/* gui-tools.c - the windows of the Tools menu, the filter and the tabs, in
 * the real window on a small tree of files. Run as gui-snapshot.c is, by
 * tests/gui-snapshot.sh. */
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <string.h>

#include "app.h"
#include "i18n.h"
#include "panel.h"
#include "plugin.h"
#include "searchdialog.h"
#include "shortcuts.h"
#include "pathhints.h"
#include "settings.h"
#include "sheet.h"
#include "shellpane.h"
#include "syncdialog.h"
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

/* Broadway gives the keyboard to a window only after a dialog. */
static void
give_keyboard (void)
{
  GdkEvent *event = gdk_event_new (GDK_FOCUS_CHANGE);

  event->focus_change.window =
      g_object_ref (gtk_widget_get_window (window ()));
  event->focus_change.send_event = TRUE;
  event->focus_change.in = TRUE;
  gtk_widget_send_focus_change (window (), event);
  gdk_event_free (event);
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

static GtkWidget *
named (GtkWidget *widget, const gchar *name)
{
  GList     *children, *l;
  GtkWidget *found = NULL;

  if (g_strcmp0 (gtk_widget_get_name (widget), name) == 0)
    return widget;
  if (!GTK_IS_CONTAINER (widget))
    return NULL;
  children = gtk_container_get_children (GTK_CONTAINER (widget));
  for (l = children; l != NULL && found == NULL; l = l->next)
    found = named (l->data, name);
  g_list_free (children);
  return found;
}

/* A key, as the window hears it. */
static void
key_in (GtkWidget *win, guint keyval, guint state)
{
  GdkEvent *event = gdk_event_new (GDK_KEY_PRESS);
  gboolean  done;

  event->key.window = g_object_ref (gtk_widget_get_window (win));
  event->key.keyval = keyval;
  event->key.state = state;
  gdk_event_set_device (event, gdk_seat_get_keyboard (
      gdk_display_get_default_seat (gdk_display_get_default ())));
  g_signal_emit_by_name (win, "key-press-event", event, &done);
  gdk_event_free (event);
}

/* The rows, "name|size" with their marks, a folder before its files. */
static gchar *
find_rows (GtkWidget *win)
{
  GtkTreeModel *model = gtk_tree_view_get_model (
      GTK_TREE_VIEW (named (win, "find-list")));
  GString      *all = g_string_new (NULL);
  GtkTreeIter   iter;
  gboolean      more;

  for (more = gtk_tree_model_get_iter_first (model, &iter); more;
       more = gtk_tree_model_iter_next (model, &iter))
    {
      gchar *text, *size, *plain;
      gint   index;

      gtk_tree_model_get (model, &iter, 0, &index, 2, &text, 3, &size, -1);
      CHECK (pango_parse_markup (text, -1, 0, NULL, &plain, NULL, NULL));
      g_string_append_printf (all, "%s%s;", index < 0 ? "#" : "",
                              g_strdelimit (plain, "\n", '>'));
      if (index < 0)
        {
          g_free (plain);
          CHECK (pango_parse_markup (size, -1, 0, NULL, &plain, NULL, NULL));
          g_string_append_printf (all, "%s;", plain);
        }
      g_free (plain);
      g_free (size);
      g_free (text);
    }
  return g_string_free (all, FALSE);
}

static gboolean
rows_are (GtkWidget *win, const gchar *expected)
{
  gchar   *rows = find_rows (win);
  gboolean same = g_str_equal (rows, expected);

  if (!same)
    g_printerr ("found: %s\n", rows);
  g_free (rows);
  return same;
}

static gint
chosen_row (GtkWidget *win)
{
  GtkTreeModel *model;
  GtkTreeIter   iter;
  gint          index = -1;

  if (gtk_tree_selection_get_selected (gtk_tree_view_get_selection (
          GTK_TREE_VIEW (named (win, "find-list"))), &model, &iter))
    gtk_tree_model_get (model, &iter, 0, &index, -1);
  return index;
}

/* By folder, with the line the words are in; the arrows pass over the
 * folders. */
static void
test_find_rows (GtkWidget *win)
{
  CHECK (rows_are (win, "#find;1;one.txt>a needle;"
                        "#deep/er;1;two.txt>the Needle again;"));
  CHECK (chosen_row (win) == 0);
  key_in (win, GDK_KEY_Down, 0);
  CHECK (chosen_row (win) == 1);
  key_in (win, GDK_KEY_Down, 0);
  CHECK (chosen_row (win) == 1);
  key_in (win, GDK_KEY_Page_Up, 0);
  CHECK (chosen_row (win) == 0);
}

/* What is typed is looked for at once, from where the panel is now. */
static void
test_find_typing (gpointer d)
{
  GtkWidget *win = mc_search_dialog_get_window (d);
  GtkWidget *sought = named (win, "find-sought");
  GtkWidget *stack = named (win, "find-stack");
  GtkWidget *by_text = named (win, "find-by-text");

  /* narrowing what is shown does not leave the folder searched */
  gtk_combo_box_set_active (GTK_COMBO_BOX (named (win, "find-when")), 1);
  WAIT_FOR (!mc_search_dialog_is_running (d));
  CHECK (mc_search_dialog_n_found (d) == 2);
  gtk_combo_box_set_active (GTK_COMBO_BOX (named (win, "find-size")), 2);
  WAIT_FOR (!mc_search_dialog_is_running (d));
  CHECK (mc_search_dialog_n_found (d) == 0 && rows_are (win, ""));
  gtk_combo_box_set_active (GTK_COMBO_BOX (named (win, "find-size")), 0);
  gtk_combo_box_set_active (GTK_COMBO_BOX (named (win, "find-when")), 0);
  WAIT_FOR (!mc_search_dialog_is_running (d));
  CHECK (mc_search_dialog_n_found (d) == 2);

  /* from a folder inside, something new: there only */
  win_action ("find");
  gtk_entry_set_text (GTK_ENTRY (sought), "needle a");
  WAIT_FOR (!mc_search_dialog_is_running (d));
  CHECK (rows_are (win, "#er;1;two.txt>the Needle again;"));

  /* nothing asked: nothing shown */
  gtk_entry_set_text (GTK_ENTRY (sought), "");
  CHECK (g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (stack)),
                    "hint") == 0);
  take_picture (win, "tools-find-hint.png");

  gtk_widget_hide (win);
  show (0, "find");
  win_action ("find");
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (
      gtk_radio_button_get_group (GTK_RADIO_BUTTON (by_text))->next->data),
      TRUE);
  gtk_entry_set_text (GTK_ENTRY (sought), "t");
  gtk_entry_set_text (GTK_ENTRY (sought), "th");
  CHECK (mc_search_dialog_is_running (d));
  WAIT_FOR (!mc_search_dialog_is_running (d));
  CHECK (rows_are (win, "#deep;1;three.log;"));
  take_picture (win, "tools-find-names.png");

  /* F3 on a folder goes into it */
  gtk_entry_set_text (GTK_ENTRY (sought), "er");
  key_in (win, GDK_KEY_Return, 0);      /* typed: looks, does not go */
  CHECK (gtk_widget_get_visible (win));
  WAIT_FOR (!mc_search_dialog_is_running (d));
  CHECK (rows_are (win, "#deep;1;er;"));
  key_in (win, GDK_KEY_F3, 0);
  CHECK (shows (0, "find/deep/er"));
  CHECK (!gtk_widget_get_visible (win));
}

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

  test_find_rows (mc_search_dialog_get_window (d));

  /* choosing one: the panel goes there, the window steps aside */
  mc_search_dialog_choose (d, 1);
  CHECK (shows (0, "find/deep/er"));
  CHECK (cursor_is_on (0, "two.txt"));
  CHECK (!gtk_widget_get_visible (mc_search_dialog_get_window (d)));
  /* and is as it was when it comes back */
  win_action ("find");
  CHECK (mc_search_dialog_n_found (d) == 2);
  test_find_typing (d);
  gtk_widget_hide (mc_search_dialog_get_window (d));
}

/* ---- where the menu of a row opens -------------------------------------------------- */

static gboolean
place_is_of (const gchar *name, GType type)
{
  GdkRectangle place;
  GtkWidget   *list;
  GtkTreePath *path = NULL, *cursor = NULL;
  gint         x, y;
  gboolean     same;

  mc_panel_select_name (panel (0), name);
  wait_ms (100);
  list = mc_panel_get_cursor_place (panel (0), &place);
  if (!G_TYPE_CHECK_INSTANCE_TYPE (list, type))
    return FALSE;
  x = place.x + 2;
  y = place.y + place.height / 2;
  if (GTK_IS_TREE_VIEW (list))
    {
      gtk_tree_view_get_cursor (GTK_TREE_VIEW (list), &cursor, NULL);
      gtk_tree_view_convert_widget_to_bin_window_coords (
          GTK_TREE_VIEW (list), x, y, &x, &y);
      gtk_tree_view_get_path_at_pos (GTK_TREE_VIEW (list), x, y, &path, NULL,
                                     NULL, NULL);
    }
  else
    {
      gtk_icon_view_get_cursor (GTK_ICON_VIEW (list), &cursor, NULL);
      /* asked in the whole grid, not in the part in sight */
      x = place.x + place.width / 2;
      y += gtk_adjustment_get_value (gtk_scrollable_get_vadjustment (
          GTK_SCROLLABLE (list)));
      path = gtk_icon_view_get_path_at_pos (GTK_ICON_VIEW (list), x, y);
    }
  same = path != NULL && cursor != NULL &&
         gtk_tree_path_compare (path, cursor) == 0;
  gtk_tree_path_free (path);
  gtk_tree_path_free (cursor);
  return same;
}

/* On the row, also for one far down that has to be brought in sight. */
static void
test_menu_place (void)
{
  gint i;

  for (i = 0; i < 60; i++)
    {
      gchar *name = g_strdup_printf ("many/row-%02d.txt", i);

      write_file (name, "x");
      g_free (name);
    }
  show (0, "many");
  mc_panel_grab_focus (panel (0));
  CHECK (place_is_of ("row-01.txt", GTK_TYPE_TREE_VIEW));
  CHECK (place_is_of ("row-59.txt", GTK_TYPE_TREE_VIEW));
  CHECK (place_is_of ("row-30.txt", GTK_TYPE_TREE_VIEW));
  g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                      g_variant_new_boolean (TRUE));
  g_action_group_change_action_state (G_ACTION_GROUP (app), "icons-view",
                                      g_variant_new_boolean (TRUE));
  wait_ms (300);
  CHECK (place_is_of ("row-01.txt", GTK_TYPE_ICON_VIEW));
  CHECK (place_is_of ("row-59.txt", GTK_TYPE_ICON_VIEW));
  g_action_group_change_action_state (G_ACTION_GROUP (app), "icons-view",
                                      g_variant_new_boolean (FALSE));
  g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                      g_variant_new_boolean (FALSE));
  wait_ms (200);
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

/* ---- the questions inside the window ------------------------------------------- */

/* The one asked now, if any. */
static McSheet *
open_sheet (void)
{
  return mc_sheet_shown (GTK_OVERLAY (find_child (window (), GTK_TYPE_OVERLAY,
                                                  NULL)));
}

static GtkWidget *
in_sheet (const gchar *name)
{
  return open_sheet () != NULL
             ? named (mc_sheet_get_widget (open_sheet ()), name) : NULL;
}

/* What is done with the next question, that waits meanwhile; it has to close
 * it. */
typedef void (*InSheet) (void);

static gboolean
sheet_is_open (gpointer work)
{
  if (open_sheet () == NULL)
    return G_SOURCE_CONTINUE;
  ((InSheet) work) ();
  return G_SOURCE_REMOVE;
}

static void
ask (const gchar *action, InSheet work)
{
  guint timer = g_timeout_add (30, sheet_is_open, (gpointer) work);

  win_action (action);
  /* Asked nothing: the work waits for no one. */
  if (g_main_context_find_source_by_id (NULL, timer) != NULL)
    {
      g_source_remove (timer);
      CHECK (!"a question");
    }
}

/* ---- the menus with Alt, and all the keys --------------------------------------- */

static void
find_bar (GtkWidget *widget, gpointer found)
{
  if (GTK_IS_MENU_BAR (widget))
    *(GtkWidget **) found = widget;
}

static gboolean
menus_are_open (void)
{
  GtkWidget *bar = NULL;

  gtk_container_forall (GTK_CONTAINER (window ()), find_bar, &bar);
  return gtk_menu_shell_get_selected_item (GTK_MENU_SHELL (bar)) != NULL;
}

static void
send_key (guint keyval, gboolean down, guint state)
{
  GdkEvent *event = gdk_event_new (down ? GDK_KEY_PRESS : GDK_KEY_RELEASE);

  event->key.window = g_object_ref (gtk_widget_get_window (window ()));
  event->key.keyval = keyval;
  event->key.state = state;
  gdk_event_set_device (event, gdk_seat_get_keyboard (
      gdk_display_get_default_seat (gdk_display_get_default ())));
  gtk_widget_event (window (), event);
  gdk_event_free (event);
}

static guint worse;             /* other criticals met meanwhile */

static void
on_critical (const gchar *domain, GLogLevelFlags level, const gchar *message,
             gpointer data)
{
  if (!g_str_has_suffix (message, " >= 0' failed"))
    {
      g_printerr ("FAILED: %s\n", message);
      worse++;
    }
}

/* Alt by itself. */
static void
press_alt (guint keyval)
{
  send_key (keyval, TRUE, 0);
  CHECK (!menus_are_open ());           /* when it is let go */
  send_key (keyval, TRUE, GDK_MOD1_MASK);       /* held down */
  send_key (keyval, FALSE, GDK_MOD1_MASK);
}

static void
close_menus (void)
{
  GtkWidget *bar = NULL;

  gtk_container_forall (GTK_CONTAINER (window ()), find_bar, &bar);
  gtk_menu_shell_cancel (GTK_MENU_SHELL (bar));
}

