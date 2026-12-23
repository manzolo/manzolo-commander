/* gui-tools.c - the windows of the Tools menu, the filter and the tabs, in
 * the real window on a small tree of files. Run as gui-snapshot.c is, by
 * tests/gui-snapshot.sh. */
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <string.h>

#include "app.h"
#include "panel.h"
#include "searchdialog.h"
#include "settings.h"
#include "vfs.h"
#include "window.h"

static GtkApplication *app;
static const gchar    *out_dir;
static gchar          *root;
static gint            failures;

#define CHECK(cond) \
  G_STMT_START { \
    if (!(cond)) \
      { \
        g_printerr ("FAILED (%s:%d): %s\n", G_STRFUNC, __LINE__, #cond); \
        failures++; \
      } \
  } G_STMT_END

/* ---- files ----------------------------------------------------------------- */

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

static void
remove_tree (const gchar *path)
{
  GDir        *dir = g_file_test (path, G_FILE_TEST_IS_SYMLINK)
      ? NULL : g_dir_open (path, 0, NULL);
  const gchar *name;

  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
      gchar *child = g_build_filename (path, name, NULL);

      remove_tree (child);
      g_free (child);
    }
  if (dir != NULL)
    g_dir_close (dir);
  g_remove (path);
}

/* ---- the window --------------------------------------------------------------- */

static GtkWidget *
window (void)
{
  GList *windows = gtk_application_get_windows (app);
  GList *l;

  for (l = windows; l != NULL; l = l->next)
    if (GTK_IS_APPLICATION_WINDOW (l->data))
      return l->data;
  return NULL;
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
show (gint side, const gchar *relative)
{
  gchar *uri = uri_of (relative);

  mc_panel_set_location (panel (side), uri);
  g_free (uri);
}

static gboolean
shows (gint side, const gchar *relative)
{
  gchar   *uri = uri_of (relative);
  gboolean same = g_strcmp0 (mc_panel_get_location (panel (side)), uri) == 0;

  g_free (uri);
  return same;
}

static gboolean
cursor_is_on (gint side, const gchar *name)
{
  const McEntry *entry = mc_panel_get_cursor_entry (panel (side));

  return entry != NULL && g_strcmp0 (entry->name, name) == 0;
}

static void
wait_ms (guint ms)
{
  gint64 end = g_get_monotonic_time () + (gint64) ms * 1000;

  while (g_get_monotonic_time () < end)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (2000);
}

/* Until `cond` holds, ten seconds at most. */
#define WAIT_FOR(cond) \
  G_STMT_START { \
    guint tries_; \
    for (tries_ = 0; !(cond) && tries_ < 500; tries_++) \
      wait_ms (20); \
    CHECK (cond); \
  } G_STMT_END

static void
take_picture (GtkWidget *win, const gchar *name)
{
  cairo_surface_t *surface;
  cairo_t         *cr;
  GtkAllocation    room;
  gchar           *path = g_build_filename (out_dir, name, NULL);

  wait_ms (250);
  gtk_widget_get_preferred_size (win, NULL, NULL);
  gtk_widget_get_allocation (win, &room);
  gtk_widget_size_allocate (win, &room);
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, room.width,
                                        room.height);
  cr = cairo_create (surface);
  gtk_widget_draw (win, cr);
  CHECK (cairo_surface_write_to_png (surface, path) == CAIRO_STATUS_SUCCESS);
  g_print ("%s\n", path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  g_free (path);
}

/* ---- finding files --------------------------------------------------------------- */

static void
test_find (void)
{
  McSearchDialog *d;

  write_file ("find/one.txt", "a needle\n");
  write_file ("find/deep/er/two.txt", "the Needle again\n");
  write_file ("find/deep/three.log", "nothing\n");
  show (0, "find");
  mc_panel_grab_focus (panel (0));
  win_action ("find");
  d = mc_window_get_search (window ());
  CHECK (gtk_widget_get_visible (mc_search_dialog_get_window (d)));

  mc_search_dialog_start (d, "*.txt;*.log", "");
  WAIT_FOR (!mc_search_dialog_is_running (d));
  CHECK (mc_search_dialog_n_found (d) == 3);
  /* a new search starts from nothing */
  mc_search_dialog_start (d, "", "needle");
  WAIT_FOR (!mc_search_dialog_is_running (d));
  CHECK (mc_search_dialog_n_found (d) == 2);
  take_picture (mc_search_dialog_get_window (d), "tools-find.png");

  /* choosing one: the panel goes there, the window steps aside */
  mc_search_dialog_choose (d, 1);
  CHECK (shows (0, "find/deep/er"));
  CHECK (cursor_is_on (0, "two.txt"));
  CHECK (!gtk_widget_get_visible (mc_search_dialog_get_window (d)));
  /* and is as it was when it comes back */
  win_action ("find");
  CHECK (mc_search_dialog_n_found (d) == 2);
  gtk_widget_hide (mc_search_dialog_get_window (d));
}

/* ---- the filter --------------------------------------------------------------------- */

static GtkWidget *
find_child (GtkWidget *widget, GType type, const gchar *style_class)
{
  GList     *children, *l;
  GtkWidget *found = NULL;

  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type) &&
      (style_class == NULL ||
       gtk_style_context_has_class (gtk_widget_get_style_context (widget),
                                    style_class)))
    return widget;
  if (!GTK_IS_CONTAINER (widget))
    return NULL;
  children = gtk_container_get_children (GTK_CONTAINER (widget));
  for (l = children; l != NULL && found == NULL; l = l->next)
    found = find_child (l->data, type, style_class);
  g_list_free (children);
  return found;
}

