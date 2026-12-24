/* test-sftp-dialog.c - SSH Places with the SFTP of its own, as on Windows,
 * from the question about the server's key to the password; run by
 * tests/sftp.sh. */
#include <glib/gstdio.h>
#include <string.h>

#include "app.h"
#include "panel.h"
#include "plugin.h"
#include "settings.h"
#include "sheet.h"
#include "vfs.h"
#include "window.h"

enum { CONNECT = 3, UNMOUNT = 4 };

static GtkWidget *window;

static GtkWidget *
find (GtkWidget *widget, const gchar *name)
{
  GtkWidget *found = NULL;

  if (g_strcmp0 (gtk_widget_get_name (widget), name) == 0)
    return widget;
  if (GTK_IS_CONTAINER (widget))
    {
      GList *children = gtk_container_get_children (GTK_CONTAINER (widget));

      for (GList *l = children; l != NULL && found == NULL; l = l->next)
        found = find (l->data, name);
      g_list_free (children);
    }
  return found;
}

static GtkWidget *
anywhere (const gchar *name)
{
  GList     *windows = gtk_window_list_toplevels ();
  GtkWidget *found = NULL;

  for (GList *l = windows; l != NULL && found == NULL; l = l->next)
    found = find (l->data, name);
  g_list_free (windows);
  return found;
}

#define WAIT_FOR(cond) \
  G_STMT_START { \
    gint64 end_ = g_get_monotonic_time () + 10 * G_USEC_PER_SEC; \
    while (!(cond) && g_get_monotonic_time () < end_) \
      if (!g_main_context_iteration (NULL, FALSE)) \
        g_usleep (5000); \
    g_assert_true (cond); \
  } G_STMT_END

static void
picture (GtkWidget *win, const gchar *name)
{
  gchar           *path = g_build_filename (g_getenv ("MC_TEST_PICTURES"), name,
                                            NULL);
  GtkAllocation    room;
  cairo_surface_t *surface;
  cairo_t         *cr;
  gint64           end = g_get_monotonic_time () + 400000;

  while (g_get_monotonic_time () < end)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (2000);
  gtk_widget_get_allocation (win, &room);
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, room.width,
                                        room.height);
  cr = cairo_create (surface);
  gtk_widget_draw (win, cr);
  cairo_surface_write_to_png (surface, path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  g_free (path);
}

static GtkWidget *
open_places (const gchar *uri, const gchar *folder)
{
  GUri      *parsed = g_uri_parse (uri, G_URI_FLAGS_NONE, NULL);
  GtkWidget *d;

  g_action_group_activate_action (G_ACTION_GROUP (window), "plugin-action",
                                  g_variant_new_string ("ssh-places.connect"));
  d = anywhere ("ssh-places");
  g_assert_nonnull (d);
  gtk_entry_set_text (GTK_ENTRY (find (d, "ssh-name")), "Test");
  gtk_entry_set_text (GTK_ENTRY (find (d, "ssh-host")),
                      g_uri_get_host (parsed));
  gtk_entry_set_text (GTK_ENTRY (find (d, "ssh-user")),
                      g_uri_get_user (parsed));
  gtk_entry_set_text (GTK_ENTRY (find (d, "ssh-folder")), folder);
  gtk_spin_button_set_value (GTK_SPIN_BUTTON (find (d, "ssh-port")),
                             g_uri_get_port (parsed));
  g_uri_unref (parsed);
  return d;
}

/* Another loop runs inside each question: they are answered from here. */
static gint trust_answer;

static gboolean
answer_trust (gpointer fingerprint)
{
  GtkWidget *ask = anywhere ("ssh-trust");
  gchar     *text = NULL;

  if (ask == NULL)
    return G_SOURCE_CONTINUE;
  g_object_get (ask, "secondary-text", &text, NULL);
  if (fingerprint != NULL)
    g_assert_nonnull (strstr (text, fingerprint));
  if (trust_answer == GTK_RESPONSE_YES)
    picture (ask, "sftp-trust.png");
  g_free (text);
  gtk_dialog_response (GTK_DIALOG (ask), trust_answer);
  return G_SOURCE_REMOVE;
}