static void
alt_behind_a_question (void)
{
  send_key (GDK_KEY_Alt_L, TRUE, 0);
  send_key (GDK_KEY_Alt_L, FALSE, GDK_MOD1_MASK);
  CHECK (!menus_are_open ());
  mc_sheet_respond (open_sheet (), GTK_RESPONSE_CANCEL);
}

static void
test_alt_menus (void)
{
  /* GTK measures and draws a menu before it has a size, on Broadway, and
   * says so: with menus that really open, those criticals are not ours. */
  GLogLevelFlags fatal = g_log_set_always_fatal (G_LOG_FATAL_MASK);
  guint          handler = g_log_set_handler ("Gtk", G_LOG_LEVEL_CRITICAL,
                                              on_critical, NULL);

  mc_panel_grab_focus (panel (0));
  CHECK (!menus_are_open ());
  press_alt (GDK_KEY_Alt_L);
  CHECK (menus_are_open ());
  close_menus ();
  CHECK (!menus_are_open ());
  /* the other one */
  press_alt (GDK_KEY_Alt_R);
  CHECK (menus_are_open ());
  close_menus ();

  /* with another key it was for that */
  send_key (GDK_KEY_Alt_L, TRUE, 0);
  send_key (GDK_KEY_Shift_L, TRUE, GDK_MOD1_MASK);
  send_key (GDK_KEY_Shift_L, FALSE, GDK_MOD1_MASK | GDK_SHIFT_MASK);
  send_key (GDK_KEY_Alt_L, FALSE, GDK_MOD1_MASK);
  CHECK (!menus_are_open ());
  send_key (GDK_KEY_Shift_L, TRUE, 0);
  send_key (GDK_KEY_Alt_L, TRUE, GDK_SHIFT_MASK);
  send_key (GDK_KEY_Alt_L, FALSE, GDK_SHIFT_MASK | GDK_MOD1_MASK);
  CHECK (!menus_are_open ());
  /* Alt+Tab: let go after another window took the keys */
  {
    GdkEvent *event = gdk_event_new (GDK_FOCUS_CHANGE);

    send_key (GDK_KEY_Alt_L, TRUE, 0);
    event->focus_change.window =
        g_object_ref (gtk_widget_get_window (window ()));
    event->focus_change.in = FALSE;
    gtk_widget_event (window (), event);
    gdk_event_free (event);
    send_key (GDK_KEY_Alt_L, FALSE, GDK_MOD1_MASK);
    CHECK (!menus_are_open ());
  }
  /* held, for the mouse or for nothing */
  send_key (GDK_KEY_Alt_L, TRUE, 0);
  wait_ms (800);
  send_key (GDK_KEY_Alt_L, FALSE, GDK_MOD1_MASK);
  CHECK (!menus_are_open ());
  /* only let go here: it was pressed elsewhere */
  send_key (GDK_KEY_Alt_L, FALSE, GDK_MOD1_MASK);
  CHECK (!menus_are_open ());
  ask ("make-directory", alt_behind_a_question);
  wait_ms (200);
  g_log_remove_handler ("Gtk", handler);
  g_log_set_always_fatal (fatal);
  CHECK (worse == 0);
}

static guint
n_shown (GtkWidget *list)
{
  GList *rows = gtk_container_get_children (GTK_CONTAINER (list)), *l;
  guint  n = 0;

  for (l = rows; l != NULL; l = l->next)
    n += gtk_widget_get_child_visible (l->data);
  g_list_free (rows);
  return n;
}

static void
test_shortcuts (void)
{
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (window ()));
  gchar         **actions = gtk_application_list_action_descriptions (app);
  GtkWidget      *win, *list, *sought, *stack;
  guint           i, all;

  /* every command that has keys is told */
  for (i = 0; actions[i] != NULL; i++)
    /* these by their keys: Ctrl+C, X, V and Z */
    if (!g_str_has_prefix (actions[i], "win.clip-") &&
        !g_str_equal (actions[i], "win.undo-delete") &&
        !mc_shortcuts_has (actions[i]))
      {
        g_printerr ("not in the shortcuts: %s\n", actions[i]);
        CHECK (FALSE);
      }
  g_strfreev (actions);

  win_action ("shortcuts");
  win = g_object_get_data (G_OBJECT (window ()), "mc-shortcuts");
  CHECK (win != NULL);
  win_action ("shortcuts");             /* not a second one */
  CHECK (win == g_object_get_data (G_OBJECT (window ()), "mc-shortcuts"));
  list = named (win, "shortcuts-list");
  sought = named (win, "shortcuts-sought");
  stack = named (win, "shortcuts-stack");
  wait_ms (100);
  all = n_shown (list);
  CHECK (all > 40);
  take_picture (win, "tools-shortcuts.png");
  gtk_entry_set_text (GTK_ENTRY (sought), "files FIND");
  wait_ms (100);
  CHECK (n_shown (list) == 1);
  gtk_entry_set_text (GTK_ENTRY (sought), "alt+f7");
  wait_ms (100);
  CHECK (n_shown (list) == 1);
  gtk_entry_set_text (GTK_ENTRY (sought), "no such thing");
  CHECK (g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (stack)),
                    "none") == 0);
  gtk_entry_set_text (GTK_ENTRY (sought), "");
  wait_ms (100);
  CHECK (n_shown (list) == all);
  key_in (win, GDK_KEY_Escape, 0);
  CHECK (g_object_get_data (G_OBJECT (window ()), "mc-shortcuts") == NULL);
}

/* A key, as it comes from the keyboard: to the window. */
static void
key (guint keyval, GdkModifierType state)
{
  gboolean asked = open_sheet () != NULL;
  gboolean taken = press (window (), keyval, state);

  /* No command of the window hears it. */
  CHECK (taken || !asked);
}

/* A key that opens a menu. Broadway, with no browser looking, has no room to
 * measure it in, and GTK complains: only there, and only GTK, may it. */
static void
menu_key (guint keyval, GdkModifierType state)
{
  GLogLevelFlags was = g_log_set_always_fatal (G_LOG_FATAL_MASK);

  g_log_set_fatal_mask ("GLib-GObject",
                        G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
  key (keyval, state);
  g_log_set_always_fatal (was);
}

/* The menu a row of the column has open, closed again: how many items it
 * had, 0 for no menu. */
static guint
close_place_menu (void)
{
  GList *l = gtk_menu_get_for_attach_widget (window ());
  guint  items = 0;

  for (; l != NULL; l = l->next)
    if (gtk_widget_get_visible (l->data))
      {
        GList *children = gtk_container_get_children (GTK_CONTAINER (l->data));

        items = g_list_length (children);
        g_list_free (children);
        gtk_menu_shell_deactivate (GTK_MENU_SHELL (l->data));
        break;
      }
  return items;
}

static gboolean
can_accept (gint response)
{
  GtkWidget *button = mc_sheet_get_answer (open_sheet (), response);

  return button != NULL && gtk_widget_is_sensitive (button);
}

static gboolean
says (const gchar *note)
{
  return g_str_equal (mc_sheet_get_note (open_sheet ()), note);
}

static void
type_in (const gchar *field, const gchar *text)
{
  gtk_entry_set_text (GTK_ENTRY (in_sheet (field)), text);
}

static gboolean
line_is (const gchar *text)
{
  GtkWidget *line = named (mc_sheet_get_widget (open_sheet ()),
                           "sheet-detail");

  return g_strcmp0 (gtk_label_get_text (GTK_LABEL (line)), text) == 0;
}

static gboolean
file_is (const gchar *relative, const gchar *content)
{
  gchar   *path = path_of (relative), *text = NULL;
  gboolean same = g_file_get_contents (path, &text, NULL, NULL) &&
                  g_strcmp0 (text, content) == 0;

  g_free (text);
  g_free (path);
  return same;
}

static void
rename_wrong_then_right (void)
{
  GtkWidget *name = in_sheet ("sheet-name");
  gint       start, end;

  CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) == name);
  CHECK (gtk_editable_get_selection_bounds (GTK_EDITABLE (name), &start, &end)
         && start == 0 && end == 6);            /* "report", not ".txt" */
  /* The commands of the window do nothing now, by key or otherwise. */
  key (GDK_KEY_F8, 0);
  win_action ("delete");
  win_action ("make-directory");
  CHECK (in_sheet ("sheet-name") == name);
  type_in ("sheet-name", "  ");
  CHECK (!can_accept (GTK_RESPONSE_OK));
  key (GDK_KEY_Return, 0);
  CHECK (open_sheet () != NULL);
  type_in ("sheet-name", "a/b");
  key (GDK_KEY_Return, 0);
  CHECK (open_sheet () != NULL && says ("A name cannot have “/” in it"));
  type_in ("sheet-name", "notes.txt");
  CHECK (says (""));
  key (GDK_KEY_Return, 0);
  CHECK (open_sheet () != NULL &&
         says ("There is already one with this name"));
  take_picture (window (), "tools-sheet-rename.png");
  type_in ("sheet-name", "summary.txt");
  key (GDK_KEY_Return, 0);
}

static void
give_up_with_escape (void)
{
  type_in ("sheet-name", "never.txt");
  key (GDK_KEY_Escape, 0);
}

static void
give_up_closing_the_window (void)
{
  gboolean  stopped = FALSE;
  GdkEvent *event = gdk_event_new (GDK_DELETE);

  type_in ("sheet-name", "never.txt");
  event->any.window = g_object_ref (gtk_widget_get_window (window ()));
  g_signal_emit_by_name (window (), "delete-event", event, &stopped);
  gdk_event_free (event);
  CHECK (stopped);
}

/* How many folders are proposed. The list itself does not open on Broadway,
 * which has no grab to give it. */
static gint
hints_offered (GtkWidget *entry)
{
  return gtk_tree_model_iter_n_children (
      gtk_entry_completion_get_model (
          gtk_entry_get_completion (GTK_ENTRY (entry))), NULL);
}

static void
copy_one (void)
{
  GtkWidget *to = in_sheet ("sheet-to"), *chips = in_sheet ("sheet-recent");
  GtkWidget *chip, *focus;
  gchar     *there = path_of ("sheet/there"), *nowhere = path_of ("sheet/no/x");
  gchar     *recent = path_of ("sheet/recent");
  gboolean   visited = FALSE;
  guint      i;

  CHECK (g_str_equal (gtk_entry_get_text (GTK_ENTRY (to)), there));
  CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) == to);
  CHECK (line_is ("8 bytes · from here"));
  WAIT_FOR (g_str_has_suffix (mc_sheet_get_note (open_sheet ()),
                              " free there"));
  take_picture (window (), "tools-sheet-copy.png");
  type_in ("sheet-to", nowhere);
  key (GDK_KEY_Return, 0);
  CHECK (open_sheet () != NULL && says ("There is no such folder"));
  type_in ("sheet-to", "");
  CHECK (!can_accept (GTK_RESPONSE_OK));
  /* a folder of before, with a click */
  chip = chips != NULL ? find_child (chips, GTK_TYPE_BUTTON, NULL) : NULL;
  CHECK (chip != NULL);
  if (chip != NULL)
    gtk_button_clicked (GTK_BUTTON (chip));
  CHECK (g_str_equal (gtk_entry_get_text (GTK_ENTRY (to)), recent));
  CHECK (can_accept (GTK_RESPONSE_OK));
  /* Half a name: the folders it may be, in a list, and Tab for the rest. */
  {
    gchar *half = path_of ("sheet/re"), *whole = path_of ("sheet/recent/");

    gtk_widget_grab_focus (to);
    type_in ("sheet-to", half);
    CHECK (hints_offered (to) == 1);
    key (GDK_KEY_Tab, 0);
    CHECK (g_str_equal (gtk_entry_get_text (GTK_ENTRY (to)), whole));
    CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) == to);
    g_free (whole);
    g_free (half);
  }
  /* The list of the arrow: Esc closes it, not the question. */
  key (GDK_KEY_Down, GDK_MOD1_MASK);
  wait_ms (300);
  CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) != to);
  key (GDK_KEY_Escape, 0);
  wait_ms (300);
  CHECK (open_sheet () != NULL);
  CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) == to);
  /* Tab goes round in the sheet, never to the panels. */
  for (i = 0; i < 12; i++)
    {
      key (GDK_KEY_Tab, 0);
      focus = gtk_window_get_focus (GTK_WINDOW (window ()));
      CHECK (focus != NULL && gtk_widget_is_ancestor (
          focus, mc_sheet_get_widget (open_sheet ())));
      visited = visited || focus == in_sheet ("sheet-name");
    }
  CHECK (visited);
  type_in ("sheet-name", "copied.txt");
  mc_sheet_accept (open_sheet ());
  g_free (recent);
  g_free (nowhere);
  g_free (there);
}

/* A whole path, name and all; the field of the name was not touched. */
static void
copy_as (void)
{
  gchar *path = path_of ("sheet/there/as.txt");

  type_in ("sheet-to", path);
  key (GDK_KEY_Return, 0);
  g_free (path);
}

/* The two disagree: not a guess, an error. */
static void
copy_as_two_names (void)
{
  gchar *path = path_of ("sheet/there/one.txt");

  type_in ("sheet-to", path);
  type_in ("sheet-name", "two.txt");
  mc_sheet_accept (open_sheet ());
  CHECK (open_sheet () != NULL && says ("There is no such folder"));
  mc_sheet_respond (open_sheet (), GTK_RESPONSE_CANCEL);
  g_free (path);
}

static void
move_many (void)
{
  CHECK (in_sheet ("sheet-name") == NULL);
  WAIT_FOR (line_is ("2 folders, 3 files · 20 bytes · from here"));
  take_picture (window (), "tools-sheet-move-dark.png");
  key (GDK_KEY_Escape, 0);
}

static void
enter (void)
{
  key (GDK_KEY_Return, 0);
}

static void
wastebasket (void)
{
  CHECK (line_is ("notes.txt, summary.txt · 14 bytes"));
  CHECK (says ("Ctrl+Z puts them back."));
  take_picture (window (), "tools-sheet-delete.png");
  key (GDK_KEY_Escape, 0);
}

/* A check that takes its time, the window alive: Enter pressed again and Esc
 * are not for it, and it is not started twice. */