static gboolean
press (GtkWidget *widget, guint keyval, GdkModifierType state)
{
  GdkEvent *event = gdk_event_new (GDK_KEY_PRESS);
  gboolean  handled = FALSE;

  event->key.window = g_object_ref (gtk_widget_get_window (window ()));
  event->key.send_event = TRUE;
  event->key.keyval = keyval;
  event->key.state = state;
  gdk_event_set_device (event, gdk_seat_get_keyboard (
      gdk_display_get_default_seat (gdk_display_get_default ())));
  g_signal_emit_by_name (widget, "key-press-event", event, &handled);
  gdk_event_free (event);
  return handled;
}

static guint
n_marked_or_cursor (gint side)
{
  GPtrArray *items = mc_panel_get_selection (panel (side));
  guint      n = items->len;

  g_ptr_array_unref (items);
  return n;
}

static void
test_filter (void)
{
  GtkWidget *bar, *entry, *list;

  write_file ("filter/report.pdf", "x");
  write_file ("filter/Report 2.txt", "x");
  write_file ("filter/notes.txt", "x");
  write_file ("filter/.report-hidden", "x");
  write_file ("filter/inside/report.txt", "x");
  show (0, "filter");
  mc_panel_grab_focus (panel (0));
  bar = find_child (mc_panel_get_widget (panel (0)), GTK_TYPE_BOX, "mc-filter");
  entry = find_child (bar, GTK_TYPE_ENTRY, NULL);
  list = find_child (mc_panel_get_widget (panel (0)), GTK_TYPE_TREE_VIEW, NULL);
  CHECK (!gtk_widget_get_visible (bar));
  CHECK (mc_panel_get_n_entries (panel (0)) == 4);
  mc_panel_select_all (panel (0));

  win_action ("filter");
  CHECK (gtk_widget_get_visible (bar));
  CHECK (gtk_widget_is_focus (entry));
  gtk_entry_set_text (GTK_ENTRY (entry), "REPORT");
  CHECK (mc_panel_get_n_entries (panel (0)) == 2);
  /* what is not shown is not marked any more */
  CHECK (n_marked_or_cursor (0) == 2);
  take_picture (window (), "tools-filter.png");
  /* a file that comes meanwhile: shown if it matches */
  write_file ("filter/report 3.txt", "x");
  write_file ("filter/other.txt", "x");
  WAIT_FOR (mc_panel_get_n_entries (panel (0)) == 3);
  gtk_entry_set_text (GTK_ENTRY (entry), "*.pdf;note");
  CHECK (mc_panel_get_n_entries (panel (0)) == 2);
  CHECK (cursor_is_on (0, "report.pdf"));

  /* Enter keeps it and goes to the list; there Esc ends it */
  CHECK (press (entry, GDK_KEY_Return, 0));
  CHECK (gtk_widget_is_focus (list));
  CHECK (g_strcmp0 (mc_panel_get_filter (panel (0)), "*.pdf;note") == 0);
  CHECK (press (list, GDK_KEY_Escape, 0));
  CHECK (mc_panel_get_filter (panel (0)) == NULL);
  CHECK (!gtk_widget_get_visible (bar));
  CHECK (mc_panel_get_n_entries (panel (0)) == 6);
  CHECK (n_marked_or_cursor (0) == 1);
  CHECK (cursor_is_on (0, "report.pdf"));

  /* it ends with the folder it was for */
  mc_panel_set_filter (panel (0), "inside");
  CHECK (cursor_is_on (0, "inside"));
  show (0, "filter/inside");
  CHECK (mc_panel_get_filter (panel (0)) == NULL);
  CHECK (mc_panel_get_n_entries (panel (0)) == 1);
}

/* ---- running it --------------------------------------------------------------------- */

static gboolean
run_all (gpointer unused)
{
  static void (*const tests[]) (void) = {
    test_find, test_filter,
  };
  guint i;

  for (i = 0; i < G_N_ELEMENTS (tests); i++)
    tests[i] ();
  gtk_window_close (GTK_WINDOW (window ()));
  return G_SOURCE_REMOVE;
}

static void
on_startup_done (GApplication *application, gpointer user_data)
{
  g_timeout_add (400, run_all, NULL);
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
  {
    gchar *cache = g_build_filename (root, "cache", NULL);

    g_setenv ("XDG_CACHE_HOME", cache, TRUE);
    g_free (cache);
  }
  app = mc_app_new (G_APPLICATION_NON_UNIQUE | G_APPLICATION_HANDLES_OPEN);
  g_signal_connect_after (app, "startup", G_CALLBACK (on_startup_done), NULL);
  g_application_run (G_APPLICATION (app), 1, argv);
  g_object_unref (app);
  remove_tree (root);
  g_free (root);
  if (failures > 0)
    g_printerr ("%d check(s) failed\n", failures);
  return failures > 0 ? 1 : 0;
}
