/* gui-snapshot.c - the real window, driven through its actions on a small
 * tree of files, with a picture saved along the way. Run it with
 * tests/gui-snapshot.sh, which gives it a display nobody sees.
 *
 * It is a smoke test of what the unit tests cannot reach: the panels, the
 * dialogs of copy, move and delete, the worker thread, a plugin's action.
 * The dialogs are answered by timers, as a person would.
 */
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <string.h>

#include "app.h"
#include "panel.h"
#include "plugin.h"
#include "window.h"

static GtkApplication *app;
static const gchar    *out_dir;
static gchar          *root;
static gint            failures;
static guint           step;
static const gchar    *pending_snapshot;
static gchar          *captured;      /* the text of the last message box */

#define CHECK(cond) \
  G_STMT_START { \
    if (!(cond)) \
      { \
        g_printerr ("FAILED (step %u): %s\n", step, #cond); \
        failures++; \
      } \
  } G_STMT_END

/* ---- the tree of files -------------------------------------------------- */

static gchar *
path_of (const gchar *relative)
{
  return g_build_filename (root, relative, NULL);
}

static gchar *
uri_of (const gchar *relative)
{
  gchar *path = path_of (relative);
  gchar *uri = g_filename_to_uri (path, NULL, NULL);

  g_free (path);
  return uri;
}

static void
write_file (const gchar *relative, const gchar *content)
{
  gchar *path = path_of (relative);
  gchar *dir = g_path_get_dirname (path);

  g_mkdir_with_parents (dir, 0755);
  g_file_set_contents (path, content, -1, NULL);
  g_free (dir);
  g_free (path);
}

static gboolean
exists (const gchar *relative)
{
  gchar   *path = path_of (relative);
  gboolean result = g_file_test (path, G_FILE_TEST_EXISTS);

  g_free (path);
  return result;
}

static gboolean
has_content (const gchar *relative, const gchar *expected)
{
  gchar   *path = path_of (relative);
  gchar   *content = NULL;
  gboolean result = g_file_get_contents (path, &content, NULL, NULL) &&
                    g_str_equal (content, expected);

  g_free (content);
  g_free (path);
  return result;
}

static void
remove_tree (const gchar *path)
{
  if (g_file_test (path, G_FILE_TEST_IS_DIR))
    {
      GDir        *dir = g_dir_open (path, 0, NULL);
      const gchar *name;

      while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
        {
          gchar *child = g_build_filename (path, name, NULL);

          remove_tree (child);
          g_free (child);
        }
      if (dir != NULL)
        g_dir_close (dir);
    }
  g_remove (path);
}

/* ---- the window --------------------------------------------------------- */

static GtkWidget *
window (void)
{
  GList *windows = gtk_application_get_windows (app);

  return windows != NULL ? windows->data : NULL;
}

static McPanel *
panel (gint side)
{
  return mc_window_get_panel (window (), side);
}

static void
win_action (const gchar *name)
{
  g_action_group_activate_action (G_ACTION_GROUP (window ()), name, NULL);
}

static void
snapshot (const gchar *name)
{
  pending_snapshot = name;
}

static void
take_snapshot (const gchar *name)
{
  GtkWidget       *win = window ();
  gint             width = gtk_widget_get_allocated_width (win);
  gint             height = gtk_widget_get_allocated_height (win);
  cairo_surface_t *surface =
      cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
  cairo_t         *cr = cairo_create (surface);
  gchar           *path = g_build_filename (out_dir, name, NULL);

  gtk_widget_draw (win, cr);
  CHECK (cairo_surface_write_to_png (surface, path) == CAIRO_STATUS_SUCCESS);
  g_print ("%s\n", path);

  g_free (path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

/* The dialog now in front of the main window, if any. */
static GtkWidget *
open_dialog (void)
{
  GList     *toplevels = gtk_window_list_toplevels ();
  GtkWidget *dialog = NULL;
  GList     *l;

  for (l = toplevels; l != NULL; l = l->next)
    if (GTK_IS_DIALOG (l->data) && gtk_widget_get_visible (l->data))
      dialog = l->data;
  g_list_free (toplevels);
  return dialog;
}

/* Answers the dialog that is open, as a click on one of its buttons. */
static gboolean
answer (gpointer response)
{
  GtkWidget *dialog = open_dialog ();

  if (dialog == NULL)
    {
      g_printerr ("FAILED (step %u): no dialog to answer\n", step);
      failures++;
      return G_SOURCE_REMOVE;
    }
  if (GTK_IS_MESSAGE_DIALOG (dialog))
    {
      g_free (captured);
      g_object_get (dialog, "secondary-text", &captured, NULL);
    }
  gtk_dialog_response (GTK_DIALOG (dialog), GPOINTER_TO_INT (response));
  return G_SOURCE_REMOVE;
}

/* A dialog blocks the action that opens it: its answer must be on its way
 * before. `delay` is in milliseconds from now. */
static void
answer_later (guint delay, gint response)
{
  g_timeout_add (delay, answer, GINT_TO_POINTER (response));
}

static guint
selection_length (gint side)
{
  GPtrArray *selection = mc_panel_get_selection (panel (side));
  guint      length = selection->len;

  g_ptr_array_unref (selection);
  return length;
}

/* ---- the script --------------------------------------------------------- */

static gboolean
next_step (gpointer user_data)
{
  gchar *uri;

  /* A job still running, or a dialog still open: wait for the next turn. */
  if (mc_window_is_busy (window ()) || open_dialog () != NULL)
    return G_SOURCE_CONTINUE;

  if (pending_snapshot != NULL)
    {
      take_snapshot (pending_snapshot);
      pending_snapshot = NULL;
    }

  switch (++step)
    {
    case 1:     /* the two folders, hidden files not shown */
      uri = uri_of ("sinistra");
      mc_panel_set_location (panel (0), uri);
      g_free (uri);
      uri = uri_of ("destra");
      mc_panel_set_location (panel (1), uri);
      g_free (uri);
      CHECK (mc_panel_get_n_entries (panel (0)) == 3);
      CHECK (mc_panel_get_n_entries (panel (1)) == 0);
      CHECK (mc_plugins_get_all ()->len == 1);
      break;

    case 2:     /* Ctrl+H */
      g_action_group_change_action_state (G_ACTION_GROUP (app), "show-hidden",
                                          g_variant_new_boolean (TRUE));
      CHECK (mc_panel_get_n_entries (panel (0)) == 4);
      snapshot ("1-panels.png");
      break;

    case 3:     /* F5 on a folder: copied with what is inside */
      mc_panel_grab_focus (panel (0));
      mc_panel_select_name (panel (0), "documenti");
      CHECK (selection_length (0) == 1);
      answer_later (300, GTK_RESPONSE_OK);
      win_action ("copy");
      break;

    case 4:
      CHECK (has_content ("destra/documenti/dentro.txt", "dentro\n"));
      CHECK (has_content ("sinistra/documenti/dentro.txt", "dentro\n"));
      CHECK (mc_panel_get_n_entries (panel (1)) == 1);
      break;

    case 5:     /* F6 with everything marked; "documenti" is already there:
                 * the question about what exists is answered "skip" */
      mc_panel_select_all (panel (0));
      CHECK (selection_length (0) == 4);
      snapshot ("2-marked.png");
      break;

    case 6:
      answer_later (300, GTK_RESPONSE_OK);
      answer_later (700, GTK_RESPONSE_NO);
      win_action ("move");
      break;

    case 7:
      CHECK (has_content ("destra/alfa.txt", "alfa\n"));
      CHECK (has_content ("destra/beta.txt", "beta\n"));
      CHECK (has_content ("destra/.nascosto", "x\n"));
      CHECK (!exists ("sinistra/alfa.txt"));
      /* The file that was skipped is still in the source. */
      CHECK (has_content ("sinistra/documenti/dentro.txt", "dentro\n"));
      CHECK (mc_panel_get_n_entries (panel (0)) == 1);
      CHECK (mc_panel_get_n_entries (panel (1)) == 4);
      break;

    case 8:     /* F8, confirmed */
      mc_panel_select_name (panel (0), "documenti");
      answer_later (300, GTK_RESPONSE_YES);
      win_action ("delete");
      break;

    case 9:
      CHECK (!exists ("sinistra/documenti"));
      CHECK (mc_panel_get_n_entries (panel (0)) == 0);
      /* F8 again, but changing one's mind. */
      mc_panel_grab_focus (panel (1));
      mc_panel_select_name (panel (1), "beta.txt");
      answer_later (300, GTK_RESPONSE_CANCEL);
      win_action ("delete");
      break;

    case 10:
      CHECK (has_content ("destra/beta.txt", "beta\n"));
      /* F7 and a rename. */
      answer_later (300, GTK_RESPONSE_OK);
      win_action ("make-directory");      /* the box is empty: no folder */
      break;

    case 11:
      CHECK (mc_panel_get_n_entries (panel (1)) == 4);
      /* The plugin's action on a file whose checksum is known. */
      mc_panel_select_name (panel (1), "alfa.txt");
      answer_later (300, GTK_RESPONSE_CLOSE);
      g_action_group_activate_action (G_ACTION_GROUP (window ()),
                                      "plugin-action",
                                      g_variant_new_string ("example.sha256"));
      break;

    case 12:
      {
        gchar *sum = g_compute_checksum_for_string (G_CHECKSUM_SHA256,
                                                    "alfa\n", -1);

        CHECK (captured != NULL && strstr (captured, sum) != NULL);
        g_free (sum);
      }
      g_action_group_change_action_state (G_ACTION_GROUP (app), "dark-theme",
                                          g_variant_new_boolean (TRUE));
      win_action ("swap");
      snapshot ("3-dark-swapped.png");
      break;

    case 13:
      uri = uri_of ("destra");
      CHECK (g_str_equal (mc_panel_get_location (panel (0)), uri));
      g_free (uri);
      break;

    default:
      g_action_group_activate_action (G_ACTION_GROUP (app), "quit", NULL);
      return G_SOURCE_REMOVE;
    }
  return G_SOURCE_CONTINUE;
}

static void
on_startup_done (GApplication *application, gpointer user_data)
{
  g_timeout_add (400, next_step, NULL);
}

int
main (int argc, char **argv)
{
  if (argc != 2)
    {
      g_printerr ("usage: %s OUTPUT_DIR\n", argv[0]);
      return 2;
    }
  out_dir = argv[1];

  root = g_dir_make_tmp ("manzolo-commander-XXXXXX", NULL);
  write_file ("sinistra/alfa.txt", "alfa\n");
  write_file ("sinistra/beta.txt", "beta\n");
  write_file ("sinistra/.nascosto", "x\n");
  write_file ("sinistra/documenti/dentro.txt", "dentro\n");
  write_file ("destra/.keep", "");
  {
    gchar *keep = path_of ("destra/.keep");

    g_remove (keep);
    g_free (keep);
  }

  app = mc_app_new (G_APPLICATION_NON_UNIQUE);
  g_signal_connect_after (app, "startup", G_CALLBACK (on_startup_done), NULL);
  g_application_run (G_APPLICATION (app), 1, argv);
  g_object_unref (app);

  remove_tree (root);
  g_free (root);
  g_free (captured);

  if (failures > 0)
    g_printerr ("%d check(s) failed\n", failures);
  return failures > 0 ? 1 : 0;
}