static guint checks, checks_inside;

static gboolean
slow_check (McSheet *sheet, gpointer data)
{
  checks++;
  checks_inside++;
  CHECK (checks_inside == 1);
  if (checks_inside == 1)
    {
      mc_sheet_respond (sheet, GTK_RESPONSE_OK);
      mc_sheet_respond (sheet, GTK_RESPONSE_CANCEL);
      CHECK (mc_sheet_shown (GTK_OVERLAY (data)) == sheet);
    }
  checks_inside--;
  return checks > 1;            /* the first time something is wrong */
}

static gboolean
press_ok (gpointer sheet)
{
  mc_sheet_respond (sheet, GTK_RESPONSE_OK);
  return checks < 2 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

static gboolean
press_ok_once (gpointer sheet)
{
  mc_sheet_respond (sheet, GTK_RESPONSE_OK);
  return G_SOURCE_REMOVE;
}

static void
test_slow_check (void)
{
  GtkWidget *host = find_child (window (), GTK_TYPE_OVERLAY, NULL);
  McSheet   *sheet = mc_sheet_new (GTK_OVERLAY (host), NULL, "Slow", NULL);

  mc_sheet_add_answer (sheet, "Cancel", GTK_RESPONSE_CANCEL);
  mc_sheet_add_answer (sheet, "Go", GTK_RESPONSE_OK);
  mc_sheet_set_check (sheet, slow_check, host);
  g_timeout_add (50, press_ok, sheet);
  CHECK (mc_sheet_run (sheet, NULL) == GTK_RESPONSE_OK);
  CHECK (checks == 2);
  mc_sheet_free (sheet);
}

static guint stops;

static void
stop_it (gpointer loop)
{
  stops++;
  g_main_loop_quit (loop);
}

static gboolean
press_escape (gpointer sheet)
{
  mc_sheet_respond (sheet, GTK_RESPONSE_CANCEL);
  mc_sheet_respond (sheet, GTK_RESPONSE_CANCEL);
  return G_SOURCE_REMOVE;
}

/* A check that lasts until it is stopped. */
static gboolean
endless_check (McSheet *sheet, gpointer data)
{
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);

  mc_sheet_set_stop (sheet, stop_it, loop);
  g_timeout_add (50, press_escape, sheet);
  g_main_loop_run (loop);
  mc_sheet_set_stop (sheet, NULL, NULL);
  g_main_loop_unref (loop);
  return FALSE;
}

/* Cancel while it is checking: it stops, and the sheet goes, all at once. */
static void
test_stopped_check (void)
{
  GtkWidget *host = find_child (window (), GTK_TYPE_OVERLAY, NULL);
  McSheet   *sheet = mc_sheet_new (GTK_OVERLAY (host), NULL, "Endless", NULL);

  mc_sheet_add_answer (sheet, "Cancel", GTK_RESPONSE_CANCEL);
  mc_sheet_add_answer (sheet, "Go", GTK_RESPONSE_OK);
  mc_sheet_set_check (sheet, endless_check, NULL);
  g_timeout_add (50, press_ok_once, sheet);
  CHECK (mc_sheet_run (sheet, NULL) == GTK_RESPONSE_CANCEL);
  CHECK (stops == 1);
  mc_sheet_free (sheet);
}

static void
test_sheets (void)
{
  gchar *uri;

  write_file ("sheet/here/report.txt", "a report");
  write_file ("sheet/here/notes.txt", "notes\n");
  write_file ("sheet/here/box/deep/in.txt", "inside");
  write_file ("sheet/there/x", "x");
  write_file ("sheet/recent/y", "y");
  uri = uri_of ("sheet/recent");
  mc_recent_add (uri);
  g_free (uri);
  show (0, "sheet/here");
  show (1, "sheet/there");
  mc_panel_grab_focus (panel (0));
  wait_ms (100);

  give_keyboard ();
  mc_panel_select_name (panel (0), "report.txt");
  ask ("rename", rename_wrong_then_right);
  CHECK (cursor_is_on (0, "summary.txt"));
  CHECK (file_is ("sheet/here/summary.txt", "a report"));
  CHECK (file_is ("sheet/here/notes.txt", "notes\n"));
  CHECK (open_sheet () == NULL);
  ask ("rename", give_up_with_escape);
  CHECK (cursor_is_on (0, "summary.txt"));
  ask ("rename", give_up_closing_the_window);
  CHECK (window () != NULL && cursor_is_on (0, "summary.txt"));
  /* The keyboard is back in the list. */
  CHECK (gtk_widget_is_ancestor (
      gtk_window_get_focus (GTK_WINDOW (window ())),
      mc_panel_get_widget (panel (0))));

  ask ("copy", copy_one);
  WAIT_FOR (!mc_window_is_busy (window ()) &&
            file_is ("sheet/recent/copied.txt", "a report"));
  ask ("copy", copy_as);
  WAIT_FOR (!mc_window_is_busy (window ()) &&
            file_is ("sheet/there/as.txt", "a report"));
  ask ("copy", copy_as_two_names);

  /* Enter deletes nothing for good: that answer has to be meant. */
  ask ("delete-for-good", enter);
  wait_ms (100);
  CHECK (file_is ("sheet/here/summary.txt", "a report"));

  g_action_group_change_action_state (G_ACTION_GROUP (app), "dark-theme",
                                      g_variant_new_boolean (TRUE));
  mc_panel_select_all (panel (0));
  ask ("move", move_many);
  g_action_group_change_action_state (G_ACTION_GROUP (app), "dark-theme",
                                      g_variant_new_boolean (FALSE));
  uri = path_of ("sheet/here/box");
  remove_tree (uri);
  g_free (uri);
  mc_panel_reload (panel (0));
  mc_panel_select_all (panel (0));
  ask ("delete", wastebasket);
  CHECK (file_is ("sheet/here/summary.txt", "a report"));
  test_slow_check ();
  test_stopped_check ();
}

/* ---- many names at once --------------------------------------------------------------- */

/* The dialog in front, that waits for an answer. */
static GtkWidget *
open_dialog (void)
{
  GList     *all = gtk_window_list_toplevels (), *l;
  GtkWidget *found = NULL;

  for (l = all; l != NULL; l = l->next)
    if (GTK_IS_DIALOG (l->data) && gtk_widget_get_mapped (l->data))
      found = l->data;
  g_list_free (all);
  return found;
}

/* What is done in the next dialog: gtk_dialog_run() is waiting meanwhile. */
typedef void (*InDialog) (GtkWidget *dialog);

static gboolean
when_open (gpointer data)
{
  GtkWidget *dialog = open_dialog ();

  if (dialog == NULL)
    return G_SOURCE_CONTINUE;
  ((InDialog) data) (dialog);
  return G_SOURCE_REMOVE;
}

/* The field that a label with this text is for. */
static GtkWidget *
field_of (GtkWidget *widget, const gchar *text)
{
  GList     *children, *l;
  GtkWidget *found = NULL;

  if (GTK_IS_LABEL (widget) &&
      g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text) == 0)
    return gtk_label_get_mnemonic_widget (GTK_LABEL (widget));
  if (!GTK_IS_CONTAINER (widget))
    return NULL;
  children = gtk_container_get_children (GTK_CONTAINER (widget));
  for (l = children; l != NULL && found == NULL; l = l->next)
    found = field_of (l->data, text);
  g_list_free (children);
  return found;
}

static gboolean
can_answer_ok (GtkWidget *dialog)
{
  return gtk_widget_get_sensitive (gtk_dialog_get_widget_for_response (
      GTK_DIALOG (dialog), GTK_RESPONSE_OK));
}

static gboolean
exists (const gchar *relative)
{
  gchar   *path = path_of (relative);
  gboolean result = g_file_test (path, G_FILE_TEST_EXISTS);

  g_free (path);
  return result;
}

static void
number_them (GtkWidget *dialog)
{
  GtkEntry *name = GTK_ENTRY (field_of (dialog, "Name:"));

  CHECK (!can_answer_ok (dialog));              /* nothing changes yet */
  gtk_entry_set_text (name, "same");
  CHECK (!can_answer_ok (dialog));              /* two with one name */
  take_picture (dialog, "tools-rename-problem.png");
  gtk_entry_set_text (name, "sea [C] [D]");
  gtk_entry_set_text (name, "sea [C]");
  CHECK (can_answer_ok (dialog));
  take_picture (dialog, "tools-rename.png");
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
}

static void
change_ones_mind (GtkWidget *dialog)
{
  gtk_entry_set_text (GTK_ENTRY (field_of (dialog, "Name:")), "other [C]");
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
}

/* What the Edit menu offers to take back. */
static gboolean
undo_says (const gchar *expected)
{
  GMenuModel *bar = gtk_application_get_menubar (app);
  GMenuModel *edit = g_menu_model_get_item_link (bar, 1, G_MENU_LINK_SUBMENU);
  gchar      *label = NULL;
  gint        i, j;

  for (i = 0; i < g_menu_model_get_n_items (edit); i++)
    {
      GMenuModel *section = g_menu_model_get_item_link (edit, i,
                                                        G_MENU_LINK_SECTION);

      for (j = 0; section != NULL && j < g_menu_model_get_n_items (section); j++)
        {
          gchar *action = NULL;

          g_menu_model_get_item_attribute (section, j, G_MENU_ATTRIBUTE_ACTION,
                                           "s", &action);
          if (g_strcmp0 (action, "win.undo-delete") == 0)
            g_menu_model_get_item_attribute (section, j,
                                             G_MENU_ATTRIBUTE_LABEL, "s",
                                             &label);
          g_free (action);
        }
      g_clear_object (&section);
    }
  g_object_unref (edit);
  if (g_strcmp0 (label, expected) != 0)
    g_printerr ("undo says: %s\n", label);
  i = g_strcmp0 (label, expected);
  g_free (label);
  return i == 0;
}

static void
test_multi_rename (void)
{
  write_file ("many/IMG_1.jpg", "x");
  write_file ("many/IMG_2.jpg", "x");
  write_file ("many/notes.txt", "x");
  show (0, "many");
  mc_panel_grab_focus (panel (0));
  mc_panel_set_filter (panel (0), "*.jpg");
  mc_panel_select_all (panel (0));

  g_timeout_add (50, when_open, change_ones_mind);
  win_action ("multi-rename");
  CHECK (exists ("many/IMG_1.jpg") && !exists ("many/other 01.jpg"));

  g_timeout_add (50, when_open, number_them);
  win_action ("multi-rename");
  CHECK (exists ("many/sea 01.jpg") && exists ("many/sea 02.jpg"));
  CHECK (exists ("many/notes.txt"));
  CHECK (!exists ("many/IMG_1.jpg") && !exists ("many/IMG_2.jpg"));

  CHECK (undo_says ("_Undo: Take Back the Names of 2 Files"));

  /* Ctrl+Z, but there is another one with that name: once it is out of the
   * way it can be done again. */
  write_file ("many/IMG_2.jpg", "in the way");
  ask ("undo-delete", enter);
  CHECK (exists ("many/sea 01.jpg") && exists ("many/sea 02.jpg"));
  CHECK (undo_says ("_Undo: Take Back the Names of 2 Files"));
  {
    gchar *path = path_of ("many/IMG_2.jpg");

    g_remove (path);
    g_free (path);
  }

  /* Ctrl+Z: they have their names again */
  win_action ("undo-delete");
  CHECK (exists ("many/IMG_1.jpg") && exists ("many/IMG_2.jpg"));
  CHECK (!exists ("many/sea 01.jpg"));
  CHECK (cursor_is_on (0, "IMG_1.jpg"));
  CHECK (undo_says ("_Undo Delete or Rename"));
  CHECK (!g_action_group_get_action_enabled (G_ACTION_GROUP (window ()),
                                             "undo-delete"));
}

/* ---- two folders ---------------------------------------------------------------------- */

static gchar *
content_of (const gchar *relative)
{
  gchar *path = path_of (relative);
  gchar *content = NULL;

  g_file_get_contents (path, &content, NULL, NULL);
  g_free (path);
  return content != NULL ? content : g_strdup ("(not there)");
}

static gboolean
holds (const gchar *relative, const gchar *expected)
{
  gchar   *content = content_of (relative);
  gboolean same = g_str_equal (content, expected);

  if (!same)
    g_printerr ("%s: %s\n", relative, content);
  g_free (content);
  return same;
}

/* An hour ago, or two. */
static void
make_old (const gchar *relative, gint hours)
{
  gchar  *path = path_of (relative);
  GFile  *file = g_file_new_for_path (path);

  g_file_set_attribute_uint64 (
      file, G_FILE_ATTRIBUTE_TIME_MODIFIED,
      g_get_real_time () / G_USEC_PER_SEC - hours * 3600,
      G_FILE_QUERY_INFO_NONE, NULL, NULL);
  g_object_unref (file);
  g_free (path);
}

static GtkTreeModel *
rows_of (GtkWidget *dialog)
{
  return gtk_tree_view_get_model (GTK_TREE_VIEW (
      find_child (dialog, GTK_TYPE_TREE_VIEW, NULL)));
}

static gint
n_rows (GtkWidget *dialog)
{
  GtkTreeModel *model = rows_of (dialog);

  return model != NULL ? gtk_tree_model_iter_n_children (model, NULL) : 0;
}

static void
choose_copies (GtkWidget *dialog)
{
  GtkWidget   *view = find_child (dialog, GTK_TYPE_TREE_VIEW, NULL);
  GtkTreePath *path;

  WAIT_FOR (n_rows (dialog) == 5);
  CHECK (can_answer_ok (dialog));
  take_picture (dialog, "tools-compare.png");
  /* "apart.txt" stays as it is: → becomes ←, and then nothing */
  path = gtk_tree_path_new_first ();
  gtk_tree_view_set_cursor (GTK_TREE_VIEW (view), path, NULL, FALSE);
  gtk_tree_path_free (path);
  CHECK (press (view, GDK_KEY_space, 0));
  /* and this one comes to the left while the window is open */
  write_file ("sync/a/right.txt", "just made");
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
}

