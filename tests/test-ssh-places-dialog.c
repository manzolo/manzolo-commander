/* The menu action, saved form, panel navigation and disconnect, without SSH. */
#include "app.h"
#include "panel.h"
#include "plugin.h"
#include "remote.h"
#include "window.h"
#include <glib/gstdio.h>

static GtkWidget *
find (GtkWidget *widget, const gchar *name)
{
  if (g_strcmp0 (gtk_widget_get_name (widget), name) == 0)
    return widget;
  if (GTK_IS_CONTAINER (widget))
    {
      GList *children = gtk_container_get_children (GTK_CONTAINER (widget));
      GtkWidget *found = NULL;

      for (GList *l = children; l != NULL && found == NULL; l = l->next)
        found = find (l->data, name);
      g_list_free (children);
      return found;
    }
  return NULL;
}

static GtkWidget *
dialog_or_null (void)
{
  GList *windows = gtk_window_list_toplevels ();
  GtkWidget *found = NULL;

  for (GList *l = windows; l != NULL && found == NULL; l = l->next)
    found = find (l->data, "ssh-places");
  g_list_free (windows);
  return found;
}

/* Connected: the dialog closes by itself. */
static void
wait_closed (void)
{
  for (gint i = 0; i < 300 && dialog_or_null () != NULL; i++)
    {
      while (g_main_context_iteration (NULL, FALSE))
        ;
      g_usleep (10000);
    }
  g_assert_null (dialog_or_null ());
}

static const gchar *
button_label (GtkWidget *d, gint response)
{
  return gtk_button_get_label (GTK_BUTTON (gtk_dialog_get_widget_for_response (
      GTK_DIALOG (d), response)));
}

static GtkWidget *
dialog (void)
{
  GList *windows = gtk_window_list_toplevels ();
  GtkWidget *found = NULL;

  for (GList *l = windows; l != NULL && found == NULL; l = l->next)
    found = find (l->data, "ssh-places");
  g_list_free (windows);
  g_assert_nonnull (found);
  return found;
}

static void
set (GtkWidget *d, const gchar *name, const gchar *value)
{
  GtkWidget *entry = find (d, name);

  g_assert_nonnull (entry);
  gtk_entry_set_text (GTK_ENTRY (entry), value);
}

static void
wait_status (GtkWidget *d, const gchar *expected)
{
  GtkWidget *status = find (d, "ssh-status");
  gint64 deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;

  while (g_strcmp0 (gtk_label_get_text (GTK_LABEL (status)), expected) != 0 &&
         g_get_monotonic_time () < deadline)
    {
      while (g_main_context_iteration (NULL, FALSE));
      g_usleep (5000);
    }
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (status)), ==, expected);
}

static gboolean
menu_has (GMenuModel *menu, const gchar *label)
{
  for (gint i = 0; i < g_menu_model_get_n_items (menu); i++)
    {
      gchar *text = NULL;
      g_menu_model_get_item_attribute (menu, i, G_MENU_ATTRIBUTE_LABEL, "s", &text);
      gboolean match = g_strcmp0 (text, label) == 0;
      g_free (text);
      if (match)
        return TRUE;
      const gchar *links[] = { G_MENU_LINK_SECTION, G_MENU_LINK_SUBMENU };
      for (guint j = 0; j < G_N_ELEMENTS (links); j++)
        {
          GMenuModel *child = g_menu_model_get_item_link (menu, i, links[j]);
          if (child != NULL)
            {
              match = menu_has (child, label);
              g_object_unref (child);
              if (match)
                return TRUE;
            }
        }
    }
  return FALSE;
}

/* Is the button to leave the server there, in this panel? */
static gboolean
can_leave (McPanel *panel)
{
  return gtk_widget_get_visible (find (mc_panel_get_widget (panel),
                                       "path-disconnect"));
}