static McSheet *
sheet (void)
{
  GtkWidget *overlay = window;
  GList     *todo = g_list_prepend (NULL, overlay);
  McSheet   *found = NULL;

  while (todo != NULL && found == NULL)
    {
      GtkWidget *at = todo->data;

      todo = g_list_delete_link (todo, todo);
      if (GTK_IS_OVERLAY (at))
        found = mc_sheet_shown (GTK_OVERLAY (at));
      if (GTK_IS_CONTAINER (at))
        todo = g_list_concat (gtk_container_get_children (GTK_CONTAINER (at)),
                              todo);
    }
  g_list_free (todo);
  return found;
}

static guint passwords_typed;

static gboolean
type_password (gpointer password)
{
  static gboolean wrong_first = TRUE;
  GtkWidget      *entry = anywhere ("sheet-password");
  McSheet        *s = sheet ();

  if (entry == NULL || s == NULL)
    return G_SOURCE_CONTINUE;
  if (wrong_first)
    {
      wrong_first = FALSE;
      gtk_entry_set_text (GTK_ENTRY (entry), "not this");
      mc_sheet_accept (s);
      g_assert_cmpstr (mc_sheet_get_problem (s), ==,
                       "The password is not right");
      picture (window, "sftp-password.png");
      return G_SOURCE_CONTINUE;
    }
  gtk_entry_set_text (GTK_ENTRY (entry), password);
  mc_sheet_accept (s);
  passwords_typed++;
  return G_SOURCE_REMOVE;
}

/* What F12 would start. */
static gchar *started;

static gboolean
record_spawn (gchar **argv, const gchar *cwd, GError **error)
{
  g_free (started);
  started = g_strjoinv (" ", argv);
  return TRUE;
}