static gint
way_at (GtkWidget *dialog, const gchar *row)
{
  GtkTreeModel *model = rows_of (dialog);
  GtkTreeIter   iter;
  gint          way = -1;

  if (gtk_tree_model_get_iter_from_string (model, &iter, row))
    gtk_tree_model_get (model, &iter, 3, &way, -1);
  return way;
}

/* The row `n` of the menu of the marked rows. */
static void
choose_way (GtkWidget *view, guint n, gboolean can)
{
  GList     *items = gtk_container_get_children (GTK_CONTAINER (
      mc_sync_dialog_menu (view)));
  GtkWidget *item;

  CHECK (g_list_length (gtk_menu_get_for_attach_widget (view)) == 1);
  CHECK (g_list_length (items) == 3);
  item = g_list_nth_data (items, n);
  CHECK (gtk_widget_get_sensitive (item) == can);
  if (can)
    gtk_menu_item_activate (GTK_MENU_ITEM (item));
  g_list_free (items);
}

/* The label, or the check button, that is written so. */
static GtkWidget *
written (GtkWidget *widget, const gchar *text)
{
  GList     *children, *l;
  GtkWidget *found = NULL;

  if ((GTK_IS_LABEL (widget) &&
       g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text) == 0) ||
      (GTK_IS_CHECK_BUTTON (widget) &&
       g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), text) == 0))
    return widget;
  if (!GTK_IS_CONTAINER (widget))
    return NULL;
  children = gtk_container_get_children (GTK_CONTAINER (widget));
  for (l = children; l != NULL && found == NULL; l = l->next)
    found = written (l->data, text);
  g_list_free (children);
  return found;
}

/* What was chosen by hand stays when the identical ones are shown, and goes
 * with another proposal for all; and the two folders are those compared,
 * wherever a panel has gone meanwhile. */
static void
choose_and_look (GtkWidget *dialog)
{
  GtkWidget   *view = find_child (dialog, GTK_TYPE_TREE_VIEW, NULL);
  GtkWidget   *ways = find_child (dialog, GTK_TYPE_COMBO_BOX, NULL);
  GtkWidget   *identical = written (dialog, "Show the _identical ones");
  GtkTreePath *path = gtk_tree_path_new_from_string ("1");

  WAIT_FOR (n_rows (dialog) == 3);              /* new, newer, older */
  CHECK (written (dialog, "2 to copy → right, 1 ← left: 1 new, 2 over "
                          "another file; 0 left alone, 1 identical") != NULL);
  gtk_tree_view_set_cursor (GTK_TREE_VIEW (view), path, NULL, FALSE);
  CHECK (way_at (dialog, "1") == MC_SYNC_TO_RIGHT);
  choose_way (view, 1, TRUE);                   /* the other way round */
  CHECK (way_at (dialog, "1") == MC_SYNC_TO_LEFT);
  choose_way (view, 2, TRUE);
  CHECK (way_at (dialog, "1") == MC_SYNC_SKIP);
  gtk_tree_path_free (path);
  path = gtk_tree_path_new_from_string ("0");   /* only on the left */
  gtk_tree_view_set_cursor (GTK_TREE_VIEW (view), path, NULL, FALSE);
  choose_way (view, 1, FALSE);
  gtk_tree_path_free (path);
  take_picture (dialog, "tools-compare-chosen.png");

  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (identical), TRUE);
  CHECK (n_rows (dialog) == 4);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (identical), FALSE);
  CHECK (way_at (dialog, "0") == MC_SYNC_TO_RIGHT);
  CHECK (way_at (dialog, "1") == MC_SYNC_SKIP);
  CHECK (way_at (dialog, "2") == MC_SYNC_TO_LEFT);
  gtk_combo_box_set_active (GTK_COMBO_BOX (ways), 1);
  CHECK (way_at (dialog, "1") == MC_SYNC_TO_RIGHT);
  CHECK (way_at (dialog, "2") == MC_SYNC_SKIP);

  show (0, "sync");
  show (1, "sync");
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
}

static void
only_look (GtkWidget *dialog)
{
  WAIT_FOR (n_rows (dialog) == 2);
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
}

static void
test_compare (void)
{
  write_file ("sync/a/apart.txt", "only here");
  write_file ("sync/a/both.txt", "same");
  write_file ("sync/b/both.txt", "same");
  write_file ("sync/a/deep/down/left.txt", "from a");
  write_file ("sync/b/deep/other.txt", "from b");
  write_file ("sync/a/newer.txt", "the good one");
  write_file ("sync/b/newer.txt", "an old one");
  make_old ("sync/b/newer.txt", 2);
  write_file ("sync/b/right.txt", "from b");
  show (0, "sync/a");
  show (1, "sync/a");
  mc_panel_grab_focus (panel (0));
  CHECK (!g_action_group_get_action_enabled (G_ACTION_GROUP (window ()),
                                             "compare"));
  show (1, "sync/b");
  CHECK (g_action_group_get_action_enabled (G_ACTION_GROUP (window ()),
                                            "compare"));

  g_timeout_add (50, when_open, choose_copies);
  win_action ("compare");
  WAIT_FOR (!mc_window_is_busy (window ()));
  CHECK (holds ("sync/b/deep/down/left.txt", "from a"));
  CHECK (holds ("sync/a/deep/other.txt", "from b"));
  CHECK (holds ("sync/b/newer.txt", "the good one"));
  CHECK (holds ("sync/a/newer.txt", "the good one"));
  CHECK (holds ("sync/a/right.txt", "just made"));      /* not covered */
  CHECK (holds ("sync/b/right.txt", "from b"));
  CHECK (!exists ("sync/b/apart.txt"));

  /* What was copied is equal now, dates included. */
  g_timeout_add (50, when_open, only_look);
  win_action ("compare");
  CHECK (!mc_window_is_busy (window ()));

  write_file ("sync/c/a new", "new");
  write_file ("sync/c/b newer", "good");
  write_file ("sync/d/b newer", "old");
  make_old ("sync/d/b newer", 2);
  write_file ("sync/c/c older", "old");
  make_old ("sync/c/c older", 2);
  write_file ("sync/d/c older", "good");
  write_file ("sync/c/same", "same");
  write_file ("sync/d/same", "same");
  show (0, "sync/c");
  show (1, "sync/d");
  g_timeout_add (50, when_open, choose_and_look);
  win_action ("compare");
  WAIT_FOR (!mc_window_is_busy (window ()));
  CHECK (holds ("sync/d/a new", "new") && holds ("sync/d/b newer", "good"));
  CHECK (holds ("sync/c/c older", "old") && holds ("sync/d/c older", "good"));
}

/* ---- tabs --------------------------------------------------------------------------------- */

static void
test_tabs (void)
{
  McPanel   *p = panel (0);
  GtkWidget *strip, *list;
  gchar    **uris;

  write_file ("tabs/one/a.txt", "x");
  write_file ("tabs/one/b.txt", "x");
  write_file ("tabs/two/c.txt", "x");
  write_file ("tabs/three/d.txt", "x");
  strip = find_child (mc_panel_get_widget (p), GTK_TYPE_BOX, "mc-tabs");
  list = find_child (mc_panel_get_widget (p), GTK_TYPE_TREE_VIEW, NULL);
  show (0, "tabs");
  show (0, "tabs/one");
  mc_panel_select_name (p, "b.txt");
  mc_panel_grab_focus (p);
  CHECK (mc_panel_get_n_tabs (p) == 1 && !gtk_widget_get_visible (strip));
  CHECK (!g_action_group_get_action_enabled (G_ACTION_GROUP (window ()),
                                             "close-tab"));

  /* The same folder, the cursor where it was, and no way back yet. */
  win_action ("new-tab");
  CHECK (mc_panel_get_n_tabs (p) == 2 && mc_panel_get_tab (p) == 1);
  CHECK (gtk_widget_get_visible (strip));
  CHECK (shows (0, "tabs/one") && cursor_is_on (0, "b.txt"));
  CHECK (!mc_panel_can_go_back (p));
  show (0, "tabs/two");
  {
    gchar *uri = uri_of ("tabs/three");

    mc_panel_add_tab (p, uri, TRUE);            /* in the background */
    g_free (uri);
  }
  CHECK (shows (0, "tabs/two") && mc_panel_get_n_tabs (p) == 3);
  take_picture (window (), "tools-tabs.png");

  /* Each has its own way back; changing tab is not a step of it. */
  CHECK (press (list, GDK_KEY_Tab, GDK_CONTROL_MASK));
  CHECK (shows (0, "tabs/three") && mc_panel_get_tab (p) == 2);
  CHECK (!mc_panel_can_go_back (p));
  CHECK (press (list, GDK_KEY_Page_Down, GDK_CONTROL_MASK));
  CHECK (shows (0, "tabs/one") && cursor_is_on (0, "b.txt"));
  CHECK (mc_panel_go_back (p) && shows (0, "tabs"));
  CHECK (mc_panel_go_forward (p) && shows (0, "tabs/one"));
  CHECK (press (list, GDK_KEY_ISO_Left_Tab,
                GDK_CONTROL_MASK | GDK_SHIFT_MASK));
  CHECK (shows (0, "tabs/three"));
  CHECK (press (list, GDK_KEY_Page_Up, GDK_CONTROL_MASK));
  CHECK (shows (0, "tabs/two"));
  CHECK (mc_panel_go_back (p) && shows (0, "tabs/one"));
  CHECK (mc_panel_go_forward (p));

  uris = mc_panel_get_tabs (p);
  CHECK (g_strv_length (uris) == 3 && g_str_has_suffix (uris[0], "/one") &&
         g_str_has_suffix (uris[1], "/two") &&
         g_str_has_suffix (uris[2], "/three"));
  g_strfreev (uris);

  /* A folder that is gone: the panel stays, and says why. */
  {
    gchar *path = path_of ("tabs/three");

    remove_tree (path);
    g_free (path);
  }
  mc_panel_select_tab (p, 2);
  CHECK (shows (0, "tabs/two") && mc_panel_get_tab (p) == 1);
  win_action ("close-tab");             /* its neighbour cannot be opened */
  CHECK (shows (0, "tabs/two") && mc_panel_get_n_tabs (p) == 3);
  mc_panel_close_tab (p, 2);
  CHECK (mc_panel_get_n_tabs (p) == 2 && shows (0, "tabs/two"));
  show (0, "tabs");
  CHECK (mc_panel_get_n_tabs (p) == 2);

  win_action ("close-tab");
  CHECK (mc_panel_get_n_tabs (p) == 1 && shows (0, "tabs/one"));
  CHECK (cursor_is_on (0, "b.txt"));
  CHECK (!gtk_widget_get_visible (strip));
  CHECK (mc_panel_can_go_back (p));
  win_action ("close-tab");
  CHECK (mc_panel_get_n_tabs (p) == 1 && shows (0, "tabs/one"));
}

/* ---- the signs of git ---------------------------------------------------------------------- */

static void
git (const gchar *arguments)
{
  gchar *repository = path_of ("repo");
  gchar *line = g_strdup_printf (
      "git -C \"%s\" -c user.name=x -c user.email=x@example.org "
      "-c init.defaultBranch=main %s", repository, arguments);
  gint   status = 1;

  CHECK (g_spawn_command_line_sync (line, NULL, NULL, &status, NULL) &&
         status == 0);
  g_free (line);
  g_free (repository);
}

static const gchar *
summary_text (void)
{
  GtkWidget *status = find_child (mc_panel_get_widget (panel (0)),
                                  GTK_TYPE_LABEL, "mc-status");
  GList     *both = gtk_container_get_children (
      GTK_CONTAINER (gtk_widget_get_parent (status)));
  GtkWidget *summary = g_list_last (both)->data;

  g_list_free (both);
  return gtk_widget_get_visible (summary)
      ? gtk_label_get_text (GTK_LABEL (summary)) : "";
}

static gboolean
signs_are_shown (void)
{
  GtkWidget *view = find_child (mc_panel_get_widget (panel (0)),
                                GTK_TYPE_TREE_VIEW, NULL);

  return gtk_tree_view_column_get_visible (
      gtk_tree_view_get_column (GTK_TREE_VIEW (view), 1));
}

static void
test_git (void)
{
  gchar *program = g_find_program_in_path ("git");

  if (program == NULL || mc_plugins_get_decorators ()->len == 0)
    {
      g_print ("no git, or no plugin for it: not tried\n");
      g_free (program);
      return;
    }
  g_free (program);
  write_file ("repo/kept.txt", "x");
  write_file ("repo/changed.txt", "x");
  write_file ("repo/src/main.c", "x");
  git ("init -q");
  git ("add .");
  git ("commit -q -m first");
  write_file ("repo/changed.txt", "xy");
  write_file ("repo/src/main.c", "xy");
  write_file ("repo/ready.txt", "x");
  git ("add ready.txt");
  write_file ("repo/new.txt", "x");
  show (0, "repo");
  mc_panel_grab_focus (panel (0));
  WAIT_FOR (g_str_equal (summary_text (), "main · 2 changed · 1 ready · 1 new"));
  CHECK (signs_are_shown ());
  mc_panel_select_name (panel (0), "kept.txt");
  take_picture (window (), "tools-git.png");

  /* A commit changes nothing here, but what git says does. */
  git ("commit -q -a -m second");
  mc_panel_refresh_in_background (panel (0));
  WAIT_FOR (g_str_equal (summary_text (), "main · 1 new"));
  /* Nothing of it where there is no repository. */
  show (0, "find");
  CHECK (g_str_equal (summary_text (), "") && !signs_are_shown ());
  wait_ms (300);
  CHECK (g_str_equal (summary_text (), "") && !signs_are_shown ());
}

/* ---- a terminal, and what was kept from last time ---------------------------------------- */

static gchar *started, *started_in;

static gboolean
record_open (GAppInfo *info, const gchar *uri, GError **error)
{
  return TRUE;
}

static gboolean
record_spawn (gchar **argv, const gchar *cwd, GError **error)
{
  g_free (started);
  g_free (started_in);
  started = g_path_get_basename (argv[0]);
  started_in = g_strdup (cwd);
  return TRUE;
}