static void
connect_again (GtkWidget *window)
{
  GtkWidget *d;

  g_action_group_activate_action (G_ACTION_GROUP (window), "plugin-action",
                                  g_variant_new_string ("ssh-places.connect"));
  d = dialog ();
  g_assert_cmpstr (button_label (d, 3), ==, "_Connect");
  gtk_dialog_response (GTK_DIALOG (d), 3);
  wait_closed ();
}

int
main (int argc, char **argv)
{
  GError *error = NULL;
  GtkApplication *app;
  GtkWidget *window, *d;
  gchar *uri, *path;

  gtk_init (&argc, &argv);
  g_assert_true (mc_plugin_load (g_getenv ("MC_TEST_SSH_PLUGIN"), &error));
  g_assert_no_error (error);
  app = mc_app_new (G_APPLICATION_NON_UNIQUE);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, &error));
  g_assert_no_error (error);
  g_assert_true (menu_has (gtk_application_get_menubar (app), "SSH Places…"));
  /* In every language, not only in the one the menus are written in. */
  g_action_group_change_action_state (G_ACTION_GROUP (app), "language",
                                      g_variant_new_string ("it"));
  while (g_main_context_iteration (NULL, FALSE))
    ;
  g_assert_true (menu_has (gtk_application_get_menubar (app), "_Vai"));
  g_assert_true (menu_has (gtk_application_get_menubar (app), "Posizioni SSH…"));
  g_action_group_change_action_state (G_ACTION_GROUP (app), "language",
                                      g_variant_new_string ("en"));
  while (g_main_context_iteration (NULL, FALSE))
    ;
  window = mc_window_new (app);
  gtk_widget_show_all (window);
  g_action_group_activate_action (G_ACTION_GROUP (window), "plugin-action",
                                  g_variant_new_string ("ssh-places.connect"));
  d = dialog ();
  set (d, "ssh-name", "Test server");
  set (d, "ssh-host", "test.invalid");
  set (d, "ssh-user", "alice");
  set (d, "ssh-folder", "/remote folder");
  gtk_spin_button_set_value (GTK_SPIN_BUTTON (find (d, "ssh-port")), 2222);
  gtk_dialog_response (GTK_DIALOG (d), 1); /* Save. */
  wait_status (d, "Connection saved. No password is stored.");
  gtk_dialog_response (GTK_DIALOG (d), GTK_RESPONSE_CLOSE);
  g_action_group_activate_action (G_ACTION_GROUP (window), "plugin-action",
                                  g_variant_new_string ("ssh-places.connect"));
  d = dialog ();
  g_assert_cmpstr (gtk_entry_get_text (GTK_ENTRY (find (d, "ssh-host"))), ==, "test.invalid");
  g_assert_cmpstr (gtk_entry_get_text (GTK_ENTRY (find (d, "ssh-folder"))), ==, "/remote folder");
  g_assert_cmpint (gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (find (d, "ssh-port"))), ==, 2222);
  g_assert_cmpstr (button_label (d, 3), ==, "_Connect");
  gtk_dialog_response (GTK_DIALOG (d), 3); /* Connect. */
  wait_closed ();
  path = g_build_filename (g_getenv ("XDG_RUNTIME_DIR"), "manzolo-commander", "ssh", "Test server", NULL);
  uri = g_filename_to_uri (path, NULL, NULL);
  McPanel *left = mc_window_get_panel (window, 0);
  McPanel *right = mc_window_get_panel (window, 1);
  g_assert_cmpstr (mc_panel_get_location (left), ==, uri);
  g_assert_cmpuint (mc_panel_get_n_entries (left), ==, 1);
  mc_panel_set_location (right, uri);

  /* Again, already connected: Open, and it only shows it. */
  mc_panel_go_up (left);
  g_action_group_activate_action (G_ACTION_GROUP (window), "plugin-action",
                                  g_variant_new_string ("ssh-places.connect"));
  d = dialog ();
  g_assert_cmpstr (button_label (d, 3), ==, "_Open");
  wait_status (d, "Already connected: Open shows it.");
  gtk_dialog_response (GTK_DIALOG (d), 3);
  wait_closed ();
  g_assert_cmpstr (mc_panel_get_location (left), ==, uri);

  /* The end of the program does not force what is in use. */
  gchar *busy = g_build_filename (g_getenv ("XDG_RUNTIME_DIR"), "ssh-busy", NULL);
  gchar *file = g_strconcat (uri, "/remote.txt", NULL);
  gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  g_assert_true (g_file_set_contents (busy, "", 0, NULL));
  mc_remote_disconnect_all (5000);
  g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));
  g_remove (busy);

  /* The button is there on the server, and leaves it with both panels. */
  g_assert_true (can_leave (left) && can_leave (right));
  g_assert_true (g_action_group_get_action_enabled (G_ACTION_GROUP (window),
                                                    "disconnect"));
  gtk_button_clicked (GTK_BUTTON (find (mc_panel_get_widget (right),
                                        "path-disconnect")));
  for (gint i = 0; i < 500 && g_file_test (path, G_FILE_TEST_EXISTS); i++)
    {
      while (g_main_context_iteration (NULL, FALSE));
      g_usleep (10000);
    }
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_assert_cmpstr (mc_panel_get_location (left), ==, home);
  g_assert_cmpstr (mc_panel_get_location (right), ==, home);
  g_assert_false (can_leave (left) || can_leave (right));
  g_assert_false (g_action_group_get_action_enabled (G_ACTION_GROUP (window),
                                                     "disconnect"));

  /* Changing folder leaves it connected; the end of the program does not. */
  connect_again (window);
  mc_panel_set_location (right, home);
  mc_panel_set_location (left, home);
  while (g_main_context_iteration (NULL, FALSE));
  g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));
  mc_remote_disconnect_all (5000);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));

  /* Unless a file of it went to another program. */
  connect_again (window);
  mc_remote_used (file);
  mc_remote_disconnect_all (5000);
  g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));
  mc_panel_set_location (left, uri);
  mc_panel_set_location (right, uri);
  g_free (file);
  g_free (busy);

  g_action_group_activate_action (G_ACTION_GROUP (window), "plugin-action",
                                  g_variant_new_string ("ssh-places.connect"));
  d = dialog ();
  gtk_dialog_response (GTK_DIALOG (d), 4); /* Disconnect both panels. */
  wait_status (d, "Disconnected.");
  g_assert_cmpstr (button_label (d, 3), ==, "_Connect");
  g_assert_cmpstr (mc_panel_get_location (left), ==, home);
  g_assert_cmpstr (mc_panel_get_location (right), ==, home);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  gchar *program = g_build_filename (g_getenv ("PATH"), "sshfs", NULL);
  gchar *hidden = g_strconcat (program, ".hidden", NULL);
  g_assert_cmpint (g_rename (program, hidden), ==, 0);
  gtk_dialog_response (GTK_DIALOG (d), 3);
  wait_status (d, "SSH folders need the GVfs SFTP backend (gvfs-backends) or sshfs. Neither is available.");
  g_assert_cmpint (g_rename (hidden, program), ==, 0);
  gchar *slow = g_build_filename (g_getenv ("XDG_RUNTIME_DIR"), "ssh-slow", NULL);
  g_assert_true (g_file_set_contents (slow, "", 0, NULL));
  gtk_dialog_response (GTK_DIALOG (d), 3);
  gtk_dialog_response (GTK_DIALOG (d), GTK_RESPONSE_CLOSE); /* Cancel. */
  wait_status (d, "Operation was cancelled");
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_remove (slow);
  g_free (slow);
  g_free (hidden);
  g_free (program);
  gtk_dialog_response (GTK_DIALOG (d), 2); /* Remove saved connection. */
  wait_status (d, "Connection removed. Any active mount stays connected.");
  gtk_dialog_response (GTK_DIALOG (d), GTK_RESPONSE_CLOSE);
  gtk_widget_destroy (window);
  g_object_unref (app);
  g_free (home);
  g_free (uri);
  g_free (path);
  return 0;
}