int
main (int argc, char **argv)
{
  const gchar    *base = g_getenv ("MC_TEST_SFTP");
  const gchar    *folder = g_getenv ("MC_TEST_SFTP_ROOT");
  const gchar    *locked = g_getenv ("MC_TEST_SFTP_PASSWORD_URI");
  GtkApplication *app;
  GtkWidget      *d;
  McPanel        *left, *right;
  gchar          *uri, *path, *home;
  GError         *error = NULL;

  gtk_init (&argc, &argv);
  g_assert_true (mc_plugin_load (g_getenv ("MC_TEST_SSH_PLUGIN"), &error));
  g_assert_no_error (error);
  app = mc_app_new (G_APPLICATION_NON_UNIQUE);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, &error));
  window = mc_window_new (app);
  gtk_widget_show_all (window);
  left = mc_window_get_panel (window, 0);
  right = mc_window_get_panel (window, 1);
  path = g_build_filename (folder, "report \xc3\xa8.txt", NULL);
  g_assert_true (g_file_set_contents (path, "remote", -1, NULL));

  /* No: nothing is remembered, nothing opened. */
  d = open_places (base, folder);
  trust_answer = GTK_RESPONSE_CANCEL;
  g_timeout_add (50, answer_trust, (gpointer) g_getenv ("MC_TEST_SFTP_FINGERPRINT"));
  gtk_dialog_response (GTK_DIALOG (d), CONNECT);
  WAIT_FOR (g_strcmp0 (gtk_label_get_text (GTK_LABEL (find (d, "ssh-status"))),
                       "Not connected.") == 0);
  g_assert_false (g_str_has_prefix (mc_panel_get_location (left), "sftp:"));
  /* Yes. */
  trust_answer = GTK_RESPONSE_YES;
  g_timeout_add (50, answer_trust, NULL);
  gtk_dialog_response (GTK_DIALOG (d), CONNECT);
  WAIT_FOR (anywhere ("ssh-places") == NULL);
  WAIT_FOR (g_str_has_prefix (mc_panel_get_location (left), "sftp:"));
  WAIT_FOR (mc_panel_get_n_entries (left) == 1);
  uri = g_strdup (mc_panel_get_location (left));
  mc_panel_select_name (left, "report \xc3\xa8.txt");
  g_assert_cmpstr (mc_panel_get_cursor_entry (left)->name, ==,
                   "report \xc3\xa8.txt");
  picture (window, "sftp-panel.png");

  /* Known now: no question. And away from both panels at the end. */
  mc_panel_set_location (right, uri);
  WAIT_FOR (g_strcmp0 (mc_panel_get_location (right), uri) == 0);
  d = open_places (base, folder);
  gtk_dialog_response (GTK_DIALOG (d), UNMOUNT);
  WAIT_FOR (g_strcmp0 (gtk_label_get_text (GTK_LABEL (find (d, "ssh-status"))),
                       "Disconnected.") == 0);
  home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  g_assert_cmpstr (mc_panel_get_location (left), ==, home);
  g_assert_cmpstr (mc_panel_get_location (right), ==, home);
  gtk_dialog_response (GTK_DIALOG (d), GTK_RESPONSE_CLOSE);

  /* A key with a password, chosen and saved: from then on it is the one, also
   * for who goes there without the dialog, though ~/.ssh has a good one. */
  d = open_places (base, folder);
  g_free (path);
  path = g_build_filename (g_getenv ("MC_TEST_SFTP_KEYS"), "locked", NULL);
  gtk_entry_set_text (GTK_ENTRY (find (d, "ssh-key")), path);
  picture (d, "sftp-places.png");
  gtk_dialog_response (GTK_DIALOG (d), 1 /* Save */);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (find (d, "ssh-status"))), ==,
                   "Connection saved. No password is stored.");
  g_assert_cmpstr (gtk_entry_get_text (GTK_ENTRY (find (d, "ssh-key"))), ==,
                   path);
  gtk_dialog_response (GTK_DIALOG (d), GTK_RESPONSE_CLOSE);
  g_timeout_add (50, type_password, (gpointer) "made up");
  mc_panel_set_location (left, uri);
  WAIT_FOR (g_strcmp0 (mc_panel_get_location (left), uri) == 0);
  WAIT_FOR (mc_panel_get_n_entries (left) == 1);
  g_assert_cmpuint (passwords_typed, ==, 1);
  {
    static const McLaunchHooks hooks = { NULL, record_spawn };
    gchar *wanted = g_strdup_printf (
        "-i %s -o IdentitiesOnly=yes -l %s -- 127.0.0.1 cd -- '%s' && exec "
        "$SHELL -l", path, g_get_user_name (), folder);

    settings_get ()->terminal = g_strdup ("sh");
    mc_window_set_launch_hooks (&hooks);
    g_action_group_activate_action (G_ACTION_GROUP (window), "terminal", NULL);
    mc_window_set_launch_hooks (NULL);
    g_assert_nonnull (started);
    g_assert_true (g_str_has_suffix (started, wanted));
    g_free (wanted);
  }

  /* The button at the end of the path: both panels out, the connection
   * closed and its password forgotten, so that it is asked for again. */
  mc_panel_set_location (right, uri);
  WAIT_FOR (g_strcmp0 (mc_panel_get_location (right), uri) == 0);
  gtk_button_clicked (GTK_BUTTON (find (mc_panel_get_widget (left),
                                        "path-disconnect")));
  WAIT_FOR (g_strcmp0 (mc_panel_get_location (left), home) == 0);
  WAIT_FOR (g_strcmp0 (mc_panel_get_location (right), home) == 0);
  WAIT_FOR (mc_window_get_notice (window) != NULL &&
            g_str_has_prefix (mc_window_get_notice (window),
                              "Disconnected from "));
  g_timeout_add (50, type_password, (gpointer) "made up");
  mc_panel_set_location (left, uri);
  WAIT_FOR (g_strcmp0 (mc_panel_get_location (left), uri) == 0);
  g_assert_cmpuint (passwords_typed, ==, 2);

  if (locked != NULL)
    {
      d = open_places (locked, "/");
      gtk_entry_set_text (GTK_ENTRY (find (d, "ssh-key")), "");
      g_timeout_add (50, answer_trust, NULL);
      g_timeout_add (50, type_password, (gpointer) g_getenv ("MC_TEST_SFTP_PASSWORD"));
      gtk_dialog_response (GTK_DIALOG (d), CONNECT);
      WAIT_FOR (anywhere ("ssh-places") == NULL);
      WAIT_FOR (g_str_has_prefix (mc_panel_get_location (left), "sftp:"));
      WAIT_FOR (mc_panel_get_n_entries (left) > 3);
    }
  g_free (home);
  g_free (uri);
  g_free (path);
  gtk_widget_destroy (window);
  g_object_unref (app);
  g_print ("SSH Places with its own SFTP: all as expected\n");
  return 0;
}