/* The label and the action of "Terminal…" in the menu of the right button. */
static gchar *
terminal_in_menu (void)
{
  GMenuModel *menu = mc_window_get_context_model (window ());
  gchar      *found = NULL;
  gint        i, j;

  for (i = 0; i < g_menu_model_get_n_items (menu); i++)
    {
      GMenuModel *section = g_menu_model_get_item_link (menu, i,
                                                        G_MENU_LINK_SECTION);

      for (j = 0; section != NULL && j < g_menu_model_get_n_items (section); j++)
        {
          gchar *label = NULL, *action = NULL;

          g_menu_model_get_item_attribute (section, j, "label", "s", &label);
          g_menu_model_get_item_attribute (section, j, "action", "s", &action);
          if (found == NULL && label != NULL &&
              g_str_has_prefix (label, "Terminal"))
            found = g_strdup_printf ("%s|%s", label, action);
          g_free (label);
          g_free (action);
        }
      g_clear_object (&section);
    }
  g_object_unref (menu);
  return found;
}

/* The menu says where: here, as F12, or in the folder at the cursor. */
static void
test_terminal_menu (void)
{
  static const McLaunchHooks recorders = { record_open, record_spawn };
  gchar *inside = path_of ("term/my_dir"), *here = path_of ("term"), *item;

  write_file ("term/my_dir/x", "x");
  write_file ("term/a.txt", "x");
  mc_window_set_launch_hooks (&recorders);
  settings_get ()->terminal = g_strdup ("sh");
  show (0, "term");
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "a.txt");
  item = terminal_in_menu ();
  CHECK (g_strcmp0 (item, "Terminal Here|win.terminal") == 0);
  g_free (item);
  mc_panel_select_name (panel (0), "my_dir");
  item = terminal_in_menu ();
  CHECK (g_strcmp0 (item, "Terminal in “my__dir”|win.terminal-in") == 0);
  g_free (item);
  win_action ("terminal-in");
  CHECK (g_strcmp0 (started_in, inside) == 0);
  win_action ("terminal");
  CHECK (g_strcmp0 (started_in, here) == 0);
  g_clear_pointer (&started, g_free);
  g_clear_pointer (&started_in, g_free);
  mc_window_set_launch_hooks (NULL);
  g_free (inside);
  g_free (here);
}

static void
test_terminal (void)
{
  static const McLaunchHooks recorders = { record_open, record_spawn };
  gchar *path = path_of ("tabs/one");

  mc_window_set_launch_hooks (&recorders);
  settings_get ()->terminal = g_strdup ("sh");
  show (0, "tabs/one");
  mc_panel_grab_focus (panel (0));
  win_action ("terminal");
  CHECK (g_strcmp0 (started, "sh") == 0);
  CHECK (g_strcmp0 (started_in, path) == 0);
  g_clear_pointer (&started, g_free);
  g_clear_pointer (&started_in, g_free);
  mc_window_set_launch_hooks (NULL);
  g_free (path);
}

/* ---- the terminal under the panels (F12) ---------------------------------------------- */

#ifdef G_OS_UNIX
static gboolean
shell_is_in (const gchar *relative)
{
  McShellPane *pane = mc_window_get_shell (window ());
  gchar       *path = path_of (relative);
  gchar       *real = g_canonicalize_filename (path, NULL);
  gchar       *now = pane != NULL ? mc_shell_pane_get_folder (pane) : NULL;
  gboolean     same = g_strcmp0 (now, real) == 0;

  g_free (now);
  g_free (real);
  g_free (path);
  return same;
}

static gboolean
shell_action_is (gboolean on)
{
  GVariant *state = g_action_group_get_action_state (
      G_ACTION_GROUP (window ()), "shell");
  gboolean  same = g_variant_get_boolean (state) == on;

  g_variant_unref (state);
  return same;
}
#endif

static void
test_shell (void)
{
#ifdef G_OS_UNIX
  McShellPane *pane;
  GtkWidget   *widget;
  gchar       *line;

  /* What is written at the prompt: quoted, and safe for a name that looks
   * like an option. */
  line = mc_shell_pane_line_for ("/tmp/it's here");
  CHECK (g_strcmp0 (line, " cd -- '/tmp/it'\\''s here'\n") == 0);
  g_free (line);
  if (!mc_shell_pane_available ())
    {
      g_print ("no VTE library here: the terminal under the panels is not tried\n");
      return;
    }
  g_setenv ("SHELL", "/bin/sh", TRUE);
  write_file ("shell/one/a.txt", "x");
  write_file ("shell/two/b.txt", "x");
  show (0, "shell/one");
  mc_panel_grab_focus (panel (0));
  CHECK (mc_window_get_shell (window ()) == NULL);
  CHECK (shell_action_is (FALSE));

  /* F12: a shell in the folder of the active panel, with the keyboard. */
  win_action ("shell");
  pane = mc_window_get_shell (window ());
  CHECK (pane != NULL);
  if (pane == NULL)
    return;
  widget = mc_shell_pane_get_widget (pane);
  CHECK (gtk_widget_get_visible (widget));
  CHECK (shell_action_is (TRUE));
  CHECK (mc_shell_pane_has_focus (pane));
  WAIT_FOR (shell_is_in ("shell/one"));
  CHECK (!mc_shell_pane_is_busy (pane));
  take_picture (window (), "tools-shell.png");

  /* With the focus in it, the panel may go elsewhere: the shell stays. */
  show (0, "shell/two");
  WAIT_FOR (shows (0, "shell/two"));
  wait_ms (600);
  CHECK (shell_is_in ("shell/one"));
  /* Back in the panels, a folder entered takes the shell along. */
  mc_panel_grab_focus (panel (0));
  CHECK (!mc_shell_pane_has_focus (pane));
  show (0, "shell");
  WAIT_FOR (shell_is_in ("shell"));
  /* ...and the other panel, when it becomes the active one. */
  show (1, "shell/two");
  WAIT_FOR (shows (1, "shell/two"));
  mc_panel_grab_focus (panel (1));
  WAIT_FOR (shell_is_in ("shell/two"));
  mc_panel_grab_focus (panel (0));
  WAIT_FOR (shell_is_in ("shell"));

  /* F12 again: hidden, the panels have the keyboard, the shell goes on. */
  mc_shell_pane_grab_focus (pane);
  win_action ("shell");
  CHECK (!gtk_widget_get_visible (widget));
  CHECK (shell_action_is (FALSE));
  CHECK (mc_shell_pane_is_running (pane));
  /* Hidden, it does not follow... */
  show (0, "shell/one");
  WAIT_FOR (shows (0, "shell/one"));
  wait_ms (600);
  CHECK (shell_is_in ("shell"));
  /* ...and shown again it is the same shell, taken where the panel is. */
  win_action ("shell");
  CHECK (mc_window_get_shell (window ()) == pane);
  CHECK (gtk_widget_get_visible (widget));
  WAIT_FOR (shell_is_in ("shell/one"));
  win_action ("shell");
  CHECK (!gtk_widget_get_visible (widget));
  mc_panel_grab_focus (panel (0));
#endif
}

/* ---- inside an archive -------------------------------------------------------------- */

static gchar *opened;

static gboolean
record_the_file (GAppInfo *program, const gchar *uri, GError **error)
{
  g_free (opened);
  opened = g_filename_from_uri (uri, NULL, NULL);
  return TRUE;
}

/* Answers the next question: with `text` as the name, or as it is. */
static gboolean
answer (gpointer text)
{
  McSheet   *sheet = open_sheet ();
  GtkWidget *name;

  if (sheet == NULL)
    return G_SOURCE_CONTINUE;
  name = in_sheet ("sheet-name");
  if (name != NULL && text != NULL)
    gtk_entry_set_text (GTK_ENTRY (name), text);
  if (mc_sheet_get_answer (sheet, GTK_RESPONSE_YES) != NULL)
    mc_sheet_respond (sheet, GTK_RESPONSE_YES);
  else
    mc_sheet_accept (sheet);
  return G_SOURCE_REMOVE;
}

static gboolean
text_is_shown (GtkWidget *widget, const gchar *text)
{
  GtkWidget     *view = find_child (widget, GTK_TYPE_TEXT_VIEW, NULL);
  GtkTextIter    start, end;
  GtkTextBuffer *buffer;
  gchar         *shown;
  gboolean       same;

  if (view == NULL)
    return FALSE;
  buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  shown = gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
  same = g_str_equal (shown, text);
  g_free (shown);
  return same;
}

static void speak (const gchar *language);

static void
test_archive (void)
{
  static const guchar         empty[22] = { 'P', 'K', 5, 6 };
  static const McLaunchHooks  recorders = { record_the_file, record_spawn };
  gchar                      *path = path_of ("zip/box.zip"), *content = NULL;
  gchar                      *here;
  GList                      *plugins = NULL;
  guint                       i;
  const GPtrArray            *all = mc_plugins_get_all ();

  for (i = 0; i < all->len; i++)
    if (g_str_equal (((McPlugin *) g_ptr_array_index (all, i))->name,
                     "archives"))
      plugins = g_list_prepend (plugins, NULL);
  if (plugins == NULL)
    {
      g_print ("no plugin for the archives: not tried\n");
      g_free (path);
      return;
    }
  g_list_free (plugins);
  write_file ("zip/a folder/x", "");
  write_file ("zip/letter.txt", "dear all");
  g_assert_true (g_file_set_contents (path, (const gchar *) empty,
                                      sizeof empty, NULL));
  mc_window_set_launch_hooks (&recorders);
  show (0, "zip");
  show (1, "zip");
  mc_panel_grab_focus (panel (1));
  mc_panel_select_name (panel (1), "box.zip");
  win_action ("view");
  WAIT_FOR (g_str_has_prefix (mc_panel_get_location (panel (1)),
                              "mcarchive://"));

  /* a folder in there, a file into it */
  g_timeout_add (50, answer, (gpointer) "papers");
  win_action ("make-directory");
  WAIT_FOR (cursor_is_on (1, "papers"));
  win_action ("view");
  WAIT_FOR (g_str_has_suffix (mc_panel_get_location (panel (1)), "/papers"));
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "letter.txt");
  g_timeout_add (50, answer, NULL);
  win_action ("copy");
  WAIT_FOR (!mc_window_is_busy (window ()));
  mc_panel_grab_focus (panel (1));
  mc_panel_select_name (panel (1), "letter.txt");
  CHECK (cursor_is_on (1, "letter.txt"));
  take_picture (window (), "tools-archive.png");

  /* opened: a copy, only to be read */
  win_action ("view");
  WAIT_FOR (opened != NULL);
  CHECK (opened != NULL &&
         g_file_get_contents (opened, &content, NULL, NULL));
  CHECK (g_strcmp0 (content, "dear all") == 0);
  CHECK (mc_window_get_notice (window ()) != NULL &&
         strstr (mc_window_get_notice (window ()), "only to be read") != NULL);
  g_free (content);
#ifdef G_OS_UNIX
  {
    GStatBuf s;

    CHECK (g_stat (opened, &s) == 0 && (s.st_mode & 0222) == 0);
  }
#endif

  /* and seen in the preview */
  g_action_group_activate_action (G_ACTION_GROUP (app), "preview", NULL);
  WAIT_FOR (text_is_shown (window (), "dear all"));
  take_picture (window (), "tools-archive-preview.png");
  g_action_group_activate_action (G_ACTION_GROUP (app), "preview", NULL);

  /* deleted, after asking once */
  g_timeout_add (50, answer, NULL);
  win_action ("delete");
  WAIT_FOR (!mc_window_is_busy (window ()));
  mc_panel_select_name (panel (1), "letter.txt");
  CHECK (!cursor_is_on (1, "letter.txt"));
  /* up, and out of it, on the archive */
  mc_panel_go_up (panel (1));
  WAIT_FOR (cursor_is_on (1, "papers"));
  mc_panel_go_up (panel (1));
  WAIT_FOR (shows (1, "zip"));
  here = g_strdup (mc_panel_get_cursor_entry (panel (1)) != NULL
      ? mc_panel_get_cursor_entry (panel (1))->name : "");
  CHECK (g_str_equal (here, "box.zip"));
  g_free (here);
  /* The copy is still open in some program: another language does not take
   * it away. */
  CHECK (g_file_test (opened, G_FILE_TEST_EXISTS));
  speak ("it");
  CHECK (g_file_test (opened, G_FILE_TEST_EXISTS));
  speak ("en");
  CHECK (g_file_test (opened, G_FILE_TEST_EXISTS));
  give_keyboard ();
  g_clear_pointer (&opened, g_free);
  mc_window_set_launch_hooks (NULL);
  g_free (path);
}

/* ---- the language ------------------------------------------------------------------- */

/* The words of a widget and of all it holds that have a translation, and are
 * not it: none, once the language has changed. */
static guint
count_english (GtkWidget *widget)
{
  const gchar *texts[2] = { NULL, NULL };
  gchar       *tip = gtk_widget_get_tooltip_text (widget);
  GList       *children, *l;
  guint        i, n = 0;

  if (GTK_IS_LABEL (widget))
    texts[0] = gtk_label_get_label (GTK_LABEL (widget));
  texts[1] = tip;
  for (i = 0; i < 2; i++)
    {
      const McText *t = mc_catalogues[0].texts;

      if (texts[i] == NULL || *texts[i] == '\0')
        continue;
      for (; t->text != NULL; t++)
        if (g_str_equal (t->text, texts[i]) &&
            !g_str_equal (t->text, t->translated))
          {
            g_printerr ("still in English: “%s”\n", texts[i]);
            n++;
            break;
          }
    }
  g_free (tip);
  if (!GTK_IS_CONTAINER (widget))
    return n;
  children = gtk_container_get_children (GTK_CONTAINER (widget));
  for (l = children; l != NULL; l = l->next)
    n += count_english (l->data);
  g_list_free (children);
  return n;
}

/* ---- archives with a password --------------------------------------------- */

static gboolean
has_action (const gchar *id)
{
  const McAction *action = mc_plugins_find_action (id);

  return action != NULL;
}

static void
plugin_action (const gchar *id, InSheet work)
{
  guint timer = work != NULL
      ? g_timeout_add (30, sheet_is_open, (gpointer) work) : 0;

  g_action_group_activate_action (G_ACTION_GROUP (window ()), "plugin-action",
                                  g_variant_new_string (id));
  /* It may look first, and ask after. */
  if (timer != 0)
    WAIT_FOR (g_main_context_find_source_by_id (NULL, timer) == NULL);
  if (timer != 0 && g_main_context_find_source_by_id (NULL, timer) != NULL)
    {
      g_source_remove (timer);
      CHECK (!"a question of a plugin");
    }
}

static GtkWidget *
radio_saying (GtkWidget *widget, const gchar *text)
{
  GList     *children, *l;
  GtkWidget *found = NULL;

  if (GTK_IS_RADIO_BUTTON (widget) &&
      g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), text) == 0)
    return widget;
  if (!GTK_IS_CONTAINER (widget))
    return NULL;
  children = gtk_container_get_children (GTK_CONTAINER (widget));
  for (l = children; l != NULL && found == NULL; l = l->next)
    found = radio_saying (l->data, text);
  g_list_free (children);
  return found;
}

static void
choose (const gchar *text)
{
  GtkWidget *button = radio_saying (mc_sheet_get_widget (open_sheet ()), text);

  CHECK (button != NULL);
  if (button != NULL)
    gtk_button_clicked (GTK_BUTTON (button));
}

/* Of the box with both passwords. */
static gboolean
can_type_password (void)
{
  return gtk_widget_is_sensitive (in_sheet ("compress-password"));
}

static void
ask_for_zip (void)
{
  CHECK (can_type_password ());
  choose ("tar.xz");
  CHECK (!can_type_password ());
  take_picture (window (), "tools-compress-tar.png");
  choose ("7z");
  CHECK (can_type_password () == g_getenv ("MC_TEST_SEVEN_ZIP_THERE")[0] - '0');
  choose ("zip");
  CHECK (can_type_password ());
  type_in ("compress-name", "closed.zip");
  type_in ("compress-password", "one");
  type_in ("compress-again", "two");
  mc_sheet_accept (open_sheet ());
  CHECK (open_sheet () != NULL && says ("The two passwords are not the same."));
  type_in ("compress-again", "one");
  CHECK (!says ("The two passwords are not the same."));
  take_picture (window (), "tools-compress.png");
  mc_sheet_accept (open_sheet ());
}

/* A password typed, and then a tar chosen: made, without. */
static void
ask_for_tar (void)
{
  type_in ("compress-password", "one");
  choose ("tar.zst");
  type_in ("compress-name", "open.tar.zst");
  mc_sheet_accept (open_sheet ());
}

static void
ask_for_seven (void)
{
  choose ("7z");
  choose ("Fast");
  type_in ("compress-name", "hidden.7z");
  type_in ("compress-password", "one");
  type_in ("compress-again", "one");
  mc_sheet_accept (open_sheet ());
}

static void
wrong_then_names (void)
{
  CHECK (in_sheet ("sheet-password") != NULL);
  CHECK (mc_sheet_get_answer (open_sheet (), GTK_RESPONSE_NO) != NULL);
  CHECK (!can_accept (GTK_RESPONSE_OK));
  type_in ("sheet-password", "wrong");
  mc_sheet_accept (open_sheet ());
  CHECK (open_sheet () != NULL && says ("The password is not right"));
  take_picture (window (), "tools-password.png");
  mc_sheet_respond (open_sheet (), GTK_RESPONSE_NO);
}

static void
cancel_it (void)
{
  mc_sheet_respond (open_sheet (), GTK_RESPONSE_CANCEL);
}

static void
right_password (void)
{
  type_in ("sheet-password", "one");
  mc_sheet_accept (open_sheet ());
}

static void
right_password_hidden (void)
{
  /* No names to see: that answer is not there. */
  CHECK (mc_sheet_get_answer (open_sheet (), GTK_RESPONSE_NO) == NULL);
  right_password ();
}

static void
compress_in_italian (void)
{
  type_in ("compress-password", "una");
  type_in ("compress-again", "una");
  CHECK (count_english (window ()) == 0);
  take_picture (window (), "tools-compress-italian.png");
  cancel_it ();
}

static void
as_it_is (void)
{
  mc_sheet_accept (open_sheet ());
}

/* Another language while something is compressed: not now. The window of the
 * job would go, and the job speaks to it when it ends. */
static void
test_job_and_language (void)
{
  gsize      size = 60 * 1024 * 1024, i;
  gchar     *path = path_of ("job/noise"), *noise;
  GtkWidget *before = window ();

  if (!has_action ("compress.compress"))
    {
      g_free (path);
      return;
    }
  noise = g_malloc (size);
  for (i = 0; i < size; i += 4)
    *(guint32 *) (noise + i) = g_random_int ();
  write_file ("job/x", "");
  CHECK (g_file_set_contents (path, noise, size, NULL));
  g_free (noise);
  show (0, "job");
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "noise");
  plugin_action ("compress.compress", as_it_is);
  CHECK (!exists ("job/noise.zip"));             /* still at it */
  speak ("it");
  CHECK (window () == before);
  CHECK (g_str_equal (mc_language_get (), "en"));
  WAIT_FOR (exists ("job/noise.zip"));
  wait_ms (500);
  /* and then it can */
  speak ("it");
  CHECK (g_str_equal (mc_language_get (), "it"));
  speak ("en");
  give_keyboard ();
  g_free (path);
}

static void
test_locked (void)
{
  gchar *seven = g_find_program_in_path ("7z");
  guint  timer;

  if (!has_action ("compress.compress") || !has_action ("archives.check"))
    {
      g_print ("no plugins for the archives: not tried\n");
      g_free (seven);
      return;
    }
  g_setenv ("MC_TEST_SEVEN_ZIP_THERE", seven != NULL ? "1" : "0", TRUE);
  write_file ("locked/papers/a.txt", "dear all");
  write_file ("locked/papers/b.txt", "beta");
  write_file ("locked/taken/other", "");
  show (0, "locked/papers");
  show (1, "locked/taken");
  mc_panel_grab_focus (panel (0));
  mc_panel_select_all (panel (0));
  plugin_action ("compress.compress", ask_for_zip);
  WAIT_FOR (exists ("locked/papers/closed.zip"));
  WAIT_FOR (mc_panel_get_n_entries (panel (0)) == 3);

  /* Going in: asked, and without it only the names. */
  mc_panel_select_name (panel (0), "closed.zip");
  timer = g_timeout_add (30, sheet_is_open, wrong_then_names);
  win_action ("view");
  WAIT_FOR (g_str_has_prefix (mc_panel_get_location (panel (0)),
                              "mcarchive://"));
  WAIT_FOR (mc_panel_get_n_entries (panel (0)) == 2);
  CHECK (g_main_context_find_source_by_id (NULL, timer) == NULL);
  CHECK (mc_panel_get_n_entries (panel (0)) == 2);
  take_picture (window (), "tools-names-only.png");
  mc_panel_go_up (panel (0));
  WAIT_FOR (shows (0, "locked/papers"));

  /* Taken out in the other panel: asked again, as now it is needed. */
  mc_panel_select_name (panel (0), "closed.zip");
  plugin_action ("archives.extract-other", cancel_it);
  wait_ms (300);
  CHECK (!exists ("locked/taken/closed"));
  plugin_action ("archives.extract-other", right_password);
  WAIT_FOR (exists ("locked/taken/closed/b.txt"));
  CHECK (file_is ("locked/taken/closed/a.txt", "dear all"));
  WAIT_FOR (!mc_window_is_busy (window ()));
  wait_ms (300);
  /* From now on it is known. */
  plugin_action ("archives.extract-here", NULL);
  WAIT_FOR (exists ("locked/papers/closed/b.txt"));
  CHECK (open_sheet () == NULL);
  CHECK (file_is ("locked/papers/closed/b.txt", "beta"));
  wait_ms (300);

  mc_panel_select_name (panel (0), "a.txt");
  plugin_action ("compress.compress", ask_for_tar);
  WAIT_FOR (exists ("locked/papers/open.tar.zst"));
  wait_ms (300);
  mc_panel_select_name (panel (0), "open.tar.zst");
  plugin_action ("archives.extract-other", NULL);
  WAIT_FOR (file_is ("locked/taken/a.txt", "dear all"));
  wait_ms (300);

  if (seven != NULL)
    {
      mc_panel_select_name (panel (0), "a.txt");
      plugin_action ("compress.compress", ask_for_seven);
      WAIT_FOR (exists ("locked/papers/hidden.7z"));
      wait_ms (300);
      mc_panel_select_name (panel (0), "hidden.7z");
      timer = g_timeout_add (30, sheet_is_open, cancel_it);
      win_action ("view");
      WAIT_FOR (g_main_context_find_source_by_id (NULL, timer) == NULL);
      wait_ms (300);
      CHECK (shows (0, "locked/papers"));
      mc_panel_select_name (panel (0), "hidden.7z");
      timer = g_timeout_add (30, sheet_is_open, right_password_hidden);
      win_action ("view");
      WAIT_FOR (g_str_has_prefix (mc_panel_get_location (panel (0)),
                                  "mcarchive://"));
      WAIT_FOR (cursor_is_on (0, "a.txt") ||
                mc_panel_get_n_entries (panel (0)) == 1);
      CHECK (mc_panel_get_n_entries (panel (0)) == 1);
      mc_panel_go_up (panel (0));
      WAIT_FOR (shows (0, "locked/papers"));
    }

  speak ("it");
  give_keyboard ();
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "a.txt");
  plugin_action ("compress.compress", compress_in_italian);
  speak ("en");
  give_keyboard ();
  show (0, "locked");
  show (1, "locked");
  g_free (seven);
}

/* A link in the other panel: made, seen there, and never over something. */
static void
press_ok_named (gpointer name)
{
  gtk_entry_set_text (GTK_ENTRY (in_sheet ("link-name")), name);
  mc_sheet_accept (open_sheet ());
}

static void
link_twice (void)
{
  GtkWidget *name = in_sheet ("link-name");

  CHECK (name != NULL);
  take_picture (window (), "tools-link.png");
  /* The name is taken: it stays, and says so. */
  gtk_entry_set_text (GTK_ENTRY (name), "taken");
  mc_sheet_accept (open_sheet ());
  CHECK (open_sheet () != NULL);
  CHECK (g_strcmp0 (mc_sheet_get_problem (open_sheet ()),
                    "“taken” is there already") == 0);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (in_sheet ("link-relative")),
                                TRUE);
  press_ok_named ((gpointer) "way");
}

static void
test_link (void)
{
  gchar *path = path_of ("link/there/way"), *target;

  write_file ("link/here/report.txt", "contents");
  write_file ("link/there/taken", "precious");
  show (0, "link/here");
  show (1, "link/there");
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "report.txt");
  plugin_action ("links.create", link_twice);
  target = g_file_read_link (path, NULL);
  CHECK (g_strcmp0 (target, "../here/report.txt") == 0);
  CHECK (file_is ("link/there/way", "contents"));
  CHECK (file_is ("link/there/taken", "precious"));
  WAIT_FOR (mc_panel_get_n_entries (panel (1)) == 2);
  g_free (target);
  g_free (path);
}

/* With one panel, or with the same folder on both sides, the link is made
 * "here": the entry of the menu says so, and it is where it goes. */
static void
link_here (void)
{
  GtkWidget *name = in_sheet ("link-name");

  /* a name that is free, proposed: not the one of the file itself */
  CHECK (name != NULL &&
         g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (name)), "report.txt") != 0);
  press_ok_named ((gpointer) "beside");
}

static void
test_link_here (void)
{
  const McAction *there = mc_plugins_find_action ("links.create");
  const McAction *here = mc_plugins_find_action ("links.create-here");
  gchar          *path = path_of ("link/here/beside"), *target;
  gchar          *dir = uri_of ("link/here");
  GPtrArray      *items;
  McSelection     selection;

  CHECK (there != NULL && here != NULL);
  if (there == NULL || here == NULL)
    return;
  show (0, "link/here");
  show (1, "link/there");
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "report.txt");
  items = mc_panel_get_selection (panel (0));
  selection = (McSelection) { dir, (const McEntry *const *) items->pdata,
                              items->len, GTK_WINDOW (window ()) };
  /* two panels, two folders: "in the Other Panel", and only that */
  CHECK (there->applies (&selection, there->user_data));
  CHECK (!here->applies (&selection, here->user_data));
  /* one panel: "Here", and only that */
  g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                      g_variant_new_boolean (TRUE));
  wait_ms (300);
  CHECK (!there->applies (&selection, there->user_data));
  CHECK (here->applies (&selection, here->user_data));
  g_ptr_array_unref (items);
  plugin_action ("links.create-here", link_here);
  target = g_file_read_link (path, NULL);
  CHECK (g_strcmp0 (target, "report.txt") == 0 ||
         (target != NULL && g_str_has_suffix (target, "/link/here/report.txt")));
  CHECK (file_is ("link/here/beside", "contents"));
  g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                      g_variant_new_boolean (FALSE));
  wait_ms (300);
  g_free (target);
  g_free (dir);
  g_free (path);
}

/* ---- Disk Usage ------------------------------------------------------------ */

static void
write_blob (const gchar *relative, gsize kib)
{
  gchar *path = path_of (relative), *dir = g_path_get_dirname (path);
  gchar *bytes = g_malloc (kib * 1024);

  memset (bytes, 'u', kib * 1024);
  g_mkdir_with_parents (dir, 0755);
  g_file_set_contents (path, bytes, (gssize) (kib * 1024), NULL);
  g_free (bytes);
  g_free (dir);
  g_free (path);
}

static GtkWidget *
usage_window (void)
{
  GList     *all = gtk_window_list_toplevels (), *l;
  GtkWidget *found = NULL;

  for (l = all; l != NULL; l = l->next)
    if (g_str_equal (gtk_widget_get_name (l->data), "disk-usage") &&
        gtk_widget_get_visible (l->data))
      found = l->data;
  g_list_free (all);
  return found;
}

static gboolean
usage_drawn (void)
{
  GtkWidget *win = usage_window ();

  return win != NULL &&
         g_strcmp0 (gtk_stack_get_visible_child_name (
                        GTK_STACK (named (win, "usage-stack"))), "drawing") == 0;
}

static guint
usage_rows (void)
{
  return (guint) gtk_tree_model_iter_n_children (
      gtk_tree_view_get_model (GTK_TREE_VIEW (named (usage_window (),
                                                     "usage-list"))), NULL);
}

/* The name in the row `n` of the list. */
static gchar *
usage_row (guint n)
{
  GtkTreeModel *model = gtk_tree_view_get_model (
      GTK_TREE_VIEW (named (usage_window (), "usage-list")));
  GtkTreeIter   row;
  gchar        *name = NULL;

  if (gtk_tree_model_iter_nth_child (model, &row, NULL, (gint) n))
    gtk_tree_model_get (model, &row, 2, &name, -1);
  return name;
}

static gboolean
usage_row_is (guint n, const gchar *name)
{
  gchar   *found = usage_row (n);
  gboolean same = g_strcmp0 (found, name) == 0;

  g_free (found);
  return same;
}

static gboolean
usage_where_ends (const gchar *suffix)
{
  return g_str_has_suffix (
      gtk_label_get_text (GTK_LABEL (named (usage_window (), "usage-where"))),
      suffix);
}

static const gchar *
usage_status (void)
{
  return gtk_label_get_text (GTK_LABEL (named (usage_window (),
                                               "usage-status")));
}

/* The mouse on the drawing: moved there, or a button pressed there. */
static void
usage_mouse (GdkEventType type, gdouble x, gdouble y, guint button)
{
  GtkWidget *chart = named (usage_window (), "usage-chart");
  GdkEvent  *event = gdk_event_new (type);
  GdkSeat   *seat = gdk_display_get_default_seat (gdk_display_get_default ());

  if (type == GDK_MOTION_NOTIFY)
    {
      event->motion.window = g_object_ref (gtk_widget_get_window (chart));
      event->motion.send_event = TRUE;
      event->motion.x = x;
      event->motion.y = y;
    }
  else
    {
      event->button.window = g_object_ref (gtk_widget_get_window (chart));
      event->button.send_event = TRUE;
      event->button.x = x;
      event->button.y = y;
      event->button.button = button;
    }
  gdk_event_set_device (event, gdk_seat_get_pointer (seat));
  gtk_widget_event (chart, event);
  gdk_event_free (event);
  wait_ms (150);
}

static void
test_disk_usage (void)
{
  GtkWidget *win, *chart, *list;
  gchar     *name, *cache_uri = uri_of ("usage/weigh/cache");
  gdouble    w, h, r;
  guint      i;

  if (!has_action ("disk-usage.folder"))
    {
      CHECK (!"the disk-usage plugin is built everywhere");
      return;
    }
  write_blob ("usage/weigh/video/film.mkv", 900);
  write_blob ("usage/weigh/video/clip.mp4", 300);
  write_blob ("usage/weigh/photos/2024/a.jpg", 200);
  write_blob ("usage/weigh/photos/2024/b.jpg", 150);
  write_blob ("usage/weigh/photos/2023/c.jpg", 100);
  write_blob ("usage/weigh/docs/report.pdf", 80);
  write_blob ("usage/weigh/docs/notes.txt", 4);
  write_blob ("usage/weigh/backup.tar", 400);
  for (i = 1; i <= 80; i++)
    {
      name = g_strdup_printf ("usage/weigh/cache/f%02u", i);
      write_blob (name, 4);
      g_free (name);
    }
  name = path_of ("usage/weigh/empty");
  g_mkdir_with_parents (name, 0755);
  g_free (name);

  /* from the context menu, for the folder under the cursor */
  show (0, "usage");
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "weigh");
  CHECK (usage_window () == NULL);
  plugin_action ("disk-usage.folder", NULL);
  WAIT_FOR (usage_window () != NULL);
  WAIT_FOR (usage_drawn ());
  win = usage_window ();
  if (win == NULL || !usage_drawn ())
    return;
  chart = named (win, "usage-chart");
  list = named (win, "usage-list");

  /* what is in it, the largest first; the folder itself above and below */
  CHECK (usage_rows () == 6);
  CHECK (usage_row_is (0, "video") && usage_row_is (1, "photos") &&
         usage_row_is (2, "backup.tar") && usage_row_is (3, "cache") &&
         usage_row_is (4, "docs") && usage_row_is (5, "empty"));
  CHECK (usage_where_ends ("/usage/weigh"));
  CHECK (strstr (usage_status (), "88 files") != NULL);
  CHECK (strstr (usage_status (), "could not be read") == NULL);
  CHECK (g_str_has_suffix (gtk_window_get_title (GTK_WINDOW (win)), "weigh"));
  CHECK (!gtk_widget_get_sensitive (named (win, "usage-up")));
  take_picture (win, "tools-disk-usage-rings.png");

  /* the rings: just right of the top, in the first one, is the largest */
  w = gtk_widget_get_allocated_width (chart);
  h = gtk_widget_get_allocated_height (chart);
  r = MIN (w, h) / 2 - 10;
  usage_mouse (GDK_MOTION_NOTIFY, w / 2 + 8, h / 2 - r * 0.35, 0);
  CHECK (g_str_has_prefix (usage_status (), "video — "));
  CHECK (strstr (usage_status (), "2 files") != NULL);
  /* a click goes in; in the middle, a click comes back, with it chosen */
  usage_mouse (GDK_BUTTON_PRESS, w / 2 + 8, h / 2 - r * 0.35, 1);
  CHECK (usage_where_ends ("/usage/weigh/video"));
  CHECK (usage_rows () == 2 && usage_row_is (0, "film.mkv"));
  CHECK (gtk_widget_get_sensitive (named (win, "usage-up")));
  usage_mouse (GDK_BUTTON_PRESS, w / 2, h / 2, 1);
  CHECK (usage_where_ends ("/usage/weigh") && usage_rows () == 6);
  {
    GtkTreeModel *model;
    GtkTreeIter   row;
    gchar        *chosen = NULL;

    if (gtk_tree_selection_get_selected (
            gtk_tree_view_get_selection (GTK_TREE_VIEW (list)), &model, &row))
      gtk_tree_model_get (model, &row, 2, &chosen, -1);
    CHECK (g_strcmp0 (chosen, "video") == 0);
    g_free (chosen);
  }

  /* the map: the largest at the top left, open, its name on a strip */
  gtk_toggle_button_set_active (
      GTK_TOGGLE_BUTTON (named (win, "usage-map")), TRUE);
  take_picture (win, "tools-disk-usage-map.png");
  /* and in the dark */
  g_action_group_change_action_state (G_ACTION_GROUP (app), "dark-theme",
                                      g_variant_new_boolean (TRUE));
  take_picture (win, "tools-disk-usage-map-dark.png");
  gtk_toggle_button_set_active (
      GTK_TOGGLE_BUTTON (named (win, "usage-rings")), TRUE);
  take_picture (win, "tools-disk-usage-rings-dark.png");
  gtk_toggle_button_set_active (
      GTK_TOGGLE_BUTTON (named (win, "usage-map")), TRUE);
  g_action_group_change_action_state (G_ACTION_GROUP (app), "dark-theme",
                                      g_variant_new_boolean (FALSE));
  wait_ms (200);
  usage_mouse (GDK_MOTION_NOTIFY, 60, 60, 0);
  CHECK (g_str_has_prefix (usage_status (), "film.mkv — "));
  usage_mouse (GDK_BUTTON_PRESS, 16, 11, 1);
  CHECK (usage_where_ends ("/usage/weigh/video") && usage_rows () == 2);
  gtk_button_clicked (GTK_BUTTON (named (win, "usage-up")));
  CHECK (usage_where_ends ("/usage/weigh"));

  /* a file chosen in the drawing, shown in the panel: its folder, and the
   * cursor on it */
  usage_mouse (GDK_BUTTON_PRESS, 60, 60, 1);
  CHECK (usage_where_ends ("/usage/weigh/video"));
  gtk_button_clicked (GTK_BUTTON (named (win, "usage-show")));
  wait_ms (300);
  CHECK (g_str_has_suffix (mc_panel_get_location (panel (0)),
                           "/usage/weigh/video"));
  CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
         g_strcmp0 (mc_panel_get_cursor_entry (panel (0))->name,
                    "film.mkv") == 0);
  gtk_button_clicked (GTK_BUTTON (named (win, "usage-up")));
  CHECK (usage_where_ends ("/usage/weigh"));

  /* Enter on a row goes in too; of many files the smaller ones are one */
  {
    GtkTreePath *path = gtk_tree_path_new_from_indices (3, -1);

    gtk_tree_view_row_activated (GTK_TREE_VIEW (list), path,
                                 gtk_tree_view_get_column (GTK_TREE_VIEW (list),
                                                           0));
    gtk_tree_path_free (path);
  }
  wait_ms (150);
  CHECK (usage_where_ends ("/usage/weigh/cache"));
  CHECK (usage_rows () == 65 && usage_row_is (0, "16 smaller files"));
  take_picture (win, "tools-disk-usage-many.png");

  /* the program's panel goes where one is here */
  gtk_button_clicked (GTK_BUTTON (named (win, "usage-show")));
  wait_ms (300);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), cache_uri) == 0);
  /* and this window is still there, not tied above the program's: the
   * panel that has just moved can be seen */
  CHECK (usage_window () == win && gtk_widget_get_visible (win));
  CHECK (gtk_window_get_transient_for (GTK_WINDOW (win)) == NULL);

  /* counted again: from the folder it was opened on */
  gtk_button_clicked (GTK_BUTTON (named (win, "usage-again")));
  WAIT_FOR (usage_drawn ());
  CHECK (usage_where_ends ("/usage/weigh") && usage_rows () == 6);
  gtk_widget_destroy (win);
  wait_ms (200);
  CHECK (usage_window () == NULL);

  /* from Tools: the folder the panel shows; closed while it still counts */
  show (0, "usage/weigh/docs");
  plugin_action ("disk-usage.here", NULL);
  WAIT_FOR (usage_window () != NULL);
  if (usage_window () != NULL)
    gtk_widget_destroy (usage_window ());
  wait_ms (400);
  plugin_action ("disk-usage.here", NULL);
  WAIT_FOR (usage_drawn ());
  CHECK (usage_where_ends ("/usage/weigh/docs"));
  CHECK (usage_rows () == 2 && usage_row_is (0, "report.pdf"));
  /* Esc closes it */
  if (usage_window () != NULL)
    {
      GdkEvent *key = gdk_event_new (GDK_KEY_PRESS);

      key->key.window = g_object_ref (gtk_widget_get_window (usage_window ()));
      key->key.send_event = TRUE;
      key->key.keyval = GDK_KEY_Escape;
      gtk_widget_event (usage_window (), key);
      gdk_event_free (key);
    }
  wait_ms (300);
  CHECK (usage_window () == NULL);
  g_free (cache_uri);
}

/* The second page of Properties: by its boxes, by its number, applied. */
static void
change_permissions (GtkWidget *dialog)
{
  GtkWidget *number = named (dialog, "permissions-number");
  GtkWidget *apply = named (dialog, "permissions-apply");
  GtkWidget *run = named (dialog, "permission-2");
  GtkWidget *others = named (dialog, "permission-6");
  gchar     *path = path_of ("rights/script.sh");
  GStatBuf   st;

  CHECK (number != NULL && apply != NULL && run != NULL && others != NULL);
  gtk_notebook_set_current_page (
      GTK_NOTEBOOK (named (dialog, "properties-pages")), 1);
  CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (number)), "644") == 0);
  CHECK (!gtk_widget_get_sensitive (apply));
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (run), TRUE);
  CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (number)), "744") == 0);
  gtk_entry_set_text (GTK_ENTRY (number), "798");
  CHECK (!gtk_widget_get_sensitive (apply));
  gtk_entry_set_text (GTK_ENTRY (number), "4750");
  CHECK (!gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (others)));
  /* Nothing yet */
  CHECK (g_stat (path, &st) == 0 && (st.st_mode & 07777) == 0644);
  take_picture (dialog, "tools-permissions.png");
  gtk_button_clicked (GTK_BUTTON (apply));
  CHECK (g_stat (path, &st) == 0 && (st.st_mode & 07777) == 04750);
  CHECK (g_strcmp0 (gtk_label_get_text (GTK_LABEL (
                        named (dialog, "permissions-status"))),
                    "Permissions changed.") == 0);
  CHECK (g_strcmp0 (gtk_label_get_text (GTK_LABEL (
                        named (dialog, "property-permissions"))),
                    "rwxr-x--- (4750)") == 0);
  /* The boxes leave alone what has no box. */
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (run), FALSE);
  gtk_button_clicked (GTK_BUTTON (apply));
  CHECK (g_stat (path, &st) == 0 && (st.st_mode & 07777) == 04650);
  /* Another file in its place: not that one. */
  {
    gchar *other = path_of ("rights/other");

    write_file ("rights/other", "x");
    g_chmod (other, 0600);
    CHECK (g_rename (other, path) == 0);
    gtk_entry_set_text (GTK_ENTRY (number), "777");
    gtk_button_clicked (GTK_BUTTON (apply));
    CHECK (g_stat (path, &st) == 0 && (st.st_mode & 07777) == 0600);
    g_free (other);
  }
  g_free (path);
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
}

/* A link has no rights of its own: no page for it. */
static void
no_permissions (GtkWidget *dialog)
{
  CHECK (named (dialog, "permissions-page") == NULL);
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
}

static void
test_permissions (void)
{
  gchar *path;

  write_file ("rights/script.sh", "#!/bin/sh\n");
  path = path_of ("rights/script.sh");
  g_chmod (path, 0644);
  show (0, "rights");
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "script.sh");
  g_timeout_add (50, when_open, change_permissions);
  win_action ("properties");
  WAIT_FOR (open_dialog () == NULL);
  g_free (path);
  show (0, "link/there");
  mc_panel_select_name (panel (0), "way");
  g_timeout_add (50, when_open, no_permissions);
  win_action ("properties");
  WAIT_FOR (open_dialog () == NULL);
}

/* The first menu of the bar, as it is written. */
static gboolean
first_menu_is (const gchar *text)
{
  gchar   *label = NULL;
  gboolean same;

  g_menu_model_get_item_attribute (gtk_application_get_menubar (app), 0,
                                   G_MENU_ATTRIBUTE_LABEL, "s", &label);
  same = g_strcmp0 (label, text) == 0;
  g_free (label);
  return same;
}

static void
speak (const gchar *language)
{
  g_action_group_change_action_state (G_ACTION_GROUP (app), "language",
                                      g_variant_new_string (language));
  wait_ms (300);
}

static gboolean
language_is (const gchar *language)
{
  GVariant *state = g_action_group_get_action_state (G_ACTION_GROUP (app),
                                                     "language");
  gboolean  same = g_str_equal (g_variant_get_string (state, NULL), language)
                   && g_str_equal (mc_language_get (), language);

  g_variant_unref (state);
  return same;
}

static void
busy_asking (void)
{
  GtkWidget *before = window ();

  speak ("it");
  CHECK (window () == before && language_is ("en"));
  CHECK (g_strcmp0 (mc_window_get_notice (before),
                    "Wait for the operation in progress to end") == 0);
  key (GDK_KEY_Escape, 0);
}

static void
delete_in_italian (void)
{
  GtkWidget *yes = mc_sheet_get_answer (open_sheet (), GTK_RESPONSE_YES);

  CHECK (says ("Non passa dal cestino: non si può recuperare."));
  CHECK (gtk_style_context_has_class (gtk_widget_get_style_context (yes),
                                      GTK_STYLE_CLASS_DESTRUCTIVE_ACTION));
  CHECK (count_english (window ()) == 0);
  take_picture (window (), "tools-italian-sheet.png");
  key (GDK_KEY_Return, 0);              /* as in English: deletes nothing */
}

/* Written as the program does, picture and all; then closed. */
static void
dialog_in_italian (GtkWidget *dialog)
{
  static guint n;
  gchar       *name = g_strdup_printf ("tools-italian-dialog-%u.png", ++n);

  CHECK (count_english (dialog) == 0);
  take_picture (dialog, name);
  g_free (name);
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
}

static void
rename_all (GtkWidget *dialog)
{
  gtk_entry_set_text (GTK_ENTRY (field_of (dialog, "Name:")), "new [C]");
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
}

static void
test_language (void)
{
  GtkWidget *before;
  gchar     *second;

  write_file ("words/one.txt", "one");
  write_file ("words/two.txt", "two");
  write_file ("words/inner/x", "x");
  show (0, "words");
  show (1, "last/one");
  second = uri_of ("words/inner");
  mc_panel_add_tab (panel (0), second, TRUE);
  g_free (second);
  mc_panel_select_tab (panel (0), 0);
  mc_panel_grab_focus (panel (1));
  wait_ms (100);
  CHECK (language_is ("en") && first_menu_is ("_File"));

  /* not one there is */
  before = window ();
  speak ("xx");
  CHECK (language_is ("en") && window () == before);
  /* not while it asks */
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "one.txt");
  ask ("rename", busy_asking);
  CHECK (language_is ("en"));
  mc_panel_select_name (panel (0), "two.txt");
  g_timeout_add (50, when_open, rename_all);
  win_action ("multi-rename");
  CHECK (exists ("words/new 01.txt") && !exists ("words/two.txt"));
  mc_panel_grab_focus (panel (1));

  speak ("it");
  CHECK (language_is ("it"));
  CHECK (g_list_length (gtk_application_get_windows (app)) == 1);
  CHECK (count_english (window ()) == 0);
  CHECK (g_strcmp0 (settings_get ()->language, "it") == 0);
  CHECK (g_strcmp0 (g_getenv ("LANGUAGE"), "it") == 0);
  {
    gchar *view = NULL;

    g_menu_model_get_item_attribute (gtk_application_get_menubar (app), 4,
                                     G_MENU_ATTRIBUTE_LABEL, "s", &view);
    CHECK (g_strcmp0 (view, "Vi_sta") == 0);
    g_free (view);
  }
  /* where it was */
  CHECK (shows (0, "words") && shows (1, "last/one"));
  CHECK (mc_panel_get_n_tabs (panel (0)) == 2);
  CHECK (mc_panel_get_tab (panel (0)) == 0);
  CHECK (gtk_widget_is_ancestor (
      gtk_window_get_focus (GTK_WINDOW (window ())),
      mc_panel_get_widget (panel (1))));

  give_keyboard ();
  /* what was done before can still be taken back */
  win_action ("undo-delete");
  CHECK (exists ("words/two.txt") && !exists ("words/new 01.txt"));
  CHECK (cursor_is_on (0, "two.txt"));          /* and is seen */

  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "one.txt");
  g_action_group_change_action_state (G_ACTION_GROUP (app), "activity-log",
                                      g_variant_new_boolean (TRUE));
  take_picture (window (), "tools-italian.png");
  g_action_group_change_action_state (G_ACTION_GROUP (app), "activity-log",
                                      g_variant_new_boolean (FALSE));
  g_timeout_add (50, when_open, dialog_in_italian);
  win_action ("multi-rename");
  g_timeout_add (50, when_open, dialog_in_italian);
  win_action ("properties");
  WAIT_FOR (open_dialog () == NULL);
  g_timeout_add (50, when_open, dialog_in_italian);
  win_action ("compare");
  WAIT_FOR (open_dialog () == NULL);
  {
    GtkWidget *find;

    win_action ("find");
    find = mc_search_dialog_get_window (mc_window_get_search (window ()));
    CHECK (count_english (find) == 0);
    take_picture (find, "tools-italian-find.png");
    gtk_window_close (GTK_WINDOW (find));
  }
  ask ("delete-for-good", delete_in_italian);
  CHECK (file_is ("words/one.txt", "one"));

  speak ("en");
  CHECK (language_is ("en") && first_menu_is ("_File"));
  CHECK (g_strcmp0 (settings_get ()->language, "en") == 0);
}

/* The settings of main(): three tabs on the right, the second in front. */
static void
test_last_time (void)
{
  CHECK (mc_panel_get_n_tabs (panel (1)) == 3);
  CHECK (mc_panel_get_tab (panel (1)) == 1);
  CHECK (shows (1, "last/two"));
  mc_panel_select_tab (panel (1), 0);
  CHECK (shows (1, "last/one"));
  while (mc_panel_get_n_tabs (panel (1)) > 1)
    mc_panel_close_tab (panel (1), 1);
}

static void
write_settings (void)
{
  Settings  settings;
  gchar    *path = settings_default_path ();

  write_file ("last/one/x", "x");
  write_file ("last/two/x", "x");
  write_file ("last/three/x", "x");
  settings_set_defaults (&settings);
  settings.right = uri_of ("last/two");
  settings.right_tabs = g_new0 (gchar *, 4);
  settings.right_tabs[0] = uri_of ("last/one");
  settings.right_tabs[1] = uri_of ("last/two");
  settings.right_tabs[2] = uri_of ("last/three");
  settings.right_tab = 1;
  CHECK (settings_save_to (&settings, path));
  settings_clear (&settings);
  g_free (path);
}

/* ---- the wastebasket, in a session with its own GVfs (trash-session.sh) ------------- */

static gchar   *trash_told;     /* what the question said, once counted */
static gint     trash_answer;

static gboolean
answer_trash (gpointer unused)
{
  GtkWidget   *detail = in_sheet ("sheet-detail");
  const gchar *text;

  if (detail == NULL)
    return G_SOURCE_CONTINUE;
  text = gtk_label_get_text (GTK_LABEL (detail));
  if (strstr (text, "counting") != NULL)
    return G_SOURCE_CONTINUE;
  take_picture (window (), "tools-empty-trash.png");
  g_free (trash_told);
  trash_told = g_strdup (text);
  mc_sheet_respond (open_sheet (), trash_answer);
  return G_SOURCE_REMOVE;
}

static gboolean
can_empty (void)
{
  return g_action_group_get_action_enabled (G_ACTION_GROUP (window ()),
                                            "empty-trash");
}

static void
throw_away (const gchar *relative)
{
  gchar  *uri = uri_of (relative);
  GFile  *file = g_file_new_for_uri (uri);
  GError *error = NULL;

  CHECK (g_file_trash (file, NULL, &error));
  if (error != NULL)
    g_printerr ("%s\n", error->message);
  g_clear_error (&error);
  g_object_unref (file);
  g_free (uri);
}

static void
test_trash (void)
{
  gchar *big = g_strnfill (3000, 'x');
  guint  waiting;

  /* nothing in it: nothing to empty */
  WAIT_FOR (!can_empty ());
  /* thrown away by another program: seen all the same */
  write_file ("gone/a.txt", big);
  write_file ("gone/box/b.txt", "12345");
  write_file ("gone/box/in/c.txt", "12345");
  throw_away ("gone/a.txt");
  WAIT_FOR (can_empty ());
  throw_away ("gone/box");
  wait_ms (500);

  /* how much would go, before; and a no is a no */
  trash_answer = GTK_RESPONSE_CANCEL;
  waiting = g_timeout_add (50, answer_trash, NULL);
  win_action ("empty-trash");
  if (trash_told == NULL)           /* not even asked */
    g_source_remove (waiting);
  {
    gchar *size = g_format_size (3010);
    gchar *right = g_strconcat ("2 folders, 3 files · ", size, NULL);

    CHECK (g_strcmp0 (trash_told, right) == 0);
    if (g_strcmp0 (trash_told, right) != 0)
      g_printerr ("told: %s\n", trash_told);
    g_free (right);
    g_free (size);
  }
  wait_ms (300);
  CHECK (can_empty ());

  /* with one panel, without the mouse: Tab, down to it, Enter */
  {
    GtkWidget   *focus;
    const gchar *at = NULL;
    gint         i;

    g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                        g_variant_new_boolean (TRUE));
    wait_ms (300);
    mc_panel_grab_focus (panel (0));
    key (GDK_KEY_Tab, 0);
    for (i = 0; i < 20 && g_strcmp0 (at, "Wastebasket") != 0; i++)
      {
        key (GDK_KEY_Down, 0);
        focus = gtk_window_get_focus (GTK_WINDOW (window ()));
        at = focus != NULL ? g_object_get_data (G_OBJECT (focus), "mc-place")
                           : NULL;
      }
    CHECK (g_strcmp0 (at, "Wastebasket") == 0);
    take_picture (window (), "tools-trash-keyboard.png");
    menu_key (GDK_KEY_F10, GDK_SHIFT_MASK);   /* Open, and Empty */
    CHECK (close_place_menu () == 2);
    menu_key (GDK_KEY_Menu, 0);
    CHECK (close_place_menu () == 2);
    key (GDK_KEY_Return, 0);
    wait_ms (500);
    CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), "trash:///") == 0);
    /* F8 says what it does here */
    {
      GList *keys = gtk_container_get_children (
          GTK_CONTAINER (named (window (), "key-bar")));
      GList *l;

      for (l = keys; l != NULL; l = l->next)
        if (g_strcmp0 (gtk_actionable_get_action_name (l->data),
                       "win.delete") == 0)
          CHECK (g_strcmp0 (gtk_label_get_text (g_object_get_data (
                                l->data, "mc-word")), "Delete") == 0);
      g_list_free (keys);
    }
    g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                        g_variant_new_boolean (FALSE));
    wait_ms (300);
  }

  trash_answer = GTK_RESPONSE_YES;
  g_clear_pointer (&trash_told, g_free);
  waiting = g_timeout_add (50, answer_trash, NULL);
  win_action ("empty-trash");
  if (trash_told == NULL)
    g_source_remove (waiting);
  WAIT_FOR (!mc_window_is_busy (window ()));
  WAIT_FOR (!can_empty ());
  g_clear_pointer (&trash_told, g_free);
  g_free (big);
}

/* ---- running it --------------------------------------------------------------------- */

static gboolean
run_all (gpointer unused)
{
  static void (*const tests[]) (void) = {
    test_last_time, test_sheets, test_find, test_alt_menus,
    test_shortcuts, test_menu_place, test_filter, test_multi_rename,
    test_compare,
    test_tabs, test_git, test_archive, test_locked, test_job_and_language, test_link,
    test_link_here, test_disk_usage,
    test_permissions, test_terminal, test_terminal_menu, test_shell,
    test_language,
  };
  guint i;

  if (g_getenv ("MC_TEST_TRASH") != NULL)
    test_trash ();
  else
    for (i = 0; i < G_N_ELEMENTS (tests); i++)
      tests[i] ();
  gtk_window_close (GTK_WINDOW (window ()));
  return G_SOURCE_REMOVE;
}

/* A question nobody answers would wait for ever: it is a failure, and closed. */
static gboolean
watch_questions (gpointer unused)
{
  static McSheet *seen;
  static guint    seconds;
  McSheet        *sheet = window () != NULL ? open_sheet () : NULL;

  seconds = sheet != NULL && sheet == seen ? seconds + 1 : 0;
  seen = sheet;
  if (seconds >= 15)
    {
      g_printerr ("FAILED: nobody answered “%s” (%s)\n",
                  gtk_label_get_text (GTK_LABEL (named (mc_sheet_get_widget (sheet), "sheet-title"))),
                  mc_sheet_get_note (sheet));
      failures++;
      seconds = 0;
      mc_sheet_respond (sheet, GTK_RESPONSE_CANCEL);
    }
  return G_SOURCE_CONTINUE;
}

static void
on_startup_done (GApplication *application, gpointer user_data)
{
  g_timeout_add_seconds (1, watch_questions, NULL);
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
  write_settings ();
  g_setenv ("GIT_CONFIG_GLOBAL", "/dev/null", TRUE);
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
