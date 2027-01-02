/* gui-snapshot.c - the real window, driven through its actions on a small
 * tree of files, with a picture saved along the way. Run it with
 * tests/gui-snapshot.sh, which gives it a display nobody sees.
 *
 * It is a smoke test of what the unit tests cannot reach: the panels, the
 * dialogs of copy, move and delete, the worker thread, a plugin's action.
 * The dialogs are answered by timers, as a person would.
 */
#include <glib/gstdio.h>
#include <cairo-pdf.h>
#include <gtk/gtk.h>
#include <string.h>

#include "accents.h"
#include "app.h"
#include "panel.h"
#include "pathhints.h"
#include "plugin.h"
#include "preview.h"
#include "i18n.h"
#include "settings.h"
#include "toolitems.h"
#include "sheet.h"
#include "window.h"
#include "vfs.h"
#include "operations.h"
#include "drives.h"
#include "fake-drives.h"

static GtkApplication *app;
static void test_open_from_outside (void);
static void test_drives (void);
static void test_auto_refresh (void);
static void test_drag_and_drop (void);
static void test_clipboard (void);
static void test_single_panel (void);
static void test_search_keys (void);
static void test_copy_progress (void);
static void test_bars (void);
static const gchar    *out_dir;
static gchar          *root;
static gint            failures;
static guint           step;
static const gchar    *pending_snapshot;
static gchar          *captured;      /* the text of the last message box */
static gboolean        answered_destructive;  /* ...and its answer was red */
static gboolean        for_good_was_red;      /* Shift+F8's "Delete for Good" */
static gboolean        quit_while_compressing;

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

static gboolean
cursor_is_on (McPanel *p, const gchar *name)
{
  const McEntry *entry = mc_panel_get_cursor_entry (p);

  return entry != NULL && g_strcmp0 (entry->name, name) == 0;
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

/* Drawn by hand, not when GTK says: what changed since the last frame has to
 * be laid out first, or drawing it is a critical. */
static void
lay_out (GtkWidget *widget)
{
  GtkWidget    *win = gtk_widget_get_toplevel (widget);
  GtkAllocation room;

  gtk_widget_get_preferred_size (win, NULL, NULL);
  gtk_widget_get_allocation (win, &room);
  gtk_widget_size_allocate (win, &room);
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

  lay_out (win);
  gtk_widget_draw (win, cr);
  CHECK (cairo_surface_write_to_png (surface, path) == CAIRO_STATUS_SUCCESS);
  g_print ("%s\n", path);

  g_free (path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

/* The colour of a pixel of a widget as drawn now, 0xRRGGBB; negative
 * coordinates count from the right or the bottom. */
static guint32
pixel_of (GtkWidget *widget, gint x, gint y)
{
  gint             width = gtk_widget_get_allocated_width (widget);
  gint             height = gtk_widget_get_allocated_height (widget);
  cairo_surface_t *surface =
      cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
  cairo_t         *cr = cairo_create (surface);
  guint32          pixel;

  lay_out (widget);
  gtk_widget_draw (widget, cr);
  cairo_surface_flush (surface);
  if (x < 0)
    x += width;
  if (y < 0)
    y += height;
  pixel = *(guint32 *) (cairo_image_surface_get_data (surface) +
                        y * cairo_image_surface_get_stride (surface) +
                        x * 4) & 0xffffff;
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  return pixel;
}

/* ---- looking into widgets ---------------------------------------------- */

typedef gboolean (*WidgetTest) (GtkWidget *widget, gconstpointer data);

static gboolean
is_tool_button_for (GtkWidget *widget, gconstpointer action)
{
  return GTK_IS_TOOL_BUTTON (widget) &&
         g_strcmp0 (gtk_actionable_get_action_name (GTK_ACTIONABLE (widget)),
                    action) == 0;
}

static GtkWidget *
find_widget (GtkWidget *root_widget, WidgetTest test, gconstpointer data)
{
  GList     *children, *l;
  GtkWidget *found = NULL;

  if (test (root_widget, data))
    return root_widget;
  if (!GTK_IS_CONTAINER (root_widget))
    return NULL;
  children = gtk_container_get_children (GTK_CONTAINER (root_widget));
  for (l = children; l != NULL && found == NULL; l = l->next)
    found = find_widget (l->data, test, data);
  g_list_free (children);
  return found;
}

static gboolean
is_type (GtkWidget *widget, gconstpointer type)
{
  return G_TYPE_CHECK_INSTANCE_TYPE (widget, GPOINTER_TO_SIZE (type));
}

static gboolean
is_button_labelled (GtkWidget *widget, gconstpointer label)
{
  return GTK_IS_BUTTON (widget) &&
         g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), label) == 0;
}

/* A row of the column of the places, by its name. */
static gboolean
is_place (GtkWidget *widget, gconstpointer name)
{
  return GTK_IS_BUTTON (widget) &&
         g_strcmp0 (g_object_get_data (G_OBJECT (widget), "mc-place"), name) == 0;
}

static gboolean
is_here (GtkWidget *widget)
{
  return widget != NULL &&
         gtk_style_context_has_class (gtk_widget_get_style_context (widget),
                                      "mc-here");
}

static gboolean
is_label_containing (GtkWidget *widget, gconstpointer text)
{
  return GTK_IS_LABEL (widget) &&
         strstr (gtk_label_get_text (GTK_LABEL (widget)), text) != NULL;
}

/* The pane that shows the preview on `side`, and whether it is in front. */
static GtkWidget *
preview_pane (gint side)
{
  return mc_preview_get_widget (mc_window_get_preview (window (), side));
}

static gboolean
preview_in_front (gint side)
{
  GtkWidget *sides = gtk_widget_get_ancestor (preview_pane (side),
                                              GTK_TYPE_STACK);

  return g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (sides)),
                    "preview") == 0;
}

static gchar *
text_in_widget (GtkWidget *widget)
{
  GtkWidget     *view = find_widget (widget, is_type,
                                     GSIZE_TO_POINTER (GTK_TYPE_TEXT_VIEW));
  GtkTextBuffer *buffer;
  GtkTextIter    start, end;

  if (view == NULL)
    return NULL;
  buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  return gtk_text_buffer_get_text (buffer, &start, &end, TRUE);
}

static gchar *
preview_text (gint side)
{
  return text_in_widget (preview_pane (side));
}

static void
set_preview (gboolean on)
{
  g_action_group_change_action_state (G_ACTION_GROUP (app), "preview",
                                      g_variant_new_boolean (on));
}

/* Is the empty bottom of the left list light? */
static gboolean
list_is_light (void)
{
  GtkWidget *list = find_widget (mc_panel_get_widget (panel (0)), is_type,
                                 GSIZE_TO_POINTER (GTK_TYPE_TREE_VIEW));

  return list != NULL && (pixel_of (list, -10, -10) & 0xff) > 0x80;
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

static gboolean is_named (GtkWidget *widget, gconstpointer name);

/* The question asked inside the window, if any. */
static McSheet *
open_sheet (void)
{
  GtkWidget *stage = find_widget (window (), is_named, "stage");

  return stage != NULL ? mc_sheet_shown (GTK_OVERLAY (stage)) : NULL;
}

/* Answers the question that is open, as a click on one of its buttons. */
static gboolean
answer (gpointer response)
{
  GtkWidget *dialog = open_dialog ();
  McSheet   *sheet = open_sheet ();

  if (dialog == NULL && sheet != NULL)
    {
      GtkWidget *button;

      /* What went wrong is closed with the only answer there is. */
      if (GPOINTER_TO_INT (response) == GTK_RESPONSE_CLOSE)
        response = GINT_TO_POINTER (GTK_RESPONSE_CANCEL);
      button = mc_sheet_get_answer (sheet, GPOINTER_TO_INT (response));
      CHECK (button != NULL && gtk_widget_is_sensitive (button));
      if (button == NULL)
        return G_SOURCE_REMOVE;
      answered_destructive = gtk_style_context_has_class (
          gtk_widget_get_style_context (button),
          GTK_STYLE_CLASS_DESTRUCTIVE_ACTION);
      g_free (captured);
      captured = g_strdup (mc_sheet_get_note (sheet));
      {
        GtkWidget *text = find_widget (mc_sheet_get_widget (sheet), is_named,
                                       "sheet-text");

        if (text != NULL)
          {
            g_free (captured);
            captured = g_strdup (gtk_label_get_text (GTK_LABEL (text)));
          }
      }
      gtk_button_clicked (GTK_BUTTON (button));
      return G_SOURCE_REMOVE;
    }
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
  {
    /* The look of the answer given: red if it destroys something. */
    GtkWidget *button = gtk_dialog_get_widget_for_response (
        GTK_DIALOG (dialog), GPOINTER_TO_INT (response));

    answered_destructive =
        button != NULL &&
        gtk_style_context_has_class (gtk_widget_get_style_context (button),
                                     GTK_STYLE_CLASS_DESTRUCTIVE_ACTION);
  }
  gtk_dialog_response (GTK_DIALOG (dialog), GPOINTER_TO_INT (response));
  return G_SOURCE_REMOVE;
}

/* Lets the program run for a while: a job in its thread, its timers. */
static void
wait_ms (guint ms)
{
  gint64 end = g_get_monotonic_time () + (gint64) ms * 1000;

  while (g_get_monotonic_time () < end)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (5000);
}

/* Waits for something that comes a moment later, ten seconds at most. */
#define WAIT_FOR(cond) \
  G_STMT_START { \
    guint tries_; \
    for (tries_ = 0; !(cond) && tries_ < 500; tries_++) \
      wait_ms (20); \
  } G_STMT_END

static GtkWidget *find_descendant (GtkWidget *root, GType type);

static gchar *proposed;        /* the text a question with a line offered */
static gchar *refused;         /* why the sheet did not take it; NULL: it did */
static gchar *to_type;          /* typed over it before OK; NULL: kept */

/* A path is typed where to go, a name in the field of the name. What is not
 * accepted leaves the question open: its reason is kept, and it is closed. */
static gboolean
answer_typing (gpointer unused)
{
  McSheet   *sheet = open_sheet ();
  GtkWidget *paper = sheet != NULL ? mc_sheet_get_widget (sheet) : NULL;
  GtkWidget *to = paper != NULL ? find_widget (paper, is_named, "sheet-to")
                                : NULL;
  GtkWidget *name = paper != NULL ? find_widget (paper, is_named, "sheet-name")
                                  : NULL;
  GtkWidget *entry = to != NULL && to_type != NULL
                         && g_path_is_absolute (to_type) ? to : name;

  if (entry == NULL)
    {
      g_printerr ("FAILED (step %u): no question to type in\n", step);
      failures++;
      return G_SOURCE_REMOVE;
    }
  g_free (proposed);
  proposed = g_strdup (gtk_entry_get_text (GTK_ENTRY (name != NULL ? name : to)));
  if (to_type != NULL)
    gtk_entry_set_text (GTK_ENTRY (entry), to_type);
  gtk_widget_activate (entry);
  g_clear_pointer (&refused, g_free);
  if (open_sheet () == sheet)   /* a job may have asked another by now */
    refused = g_strdup (mc_sheet_get_problem (sheet));
  if (refused != NULL)
    mc_sheet_respond (sheet, GTK_RESPONSE_CANCEL);
  return G_SOURCE_REMOVE;
}

static gboolean left_open;      /* Enter did nothing: the question stays */

/* Enter where the destination is, left as it was proposed: kept in
 * `proposed`, with why it was refused. */
static gboolean
answer_destination_as_is (gpointer unused)
{
  McSheet   *sheet = open_sheet ();
  GtkWidget *to = sheet != NULL ? find_widget (mc_sheet_get_widget (sheet),
                                               is_named, "sheet-to")
                                : NULL;

  g_clear_pointer (&proposed, g_free);
  g_clear_pointer (&refused, g_free);
  if (to == NULL)
    {
      g_printerr ("FAILED (step %u): no destination asked\n", step);
      failures++;
      return G_SOURCE_REMOVE;
    }
  proposed = g_strdup (gtk_entry_get_text (GTK_ENTRY (to)));
  gtk_widget_activate (to);
  left_open = open_sheet () == sheet;
  if (left_open)
    {
      refused = g_strdup (mc_sheet_get_problem (sheet));
      mc_sheet_respond (sheet, GTK_RESPONSE_CANCEL);
    }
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
has_plugin_named (const gchar *name)
{
  const GPtrArray *all = mc_plugins_get_all ();
  guint            i;

  for (i = 0; i < all->len; i++)
    if (g_strcmp0 (((McPlugin *) all->pdata[i])->name, name) == 0)
      return TRUE;
  return FALSE;
}

static GtkWidget *
find_descendant (GtkWidget *widget, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
    return widget;
  if (GTK_IS_CONTAINER (widget))
    {
      GList     *children = gtk_container_get_children (GTK_CONTAINER (widget));
      GList     *l;
      GtkWidget *found = NULL;

      for (l = children; l != NULL && found == NULL; l = l->next)
        found = find_descendant (l->data, type);
      g_list_free (children);
      return found;
    }
  return NULL;
}

/* ---- launching, recorded instead of done -------------------------------- */

static gchar *opened_uri;       /* what F3 handed to a program */
static gchar *opened_app;       /* ...and which program */
static gchar *edited_path;      /* what F4 handed to the editor */
static gchar *editor_started;

static gboolean
record_open (GAppInfo *program, const gchar *uri, GError **error)
{
  g_free (opened_uri);
  opened_uri = g_strdup (uri);
  g_free (opened_app);
  opened_app = g_strdup (g_app_info_get_id (program));
  return TRUE;
}

static gboolean
record_spawn (gchar **argv, const gchar *cwd, GError **error)
{
  g_free (editor_started);
  g_free (edited_path);
  editor_started = g_path_get_basename (argv[0]);
  edited_path = g_strdup (argv[1]);
  return TRUE;
}

static GtkWidget *
list_of (gint side)
{
  return find_widget (mc_panel_get_widget (panel (side)), is_type,
                      GSIZE_TO_POINTER (GTK_TYPE_TREE_VIEW));
}

/* A key pressed with the focus in a panel's list, as the keyboard would. */
static void
press_modified_key (gint side, guint keyval, GdkModifierType modifiers)
{
  gboolean mnemonics;
  GtkWidget *list = list_of (side);
  GdkEvent  *event = gdk_event_new (GDK_KEY_PRESS);
  GdkSeat   *seat = gdk_display_get_default_seat (gdk_display_get_default ());
  GdkKeymapKey *keys = NULL;
  gint         n_keys;

  /* To the window, which tries its shortcuts first and then gives the key
   * to the widget with the focus: the list. */
  gtk_widget_grab_focus (list);
  event->any.window = g_object_ref (gtk_widget_get_window (window ()));
  event->any.send_event = TRUE;
  gdk_event_set_device (event, gdk_seat_get_keyboard (seat));
  event->key.keyval = keyval;
  event->key.state = modifiers;
  /* GTK matches accelerators against the hardware code, not just keyval. */
  if (gdk_keymap_get_entries_for_keyval (
          gdk_keymap_get_for_display (gdk_display_get_default ()), keyval,
          &keys, &n_keys) && n_keys > 0)
    {
      event->key.hardware_keycode = keys[0].keycode;
      event->key.group = keys[0].group;
    }
  g_free (keys);
  /* Without a keymap (Broadway in a container) Ctrl+V and the Alt+V of a
   * menu are one key for GTK, and which of the two is meant changes from run
   * to run: only the shortcut is. */
  g_object_get (gtk_settings_get_default (), "gtk-enable-mnemonics",
                &mnemonics, NULL);
  g_object_set (gtk_settings_get_default (), "gtk-enable-mnemonics", FALSE,
                NULL);
  gtk_widget_event (window (), event);
  g_object_set (gtk_settings_get_default (), "gtk-enable-mnemonics",
                mnemonics, NULL);
  gdk_event_free (event);
}

/* A key for the list itself, given to it and not to the window: where
 * the display has no keymap (a container on a CI runner) the window's
 * shortcuts are matched on a hardware code that is not there, and Shift+Up
 * is taken for another key's shortcut. */
static void
press_list_key (gint side, guint keyval, GdkModifierType modifiers)
{
  GtkWidget *list = list_of (side);
  GdkEvent  *event = gdk_event_new (GDK_KEY_PRESS);
  GdkSeat   *seat = gdk_display_get_default_seat (gdk_display_get_default ());

  gtk_widget_grab_focus (list);
  event->any.window = g_object_ref (gtk_widget_get_window (list));
  event->any.send_event = TRUE;
  gdk_event_set_device (event, gdk_seat_get_keyboard (seat));
  event->key.keyval = keyval;
  event->key.state = modifiers;
  gtk_widget_event (list, event);
  gdk_event_free (event);
}

static void
press_key (gint side, guint keyval)
{
  press_modified_key (side, keyval, 0);
}

static gboolean
notice_says (const gchar *text)
{
  const gchar *notice = mc_window_get_notice (window ());

  return notice != NULL && strstr (notice, text) != NULL;
}

static gboolean
command_on (const gchar *name)
{
  return g_action_group_get_action_enabled (G_ACTION_GROUP (window ()), name);
}

/* The tooltip of the icon of a command. */
static gchar *
tooltip_of (const gchar *action)
{
  GtkWidget *bar = find_widget (window (), is_type,
                                GSIZE_TO_POINTER (GTK_TYPE_TOOLBAR));
  gint       i;

  for (i = 0; bar != NULL && i < gtk_toolbar_get_n_items (GTK_TOOLBAR (bar));
       i++)
    {
      GtkToolItem *item = gtk_toolbar_get_nth_item (GTK_TOOLBAR (bar), i);

      if (GTK_IS_ACTIONABLE (item) &&
          g_strcmp0 (gtk_actionable_get_action_name (GTK_ACTIONABLE (item)),
                     action) == 0)
        /* A tool item keeps its tooltip on the button inside. */
        return gtk_widget_get_tooltip_text (
            gtk_bin_get_child (GTK_BIN (item)));
    }
  return NULL;
}

/* Is this the icon of the toolbar for that command? */
static gboolean
is_tool_for (GtkWidget *widget, gconstpointer action)
{
  return GTK_IS_TOOL_ITEM (widget) && GTK_IS_ACTIONABLE (widget) &&
         g_strcmp0 (gtk_actionable_get_action_name (GTK_ACTIONABLE (widget)),
                    action) == 0;
}

static gchar *desktop_icons;   /* the icon theme the program found */

static gchar *
icon_theme_name (void)
{
  gchar *name = NULL;

  g_object_get (gtk_settings_get_default (), "gtk-icon-theme-name", &name,
                NULL);
  return name;
}

static gboolean
app_action_enabled (const gchar *name)
{
  return g_action_group_get_action_enabled (G_ACTION_GROUP (app), name);
}

/* An icon theme with no icons of its own, where the program looks. */
static void
fake_icon_theme (const gchar *name)
{
  gchar *dir = g_build_filename (g_get_user_data_dir (), "icons", name, NULL);
  gchar *index = g_build_filename (dir, "index.theme", NULL);

  g_mkdir_with_parents (dir, 0700);
  CHECK (g_file_set_contents (index,
                              "[Icon Theme]\nName=Test\nInherits=Adwaita\n"
                              "Directories=\n", -1, NULL));
  g_free (index);
  g_free (dir);
}

/* The desktop tells the window it is now (or no longer) full screen. */
static void
window_state_says (GdkWindowState state)
{
  GdkEvent *event = gdk_event_new (GDK_WINDOW_STATE);

  event->window_state.window =
      g_object_ref (gtk_widget_get_window (window ()));
  event->window_state.changed_mask = GDK_WINDOW_STATE_FULLSCREEN;
  event->window_state.new_window_state = state;
  gtk_widget_event (window (), event);
  gdk_event_free (event);
}

/* The state of a check item of the window: ticked or not. */
static gboolean
win_state (const gchar *name)
{
  GVariant *state = g_action_group_get_action_state (
      G_ACTION_GROUP (window ()), name);
  gboolean  on = state != NULL && g_variant_get_boolean (state);

  if (state != NULL)
    g_variant_unref (state);
  return on;
}

static gboolean
has_accel (const gchar *action, const gchar *accel)
{
  gchar  **accels = gtk_application_get_accels_for_action (app, action);
  gboolean found = FALSE;
  gchar  **a;

  for (a = accels; *a != NULL && !found; a++)
    found = g_str_equal (*a, accel);
  g_strfreev (accels);
  return found;
}

/* How many points of the drawings of the toolbar are as light as white
 * lines: next to none if the lines took the colour of the paper. */
static gint
toolbar_light_points (void)
{
  GtkWidget *toolbar = find_descendant (window (), GTK_TYPE_TOOLBAR);
  gint       i, x, y, light = 0;

  for (i = 0; i < gtk_toolbar_get_n_items (GTK_TOOLBAR (toolbar)); i++)
    {
      GtkToolItem     *item = gtk_toolbar_get_nth_item (GTK_TOOLBAR (toolbar), i);
      cairo_surface_t *surface = NULL, *copy;
      cairo_t         *cr;

      if (!GTK_IS_TOOL_BUTTON (item))
        continue;
      g_object_get (gtk_tool_button_get_icon_widget (GTK_TOOL_BUTTON (item)),
                    "surface", &surface, NULL);
      if (surface == NULL)
        continue;
      copy = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 24, 24);
      cr = cairo_create (copy);
      cairo_set_source_surface (cr, surface, 0, 0);
      cairo_paint (cr);
      cairo_destroy (cr);
      cairo_surface_flush (copy);
      for (y = 0; y < 24; y++)
        for (x = 0; x < 24; x++)
          {
            guint32 c = ((guint32 *) (cairo_image_surface_get_data (copy) +
                y * cairo_image_surface_get_stride (copy)))[x];
            gint    red = (c >> 16) & 255, green = (c >> 8) & 255,
                    blue = c & 255;

            /* grey, not the colour of what the command does */
            if (red > 140 && ABS (red - green) < 12 && ABS (green - blue) < 12)
              light++;
          }
      cairo_surface_destroy (copy);
      cairo_surface_destroy (surface);
    }
  return light;
}

/* The colours of Yaru dark in a window without the focus: white text, a
 * little transparent, on a dark paper. The lines must still be seen. */
static gboolean
toolbar_seen_in_white (void)
{
  GtkCssProvider *css = gtk_css_provider_new ();
  gint            light;

  gtk_css_provider_load_from_data (
      css,
      "@define-color theme_base_color #272727;"
      "toolbar image { color: rgba(255,255,255,0.65); transition: none; }",
      -1, NULL);
  gtk_style_context_add_provider_for_screen (
      gdk_screen_get_default (), GTK_STYLE_PROVIDER (css),
      GTK_STYLE_PROVIDER_PRIORITY_USER + 10);
  wait_ms (300);
  light = toolbar_light_points ();
  gtk_style_context_remove_provider_for_screen (gdk_screen_get_default (),
                                                GTK_STYLE_PROVIDER (css));
  g_object_unref (css);
  wait_ms (300);
  if (light < 200)
    g_printerr ("light points in the toolbar: %d\n", light);
  return light >= 200;
}

/* The same but for what drawing a letter rounds. */
static gboolean
near_colour (guint32 a, guint32 b)
{
  gint shift;

  for (shift = 0; shift < 24; shift += 8)
    if (ABS ((gint) ((a >> shift) & 0xff) - (gint) ((b >> shift) & 0xff)) > 12)
      return FALSE;
  return TRUE;
}

/* How many points of the two lists are of that colour, as drawn; only_cursor:
 * of the rows under the cursor alone. */
static gint
points_drawn (guint32 colour, gboolean only_cursor)
{
  gint side, x, y, points = 0;

  for (side = 0; side < 2; side++)
    {
      GtkWidget       *list = list_of (side);
      gint             width = gtk_widget_get_allocated_width (list);
      gint             height = gtk_widget_get_allocated_height (list);
      cairo_surface_t *copy = cairo_image_surface_create (CAIRO_FORMAT_RGB24,
                                                          width, height);
      cairo_t         *cr = cairo_create (copy);

      lay_out (list);
      gtk_widget_draw (list, cr);
      cairo_destroy (cr);
      cairo_surface_flush (copy);
      y = 0;
      if (only_cursor)
        {
          GtkTreePath *path = NULL;
          GdkRectangle row = { 0 };

          gtk_tree_view_get_cursor (GTK_TREE_VIEW (list), &path, NULL);
          if (path != NULL)
            gtk_tree_view_get_background_area (GTK_TREE_VIEW (list), path,
                                               NULL, &row);
          gtk_tree_path_free (path);
          gtk_tree_view_convert_bin_window_to_widget_coords (
              GTK_TREE_VIEW (list), 0, row.y, &x, &y);
          y = CLAMP (y, 0, height);
          height = MIN (height, y + row.height);
        }
      for (; y < height; y++)
        for (x = 0; x < width; x++)
          if (near_colour (((guint32 *) (cairo_image_surface_get_data (copy)
                + y * cairo_image_surface_get_stride (copy)))[x], colour))
            points++;
      cairo_surface_destroy (copy);
    }
  return points;
}

/* The accent in the lists: the bar at the left of the row of the cursor, in
 * the active panel. */
static gint
points_of (guint32 colour)
{
  return points_drawn (colour, TRUE);
}

/* Every button of the toolbar shows one of the program's own drawings,
 * painted: none is left empty. The ones not painted go to stderr. */
static gboolean
toolbar_icons_found (void)
{
  GtkWidget *toolbar = find_descendant (window (), GTK_TYPE_TOOLBAR);
  gboolean   all = TRUE;
  gint       i, n, buttons = 0;

  if (toolbar == NULL)
    return FALSE;
  n = gtk_toolbar_get_n_items (GTK_TOOLBAR (toolbar));
  for (i = 0; i < n; i++)
    {
      GtkToolItem *item = gtk_toolbar_get_nth_item (GTK_TOOLBAR (toolbar), i);
      GtkWidget   *widget;

      if (!GTK_IS_TOOL_BUTTON (item))
        continue;
      buttons++;
      widget = gtk_tool_button_get_icon_widget (GTK_TOOL_BUTTON (item));
      if (widget == NULL || !GTK_IS_IMAGE (widget) ||
          gtk_image_get_storage_type (GTK_IMAGE (widget)) !=
              GTK_IMAGE_SURFACE)
        {
          g_printerr ("no drawing for the button \"%s\"\n",
                      widget != NULL ? gtk_widget_get_name (widget) : "?");
          all = FALSE;
        }
    }
  return all && buttons == 20;
}

static GtkWidget *
preview_box_pane (void)
{
  McPreview *preview = mc_window_get_preview_box (window ());

  return preview != NULL ? mc_preview_get_widget (preview) : NULL;
}

/* What Shift+F9 does: the app.preview-box action (that Shift+F9 is its
 * key is checked with has_accel). A key synthesized here reached the
 * window only now and then on the CI runner; the action always does.
 * Then the time it takes. `on`: what the box should be after it. */
static void
press_shift_f9 (gboolean on)
{
  gint i;

  mc_panel_grab_focus (panel (1));
  g_action_group_activate_action (G_ACTION_GROUP (app), "preview-box", NULL);
  for (i = 0; i < 60 && settings_get ()->preview_box != on; i++)
    wait_ms (50);
  wait_ms (250);
}

/* Anything in `widget` that a click or a key could give the focus to. */
static gboolean
can_take_focus (GtkWidget *widget)
{
  GList   *children, *l;
  gboolean found = gtk_widget_get_can_focus (widget);

  if (!found && GTK_IS_CONTAINER (widget))
    {
      children = gtk_container_get_children (GTK_CONTAINER (widget));
      for (l = children; l != NULL && !found; l = l->next)
        found = can_take_focus (l->data);
      g_list_free (children);
    }
  return found;
}

static void
check_box_text (const gchar *expected, gint side)
{
  GtkWidget *pane = preview_box_pane ();
  gchar     *text;
  gint       i;

  CHECK (pane != NULL);
  if (pane == NULL)
    return;
  /* It follows the cursor a moment later, and a busy machine takes longer. */
  text = text_in_widget (pane);
  for (i = 0; i < 100 && g_strcmp0 (text, expected) != 0; i++)
    {
      wait_ms (50);
      g_free (text);
      text = text_in_widget (pane);
    }
  CHECK (g_strcmp0 (text, expected) == 0);
  g_free (text);
  CHECK (gtk_widget_get_mapped (pane));
  CHECK (gtk_widget_get_mapped (list_of (0)));
  CHECK (gtk_widget_get_mapped (list_of (1)));
  CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) == list_of (side));
  /* Not even a click inside takes the keyboard from the panels. */
  CHECK (!can_take_focus (pane));
}

static void
check_box_height (GtkWidget *frame, gint height)
{
  CHECK (ABS (gtk_widget_get_allocated_height (frame) - height) <= 2);
  CHECK (ABS (settings_get ()->preview_box_height - height) <= 2);
}

static void
test_preview_box_resize (GtkWidget *frame)
{
  GtkWidget *split = gtk_widget_get_parent (frame);
  gint       height = gtk_widget_get_allocated_height (frame) + 35;

  /* The same position change as dragging the divider. */
  gtk_paned_set_position (GTK_PANED (split),
                          gtk_paned_get_position (GTK_PANED (split)) - 35);
  wait_ms (250);
  check_box_height (frame, height);

  /* F1, the key itself: the window with all of them */
  {
    GtkWidget *keys;

    press_key (1, GDK_KEY_F1);
    keys = g_object_get_data (G_OBJECT (window ()), "mc-shortcuts");
    CHECK (keys != NULL);
    if (keys != NULL)
      gtk_widget_destroy (keys);
    wait_ms (100);
  }

  /* Both toggles stay on, but only F9 loads and displays a preview. */
  press_key (1, GDK_KEY_F9);
  CHECK (settings_get ()->preview && settings_get ()->preview_box);
  CHECK (preview_box_pane () == NULL);
  CHECK (!gtk_widget_get_mapped (frame));
  CHECK (preview_in_front (0));
  wait_ms (250);
  press_key (1, GDK_KEY_F9);
  wait_ms (250);
  CHECK (!settings_get ()->preview && settings_get ()->preview_box);
  check_box_height (frame, height);
  check_box_text ("alfa\n", 1);

  /* Hiding with a cursor update pending must cancel that update. */
  mc_panel_select_name (panel (1), "foto.png");
  press_shift_f9 (FALSE);
  CHECK (!settings_get ()->preview_box);
  CHECK (preview_box_pane () == NULL);
  wait_ms (250);
  CHECK (!gtk_widget_get_mapped (frame));
  CHECK (settings_get ()->preview_box_height == height);
  press_shift_f9 (TRUE);
  wait_ms (250);
  check_box_height (frame, height);
}

/* ---- richer previews: thumbnailers and archives ------------------------ */

/* Thumbnailers of the test's own, in the user's data folder (the test's
 * HOME), which comes before the system's: one copies a known picture,
 * one fails, one never ends. */
static void
write_thumbnailer (const gchar *name, const gchar *text)
{
  gchar *dir = g_build_filename (g_get_user_data_dir (), "thumbnailers",
                                 NULL);
  gchar *path = g_build_filename (dir, name, NULL);

  /* Only ever in the test's own HOME. */
  CHECK (g_str_has_prefix (dir, g_get_home_dir ()) &&
         g_strcmp0 (g_getenv ("GDK_BACKEND"), "broadway") == 0);
  g_mkdir_with_parents (dir, 0700);
  CHECK (g_file_set_contents (path, text, -1, NULL));
  g_free (path);
  g_free (dir);
}

static void
write_fake_thumbnailers (void)
{
  GdkPixbuf *pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 64, 48);
  gchar     *picture = path_of ("picture.png");
  gchar     *text;

  gdk_pixbuf_fill (pixbuf, 0x2f78e0ff);
  CHECK (gdk_pixbuf_save (pixbuf, picture, "png", NULL, NULL));
  g_object_unref (pixbuf);
  text = g_strdup_printf ("[Thumbnailer Entry]\nTryExec=cp\n"
                          "Exec=cp '%s' %%o\nMimeType=application/x-mobipocket-ebook;\n",
                          picture);
  write_thumbnailer ("fake-book.thumbnailer", text);
  g_free (text);
  write_thumbnailer ("fake-broken.thumbnailer",
              "[Thumbnailer Entry]\nExec=false %o\nMimeType=font/ttf;\n");
  write_thumbnailer ("fake-slow.thumbnailer",
              "[Thumbnailer Entry]\nExec=sleep 30\n"
              "MimeType=application/x-blender;\n");
  g_free (picture);
}

/* Waits until `widget` holds something `test` accepts, a few seconds at
 * most. */
static GtkWidget *
wait_for (GtkWidget *(*find) (gconstpointer), gconstpointer data)
{
  GtkWidget *found = NULL;
  gint       i;

  /* The preview before stays a moment (mc_preview_show waits): not that. */
  wait_ms (300);
  for (i = 0; i < 100 && found == NULL; i++)
    {
      wait_ms (50);
      found = find (data);
    }
  return found;
}

static GtkWidget *
preview_image (gconstpointer unused)
{
  GtkWidget *image = find_widget (preview_pane (1), is_type,
                                  GSIZE_TO_POINTER (GTK_TYPE_IMAGE));

  return image != NULL && gtk_image_get_storage_type (GTK_IMAGE (image)) ==
                              GTK_IMAGE_PIXBUF
             ? image
             : NULL;
}

static gboolean is_named (GtkWidget *widget, gconstpointer name);

static GtkWidget *
preview_named (gconstpointer name)
{
  return find_widget (preview_pane (1), is_named, name);
}

static GtkWidget *
preview_label (gconstpointer text)
{
  return find_widget (preview_pane (1), is_label_containing, text);
}

/* The pictures the plugin kept: those whole, and those half drawn. */
static void
count_kept (guint *whole, guint *parts)
{
  gchar       *dir = path_of ("cache/manzolo-commander/thumbnails");
  GDir        *d = g_dir_open (dir, 0, NULL);
  const gchar *name;

  *whole = *parts = 0;
  while (d != NULL && (name = g_dir_read_name (d)) != NULL)
    {
      if (g_str_has_suffix (name, ".part.png"))
        (*parts)++;
      else if (g_str_has_suffix (name, ".png"))
        (*whole)++;
    }
  if (d != NULL)
    g_dir_close (d);
  g_free (dir);
}

static void
test_rich_previews (void)
{
  static const gchar zip[] =
      "\x50\x4b\x03\x04\x14\x00\x00\x00\x00\x00\x00\x48\x94\x5d\x00\x00"
      "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x05\x00\x00\x00\x64\x6f"
      "\x63\x73\x2f\x50\x4b\x03\x04\x14\x00\x00\x00\x00\x00\x00\x48\x94"
      "\x5d\x6a\x39\xe0\xd0\x05\x00\x00\x00\x05\x00\x00\x00\x0a\x00\x00"
      "\x00\x64\x6f\x63\x73\x2f\x61\x2e\x74\x78\x74\x61\x6c\x70\x68\x61"
      "\x50\x4b\x03\x04\x14\x00\x00\x00\x00\x00\x00\x48\x94\x5d\x9b\xec"
      "\xf0\xfb\x03\x00\x00\x00\x03\x00\x00\x00\x05\x00\x00\x00\x62\x2e"
      "\x74\x78\x74\x62\x65\x74\x50\x4b\x01\x02\x14\x03\x14\x00\x00\x00"
      "\x00\x00\x00\x48\x94\x5d\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
      "\x00\x00\x05\x00\x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\xed\x41"
      "\x00\x00\x00\x00\x64\x6f\x63\x73\x2f\x50\x4b\x01\x02\x14\x03\x14"
      "\x00\x00\x00\x00\x00\x00\x48\x94\x5d\x6a\x39\xe0\xd0\x05\x00\x00"
      "\x00\x05\x00\x00\x00\x0a\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
      "\x00\xa4\x01\x23\x00\x00\x00\x64\x6f\x63\x73\x2f\x61\x2e\x74\x78"
      "\x74\x50\x4b\x01\x02\x14\x03\x14\x00\x00\x00\x00\x00\x00\x48\x94"
      "\x5d\x9b\xec\xf0\xfb\x03\x00\x00\x00\x03\x00\x00\x00\x05\x00\x00"
      "\x00\x00\x00\x00\x00\x00\x00\x00\x00\xa4\x01\x50\x00\x00\x00\x62"
      "\x2e\x74\x78\x74\x50\x4b\x05\x06\x00\x00\x00\x00\x03\x00\x03\x00"
      "\x9e\x00\x00\x00\x76\x00\x00\x00\x00\x00";
  GtkWidget *image;
  gchar     *path;
  guint      whole, parts;

  CHECK (has_plugin_named ("thumbnail-preview"));
  write_file ("destra/libro.mobi", "not really a book");
  write_file ("destra/rotto.ttf", "not really a font");
  write_file ("destra/lento.blend", "not really a scene");
  path = path_of ("destra/pacco.zip");
  CHECK (g_file_set_contents (path, zip, sizeof zip - 1, NULL));
  g_free (path);
  mc_panel_reload (panel (0));
  wait_ms (300);

  /* An e-book: the picture its thumbnailer draws, and what it is. (Songs
   * and videos go to the media-preview plugin, tested on its own.) */
  mc_panel_select_name (panel (0), "libro.mobi");
  image = wait_for (preview_image, NULL);
  CHECK (image != NULL);
  if (image != NULL)
    {
      GdkPixbuf *pixbuf = gtk_image_get_pixbuf (GTK_IMAGE (image));
      gint       w = gdk_pixbuf_get_width (pixbuf);
      gint       h = gdk_pixbuf_get_height (pixbuf);

      /* The known picture, 4:3 and blue, scaled to the pane. */
      CHECK (w > 64 && ABS (w * 3 - h * 4) <= 4);
      CHECK (gdk_pixbuf_get_pixels (pixbuf)[2] == 0xe0);
    }
  CHECK (preview_label (" · ") != NULL);
  take_snapshot ("6b-preview-thumbnail.png");
  count_kept (&whole, &parts);
  CHECK (whole == 1 && parts == 0);

  /* Seen again: from the kept picture, at once, even with the
   * thumbnailer unable to draw it now. */
  path = path_of ("picture.png");
  g_remove (path);
  g_free (path);
  mc_panel_select_name (panel (0), "alfa.txt");
  wait_ms (300);
  mc_panel_select_name (panel (0), "libro.mobi");
  wait_ms (300);
  CHECK (preview_image (NULL) != NULL);
  CHECK (find_widget (preview_pane (1), is_type,
                      GSIZE_TO_POINTER (GTK_TYPE_SPINNER)) == NULL);

  /* A thumbnailer that fails says so. */
  mc_panel_select_name (panel (0), "rotto.ttf");
  CHECK (wait_for (preview_label, "No picture could be made") != NULL);

  /* One that takes long: a spinner meanwhile; moving on forgets it. */
  mc_panel_select_name (panel (0), "lento.blend");
  wait_ms (400);
  CHECK (find_widget (preview_pane (1), is_type,
                      GSIZE_TO_POINTER (GTK_TYPE_SPINNER)) != NULL);
  count_kept (&whole, &parts);
  CHECK (whole == 1);

  /* An archive: how much it holds, and the names. */
  mc_panel_select_name (panel (0), "pacco.zip");
  if (has_plugin_named ("archive-preview"))
    {
      GtkWidget *items;

      CHECK (wait_for (preview_label, "2 files, 1 folder") != NULL);
      items = preview_label ("docs/a.txt");
      CHECK (items != NULL && strstr (gtk_label_get_text (GTK_LABEL (items)),
                                       "b.txt") != NULL);
      take_snapshot ("6c-preview-archive.png");
    }
  else
    CHECK (g_getenv ("MC_EXPECT_COMPRESS") == NULL);
  /* A real video: the player of the media-preview plugin, paused. */
  if (has_plugin_named ("media-preview") && g_getenv ("MC_TEST_MEDIA") != NULL)
    {
      gchar *clip = path_of ("destra/clip.webm");
      gchar *data = NULL;
      gsize  length = 0;

      CHECK (g_file_get_contents (g_getenv ("MC_TEST_MEDIA"), &data, &length,
                                  NULL));
      CHECK (g_file_set_contents (clip, data, length, NULL));
      g_free (data);
      g_free (clip);
      mc_panel_reload (panel (0));
      wait_ms (300);
      mc_panel_select_name (panel (0), "clip.webm");
      CHECK (wait_for (preview_named, "media-player") != NULL);
      CHECK (preview_named ("media-play") != NULL);
      CHECK (wait_for (preview_label, " / 0:02") != NULL);   /* its length */
      take_snapshot ("6d-preview-media.png");
      mc_panel_select_name (panel (0), "alfa.txt");          /* and away */
      wait_ms (400);
      CHECK (preview_named ("media-player") == NULL);
    }
  else
    CHECK (g_getenv ("MC_EXPECT_MEDIA") == NULL);
  /* The slow one was stopped: nothing half drawn is left. */
  wait_ms (300);
  count_kept (&whole, &parts);
  CHECK (parts == 0);
}

static void
test_preview_box (void)
{
  GtkWidget *pane, *frame, *image;
  GdkPixbuf *pixbuf;
  gchar     *uri;

  CHECK (has_accel ("app.preview-box", "<Shift>F9"));
  CHECK (!settings_get ()->preview_box);
  CHECK (preview_box_pane () == NULL);
  mc_panel_grab_focus (panel (1));
  mc_panel_select_name (panel (1), "alfa.txt");
  press_shift_f9 (TRUE);
  wait_ms (250);
  CHECK (settings_get ()->preview_box);
  check_box_text ("alfa\n", 1);
  pane = preview_box_pane ();
  if (pane == NULL)
    return;
  frame = gtk_widget_get_ancestor (pane, GTK_TYPE_FRAME);
  /* Never dragged: two fifths of the space the panels and the box share. */
  check_box_height (frame, gtk_widget_get_allocated_height (
                               gtk_widget_get_parent (frame)) * 2 / 5);

  mc_panel_select_name (panel (1), "foto.png");
  wait_ms (250);
  image = find_widget (pane, is_type, GSIZE_TO_POINTER (GTK_TYPE_IMAGE));
  pixbuf = image != NULL && gtk_image_get_storage_type (GTK_IMAGE (image)) ==
                              GTK_IMAGE_PIXBUF
               ? gtk_image_get_pixbuf (GTK_IMAGE (image)) : NULL;
  CHECK (pixbuf != NULL && gdk_pixbuf_get_width (pixbuf) == 120 &&
         gdk_pixbuf_get_height (pixbuf) == 80);
  CHECK (gtk_widget_get_mapped (list_of (0)));
  CHECK (gtk_widget_get_mapped (list_of (1)));
  CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) == list_of (1));
  /* the box's header names the file under the cursor */
  {
    GtkWidget *name = find_widget (frame, is_named, "preview-name");

    CHECK (name != NULL &&
           g_strcmp0 (gtk_label_get_text (GTK_LABEL (name)), "foto.png") == 0);
  }
  take_snapshot ("8-preview-box.png");

  /* Changing the active panel replaces a pending preview from the other. */
  uri = uri_of ("destra/documenti");
  mc_panel_set_location (panel (0), uri);
  g_free (uri);
  mc_panel_select_name (panel (0), "dentro.txt");
  mc_panel_select_name (panel (1), "beta.txt");
  press_key (1, GDK_KEY_Tab);
  wait_ms (250);
  check_box_text ("dentro\n", 0);
  mc_panel_select_name (panel (1), "alfa.txt");
  wait_ms (250);
  check_box_text ("dentro\n", 0); /* an inactive cursor cannot replace it */
  press_key (0, GDK_KEY_Tab);
  wait_ms (250);
  check_box_text ("alfa\n", 1);
  test_preview_box_resize (frame);

  if (has_plugin_named ("pdf-preview"))
    {
      mc_panel_select_name (panel (1), "doc.pdf");
      wait_ms (250);
      CHECK (find_widget (preview_box_pane (), is_label_containing,
                          "1 page") != NULL);
      CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) == list_of (1));
    }
  press_shift_f9 (FALSE);
  wait_ms (250);
  CHECK (preview_box_pane () == NULL);
  CHECK (gtk_widget_get_mapped (list_of (0)));
  CHECK (gtk_widget_get_mapped (list_of (1)));

  /* Not on the toolbar, where the preview has one button (the one at the
   * side): from the View menu, on, then off, the same as Shift+F9. */
  CHECK (find_widget (window (), is_tool_button_for, "app.preview-box") == NULL);
  CHECK (find_widget (window (), is_tool_button_for, "app.preview") != NULL);
  g_action_group_change_action_state (G_ACTION_GROUP (app), "preview-box",
                                      g_variant_new_boolean (TRUE));
  wait_ms (250);
  CHECK (settings_get ()->preview_box);
  CHECK (preview_box_pane () != NULL);
  g_action_group_change_action_state (G_ACTION_GROUP (app), "preview-box",
                                      g_variant_new_boolean (FALSE));
  wait_ms (250);
  CHECK (!settings_get ()->preview_box);
  CHECK (preview_box_pane () == NULL);
  uri = uri_of ("sinistra");
  mc_panel_set_location (panel (0), uri);
  g_free (uri);
}

static gboolean
is_named (GtkWidget *widget, gconstpointer name)
{
  return g_strcmp0 (gtk_widget_get_name (widget), name) == 0;
}

/* Is a name in the bar of the function keys written with an ellipsis? */
static gboolean
any_word_cut (GtkWidget *bar)
{
  GList   *buttons = gtk_container_get_children (GTK_CONTAINER (bar));
  GList   *l;
  gboolean cut = FALSE;

  for (l = buttons; l != NULL; l = l->next)
    cut |= pango_layout_is_ellipsized (gtk_label_get_layout (
        g_object_get_data (l->data, "mc-word")));
  g_list_free (buttons);
  return cut;
}

static GtkWidget *
activity_strip (void)
{
  return find_widget (window (), is_named, "activity-log");
}

static gboolean
has_mapped_widget (GtkWidget *widget, gconstpointer unused)
{
  return gtk_widget_get_mapped (widget);
}

static void
set_activity (gboolean on)
{
  g_action_group_change_action_state (G_ACTION_GROUP (app), "activity-log",
                                      g_variant_new_boolean (on));
}

static void
check_activity_order (void)
{
  gchar *text = text_in_widget (activity_strip ());
  const gchar *copied = text != NULL ? strstr (text, "Copied ") : NULL;
  const gchar *deleted = text != NULL ? strstr (text, "to the wastebasket")
                                      : NULL;

  CHECK (copied != NULL && deleted != NULL && copied < deleted);
  CHECK (text != NULL && strstr (text, "skipped") != NULL);
  g_free (text);
}

static void
check_activity_contains (const gchar *message)
{
  gchar *text = text_in_widget (activity_strip ());

  CHECK (text != NULL && strstr (text, message) != NULL);
  g_free (text);
}

static void
test_look_and_activity (void)
{
  GtkWidget *strip = activity_strip ();
  GtkWidget *button = find_widget (strip, is_button_labelled, "Activity Log");
  GtkWidget *revealer = find_widget (strip, is_type,
                                     GSIZE_TO_POINTER (GTK_TYPE_REVEALER));
  GtkWidget *latest = find_widget (strip, is_named, "activity-latest");
  gint panel_height;
  guint i;

  CHECK (button != NULL && revealer != NULL);
  if (button == NULL || revealer == NULL)
    return;
  check_activity_order ();
  check_activity_contains ("Error — Cannot rename");

  /* Successful synchronous operations and their actual failure path. */
  mc_panel_grab_focus (panel (1));
  to_type = "activity-folder";
  g_timeout_add (100, answer_typing, NULL);
  win_action ("make-directory");
  CHECK (exists ("destra/activity-folder"));
  check_activity_contains ("Created folder “activity-folder”");
  to_type = "activity-renamed";
  g_timeout_add (100, answer_typing, NULL);
  win_action ("rename");
  CHECK (exists ("destra/activity-renamed"));
  check_activity_contains ("Renamed ");
  g_timeout_add (100, answer_typing, NULL);
  win_action ("make-directory");
  check_activity_contains ("Error — Cannot create the folder");
  to_type = "activity-note.txt";
  g_timeout_add (100, answer_typing, NULL);
  win_action ("new-file");
  CHECK (exists ("destra/activity-note.txt"));
  check_activity_contains ("Created file “activity-note.txt”");
  to_type = NULL;
  CHECK (latest != NULL && strstr (gtk_label_get_text (GTK_LABEL (latest)),
                                  "Created file") != NULL);
  wait_ms (6100);
  CHECK (g_strcmp0 (gtk_label_get_text (GTK_LABEL (latest)), "") == 0);
  check_activity_contains ("Created file “activity-note.txt”");

  /* A worker refusal must be recorded only after the operation stops. */
  mc_panel_select_name (panel (1), "documenti");
  to_type = path_of ("destra/documenti/inside");
  g_timeout_add (100, answer_typing, NULL);
  answer_later (500, GTK_RESPONSE_CLOSE);
  win_action ("copy");
  wait_ms (800);
  CHECK (!mc_window_is_busy (window ()));
  CHECK (!exists ("destra/documenti/inside"));
  check_activity_contains ("Error — Copying");
  g_clear_pointer (&to_type, g_free);

  /* OFF hides every descendant, even after an unrelated show_all(). */
  set_activity (FALSE);
  gtk_widget_show_all (gtk_bin_get_child (GTK_BIN (window ())));
  wait_ms (250);
  CHECK (find_widget (strip, has_mapped_widget, NULL) == NULL);
  panel_height = gtk_widget_get_allocated_height (list_of (1));
  set_activity (TRUE);
  wait_ms (250);
  CHECK (gtk_widget_get_mapped (button));
  CHECK (!gtk_revealer_get_reveal_child (GTK_REVEALER (revealer)));
  CHECK (gtk_widget_get_allocated_height (list_of (1)) < panel_height);
  check_activity_order ();
  gtk_button_clicked (GTK_BUTTON (button));
  wait_ms (250);
  CHECK (gtk_revealer_get_child_revealed (GTK_REVEALER (revealer)));
  CHECK (gtk_widget_get_mapped (find_widget (strip, is_type,
                           GSIZE_TO_POINTER (GTK_TYPE_TEXT_VIEW))));
  gtk_button_clicked (GTK_BUTTON (button));
  wait_ms (250);
  CHECK (!gtk_revealer_get_child_revealed (GTK_REVEALER (revealer)));
  set_activity (FALSE);

  /* The same relief in both themes and with either icon choice. */
  gtk_info_bar_response (
      GTK_INFO_BAR (find_widget (window (), is_type,
                                 GSIZE_TO_POINTER (GTK_TYPE_INFO_BAR))),
      GTK_RESPONSE_CLOSE);
  {
    gchar *uri = uri_of ("destra/documenti");

    mc_panel_set_location (panel (0), uri);
    g_free (uri);
  }
  mc_panel_select_name (panel (1), "alfa.txt");
  g_action_group_change_action_state (G_ACTION_GROUP (app), "preview-box",
                                      g_variant_new_boolean (TRUE));
  wait_ms (250);
  {
    GtkWidget *frame = gtk_widget_get_ancestor (preview_box_pane (), GTK_TYPE_FRAME);
    GtkWidget *split = gtk_widget_get_parent (frame);

    gtk_paned_set_position (GTK_PANED (split),
                            gtk_widget_get_allocated_height (split) - 200);
  }
  for (i = 0; i < 2; i++)
    {
      guint icons;

      g_action_group_change_action_state (G_ACTION_GROUP (app), "dark-theme",
                                          g_variant_new_boolean (i == 1));
      for (icons = 0; icons < 2; icons++)
        {
          g_action_group_change_action_state (G_ACTION_GROUP (app),
              "manzolo-icons", g_variant_new_boolean (icons == 1));
          wait_ms (250);
          CHECK (toolbar_icons_found ());
          CHECK (toolbar_seen_in_white ());
          CHECK (list_is_light () == (i == 0));
          if (icons == i)
            take_snapshot (i == 0 ? "20-look-light.png" : "21-look-dark.png");
        }
    }
  CHECK (points_of (0x5b62c9) >= 40);
  for (i = 1; i < mc_n_accents; i++)
    {
      const McAccent *accent = &mc_accents[i];
      gchar          *name = g_strdup_printf ("21b-look-%s.png", accent->id);

      g_action_group_activate_action (G_ACTION_GROUP (app), "colours",
                                      g_variant_new_string (accent->id));
      g_action_group_change_action_state (
          G_ACTION_GROUP (app), "dark-theme",
          g_variant_new_boolean (g_str_equal (accent->id, "sage")));
      wait_ms (250);
      CHECK (points_of (0x5b62c9) == 0);
      if (accent->colour != NULL)
        CHECK (points_of ((guint32) g_ascii_strtoull (accent->colour + 1, NULL,
                                                      16)) >= 40);
      CHECK (g_str_equal (settings_get ()->colours, accent->id));
      take_snapshot (name);
      g_free (name);
    }
  g_action_group_activate_action (G_ACTION_GROUP (app), "colours",
                                  g_variant_new_string ("indigo"));
  wait_ms (250);
  CHECK (points_of (0x5b62c9) >= 40);
  g_action_group_change_action_state (G_ACTION_GROUP (app), "preview-box",
                                      g_variant_new_boolean (FALSE));
  set_activity (TRUE);
  gtk_button_clicked (GTK_BUTTON (button));
  wait_ms (250);
  check_activity_order ();
  take_snapshot ("22-activity-log.png");
}

/* ---- folder sizes, properties, the refresh on coming back -------------- */

/* The text of a column (2: Size) in the row of this name on `side`. */
static gchar *
row_text (gint side, const gchar *name, gint column)
{
  GtkTreeModel *model = gtk_tree_view_get_model (GTK_TREE_VIEW (list_of (side)));
  GtkTreeIter   iter;
  gchar        *text = NULL;

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      {
        gchar *row_name = NULL;

        gtk_tree_model_get (model, &iter, 1, &row_name, -1);
        if (g_strcmp0 (row_name, name) == 0)
          gtk_tree_model_get (model, &iter, column, &text, -1);
        g_free (row_name);
      }
    while (text == NULL && gtk_tree_model_iter_next (model, &iter));
  return text;
}

static gboolean
size_cell_says (gint side, const gchar *name, const gchar *expected)
{
  gchar   *text = row_text (side, name, 2);
  gboolean same = g_strcmp0 (text, expected) == 0;

  g_free (text);
  return same;
}

/* Waits up to 5 s for the Size cell of `name` on the left to say this. */
static gboolean
wait_for_size (const gchar *name, guint64 bytes)
{
  gchar   *expected = g_format_size (bytes);
  gboolean ok = FALSE;
  gint     i;

  for (i = 0; i < 100 && !ok; i++)
    {
      ok = size_cell_says (0, name, expected);
      if (!ok)
        wait_ms (50);
    }
  g_free (expected);
  return ok;
}

/* The Properties window that is open, and the value of one of its rows. */
static GtkWidget *
properties_window (void)
{
  GList     *toplevels = gtk_window_list_toplevels ();
  GtkWidget *found = NULL;
  GList     *l;

  for (l = toplevels; l != NULL; l = l->next)
    if (GTK_IS_DIALOG (l->data) && gtk_widget_get_visible (l->data) &&
        gtk_window_get_title (l->data) != NULL &&
        g_str_has_prefix (gtk_window_get_title (l->data), "Properties of"))
      found = l->data;
  g_list_free (toplevels);
  return found;
}

static const gchar *
property (GtkWidget *dialog, const gchar *key)
{
  gchar     *name = g_strdup_printf ("property-%s", key);
  GtkWidget *label = find_widget (dialog, is_named, name);

  g_free (name);
  return label != NULL ? gtk_label_get_text (GTK_LABEL (label)) : NULL;
}

static gboolean
wait_for_property (GtkWidget *dialog, const gchar *key, const gchar *value)
{
  gint i;

  for (i = 0; i < 100; i++)
    {
      if (g_strcmp0 (property (dialog, key), value) == 0)
        return TRUE;
      wait_ms (50);
    }
  return FALSE;
}

/* What the window gets when the desktop takes the focus away, or gives
 * it back. */
static void
send_focus (GtkWidget *toplevel, gboolean in)
{
  GdkEvent *event = gdk_event_new (GDK_FOCUS_CHANGE);

  event->focus_change.window =
      g_object_ref (gtk_widget_get_window (toplevel));
  event->focus_change.send_event = TRUE;
  event->focus_change.in = in;
  gtk_widget_send_focus_change (toplevel, event);
  gdk_event_free (event);
}

static void
send_window_focus (gboolean in)
{
  send_focus (window (), in);
}

/* A place that answers only when told to: a server that is off, or slow.
 * slow://ok/ lists one file, slow://down/ fails. */
static GMutex   slow_lock;
static GCond    slow_cond;
static gboolean slow_released;

static gboolean
slow_handles (const gchar *uri)
{
  return g_str_has_prefix (uri, "slow://");
}

static GPtrArray *
slow_list (const gchar *uri, GCancellable *cancellable, GError **error)
{
  GPtrArray *entries;
  McEntry   *entry;
  gint64     until = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;

  g_mutex_lock (&slow_lock);
  while (!slow_released && g_get_monotonic_time () < until)
    g_cond_wait_until (&slow_cond, &slow_lock, until);
  g_mutex_unlock (&slow_lock);
  if (g_str_has_prefix (uri, "slow://down"))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_HOST_NOT_FOUND,
                           "No route to host");
      return NULL;
    }
  entries = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  entry = g_new0 (McEntry, 1);
  entry->name = g_strdup ("remote.txt");
  entry->uri = g_strconcat (uri, "remote.txt", NULL);
  entry->size = 6;
  g_ptr_array_add (entries, entry);
  return entries;
}

static McEntry *
slow_stat (const gchar *uri, GCancellable *cancellable, GError **error)
{
  McEntry *entry = g_new0 (McEntry, 1);

  entry->name = g_strdup ("place");
  entry->uri = g_strdup (uri);
  entry->is_dir = TRUE;
  return entry;
}

static gchar *
slow_parent (const gchar *uri)
{
  return NULL;
}

static gchar *
slow_child (const gchar *uri, const gchar *name)
{
  return g_strconcat (uri, name, NULL);
}

static gchar *
slow_display_name (const gchar *uri)
{
  return g_strdup (uri);
}

static const McVfs slow_vfs = {
  .id = "slow", .description = "a place that answers when told",
  .handles = slow_handles, .list = slow_list, .stat = slow_stat,
  .get_parent = slow_parent, .get_child = slow_child,
  .display_name = slow_display_name,
};

static void
slow_release (gboolean release)
{
  g_mutex_lock (&slow_lock);
  slow_released = release;
  g_cond_broadcast (&slow_cond);
  g_mutex_unlock (&slow_lock);
}

/* A new window whose left panel had, last time, a place that answers late
 * or never. Destroyed by the caller. */
static GtkWidget *
window_remembering (const gchar *uri, gint64 *took)
{
  Settings  *s = settings_get ();
  gchar     *saved = s->left;
  GtkWidget *other;
  gint64     start = g_get_monotonic_time ();

  s->left = g_strdup (uri);
  other = mc_window_new (app);
  *took = g_get_monotonic_time () - start;
  g_free (s->left);
  s->left = saved;
  return other;
}

static gboolean
logged (GtkWidget *win, const gchar *text)
{
  gchar   *all = text_in_widget (find_widget (win, is_named, "activity-log"));
  gboolean found = all != NULL && strstr (all, text) != NULL;

  g_free (all);
  return found;
}

static gboolean
panel_says (GtkWidget *win, const gchar *text)
{
  return find_widget (mc_panel_get_widget (mc_window_get_panel (win, 0)),
                      is_label_containing, text) != NULL;
}

/* asks://…, a server that wants a password before it lets one in: of GIO's
 * own places, the least that a panel needs. */
typedef struct { GObject parent; gchar *uri; } AskingFile;
typedef struct { GObjectClass parent; } AskingFileClass;
static void asking_file_iface (GFileIface *iface);
G_DEFINE_TYPE_WITH_CODE (AskingFile, asking_file, G_TYPE_OBJECT,
                         G_IMPLEMENT_INTERFACE (G_TYPE_FILE, asking_file_iface))

static guint asking_answered;   /* 1: answered; 2: let in */

static void asking_file_init (AskingFile *f) { }
static void asking_file_class_init (AskingFileClass *k) { }

static GFile *
asking_new (GVfs *vfs, const char *uri, gpointer data)
{
  AskingFile *f = g_object_new (asking_file_get_type (), NULL);

  f->uri = g_strdup (uri);
  return G_FILE (f);
}

static GFile *asking_dup (GFile *f) { return asking_new (NULL, ((AskingFile *) f)->uri, NULL); }
static guint asking_hash (GFile *f) { return g_str_hash (((AskingFile *) f)->uri); }
static gboolean asking_equal (GFile *a, GFile *b)
{ return g_str_equal (((AskingFile *) a)->uri, ((AskingFile *) b)->uri); }
static gboolean asking_native (GFile *f) { return FALSE; }
static gboolean asking_has_scheme (GFile *f, const char *s) { return g_str_equal (s, "asks"); }
static char *asking_scheme (GFile *f) { return g_strdup ("asks"); }
static char *asking_text (GFile *f) { return g_strdup (((AskingFile *) f)->uri); }
static char *asking_path (GFile *f) { return NULL; }
static GFile *asking_parent (GFile *f) { return NULL; }

static GFileEnumerator *
asking_list (GFile *f, const char *attributes, GFileQueryInfoFlags flags,
             GCancellable *cancellable, GError **error)
{
  g_set_error (error, G_IO_ERROR, asking_answered >= 2
                   ? G_IO_ERROR_PERMISSION_DENIED : G_IO_ERROR_NOT_MOUNTED,
               asking_answered >= 2 ? "Let in, and nothing to see"
                                    : "Not connected");
  return NULL;
}

/* The person takes longer to write the password than a server gets to
 * answer. */
static gboolean
asking_reply (gpointer data)
{
  asking_answered = 1;
  g_mount_operation_reply (data, G_MOUNT_OPERATION_HANDLED);
  return G_SOURCE_REMOVE;
}

static gboolean
asking_let_in (gpointer data)
{
  GTask *task = data;

  if (asking_answered == 1)
    asking_answered = 2;
  if (!g_task_return_error_if_cancelled (task))
    g_task_return_boolean (task, TRUE);
  g_object_unref (task);
  return G_SOURCE_REMOVE;
}

/* The dialog of GTK is not what is tried here. */
static void
asking_no_dialog (GMountOperation *op, gpointer data)
{
  g_signal_stop_emission_by_name (op, "ask-password");
}

static void
asking_mount (GFile *f, GMountMountFlags flags, GMountOperation *op,
              GCancellable *cancellable, GAsyncReadyCallback callback,
              gpointer data)
{
  GTask *task = g_task_new (f, cancellable, callback, data);

  g_signal_connect (op, "ask-password", G_CALLBACK (asking_no_dialog), NULL);
  g_signal_emit_by_name (op, "ask-password", "The password of the server",
                         "me", "", G_ASK_PASSWORD_NEED_PASSWORD);
  g_timeout_add (1200, asking_reply, op);
  g_timeout_add (1300, asking_let_in, task);
}

static gboolean
asking_mounted (GFile *f, GAsyncResult *result, GError **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
asking_file_iface (GFileIface *iface)
{
  iface->dup = asking_dup;
  iface->hash = asking_hash;
  iface->equal = asking_equal;
  iface->is_native = asking_native;
  iface->has_uri_scheme = asking_has_scheme;
  iface->get_uri_scheme = asking_scheme;
  iface->get_basename = asking_text;
  iface->get_path = asking_path;
  iface->get_uri = asking_text;
  iface->get_parse_name = asking_text;
  iface->get_parent = asking_parent;
  iface->enumerate_children = asking_list;
  iface->mount_enclosing_volume = asking_mount;
  iface->mount_enclosing_volume_finish = asking_mounted;
}

/* While a password is written the clock does not run. */
static void
test_password_takes_time (void)
{
  McPanel *p = panel (1);
  gint     k;

  g_vfs_register_uri_scheme (g_vfs_get_default (), "asks", asking_new, NULL,
                             NULL, asking_new, NULL, NULL);
  g_setenv ("MC_TEST_ANSWER_TIMEOUT_MS", "500", TRUE);
  mc_panel_set_location (p, "asks://server/");
  for (k = 0; k < 50 && find_widget (mc_panel_get_widget (p),
                                     is_label_containing,
                                     "Let in, and nothing to see") == NULL; k++)
    wait_ms (100);
  CHECK (asking_answered == 2);
  CHECK (find_widget (mc_panel_get_widget (p), is_label_containing,
                      "Let in, and nothing to see") != NULL);
  g_unsetenv ("MC_TEST_ANSWER_TIMEOUT_MS");
  mc_panel_reload (p);
}

/* The folder of last time does not answer: the window opens at once, at
 * home, and goes there if it answers; if not, it says so and stays. */
static void
test_place_not_answering (void)
{
  gchar     *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  GtkWidget *other;
  gint64     took;
  gint       k;

  mc_vfs_register (&slow_vfs);
  CHECK (mc_panel_location_may_wait ("slow://ok/"));
  CHECK (mc_panel_location_may_wait ("sftp://host/"));
  CHECK (!mc_panel_location_may_wait (home));
  CHECK (!mc_panel_location_may_wait ("archive://file%253A%252F%252F%252Ftmp%252Fa.zip/"));
  CHECK (!mc_panel_location_may_wait ("trash:///"));

  /* It answers, late. */
  slow_release (FALSE);
  other = window_remembering ("slow://ok/", &took);
  CHECK (took < G_TIME_SPAN_SECOND);
  CHECK (g_strcmp0 (mc_panel_get_location (mc_window_get_panel (other, 0)),
                    home) == 0);
  CHECK (panel_says (other, "Connecting"));
  slow_release (TRUE);
  for (k = 0; k < 50 && g_strcmp0 (mc_panel_get_location (
                            mc_window_get_panel (other, 0)), "slow://ok/") != 0; k++)
    wait_ms (100);
  CHECK (g_strcmp0 (mc_panel_get_location (mc_window_get_panel (other, 0)),
                    "slow://ok/") == 0);
  CHECK (!panel_says (other, "Connecting"));
  CHECK (!logged (other, "Could not open"));
  gtk_widget_destroy (other);

  /* It does not answer at all: home, and why, also in the log. */
  other = window_remembering ("slow://down/", &took);
  wait_ms (500);
  CHECK (g_strcmp0 (mc_panel_get_location (mc_window_get_panel (other, 0)),
                    home) == 0);
  CHECK (panel_says (other, "No route to host"));
  CHECK (logged (other, "Could not open slow://down/ (No route to host): the "
                        "panel shows "));
  gtk_widget_destroy (other);

  /* A local folder that is gone: home at once, and the same word. */
  other = window_remembering ("file:///nonexistent-mc-folder/gone", &took);
  CHECK (g_strcmp0 (mc_panel_get_location (mc_window_get_panel (other, 0)),
                    home) == 0);
  CHECK (logged (other, "Could not open file:///nonexistent-mc-folder/gone"));
  gtk_widget_destroy (other);

  /* Gone elsewhere before the answer: the late answer changes nothing. */
  slow_release (FALSE);
  other = window_remembering ("slow://ok/", &took);
  mc_panel_go_up (mc_window_get_panel (other, 0));
  slow_release (TRUE);
  wait_ms (800);
  CHECK (g_strcmp0 (mc_panel_get_location (mc_window_get_panel (other, 0)),
                    "slow://ok/") != 0);
  CHECK (!panel_says (other, "Connecting"));
  gtk_widget_destroy (other);
  wait_ms (200);

  /* It never answers: the clock runs out, the panel says so and stays. */
  slow_release (FALSE);
  g_setenv ("MC_TEST_ANSWER_TIMEOUT_MS", "500", TRUE);
  other = window_remembering ("slow://ok/", &took);
  CHECK (took < G_TIME_SPAN_SECOND);
  wait_ms (1200);
  CHECK (g_strcmp0 (mc_panel_get_location (mc_window_get_panel (other, 0)),
                    home) == 0);
  CHECK (panel_says (other, "No answer in 1 seconds"));
  CHECK (logged (other, "Could not open slow://ok/ (No answer in 1 seconds)"));
  gtk_widget_destroy (other);

  /* Going there from the panel: the window does not wait either. */
  {
    McPanel *p = panel (1);
    gchar   *was = g_strdup (mc_panel_get_location (p));
    gint64   start = g_get_monotonic_time ();

    mc_panel_set_location (p, "slow://ok/");
    CHECK (g_get_monotonic_time () - start < G_TIME_SPAN_SECOND / 2);
    CHECK (g_strcmp0 (mc_panel_get_location (p), was) == 0);
    wait_ms (1200);
    CHECK (g_strcmp0 (mc_panel_get_location (p), was) == 0);
    CHECK (find_widget (mc_panel_get_widget (p), is_label_containing,
                        "No answer in 1 seconds") != NULL);
    g_unsetenv ("MC_TEST_ANSWER_TIMEOUT_MS");
    slow_release (TRUE);
    mc_panel_set_location (p, "slow://ok/");          /* and when it answers */
    for (k = 0; k < 50 && g_strcmp0 (mc_panel_get_location (p), "slow://ok/") != 0; k++)
      wait_ms (100);
    CHECK (g_strcmp0 (mc_panel_get_location (p), "slow://ok/") == 0);
    mc_panel_set_location (p, was);
    CHECK (g_strcmp0 (mc_panel_get_location (p), was) == 0);
    g_free (was);
  }
  wait_ms (200);
  g_free (home);
  test_password_takes_time ();
}

/* Properties, or any other window of the program, and back: that is not
 * coming back from another program, the panels are not read again. From
 * elsewhere they are, also when the other window closed meanwhile. */
static void
test_focus_inside (void)
{
  GtkWidget *other;
  guint      before = mc_window_get_focus_refreshes (window ());

  other = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  gtk_window_set_transient_for (GTK_WINDOW (other), GTK_WINDOW (window ()));
  gtk_widget_show (other);
  wait_ms (200);

  send_window_focus (FALSE);
  send_focus (other, TRUE);
  wait_ms (300);
  send_focus (other, FALSE);
  send_window_focus (TRUE);
  wait_ms (300);
  CHECK (mc_window_get_focus_refreshes (window ()) == before);

  send_window_focus (FALSE);                    /* to another program */
  wait_ms (300);
  send_window_focus (TRUE);
  wait_ms (100);
  CHECK (mc_window_get_focus_refreshes (window ()) == before + 1);

  send_window_focus (FALSE);                    /* Properties, closed, */
  send_focus (other, TRUE);
  wait_ms (300);
  gtk_widget_destroy (other);                   /* then another program */
  wait_ms (300);
  send_window_focus (TRUE);
  wait_ms (100);
  CHECK (mc_window_get_focus_refreshes (window ()) == before + 2);
}

static gchar *
status_text (gint side)
{
  /* "5 bytes / 10 bytes in 1 / 3 files, 0 / 1 folder" */
  GtkWidget *label = find_widget (mc_panel_get_widget (panel (side)),
                                  is_label_containing, " folder");

  return label != NULL ? g_strdup (gtk_label_get_text (GTK_LABEL (label)))
                       : NULL;
}

/* Another folder and back: the panel forgets what it measured. */
static void
forget_measures (void)
{
  gchar *uri = g_strdup (mc_panel_get_location (panel (0)));

  mc_panel_go_up (panel (0));
  mc_panel_set_location (panel (0), uri);
  g_free (uri);
}

/* measure/ holds tree/a (100 bytes), tree/sub/b (50), tree2/c (3) and
 * plain.txt (7). */
/* A widget of the Properties window by its name. */
static GtkWidget *
named (GtkWidget *dialog, const gchar *name)
{
  return dialog != NULL ? find_widget (dialog, is_named, (gpointer) name)
                        : NULL;
}

static const gchar *
label_of (GtkWidget *dialog, const gchar *name)
{
  GtkWidget *label = named (dialog, name);

  return label != NULL ? gtk_label_get_text (GTK_LABEL (label)) : NULL;
}

static gboolean
wait_for_label (GtkWidget *dialog, const gchar *name, const gchar *value)
{
  gint i;

  for (i = 0; i < 100; i++)
    {
      if (g_strcmp0 (label_of (dialog, name), value) == 0)
        return TRUE;
      wait_ms (50);
    }
  g_printerr ("%s: \"%s\", expected \"%s\"\n", name,
              label_of (dialog, name), value);
  return FALSE;
}

/* Whether this program holds the file open: its descriptors, in /proc. */
static gboolean
file_is_open (const gchar *path)
{
  GDir        *fds = g_dir_open ("/proc/self/fd", 0, NULL);
  const gchar *fd;
  gboolean     open = FALSE;

  if (fds == NULL)
    return FALSE;
  while (!open && (fd = g_dir_read_name (fds)) != NULL)
    {
      gchar *link = g_build_filename ("/proc/self/fd", fd, NULL);
      gchar *target = g_file_read_link (link, NULL);

      open = g_strcmp0 (target, path) == 0;
      g_free (target);
      g_free (link);
    }
  g_dir_close (fds);
  return open;
}

/* Checksums in Properties: asked for, the values coreutils gives,
 * copied, compared with what is pasted; none for a folder. */
static void
test_checksums (void)
{
  static const gchar *const known[][2] = {
    { "checksum-md5", "900150983cd24fb0d6963f7d28e17f72" },
    { "checksum-sha-1", "a9993e364706816aba3e25717850c26c9cd0d89d" },
    { "checksum-sha-256", "ba7816bf8f01cfea414140de5dae2223"
                          "b00361a396177a9cb410ff61f20015ad" },
    { "checksum-sha-512", "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea2"
                          "0a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd"
                          "454d4423643ce80e2a9ac94fa54ca49f" },
  };
  gchar     *uri = uri_of ("sums");
  gchar     *path, *upper, *copied;
  GtkWidget *dialog, *calculate, *compare;
  gint       least = 0, natural = 0;
  gsize      i;

  g_mkdir_with_parents (path_of ("sums/folder"), 0755);
  write_file ("sums/abc.txt", "abc");
  /* 256 MB of nothing, taking no room: seconds of reading. */
  path = path_of ("sums/big.bin");
  {
    FILE *f = fopen (path, "wb");

    CHECK (f != NULL && ftruncate (fileno (f), 256 * 1024 * 1024) == 0);
    if (f != NULL)
      fclose (f);
  }
  mc_panel_set_location (panel (0), uri);
  mc_panel_grab_focus (panel (0));

  /* A folder: nothing to read. */
  mc_panel_select_name (panel (0), "folder");
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "properties",
                                  NULL);
  dialog = properties_window ();
  CHECK (dialog != NULL && named (dialog, "checksums-calculate") == NULL);
  if (dialog != NULL)
    gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);

  mc_panel_select_name (panel (0), "abc.txt");
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "properties",
                                  NULL);
  dialog = properties_window ();
  calculate = named (dialog, "checksums-calculate");
  compare = named (dialog, "checksums-compare");
  CHECK (calculate != NULL && compare != NULL);
  if (calculate == NULL || compare == NULL)
    {
      if (dialog != NULL)
        gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
      g_free (path);
      g_free (uri);
      return;
    }
  /* On a tab of their own; nothing read until asked. */
  CHECK (!gtk_widget_get_mapped (calculate));
  gtk_notebook_set_current_page (
      GTK_NOTEBOOK (named (dialog, "properties-pages")), -1);
  CHECK (gtk_widget_get_mapped (calculate));
  CHECK (g_strcmp0 (label_of (dialog, "checksum-sha-256"), "") == 0);
  CHECK (!gtk_widget_get_sensitive (named (dialog, "copy-sha-256")));
  gtk_widget_get_preferred_width (dialog, NULL, &natural);
  least = natural;
  gtk_entry_set_text (GTK_ENTRY (compare), known[2][1]);
  CHECK (wait_for_label (dialog, "checksums-verdict",
                         "Calculate the checksums to compare."));

  gtk_button_clicked (GTK_BUTTON (calculate));
  for (i = 0; i < G_N_ELEMENTS (known); i++)
    CHECK (wait_for_label (dialog, known[i][0], known[i][1]));
  CHECK (gtk_widget_get_sensitive (named (dialog, "copy-sha-256")));
  CHECK (!gtk_widget_get_visible (calculate));
  /* As wide as before: nothing jumps when the values arrive. */
  gtk_widget_get_preferred_width (dialog, NULL, &natural);
  CHECK (natural == least);
  CHECK (!gtk_widget_get_visible (named (dialog, "checksums-progress")));
  /* What was pasted before is compared as soon as they are there. */
  CHECK (wait_for_label (dialog, "checksums-verdict",
                         "\u2714 Same file: the SHA-256 matches."));

  /* Copied as they are, with a word to say so. */
  gtk_button_clicked (GTK_BUTTON (named (dialog, "copy-sha-256")));
  copied = gtk_clipboard_wait_for_text (
      gtk_widget_get_clipboard (dialog, GDK_SELECTION_CLIPBOARD));
  CHECK (g_strcmp0 (copied, known[2][1]) == 0);
  g_free (copied);
  CHECK (g_strcmp0 (label_of (dialog, "checksums-status"),
                    "SHA-256 copied.") == 0);
  gtk_button_clicked (GTK_BUTTON (named (dialog, "copy-md5")));
  copied = gtk_clipboard_wait_for_text (
      gtk_widget_get_clipboard (dialog, GDK_SELECTION_CLIPBOARD));
  CHECK (g_strcmp0 (copied, known[0][1]) == 0);
  g_free (copied);

  /* Pasted in capitals, or as sha512sum writes a line: still the same. */
  upper = g_ascii_strup (known[1][1], -1);
  gtk_entry_set_text (GTK_ENTRY (compare), upper);
  CHECK (g_strcmp0 (label_of (dialog, "checksums-verdict"),
                    "\u2714 Same file: the SHA-1 matches.") == 0);
  g_free (upper);
  upper = g_strdup_printf ("%s  abc.txt", known[3][1]);
  gtk_entry_set_text (GTK_ENTRY (compare), upper);
  CHECK (g_strcmp0 (label_of (dialog, "checksums-verdict"),
                    "\u2714 Same file: the SHA-512 matches.") == 0);
  upper[0] = upper[0] == 'd' ? 'e' : 'd';
  gtk_entry_set_text (GTK_ENTRY (compare), upper);
  CHECK (g_str_has_prefix (label_of (dialog, "checksums-verdict"),
                           "\u2716 Matches none"));
  g_free (upper);
  gtk_entry_set_text (GTK_ENTRY (compare), "");
  CHECK (g_strcmp0 (label_of (dialog, "checksums-verdict"), "") == 0);

  /* SHA-512 on two lines at most, the window not taller than a screen. */
  gtk_widget_get_preferred_height (dialog, &least, &natural);
  if (natural >= 700)
    g_printerr ("Properties with checksums: %d pixels tall\n", natural);
  CHECK (natural < 700);
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);

  /* A big file, the window closed while it is read: nothing breaks
   * (fatal criticals), and the reading stops: the file is let go at once,
   * not after the seconds the whole of it would take. */
  mc_panel_select_name (panel (0), "big.bin");
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "properties",
                                  NULL);
  dialog = properties_window ();
  calculate = named (dialog, "checksums-calculate");
  CHECK (calculate != NULL);
  if (calculate != NULL)
    {
      gtk_button_clicked (GTK_BUTTON (calculate));
      CHECK (gtk_widget_get_visible (named (dialog, "checksums-progress")));
      CHECK (!gtk_widget_get_sensitive (calculate));
      wait_ms (100);
      CHECK (file_is_open (path));
      gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
      wait_ms (300);
      CHECK (!file_is_open (path));
    }
  g_free (path);
  g_free (uri);
}

static void
test_folder_tools (void)
{
  gchar       *uri = uri_of ("measure");
  gchar       *path, *expected, *status;
  GtkWidget   *dialog;
  struct stat  st;

  g_mkdir_with_parents (path_of ("measure/tree/sub"), 0755);
  g_mkdir_with_parents (path_of ("measure/tree2"), 0755);
  write_file ("measure/tree/a", "0123456789012345678901234567890123456789"
                                "0123456789012345678901234567890123456789"
                                "01234567890123456789");
  write_file ("measure/tree/sub/b",
              "01234567890123456789012345678901234567890123456789");
  write_file ("measure/tree2/c", "abc");
  write_file ("measure/plain.txt", "content");
  mc_panel_set_location (panel (0), uri);
  mc_panel_grab_focus (panel (0));

  /* Ctrl+Space's action on the folder under the cursor: "…", then the
   * size; nothing in the column before. */
  mc_panel_select_name (panel (0), "tree");
  CHECK (has_accel ("win.folder-size", "<Primary>space"));
  CHECK (size_cell_says (0, "tree", "<DIR>"));
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "folder-size",
                                  NULL);
  CHECK (wait_for_size ("tree", 150));
  CHECK (size_cell_says (0, "tree2", "<DIR>"));

  /* Ctrl+R keeps what was measured; the marked total counts it. */
  mc_panel_reload (panel (0));
  CHECK (wait_for_size ("tree", 150));
  mc_panel_select_all (panel (0));
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "folder-size",
                                  NULL);
  CHECK (wait_for_size ("tree2", 3));
  CHECK (wait_for_size ("tree", 150));
  status = status_text (0);
  CHECK (g_strcmp0 (status, "160 bytes / 160 bytes in 1 / 1 file, 2 / 2 folders") == 0);
  if (g_strcmp0 (status, "160 bytes / 160 bytes in 1 / 1 file, 2 / 2 folders") != 0)
    g_printerr ("status: %s\n", status);
  g_free (status);

  /* Marks win over the cursor: only the marked folder is measured, not
   * the one under the cursor. */
  forget_measures ();
  mc_panel_select_name (panel (0), "tree2");
  press_key (0, GDK_KEY_Insert);
  mc_panel_select_name (panel (0), "tree");
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "folder-size",
                                  NULL);
  CHECK (wait_for_size ("tree2", 3));
  wait_ms (300);
  CHECK (size_cell_says (0, "tree", "<DIR>"));

  /* On a file, with nothing marked: it says there is nothing to do. */
  mc_panel_reload (panel (0));
  mc_panel_select_name (panel (0), "plain.txt");
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "folder-size",
                                  NULL);
  CHECK (notice_says ("No folder to measure"));

  /* Properties of a file: its exact size, its times, its permissions. */
  CHECK (has_accel ("win.properties", "<Alt>Return"));
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "properties",
                                  NULL);
  dialog = properties_window ();
  CHECK (dialog != NULL);
  path = path_of ("measure/plain.txt");
  CHECK (g_stat (path, &st) == 0);
  g_free (path);
  if (dialog != NULL)
    {
      GDateTime *when = g_date_time_new_from_unix_local (st.st_mtime);
      gchar     *mtime = g_date_time_format (when, "%Y-%m-%d %H:%M:%S");
      gchar      letters[10];
      gchar     *mode;
      gint       b;

      for (b = 0; b < 9; b++)
        letters[b] = (st.st_mode & (1u << (8 - b))) ? "rwxrwxrwx"[b] : '-';
      letters[9] = '\0';
      mode = g_strdup_printf ("%s (%03o)", letters, st.st_mode & 07777);

      CHECK (g_str_equal (gtk_window_get_title (GTK_WINDOW (dialog)),
                          "Properties of “plain.txt”"));
      CHECK (g_strcmp0 (property (dialog, "name"), "plain.txt") == 0);
      CHECK (g_strcmp0 (property (dialog, "size"), "7 bytes") == 0);
      CHECK (g_strcmp0 (property (dialog, "modified"), mtime) == 0);
      CHECK (g_strcmp0 (property (dialog, "permissions"), mode) == 0);
      CHECK (g_strcmp0 (property (dialog, "owner"), g_get_user_name ()) == 0);
      /* A window of a sensible size: wrapped values once made it 2000
       * pixels tall. */
      {
        gint least, natural;

        gtk_widget_get_preferred_height (dialog, &least, &natural);
        CHECK (natural < 700);
        if (natural >= 700)
          g_printerr ("properties: %d pixels tall\n", natural);
      }
      gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
      g_date_time_unref (when);
      g_free (mtime);
      g_free (mode);
    }
  CHECK (properties_window () == NULL);

  /* Of a folder not measured: counted in the window. Of one measured:
   * what the panel found, at once. */
  mc_panel_select_name (panel (0), "tree2");
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "properties",
                                  NULL);
  dialog = properties_window ();
  CHECK (dialog != NULL && g_strcmp0 (property (dialog, "kind"),
                                      "Folder") == 0);
  expected = g_strdup ("3 bytes — 1 file, 0 folders");
  CHECK (dialog != NULL && wait_for_property (dialog, "size", expected));
  g_free (expected);
  if (dialog != NULL)
    gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
  mc_panel_select_name (panel (0), "tree");
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "folder-size",
                                  NULL);
  CHECK (wait_for_size ("tree", 150));
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "properties",
                                  NULL);
  dialog = properties_window ();
  CHECK (dialog != NULL &&
         g_strcmp0 (property (dialog, "size"),
                    "150 bytes — 2 files, 1 folder") == 0);
  if (dialog != NULL)
    gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);

  /* Closed while still counting: nothing breaks (fatal criticals). */
  mc_panel_select_name (panel (0), "tree2");
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "properties",
                                  NULL);
  dialog = properties_window ();
  if (dialog != NULL)
    gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
  wait_ms (300);

  /* On "..": the folder shown. */
  mc_panel_reload (panel (0));
  {
    GtkTreeView *view = GTK_TREE_VIEW (list_of (0));
    GtkTreePath *first = gtk_tree_path_new_first ();

    gtk_tree_view_set_cursor (view, first, NULL, FALSE);
    gtk_tree_path_free (first);
  }
  CHECK (mc_panel_get_cursor_entry (panel (0)) == NULL);
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "properties",
                                  NULL);
  dialog = properties_window ();
  CHECK (dialog != NULL &&
         g_str_equal (gtk_window_get_title (GTK_WINDOW (dialog)),
                      "Properties of “measure”"));
  CHECK (dialog != NULL &&
         wait_for_property (dialog, "size", "160 bytes — 4 files, 3 folders"));
  if (dialog != NULL)
    gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);

  /* Another folder forgets the sizes of this one. */
  mc_panel_select_name (panel (0), "tree");
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "folder-size",
                                  NULL);
  CHECK (wait_for_size ("tree", 150));
  mc_panel_go_up (panel (0));
  mc_panel_set_location (panel (0), uri);
  CHECK (size_cell_says (0, "tree", "<DIR>"));

  /* Back to the window after another program changed the folder: the
   * new file shows, the mark and the cursor stay where they were. */
  mc_panel_select_name (panel (0), "plain.txt");
  press_key (0, GDK_KEY_Insert);
  mc_panel_select_name (panel (0), "plain.txt");
  CHECK (!mc_panel_refresh (panel (0)));      /* nothing changed */
  write_file ("measure/new.txt", "new");
  send_window_focus (FALSE);
  send_window_focus (TRUE);
  wait_ms (100);
  {
    gchar *size = row_text (0, "new.txt", 2);

    CHECK (g_strcmp0 (size, "3 bytes") == 0);
    g_free (size);
  }
  status = status_text (0);
  CHECK (g_strcmp0 (status, "7 bytes / 10 bytes in 1 / 2 files, 0 / 2 folders") == 0);
  if (g_strcmp0 (status, "7 bytes / 10 bytes in 1 / 2 files, 0 / 2 folders") != 0)
    g_printerr ("status: %s\n", status);
  g_free (status);
  CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
         g_str_equal (mc_panel_get_cursor_entry (panel (0))->name,
                      "plain.txt"));

  test_focus_inside ();
  test_place_not_answering ();

  /* A long folder: where it was scrolled to stays. */
  {
    GtkAdjustment *scroll;
    gdouble        before;
    gint           k;
    gchar         *many = uri_of ("many");

    g_mkdir_with_parents (path_of ("many"), 0755);
    for (k = 0; k < 200; k++)
      {
        gchar *name = g_strdup_printf ("many/f%03d", k);

        write_file (name, "x");
        g_free (name);
      }
    mc_panel_set_location (panel (0), many);
    mc_panel_select_name (panel (0), "f150");
    wait_ms (200);
    /* The cursor's row at the top: a refresh that only kept the cursor in
     * sight would bring it to the bottom. */
    {
      GtkTreePath *at = NULL;

      gtk_tree_view_get_cursor (GTK_TREE_VIEW (list_of (0)), &at, NULL);
      gtk_tree_view_scroll_to_cell (GTK_TREE_VIEW (list_of (0)), at, NULL,
                                    TRUE, 0.0, 0.0);
      gtk_tree_path_free (at);
    }
    wait_ms (200);
    scroll = gtk_scrollable_get_vadjustment (
        GTK_SCROLLABLE (list_of (0)));
    before = gtk_adjustment_get_value (scroll);
    CHECK (before > 0);
    write_file ("many/zzz", "z");
    CHECK (mc_panel_refresh (panel (0)));
    wait_ms (200);
    CHECK (gtk_adjustment_get_value (scroll) == before);
    if (gtk_adjustment_get_value (scroll) != before)
      g_printerr ("scroll %f -> %f\n", before,
                  gtk_adjustment_get_value (scroll));
    CHECK (g_str_equal (mc_panel_get_cursor_entry (panel (0))->name, "f150"));
    g_free (many);
  }

  /* Files whose name says nothing (as .profile, fstab, LICENSE): text if
   * their first bytes are, Latin-1 included; the card if they are not. */
  {
    gchar *sniff = uri_of ("sniff");
    gchar *path;
    gint   k;

    g_mkdir_with_parents (path_of ("sniff"), 0755);
    write_file ("sniff/settings", "export PATH=$HOME/bin:$PATH\n");
    path = path_of ("sniff/latin");
    CHECK (g_file_set_contents (path, "caff\xe8 forte\n", -1, NULL));
    g_free (path);
    path = path_of ("sniff/blob");
    CHECK (g_file_set_contents (path, "ELF\0\1\2\3", 7, NULL));
    g_free (path);
    mc_panel_set_location (panel (0), sniff);
    mc_panel_grab_focus (panel (0));
    set_preview (TRUE);
    mc_panel_select_name (panel (0), "settings");
    for (k = 0, path = NULL; k < 60; k++)
      {
        g_free (path);
        wait_ms (50);
        path = preview_text (1);
        if (g_strcmp0 (path, "export PATH=$HOME/bin:$PATH\n") == 0)
          break;
      }
    CHECK (g_strcmp0 (path, "export PATH=$HOME/bin:$PATH\n") == 0);
    g_free (path);
    mc_panel_select_name (panel (0), "latin");
    for (k = 0, path = NULL; k < 60; k++)
      {
        g_free (path);
        wait_ms (50);
        path = preview_text (1);
        if (path != NULL && g_str_has_prefix (path, "caff"))
          break;
      }
    CHECK (path != NULL && g_str_has_suffix (path, " forte\n"));
    g_free (path);
    mc_panel_select_name (panel (0), "blob");
    wait_ms (400);
    path = preview_text (1);
    CHECK (path == NULL);
    g_free (path);
    set_preview (FALSE);
    g_free (sniff);
  }
  g_free (uri);
}

/* A picture larger than its pane is made to fit, and leaves the window free
 * to shrink; round it the lines of a panel say what it is. */
static void
check_preview_fits (void)
{
  gchar     *path = path_of ("wide");
  gchar     *uri = uri_of ("wide");
  GdkPixbuf *wide = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 2400, 900);
  GtkWidget *side, *image;
  gint       least;

  g_mkdir (path, 0755);
  g_free (path);
  path = path_of ("wide/panorama.png");
  gdk_pixbuf_fill (wide, 0x3c4fa0ff);
  CHECK (gdk_pixbuf_save (wide, path, "png", NULL, NULL));
  g_object_unref (wide);
  mc_panel_set_location (panel (0), uri);
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "panorama.png");
  g_action_group_change_action_state (G_ACTION_GROUP (app), "preview",
                                      g_variant_new_boolean (TRUE));
  wait_ms (900);
  image = preview_image (NULL);
  CHECK (image != NULL
         && gdk_pixbuf_get_width (gtk_image_get_pixbuf (GTK_IMAGE (image)))
                > 300);
  side = gtk_widget_get_parent (preview_pane (1));
  gtk_widget_get_preferred_width (side, &least, NULL);
  CHECK (least < 200);
  CHECK (find_widget (side, is_label_containing, "panorama.png") != NULL);
  CHECK (find_widget (side, is_label_containing, "Preview — ") != NULL);
  take_snapshot ("30-preview-panel.png");
  g_action_group_change_action_state (G_ACTION_GROUP (app), "preview",
                                      g_variant_new_boolean (FALSE));
  wait_ms (200);
  g_free (path);
  g_free (uri);
}

static void
press_in (GtkWidget *widget, guint keyval)
{
  GdkEvent     *event = gdk_event_new (GDK_KEY_PRESS);
  gboolean      handled = FALSE;
  GdkKeymapKey *keys = NULL;
  gint          n = 0;

  event->key.window = g_object_ref (gtk_widget_get_window (widget));
  event->key.send_event = TRUE;
  event->key.keyval = keyval;
  /* The shortcuts of the window are looked up by the key, not its value. */
  if (gdk_keymap_get_entries_for_keyval (
          gdk_keymap_get_for_display (gdk_display_get_default ()), keyval,
          &keys, &n) && n > 0)
    event->key.hardware_keycode = keys[0].keycode;
  g_free (keys);
  gdk_event_set_device (event, gdk_seat_get_keyboard (
      gdk_display_get_default_seat (gdk_display_get_default ())));
  g_signal_emit_by_name (widget, "key-press-event", event, &handled);
  gdk_event_free (event);
}

/* Is `side` drawn as the panel the keys act on? */
static gboolean
looks_active (gint side)
{
  return gtk_style_context_has_class (
      gtk_widget_get_style_context (mc_panel_get_widget (panel (side))),
      "mc-active");
}

/* The name of the place of the column the keyboard is on, or NULL. */
static const gchar *
place_with_keyboard (void)
{
  GtkWidget *focus = gtk_window_get_focus (GTK_WINDOW (window ()));

  return focus != NULL ? g_object_get_data (G_OBJECT (focus), "mc-place") : NULL;
}

/* A key that opens a menu. Broadway, with no browser looking, has no room to
 * measure it in, and GTK complains: only there, and only GTK, may it. */
static void
menu_key (guint keyval)
{
  GLogLevelFlags was = g_log_set_always_fatal (G_LOG_FATAL_MASK);

  g_log_set_fatal_mask ("GLib-GObject",
                        G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
  press_in (window (), keyval);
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

/* Ctrl+Z on the widget that has the focus, as the window hands it on. */
static void
press_undo (void)
{
  GtkWidget *focus = gtk_window_get_focus (GTK_WINDOW (window ()));
  GdkEvent  *event = gdk_event_new (GDK_KEY_PRESS);
  gboolean   handled;

  event->key.window = g_object_ref (gtk_widget_get_window (window ()));
  event->key.send_event = TRUE;
  event->key.keyval = GDK_KEY_z;
  event->key.state = GDK_CONTROL_MASK;
  gdk_event_set_device (event, gdk_seat_get_keyboard (
      gdk_display_get_default_seat (gdk_display_get_default ())));
  CHECK (focus != NULL);
  g_signal_emit_by_name (focus, "key-press-event", event, &handled);
  gdk_event_free (event);
}

static gboolean
cancel_if_asked (gpointer asked)
{
  GtkWidget *dialog = open_dialog ();

  *(gboolean *) asked = dialog != NULL || open_sheet () != NULL;
  if (open_sheet () != NULL)
    mc_sheet_respond (open_sheet (), GTK_RESPONSE_CANCEL);
  if (dialog != NULL)
    gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
  return G_SOURCE_REMOVE;
}

/* Whether F8 asks to delete; the answer is no. */
static gboolean
f8_asks (void)
{
  gboolean asked = FALSE;

  g_timeout_add (300, cancel_if_asked, &asked);
  press_in (window (), GDK_KEY_F8);
  wait_ms (500);
  return asked;
}

static gint
picture_width (void)
{
  GtkWidget *image = preview_image (NULL);

  return image != NULL
             ? gdk_pixbuf_get_width (gtk_image_get_pixbuf (GTK_IMAGE (image)))
             : 0;
}

static gboolean
full_preview_is_on (void)
{
  GVariant *state = g_action_group_get_action_state (
      G_ACTION_GROUP (window ()), "full-preview");
  gboolean  on = g_variant_get_boolean (state);

  g_variant_unref (state);
  return on;
}

/* The preview on the whole screen: opened with nothing shown before, its
 * keys, the files one after the other, and everything back as it was. */
static void
check_full_preview (void)
{
  GtkWidget       *bar = find_descendant (window (), GTK_TYPE_TOOLBAR);
  gchar           *pdf = path_of ("wide/tre.pdf");
  gchar           *text = path_of ("wide/folder");
  cairo_surface_t *surface = cairo_pdf_surface_create (pdf, 400, 560);
  cairo_t         *cr = cairo_create (surface);
  gint             fit, i;

  for (i = 0; i < 3; i++)
    {
      cairo_rectangle (cr, 40, 40, 100 * (i + 1), 200);
      cairo_fill (cr);
      cairo_show_page (cr);
    }
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  g_mkdir (text, 0755);
  g_free (text);
  mc_panel_reload (panel (0));
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "panorama.png");
  CHECK (!settings_get ()->preview && !settings_get ()->preview_box);

  g_action_group_activate_action (G_ACTION_GROUP (window ()), "full-preview",
                                  NULL);
  wait_ms (900);
  CHECK (full_preview_is_on ());
  CHECK (!gtk_widget_get_mapped (bar));
  CHECK (!gtk_widget_get_mapped (list_of (0)));
  CHECK (gtk_widget_get_mapped (preview_pane (1)));
  fit = picture_width ();
  CHECK (fit > 800);            /* as wide as the window, or nearly */
  press_in (window (), GDK_KEY_plus);
  CHECK (picture_width () > fit * 1.2);
  press_in (window (), GDK_KEY_0);
  CHECK (picture_width () == fit);

  /* No key reaches the files out of sight. */
  CHECK (!f8_asks ());
  CHECK (exists ("wide/panorama.png"));

  /* The next file, folders skipped; its pages. */
  CHECK (mc_panel_step_file (panel (0), TRUE));
  CHECK (cursor_is_on (panel (0), "tre.pdf"));
  CHECK (!mc_panel_step_file (panel (0), TRUE));
  wait_ms (700);
  if (has_plugin_named ("pdf-preview"))
    {
      CHECK (preview_label ("Page 1 of 3") != NULL);
      press_in (window (), GDK_KEY_Right);
      press_in (window (), GDK_KEY_Right);
      CHECK (preview_label ("Page 3 of 3") != NULL);
      press_in (window (), GDK_KEY_Right);
      CHECK (preview_label ("Page 3 of 3") != NULL);
      wait_ms (250);
      take_snapshot ("31-full-preview.png");
      press_in (window (), GDK_KEY_Left);
      CHECK (preview_label ("Page 2 of 3") != NULL);
    }
  press_in (window (), GDK_KEY_Escape);
  wait_ms (500);
  CHECK (!full_preview_is_on ());
  CHECK (gtk_widget_get_mapped (bar));
  CHECK (gtk_widget_get_mapped (list_of (0)));
  CHECK (gtk_widget_get_mapped (list_of (1)));
  CHECK (gtk_widget_has_focus (list_of (0)));
  CHECK (!settings_get ()->preview);
  /* With the panels in sight the same key asks to delete. */
  mc_panel_select_name (panel (0), "panorama.png");
  CHECK (f8_asks ());
  CHECK (exists ("wide/panorama.png"));
  mc_panel_select_name (panel (0), "tre.pdf");

  /* From the side preview it goes back to it, on the same page; from the box
   * below, to the box. */
  set_preview (TRUE);
  wait_ms (600);
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "full-preview",
                                  NULL);
  wait_ms (500);
  if (has_plugin_named ("pdf-preview"))
    {
      press_in (window (), GDK_KEY_Page_Down);
      press_in (window (), GDK_KEY_Escape);
      wait_ms (500);
      CHECK (preview_label ("Page 2 of 3") != NULL);
      /* Nor does anything that looks at the preview again turn it back. */
      mc_window_apply_settings (window ());
      wait_ms (300);
      CHECK (preview_label ("Page 2 of 3") != NULL);
    }
  else
    press_in (window (), GDK_KEY_Escape);
  CHECK (settings_get ()->preview && preview_in_front (1));
  set_preview (FALSE);
  g_action_group_change_action_state (G_ACTION_GROUP (app), "preview-box",
                                      g_variant_new_boolean (TRUE));
  wait_ms (600);
  i = settings_get ()->preview_box_height;
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "full-preview",
                                  NULL);
  wait_ms (500);
  CHECK (!gtk_widget_get_mapped (list_of (0)));
  CHECK (gtk_widget_get_mapped (preview_box_pane ()));
  press_in (window (), GDK_KEY_Escape);
  wait_ms (500);
  CHECK (gtk_widget_get_mapped (list_of (0)));
  CHECK (ABS (settings_get ()->preview_box_height - i) < 4);
  g_action_group_change_action_state (G_ACTION_GROUP (app), "preview-box",
                                      g_variant_new_boolean (FALSE));
  wait_ms (200);
  g_free (pdf);
}

/* ---- the strip with the path --------------------------------------------- */

static GtkWidget *
strip_of (gint side, GType type)
{
  return find_widget (mc_panel_get_widget (panel (side)), is_type,
                      GSIZE_TO_POINTER (type));
}

/* The button of the path of `side` with this text, NULL if not in sight. */
static GtkWidget *
crumb_of (gint side, const gchar *text)
{
  GtkWidget *label = find_widget (mc_panel_get_widget (panel (side)),
                                  is_label_containing, (gpointer) text);
  GtkWidget *button = label != NULL
                          ? gtk_widget_get_ancestor (label, GTK_TYPE_BUTTON)
                          : NULL;

  return button != NULL && gtk_widget_get_mapped (button) ? button : NULL;
}

static gboolean
panel_is_in (gint side, const gchar *relative)
{
  gchar   *uri = uri_of (relative);
  gboolean in = g_strcmp0 (mc_panel_get_location (panel (side)), uri) == 0;

  g_free (uri);
  return in;
}

static void
check_path_strip (void)
{
  static const gchar *const folders[] = {
    "crumbs", "crumbs/Primavera", "crumbs/Primavera/dentro", "crumbs/Primo",
    "crumbs/Altro", "crumbs/Primavera/dentro/una cartella dal nome lungo",
    "crumbs/Primavera/dentro/una cartella dal nome lungo/"
    "e una seconda ancora piu lunga della prima"
  };
  GtkWidget       *entry, *popover, *search;
  GtkTreeModel    *hints;
  gchar           *uri, *path;
  const GPtrArray *recent;
  gsize            i;

  for (i = 0; i < G_N_ELEMENTS (folders); i++)
    {
      path = path_of (folders[i]);
      g_mkdir (path, 0755);
      g_free (path);
    }
  uri = uri_of ("crumbs/Altro");
  mc_panel_set_location (panel (0), uri);
  g_free (uri);
  uri = uri_of ("crumbs/Primavera/dentro");
  mc_panel_set_location (panel (0), uri);
  g_free (uri);
  mc_panel_grab_focus (panel (0));
  wait_ms (300);

  /* A folder of the path is a button, and the cursor lands on the way
   * back down. */
  CHECK (crumb_of (0, "Primavera") != NULL);
  take_snapshot ("26-path-buttons.png");
  if (crumb_of (0, "crumbs") != NULL)
    gtk_button_clicked (GTK_BUTTON (crumb_of (0, "crumbs")));
  wait_ms (200);
  CHECK (panel_is_in (0, "crumbs"));
  CHECK (cursor_is_on (panel (0), "Primavera"));
  CHECK (crumb_of (0, "dentro") == NULL);

  /* No room: the first folders give way to "…", the last one stays. */
  uri = uri_of (folders[6]);
  mc_panel_set_location (panel (0), uri);
  g_free (uri);
  wait_ms (300);
  CHECK (crumb_of (0, "…") != NULL);
  CHECK (crumb_of (0, "e una seconda") != NULL);
  CHECK (crumb_of (0, "crumbs") == NULL);
  take_snapshot ("27-path-long.png");

  /* Typing: hints of the folder and of the recent ones, Tab, Escape. */
  uri = uri_of ("crumbs");
  mc_panel_set_location (panel (0), uri);
  g_free (uri);
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "focus-path",
                                  NULL);
  entry = strip_of (0, GTK_TYPE_ENTRY);
  CHECK (entry != NULL && gtk_widget_get_mapped (entry)
         && gtk_widget_has_focus (entry));
  hints = gtk_entry_completion_get_model (
      gtk_entry_get_completion (GTK_ENTRY (entry)));
  path = path_of ("crumbs/pri");
  gtk_entry_set_text (GTK_ENTRY (entry), path);
  wait_ms (600);
  /* The two folders that start so, then the recent ones. */
  CHECK (gtk_tree_model_iter_n_children (hints, NULL) >= 2);
  for (i = 0; i < 2; i++)
    {
      GtkTreeIter iter;
      gchar      *found = NULL;
      gchar      *expected = uri_of (i == 0 ? "crumbs/Primavera"
                                            : "crumbs/Primo");

      if (gtk_tree_model_iter_nth_child (hints, &iter, NULL, (gint) i))
        gtk_tree_model_get (hints, &iter, 1, &found, -1);
      CHECK (g_strcmp0 (found, expected) == 0);
      g_free (found);
      g_free (expected);
    }
  take_snapshot ("28-path-hints.png");
  /* A hidden folder is proposed only while hidden files are shown. */
  {
    gchar   *hidden = path_of ("crumbs/.nascosta");
    gchar   *all = path_of ("crumbs" G_DIR_SEPARATOR_S);
    gint     with;
    gboolean shown = settings_get ()->show_hidden;

    g_mkdir (hidden, 0755);
    mc_panel_set_show_hidden (panel (0), TRUE);
    mc_panel_focus_path (panel (0));
    gtk_entry_set_text (GTK_ENTRY (entry), all);
    with = gtk_tree_model_iter_n_children (hints, NULL);
    mc_panel_set_show_hidden (panel (0), FALSE);
    mc_panel_focus_path (panel (0));
    gtk_entry_set_text (GTK_ENTRY (entry), all);
    CHECK (gtk_tree_model_iter_n_children (hints, NULL) == with - 1);
    mc_panel_set_show_hidden (panel (0), shown);
    mc_panel_focus_path (panel (0));
    gtk_entry_set_text (GTK_ENTRY (entry), path);
    g_free (hidden);
    g_free (all);
  }
  press_in (entry, GDK_KEY_Tab);
  g_free (path);
  path = path_of ("crumbs/Prim");
  CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (entry)), path) == 0);
  g_free (path);
  path = path_of ("crumbs/primo");
  gtk_entry_set_text (GTK_ENTRY (entry), path);
  g_free (path);
  press_in (entry, GDK_KEY_Tab);
  path = path_of ("crumbs/Primo" G_DIR_SEPARATOR_S);
  CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (entry)), path) == 0);
  g_free (path);
  gtk_entry_set_text (GTK_ENTRY (entry), "primavera/dentro");
  CHECK (gtk_tree_model_iter_n_children (hints, NULL) >= 1);
  gtk_entry_set_text (GTK_ENTRY (entry), "no such folder");
  CHECK (gtk_tree_model_iter_n_children (hints, NULL) == 0);
  press_in (entry, GDK_KEY_Escape);
  wait_ms (200);
  CHECK (panel_is_in (0, "crumbs"));
  CHECK (gtk_widget_has_focus (list_of (0)));
  CHECK (crumb_of (0, "crumbs") != NULL);

  /* The list of the arrow: the latest first, not the folder shown, not one
   * that is gone; letters choose. */
  path = path_of ("crumbs/Primo");
  uri = uri_of ("crumbs/Primo");
  mc_panel_set_location (panel (0), uri);
  g_free (uri);
  uri = uri_of ("crumbs");
  mc_panel_set_location (panel (0), uri);
  g_free (uri);
  recent = mc_recent_list ();
  uri = uri_of ("crumbs/Primo");
  CHECK (g_strcmp0 (g_ptr_array_index (recent, 1), uri) == 0);
  g_free (uri);
  g_rmdir (path);
  g_free (path);
  g_action_group_activate_action (G_ACTION_GROUP (window ()),
                                  "recent-folders", NULL);
  wait_ms (400);
  /* A popover is not among the children of its window: the keyboard is in
   * its search field. */
  search = gtk_window_get_focus (GTK_WINDOW (window ()));
  if (!GTK_IS_SEARCH_ENTRY (search))
    search = NULL;
  CHECK (search != NULL);
  if (search == NULL)
    return;
  popover = gtk_widget_get_ancestor (search, GTK_TYPE_POPOVER);
  CHECK (find_widget (popover, is_label_containing, "crumbs/Altro") != NULL);
  CHECK (find_widget (popover, is_label_containing, "crumbs/Primo") == NULL);
  CHECK (find_widget (popover, is_label_containing, "Home") != NULL);
  take_snapshot ("29-recent-folders.png");
  gtk_entry_set_text (GTK_ENTRY (search), "altro");
  wait_ms (200);
  press_in (search, GDK_KEY_Return);
  wait_ms (400);
  CHECK (panel_is_in (0, "crumbs/Altro"));
  CHECK (gtk_widget_has_focus (list_of (0)));

  /* Browse: the dialog starts from the folder shown, and where it says the
   * panel goes; cancelled, it stays. */
  for (i = 0; i < 2; i++)
    {
      GtkWidget *dialog;

      g_action_group_activate_action (G_ACTION_GROUP (window ()), "browse",
                                      NULL);
      wait_ms (500);
      dialog = open_dialog ();
      CHECK (GTK_IS_FILE_CHOOSER (dialog));
      if (!GTK_IS_FILE_CHOOSER (dialog))
        break;
      path = path_of ("crumbs/Altro");
      uri = gtk_file_chooser_get_current_folder (GTK_FILE_CHOOSER (dialog));
      CHECK (g_strcmp0 (uri, path) == 0);
      g_free (uri);
      g_free (path);
      uri = uri_of ("crumbs/Primavera");
      gtk_file_chooser_set_current_folder_uri (GTK_FILE_CHOOSER (dialog), uri);
      g_free (uri);
      wait_ms (500);
      gtk_dialog_response (GTK_DIALOG (dialog), i == 0 ? GTK_RESPONSE_CANCEL
                                                       : GTK_RESPONSE_ACCEPT);
      wait_ms (400);
      CHECK (panel_is_in (0, i == 0 ? "crumbs/Altro" : "crumbs/Primavera"));
      CHECK (open_dialog () == NULL);
    }

  g_action_group_activate_action (G_ACTION_GROUP (window ()),
                                  "clear-recent-folders", NULL);
  CHECK (mc_recent_list ()->len == 0);
}

/* ---- the question of Compress ------------------------------------------- */

static GtkWidget *
in_open_sheet (const gchar *name)
{
  return open_sheet () != NULL
      ? find_widget (mc_sheet_get_widget (open_sheet ()), is_named, name)
      : NULL;
}

static gboolean
is_radio_saying (GtkWidget *widget, gconstpointer text)
{
  return GTK_IS_RADIO_BUTTON (widget) &&
         g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), text) == 0;
}

/* The question is open: what is done with it, that closes it. */
static gboolean
when_sheet_is_open (gpointer work)
{
  if (open_sheet () == NULL)
    return G_SOURCE_CONTINUE;
  ((void (*) (void)) work) ();
  return G_SOURCE_REMOVE;
}

static void
compress_with (void (*work) (void))
{
  g_timeout_add (30, when_sheet_is_open, (gpointer) work);
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "plugin-action",
                                  g_variant_new_string ("compress.compress"));
}

static void
choose_format (const gchar *name)
{
  GtkWidget *button = find_widget (mc_sheet_get_widget (open_sheet ()),
                                   is_radio_saying, name);

  CHECK (button != NULL);
  if (button != NULL)
    gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (button), TRUE);
}

static void
compress_all (void)
{
  GtkEntry *entry = GTK_ENTRY (in_open_sheet ("compress-name"));

  CHECK (g_strcmp0 (gtk_entry_get_text (entry), "zip-here.zip") == 0);
  choose_format ("tar.gz");
  CHECK (g_strcmp0 (gtk_entry_get_text (entry), "zip-here.tar.gz") == 0);
  mc_sheet_accept (open_sheet ());
}

static void
compress_refused (void)
{
  McSheet  *sheet = open_sheet ();
  GtkEntry *entry = GTK_ENTRY (in_open_sheet ("compress-name"));

  CHECK (g_strcmp0 (gtk_entry_get_text (entry), "one.zip") == 0);
  gtk_entry_set_text (entry, "zip-here.tar.gz");
  mc_sheet_accept (sheet);
  CHECK (open_sheet () == sheet);                /* still asking */
  CHECK (strstr (mc_sheet_get_note (sheet), "already") != NULL);
  gtk_entry_set_text (entry, "sub/x.tar.gz");
  mc_sheet_accept (sheet);
  CHECK (open_sheet () == sheet);
  CHECK (strstr (mc_sheet_get_note (sheet), "without") != NULL);
  mc_sheet_respond (sheet, GTK_RESPONSE_CANCEL);
}

static void
compress_as_it_is (void)
{
  mc_sheet_accept (open_sheet ());
}

static gboolean
next_step (gpointer user_data)
{
  gchar *uri;

  /* A job still running, or a dialog still open: wait for the next turn. */
  if (mc_window_is_busy (window ()) || open_dialog () != NULL
      || open_sheet () != NULL)
    return G_SOURCE_CONTINUE;

  if (pending_snapshot != NULL)
    {
      take_snapshot (pending_snapshot);
      pending_snapshot = NULL;
    }

  switch (++step)
    {
    case 1:     /* the two folders, hidden files not shown */
      /* Broadway gives the keyboard to a window only after a dialog. */
      send_window_focus (TRUE);
      CHECK (!settings_get ()->activity_log);
      CHECK (activity_strip () != NULL);
      CHECK (find_widget (activity_strip (), has_mapped_widget, NULL) == NULL);
      CHECK (preview_box_pane () == NULL);
      CHECK (toolbar_icons_found ());
      /* The desktop's icons; Manzolo is not installed here, so it is not
       * offered, and asking for it changes nothing. */
      {
        gchar *icons = icon_theme_name ();

        CHECK (!app_action_enabled ("manzolo-icons"));
        g_action_group_change_action_state (G_ACTION_GROUP (app),
                                            "manzolo-icons",
                                            g_variant_new_boolean (TRUE));
        CHECK (g_strcmp0 (icon_theme_name (), icons) == 0);
        g_action_group_change_action_state (G_ACTION_GROUP (app),
                                            "manzolo-icons",
                                            g_variant_new_boolean (FALSE));
        g_free (icons);
        desktop_icons = icon_theme_name ();
        /* Installed now: Manzolo becomes a choice, from the next change of
         * look (step 12). */
        fake_icon_theme ("Manzolo");
        fake_icon_theme ("Manzolo-Dark");
      }
      /* Icons no standard theme has come with the program: never the
       * "missing" sign, with or without the Manzolo theme. */
      {
        static const gchar *const own[] = {
          "edit-move", "edit-rename", "view-preview", "view-preview-box",
          "folder-code",
          "folder-games", "folder-cloud", "folder-root", "emblem-favorite"
        };
        guint k;

        for (k = 0; k < G_N_ELEMENTS (own); k++)
          {
            GtkIconInfo *info = gtk_icon_theme_lookup_icon (
                gtk_icon_theme_get_default (), own[k], 24, 0);

            CHECK (info != NULL);
            g_clear_object (&info);
          }
      }
      /* English, GTK's words too; Italian for the programs it starts. */
      {
        gchar **env = mc_app_child_environ ();
        gchar  *keys = gtk_accelerator_get_label (GDK_KEY_F4,
                                                  GDK_SHIFT_MASK);

        CHECK (g_strcmp0 (g_getenv ("LANGUAGE"), "en") == 0);
        CHECK (g_strcmp0 (g_dgettext ("gtk30", "_Cancel"), "_Cancel") == 0);
        CHECK (g_strcmp0 (keys, "Shift+F4") == 0);
        CHECK (g_strcmp0 (g_environ_getenv (env, "LANGUAGE"), "it") == 0);
        g_free (keys);
        g_strfreev (env);
      }
      uri = uri_of ("sinistra");
      mc_panel_set_location (panel (0), uri);
      g_free (uri);
      uri = uri_of ("destra");
      mc_panel_set_location (panel (1), uri);
      g_free (uri);
      CHECK (mc_panel_get_n_entries (panel (0)) == 3);
      CHECK (mc_panel_get_n_entries (panel (1)) == 0);
      /* The example; the PDF preview and Compress where their libraries
       * were found. In the folder's order, whatever it is. */
      {
        const GPtrArray *all = mc_plugins_get_all ();
        gboolean         example = FALSE;
        guint            i;

        for (i = 0; i < all->len; i++)
          if (g_strcmp0 (((McPlugin *) all->pdata[i])->name, "example") == 0)
            example = TRUE;
        CHECK (example);
      }
      break;

    case 2:     /* Ctrl+H */
      /* Light, though the desktop's theme is dark (see main). */
      CHECK (list_is_light ());
      g_action_group_change_action_state (G_ACTION_GROUP (app), "show-hidden",
                                          g_variant_new_boolean (TRUE));
      CHECK (mc_panel_get_n_entries (panel (0)) == 4);
      snapshot ("1-panels.png");
      break;

    case 3:     /* F5 on a folder: copied with what is inside */
      set_activity (TRUE);
      mc_panel_grab_focus (panel (0));
      mc_panel_select_name (panel (0), "documenti");
      CHECK (selection_length (0) == 1);
      answer_later (300, GTK_RESPONSE_OK);
      win_action ("copy");
      break;

    case 4:
      check_activity_contains ("Copied 1 item to ");
      CHECK (has_content ("destra/documenti/dentro.txt", "dentro\n"));
      CHECK (has_content ("sinistra/documenti/dentro.txt", "dentro\n"));
      CHECK (mc_panel_get_n_entries (panel (1)) == 1);
      break;

    case 5:     /* F6 with everything marked; "documenti" is already there:
                 * the question about what exists is answered "skip" */
      mc_panel_select_all (panel (0));
      CHECK (selection_length (0) == 4);
      /* red also where the cursor is */
      wait_ms (150);                    /* the rows are painted after */
      CHECK (points_drawn (0xc62828, TRUE) > 20);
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

    case 8:     /* F8: to the wastebasket, after a question. "Cancel"
                 * leaves the folder where it is; then yes. */
      mc_panel_select_name (panel (0), "documenti");
      answer_later (300, GTK_RESPONSE_CANCEL);
      win_action ("delete");
      wait_ms (300);
      CHECK (exists ("sinistra/documenti"));
      CHECK (!mc_window_is_busy (window ()));
      answer_later (300, GTK_RESPONSE_YES);
      win_action ("delete");
      break;

    case 9:
      check_activity_order ();
      CHECK (!exists ("sinistra/documenti"));
      {
        /* in the wastebasket of HOME (the test's own), whole */
        gchar *kept = g_build_filename (g_get_user_data_dir (), "Trash",
                                        "files", "documenti", "dentro.txt",
                                        NULL);
        gchar *content = NULL;

        CHECK (g_file_get_contents (kept, &content, NULL, NULL) &&
               g_str_equal (content, "dentro\n"));
        g_free (content);
        g_free (kept);
      }
      CHECK (mc_panel_get_n_entries (panel (0)) == 0);
      /* Shift+F8: for good, after a question with a red answer. */
      write_file ("sinistra/scarto.txt", "x\n");
      mc_panel_reload (panel (0));
      mc_panel_select_name (panel (0), "scarto.txt");
      answer_later (300, GTK_RESPONSE_YES);
      win_action ("delete-for-good");
      for_good_was_red = answered_destructive;
      wait_ms (800);
      /* Shift+F8 again, but changing one's mind. */
      mc_panel_grab_focus (panel (1));
      mc_panel_select_name (panel (1), "beta.txt");
      answer_later (300, GTK_RESPONSE_CANCEL);
      win_action ("delete-for-good");
      break;

    case 10:
      CHECK (!exists ("sinistra/scarto.txt"));
      CHECK (for_good_was_red);
      {
        gchar *trashed = g_build_filename (g_get_user_data_dir (), "Trash",
                                           "files", "scarto.txt", NULL);

        CHECK (!g_file_test (trashed, G_FILE_TEST_EXISTS));  /* not there */
        g_free (trashed);
      }
      CHECK (mc_panel_get_n_entries (panel (0)) == 0);
      CHECK (has_content ("destra/beta.txt", "beta\n"));
      /* What is deleted leaves the cursor on its neighbour: the one that
       * comes up into its place, or the one above if it was the last; with
       * more than one, the first left below. */
      {
        static const gchar *const names[] = { "k1", "k2", "k3", "k4", "k5",
                                              "k6" };
        guint i;

        for (i = 0; i < G_N_ELEMENTS (names); i++)
          {
            gchar *path = g_strconcat ("sinistra/", names[i], NULL);

            write_file (path, "x\n");
            g_free (path);
          }
        mc_panel_grab_focus (panel (0));
        mc_panel_reload (panel (0));
        mc_panel_select_name (panel (0), "k3");
        answer_later (300, GTK_RESPONSE_YES);
        win_action ("delete");
        wait_ms (900);
        CHECK (!exists ("sinistra/k3"));
        CHECK (cursor_is_on (panel (0), "k4"));
        mc_panel_select_name (panel (0), "k6");
        answer_later (300, GTK_RESPONSE_YES);
        win_action ("delete");
        wait_ms (900);
        CHECK (!exists ("sinistra/k6"));
        CHECK (cursor_is_on (panel (0), "k5"));
        /* Deleted by another program: the folder reads itself again. */
        mc_panel_select_name (panel (0), "k2");
        {
          gchar *path = path_of ("sinistra/k2");

          g_unlink (path);
          g_free (path);
        }
        wait_ms (900);
        CHECK (cursor_is_on (panel (0), "k4"));
        mc_panel_select_all (panel (0));
        answer_later (300, GTK_RESPONSE_YES);
        win_action ("delete");
        wait_ms (900);
        CHECK (mc_panel_get_n_entries (panel (0)) == 0);

        /* Ctrl+Z: the last ones back, then the one before, and so on. */
        mc_panel_grab_focus (panel (0));
        press_undo ();
        CHECK (exists ("sinistra/k1"));
        CHECK (exists ("sinistra/k4"));
        CHECK (exists ("sinistra/k5"));
        CHECK (!exists ("sinistra/k6"));
        CHECK (mc_panel_get_n_entries (panel (0)) == 3);
        /* Its place taken: refused, the file there is left alone; with the
         * place free again, the same key puts it back. */
        write_file ("sinistra/k6", "other\n");
        answer_later (300, GTK_RESPONSE_CLOSE);
        press_undo ();
        wait_ms (500);
        CHECK (has_content ("sinistra/k6", "other\n"));
        {
          gchar *path = path_of ("sinistra/k6");

          g_unlink (path);
          g_free (path);
        }
        /* Not while a path is being typed. */
        mc_panel_focus_path (panel (0));
        press_undo ();
        CHECK (!exists ("sinistra/k6"));
        mc_panel_grab_focus (panel (0));
        press_undo ();
        CHECK (has_content ("sinistra/k6", "x\n"));
        CHECK (cursor_is_on (panel (0), "k6"));
        press_undo ();
        CHECK (has_content ("sinistra/k3", "x\n"));
        press_undo ();          /* the folder of the step before */
        CHECK (has_content ("sinistra/documenti/dentro.txt", "dentro\n"));
        CHECK (!g_action_group_get_action_enabled (
            G_ACTION_GROUP (window ()), "undo-delete"));
        press_undo ();          /* nothing left: it says so */
        CHECK (mc_panel_get_n_entries (panel (0)) == 6);
        mc_panel_select_all (panel (0));
        answer_later (300, GTK_RESPONSE_YES);
        win_action ("delete");
        wait_ms (900);
        CHECK (mc_panel_get_n_entries (panel (0)) == 0);
        mc_panel_grab_focus (panel (1));
        mc_panel_select_name (panel (1), "beta.txt");
      }
      /* F7 and a rename. */
      answer_later (300, GTK_RESPONSE_CANCEL);
      win_action ("make-directory");      /* no folder */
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
      /* F11; the check in the menu says what the window is (Broadway
       * has no full screen: the desktop's word is played here). */
      CHECK (has_accel ("win.fullscreen", "F11"));
      CHECK (!win_state ("fullscreen"));
      window_state_says (GDK_WINDOW_STATE_FULLSCREEN);
      CHECK (win_state ("fullscreen"));
      window_state_says (0);
      CHECK (!win_state ("fullscreen"));
      g_action_group_change_action_state (G_ACTION_GROUP (app), "dark-theme",
                                          g_variant_new_boolean (TRUE));
      /* Manzolo installed: offered, the dark set with the dark theme, the
       * light one without, and back to the desktop's when unticked. */
      CHECK (app_action_enabled ("manzolo-icons"));
      {
        gchar *icons = icon_theme_name ();

        CHECK (g_strcmp0 (icons, desktop_icons) == 0);   /* not by itself */
        g_free (icons);
      }
      g_action_group_change_action_state (G_ACTION_GROUP (app),
                                          "manzolo-icons",
                                          g_variant_new_boolean (TRUE));
      {
        gchar *icons = icon_theme_name ();

        CHECK (g_strcmp0 (icons, "Manzolo-Dark") == 0);
        g_free (icons);
      }
      g_action_group_change_action_state (G_ACTION_GROUP (app), "dark-theme",
                                          g_variant_new_boolean (FALSE));
      {
        gchar *icons = icon_theme_name ();

        CHECK (g_strcmp0 (icons, "Manzolo") == 0);
        g_free (icons);
      }
      g_action_group_change_action_state (G_ACTION_GROUP (app),
                                          "manzolo-icons",
                                          g_variant_new_boolean (FALSE));
      {
        gchar *icons = icon_theme_name ();

        CHECK (g_strcmp0 (icons, desktop_icons) == 0);
        g_free (icons);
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
      /* Files to preview, of known content. */
      {
        GdkPixbuf *pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8,
                                            120, 80);
        gchar     *path = path_of ("destra/foto.png");

        gdk_pixbuf_fill (pixbuf, 0xe0782fff);
        CHECK (gdk_pixbuf_save (pixbuf, path, "png", NULL, NULL));
        g_object_unref (pixbuf);
        g_free (path);
        /* One page, an A6 with a square on it. */
        {
          gchar           *pdf = path_of ("destra/doc.pdf");
          cairo_surface_t *surface = cairo_pdf_surface_create (pdf, 298, 420);
          cairo_t         *cr = cairo_create (surface);

          cairo_set_source_rgb (cr, 0.2, 0.5, 0.9);
          cairo_rectangle (cr, 40, 40, 200, 200);
          cairo_fill (cr);
          cairo_destroy (cr);
          cairo_surface_destroy (surface);
          g_free (pdf);
        }
        path = path_of ("destra/strano.txt");
        CHECK (g_file_set_contents (path, "a\0b", 3, NULL));
        g_free (path);
      }
      mc_panel_reload (panel (0));
      mc_panel_grab_focus (panel (0));
      mc_panel_select_name (panel (0), "alfa.txt");
      /* F9: the other side shows the file under the cursor. */
      set_preview (TRUE);
      break;

    case 14:
      CHECK (settings_get ()->preview);
      CHECK (preview_in_front (1));
      CHECK (!preview_in_front (0));
      {
        gchar *text = preview_text (1);

        CHECK (g_strcmp0 (text, "alfa\n") == 0);
        g_free (text);
      }
      snapshot ("4-preview-text.png");
      /* Moving the cursor is enough: the preview follows a moment later. */
      mc_panel_select_name (panel (0), "foto.png");
      break;

    case 15:
      {
        GtkWidget *image = preview_image (NULL);
        GdkPixbuf *pixbuf;
        gint       i;

        for (i = 0; i < 100 && image == NULL; i++)
          {
            wait_ms (50);
            image = preview_image (NULL);
          }
        pixbuf = image != NULL ? gtk_image_get_pixbuf (GTK_IMAGE (image)) : NULL;

        /* Small enough to be shown as it is, not blown up. */
        CHECK (pixbuf != NULL && gdk_pixbuf_get_width (pixbuf) == 120 &&
               gdk_pixbuf_get_height (pixbuf) == 80);
      }
      snapshot ("5-preview-image.png");
      /* A ".txt" that is not text: the card, which says why. */
      mc_panel_select_name (panel (0), "strano.txt");
      break;

    case 16:
      CHECK (preview_text (1) == NULL);
      CHECK (find_widget (preview_pane (1), is_label_containing,
                          "Binary content") != NULL);
      mc_panel_select_name (panel (0), "doc.pdf");
      break;

    case 17:   /* the first page of a PDF, by the plugin, if it is there */
      if (has_plugin_named ("pdf-preview"))
        {
          GtkWidget *image = find_widget (preview_pane (1), is_type,
                                          GSIZE_TO_POINTER (GTK_TYPE_IMAGE));

          CHECK (find_widget (preview_pane (1), is_label_containing,
                              "1 page") != NULL);
          CHECK (image != NULL &&
                 gtk_image_get_storage_type (GTK_IMAGE (image)) ==
                     GTK_IMAGE_PIXBUF);
          take_snapshot ("6-preview-pdf.png");
        }
      test_rich_previews ();
      break;

    case 18:    /* Tab: the other panel comes back, the preview moves to this
                 * side */
      mc_panel_grab_focus (panel (1));
      CHECK (preview_in_front (0));
      CHECK (!preview_in_front (1));
      set_preview (FALSE);
      CHECK (!preview_in_front (0));
      /* Ctrl+D: the folder of the active panel ("sinistra") becomes a
       * bookmark, with the name the dialog proposes. */
      CHECK (mc_window_get_n_bookmarks (window ()) == 1);   /* Home */
      answer_later (300, GTK_RESPONSE_OK);
      win_action ("add-bookmark");
      break;

    case 19:
      CHECK (mc_window_get_n_bookmarks (window ()) == 2);
      {
        GtkWidget *button = find_widget (window (), is_button_labelled,
                                         "sinistra");
        gchar     *path = g_build_filename (g_get_user_config_dir (),
                                            "manzolo-commander",
                                            "bookmarks.ini", NULL);
        gchar     *saved = NULL;

        CHECK (g_file_get_contents (path, &saved, NULL, NULL) &&
               strstr (saved, "name=sinistra") != NULL);
        g_free (saved);
        g_free (path);
        /* A click takes the active panel there. */
        mc_panel_grab_focus (panel (0));
        CHECK (button != NULL);
        if (button != NULL)
          gtk_button_clicked (GTK_BUTTON (button));
        uri = uri_of ("sinistra");
        CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), uri) == 0);
        g_free (uri);
      }
      break;

    case 20:    /* F3 enters a folder; Back and Forward, as in a browser */
      {
        static const McLaunchHooks recorders = { record_open, record_spawn };
        gchar *inside = uri_of ("destra/documenti");
        gchar *destra = uri_of ("destra");

        mc_window_set_launch_hooks (&recorders);
        mc_panel_grab_focus (panel (1));
        mc_panel_set_location (panel (1), destra);
        mc_panel_select_name (panel (1), "documenti");
        win_action ("view");
        CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), inside) == 0);
        CHECK (command_on ("go-back"));
        CHECK (!command_on ("go-forward"));
        win_action ("go-back");
        CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), destra) == 0);
        /* Back where it was, on the folder it left. */
        CHECK (mc_panel_get_cursor_entry (panel (1)) != NULL &&
               g_str_equal (mc_panel_get_cursor_entry (panel (1))->name,
                            "documenti"));
        CHECK (command_on ("go-forward"));
        win_action ("go-forward");
        CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), inside) == 0);
        /* Somewhere new: the way forward is forgotten. */
        win_action ("go-back");
        win_action ("go-up");
        CHECK (!command_on ("go-forward"));
        win_action ("go-back");
        CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), destra) == 0);
        g_free (inside);
        g_free (destra);
      }
      break;

    case 21:    /* F3 and F4 on a file say what they do; F4 on a folder,
                 * why not */
      {
        gchar *path = path_of ("destra/alfa.txt");
        gchar *saved_editor = settings_get ()->editor;

        mc_panel_select_name (panel (1), "alfa.txt");
        win_action ("view");
        if (opened_uri != NULL)
          {
            CHECK (g_str_has_suffix (opened_uri, "/destra/alfa.txt"));
            CHECK (notice_says ("Opening “alfa.txt” with "));
          }
        else
          /* A system with no program for text. */
          CHECK (notice_says ("No program is set to open “alfa.txt”"));

        settings_get ()->editor = g_strdup ("sh");
        CHECK (command_on ("edit"));
        win_action ("edit");
        CHECK (g_strcmp0 (editor_started, "sh") == 0);
        CHECK (g_strcmp0 (edited_path, path) == 0);
        CHECK (notice_says ("Editing “alfa.txt” with sh"));
        g_free (settings_get ()->editor);
        settings_get ()->editor = saved_editor;

        mc_panel_select_name (panel (1), "documenti");
        CHECK (!command_on ("edit"));
        press_key (1, GDK_KEY_F4);
        CHECK (notice_says ("F4 edits files: “documenti” is a folder"));
        snapshot ("7-notice.png");
        g_free (path);

        /* The type of the file itself: a link to a text and a text without
         * extension go to the program for text, as a text does. */
        {
          static const gchar *const names[] = { "nota.txt", "collegamento",
                                                "LEGGIMI" };
          gchar *tipi = uri_of ("tipi");
          gchar *destra = uri_of ("destra");
          gchar *target = path_of ("tipi/nota.txt");
          gchar *link = path_of ("tipi/collegamento");
          guint  i;

          write_file ("tipi/nota.txt", "una nota\n");
          write_file ("tipi/LEGGIMI", "leggimi, per favore\n");
          CHECK (symlink (target, link) == 0);
          mc_panel_set_location (panel (1), tipi);
          for (i = 0; i < G_N_ELEMENTS (names); i++)
            {
              g_clear_pointer (&opened_app, g_free);
              mc_panel_select_name (panel (1), names[i]);
              win_action ("view");
              if (g_strcmp0 (opened_app, "mc-test-viewer.desktop") != 0)
                g_printerr ("  %s went to %s\n", names[i],
                            opened_app != NULL ? opened_app : "nothing");
              CHECK (g_strcmp0 (opened_app, "mc-test-viewer.desktop") == 0);
            }
          /* Open With: another program for the same file */
          g_clear_pointer (&opened_app, g_free);
          mc_panel_grab_focus (panel (1));
          mc_panel_select_name (panel (1), "nota.txt");
          g_action_group_activate_action (G_ACTION_GROUP (window ()), "open-with",
                                          g_variant_new_string ("mc-test-other.desktop"));
          CHECK (g_strcmp0 (opened_app, "mc-test-other.desktop") == 0);
          CHECK (opened_uri != NULL && g_str_has_suffix (opened_uri, "/tipi/nota.txt"));
          /* the right button: Open With lists both programs for text */
          {
            GMenuModel *menu = mc_window_get_context_model (window ());
            GMenuModel *with = NULL;
            GString    *names = g_string_new (NULL);
            gint        i, j, k;

            for (i = 0; i < g_menu_model_get_n_items (menu) && with == NULL; i++)
              {
                GMenuModel *section = g_menu_model_get_item_link (menu, i, G_MENU_LINK_SECTION);

                for (j = 0; section != NULL && j < g_menu_model_get_n_items (section); j++)
                  {
                    gchar *label = NULL;

                    g_menu_model_get_item_attribute (section, j, G_MENU_ATTRIBUTE_LABEL, "s", &label);
                    if (g_strcmp0 (label, "Open With") == 0)
                      with = g_menu_model_get_item_link (section, j, G_MENU_LINK_SUBMENU);
                    g_free (label);
                  }
                g_clear_object (&section);
              }
            CHECK (with != NULL);
            for (k = 0; with != NULL && k < g_menu_model_get_n_items (with); k++)
              {
                gchar *label = NULL;

                g_menu_model_get_item_attribute (with, k, G_MENU_ATTRIBUTE_LABEL, "s", &label);
                g_string_append_printf (names, "%s;", label);
                g_free (label);
              }
            g_print ("open with: %s\n", names->str);
            CHECK (strstr (names->str, "Test Viewer;") != NULL);
            CHECK (strstr (names->str, "Other Editor;") != NULL);
            CHECK (g_str_has_suffix (names->str, "Other Application…;"));
            g_clear_object (&with);
            g_object_unref (menu);
            g_string_free (names, TRUE);
          }
          /* a program that is not there: nothing started */
          g_clear_pointer (&opened_app, g_free);
          g_action_group_activate_action (G_ACTION_GROUP (window ()), "open-with",
                                          g_variant_new_string ("no-such.desktop"));
          CHECK (opened_app == NULL);
          mc_panel_set_location (panel (1), destra);
          g_free (link);
          g_free (target);
          g_free (destra);
          g_free (tipi);
        }
      }
      break;

    case 22:    /* the same folder on both sides: no copy, no move, and why */
      {
        gchar *destra = uri_of ("destra");
        gchar *sinistra = uri_of ("sinistra");
        gchar *tip;

        mc_panel_set_location (panel (0), destra);
        mc_panel_grab_focus (panel (1));
        mc_panel_select_name (panel (1), "alfa.txt");
        /* One item: copied beside itself, under another name; moved, it
         * would only be renamed. */
        CHECK (command_on ("copy"));
        CHECK (!command_on ("move"));
        CHECK (command_on ("rename"));
        tip = tooltip_of ("win.move");
        CHECK (tip != NULL && strstr (tip, "Rename (F2)") != NULL);
        g_free (tip);
        tip = tooltip_of ("win.copy");
        CHECK (tip != NULL && strstr (tip, "same folder") == NULL);
        g_free (tip);
        {
          gchar *beside = path_of ("destra/alfa (copy).txt");
          gchar *itself = path_of ("destra/alfa.txt");
          gchar *text = NULL;

          to_type = NULL;
          g_timeout_add (300, answer_typing, NULL);
          win_action ("copy");
          CHECK (proposed != NULL && g_str_equal (proposed, "alfa (copy).txt"));
          wait_ms (1500);
          CHECK (g_file_get_contents (beside, &text, NULL, NULL) &&
                 g_str_has_prefix (text, "alfa"));
          g_free (text);
          /* Again: the name is free no more. */
          mc_panel_select_name (panel (1), "alfa.txt");
          to_type = "alfa.txt";           /* and onto itself: refused */
          g_timeout_add (300, answer_typing, NULL);
          win_action ("copy");
          CHECK (proposed != NULL && g_str_equal (proposed, "alfa (copy 2).txt"));
          CHECK (refused != NULL && g_str_equal (
              refused, "It is there already: give it another name"));
          /* A name taken: refused, told there and in the log. */
          mc_panel_select_name (panel (1), "alfa.txt");
          to_type = "alfa (copy).txt";
          g_timeout_add (300, answer_typing, NULL);
          win_action ("rename");
          to_type = NULL;
          CHECK (refused != NULL && g_str_equal (
              refused, "There is already one with this name"));
          CHECK (open_sheet () == NULL);
          /* an error in the log's last line: a warning sign beside it,
           * when the log is on */
          {
            GtkWidget *alert = find_widget (window (), is_named,
                                            "activity-alert");

            CHECK (alert != NULL &&
                   (!settings_get ()->activity_log ||
                    gtk_widget_get_visible (alert)));
          }
          CHECK (g_file_get_contents (itself, &text, NULL, NULL) &&
                 g_str_has_prefix (text, "alfa"));
          g_free (text);
          g_unlink (beside);
          mc_panel_reload (panel (1));
          mc_panel_reload (panel (0));
          g_free (beside);
          g_free (itself);
        }
        /* Several items: no copy either. */
        mc_panel_select_all (panel (1));
        CHECK (!command_on ("copy"));
        tip = tooltip_of ("win.copy");
        CHECK (tip != NULL && strstr (tip, "same folder") != NULL);
        g_free (tip);
        mc_panel_reload (panel (1));      /* the marks go */
        mc_panel_select_name (panel (1), "alfa.txt");
        press_key (1, GDK_KEY_F6);
        CHECK (notice_says ("Both panels show the same folder"));
        /* The close button takes the notice away. */
        gtk_info_bar_response (
            GTK_INFO_BAR (find_widget (window (), is_type,
                                       GSIZE_TO_POINTER (GTK_TYPE_INFO_BAR))),
            GTK_RESPONSE_CLOSE);
        CHECK (mc_window_get_notice (window ()) == NULL);

        mc_panel_set_location (panel (0), sinistra);
        mc_panel_grab_focus (panel (1));
        CHECK (command_on ("copy"));
        tip = tooltip_of ("win.copy");
        CHECK (tip != NULL && strstr (tip, "same folder") == NULL);
        g_free (tip);

        /* On "..": nothing to rename, delete or copy. */
        {
          GtkTreePath *top = gtk_tree_path_new_first ();

          gtk_tree_view_set_cursor (GTK_TREE_VIEW (list_of (1)), top, NULL,
                                    FALSE);
          gtk_tree_path_free (top);
        }
        CHECK (mc_panel_get_cursor_entry (panel (1)) == NULL);
        CHECK (!command_on ("rename"));
        CHECK (!command_on ("delete"));
        CHECK (!command_on ("copy"));
        /* Ctrl+A there: the cursor stays on "..", the commands come on. */
        win_action ("select-all");
        CHECK (mc_panel_get_cursor_entry (panel (1)) == NULL);
        CHECK (command_on ("delete"));
        CHECK (command_on ("copy"));
        mc_panel_reload (panel (1));      /* the marks go */
        CHECK (!command_on ("delete"));
        mc_window_set_launch_hooks (NULL);
        g_free (destra);
        g_free (sinistra);
      }
      break;

    case 23:    /* Compress…: a folder of its own to work in */
      test_preview_box ();
      test_look_and_activity ();
      if (mc_plugins_find_action ("compress.compress") == NULL)
        {
          /* Skipped only where it cannot be built: with libarchive there,
           * a missing plugin is a failure. */
          CHECK (g_getenv ("MC_EXPECT_COMPRESS") == NULL);
          g_printerr ("(Compress not built: steps skipped)\n");
          step = 26;
          break;
        }
      write_file ("zip-here/one.txt", "one\n");
      write_file ("zip-here/sub/two.txt", "two\n");
      uri = uri_of ("zip-here");
      mc_panel_set_location (panel (1), uri);
      g_free (uri);
      mc_panel_grab_focus (panel (1));
      break;

    case 24:    /* everything, as a tar.gz: the name follows the format */
      CHECK (mc_panel_get_n_entries (panel (1)) == 2);
      mc_panel_select_all (panel (1));
      compress_with (compress_all);
      break;

    case 25:    /* there, in the panel; and a name taken is refused */
      check_activity_contains ("Compressed 2 items to ");
      {
        gchar   *path = path_of ("zip-here/zip-here.tar.gz");
        GStatBuf st;

        CHECK (g_stat (path, &st) == 0 && st.st_size > 0);
        CHECK (open_dialog () == NULL);          /* the progress is gone */
        CHECK (mc_panel_get_n_entries (panel (1)) == 3);
        mc_panel_select_name (panel (1), "one.txt");
        compress_with (compress_refused);
        CHECK (open_sheet () == NULL && open_dialog () == NULL);
        CHECK (g_stat (path, &st) == 0 && st.st_size > 0);
        g_free (path);
      }
      break;

    case 26:    /* folder sizes, Properties, the refresh on coming back */
      test_folder_tools ();
      test_checksums ();
      test_open_from_outside ();
      test_drives ();
      test_auto_refresh ();
      test_drag_and_drop ();
      test_clipboard ();
      test_copy_progress ();
      check_path_strip ();
      check_preview_fits ();
      check_full_preview ();
      break;

    case 27:    /* Quit while compressing: the work stops, nothing is left
                 * of it, and then the program ends (main() looks) */
      {
        gchar  *uri = uri_of ("slow");
        gchar  *big = path_of ("slow/big.bin");
        guchar *noise = g_malloc (48 * 1024 * 1024);
        gsize   i;

        /* Noise: it does not compress, so it takes its time. */
        for (i = 0; i < 48 * 1024 * 1024; i += 4)
          *(guint32 *) (noise + i) = g_random_int ();
        CHECK (g_file_set_contents (big, (const gchar *) noise,
                                    48 * 1024 * 1024, NULL));
        g_free (noise);
        mc_panel_set_location (panel (1), uri);
        mc_panel_grab_focus (panel (1));
        mc_panel_select_name (panel (1), "big.bin");
        compress_with (compress_as_it_is);
        CHECK (open_dialog () != NULL);          /* the progress */
        quit_while_compressing = TRUE;
        g_action_group_activate_action (G_ACTION_GROUP (app), "quit", NULL);
        g_free (big);
        g_free (uri);
      }
      return G_SOURCE_REMOVE;

    default:
      g_action_group_activate_action (G_ACTION_GROUP (app), "quit", NULL);
      return G_SOURCE_REMOVE;
    }
  return G_SOURCE_CONTINUE;
}

/* What another program asks for ("manzolo-commander FOLDER", a desktop's
 * "Open with", "Show in Folder"): through GApplication's "open". */
static void
open_from_outside (const gchar *const *relative, gint n)
{
  GFile *files[2];
  gint   i;

  for (i = 0; i < n; i++)
    {
      gchar *path = path_of (relative[i]);

      files[i] = g_file_new_for_path (path);
      g_free (path);
    }
  g_application_open (G_APPLICATION (app), files, n, "");
  for (i = 0; i < n; i++)
    g_object_unref (files[i]);
}

static void
test_open_from_outside (void)
{
  const gchar *folder[] = { "outside/inner" };
  const gchar *file[] = { "outside/b.txt" };
  const gchar *both[] = { "sinistra", "outside/inner" };
  gchar       *inner = uri_of ("outside/inner");
  gchar       *outside = uri_of ("outside");
  gchar       *left = uri_of ("sinistra");
  const McEntry *at;

  write_file ("outside/inner/a.txt", "a\n");
  write_file ("outside/b.txt", "b\n");

  /* a folder: opened, in the active panel */
  mc_panel_grab_focus (panel (1));
  open_from_outside (folder, 1);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), inner) == 0);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), inner) != 0);

  /* a file: its folder, with the cursor on it */
  open_from_outside (file, 1);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), outside) == 0);
  at = mc_panel_get_cursor_entry (panel (1));
  CHECK (at != NULL && g_str_equal (at->name, "b.txt"));

  /* two folders: one each side */
  open_from_outside (both, 2);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), left) == 0);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), inner) == 0);

  g_free (inner);
  g_free (outside);
  g_free (left);
}

/* A USB stick, mounted on a folder of the test, and a disk not mounted. */
static GList *fake_volumes;

static GPtrArray *
fake_drives (void)
{
  if (fake_volumes == NULL)
    {
      gchar *root = path_of ("stick");

      fake_volumes = g_list_append (NULL, fake_volume (
          "STICK", fake_mount ("STICK", root, TRUE), TRUE));
      fake_volumes = g_list_append (fake_volumes,
                                    fake_volume ("Backup disk", NULL, FALSE));
      g_free (root);
    }
  return mc_drives_collect (fake_volumes, NULL);
}

/* The same two, and a USB disk of two partitions, both mounted, that can
 * be powered off; the disk not mounted mounts on a folder of the test. */
static GList *usb_volumes;

static GPtrArray *
usb_drives (void)
{
  if (usb_volumes == NULL)
    {
      const gchar *parts[] = { "T7_data", "T7 boot" };
      GDrive      *disk = fake_disk ("Fake_T7");
      gchar       *root;
      guint        i;

      usb_volumes = g_list_copy (fake_volumes);
      ((FakeVolume *) usb_volumes->next->data)->root = path_of ("backup");
      for (i = 0; i < G_N_ELEMENTS (parts); i++)
        {
          GVolume *volume;

          root = path_of (i == 0 ? "t7/data" : "t7/boot");
          volume = fake_volume (parts[i], fake_mount (parts[i], root, FALSE),
                                FALSE);
          ((FakeVolume *) volume)->disk = g_strdup ("/disks/T7");
          ((FakeVolume *) volume)->drive = disk;
          usb_volumes = g_list_append (usb_volumes, volume);
          g_free (root);
        }
    }
  return mc_drives_collect (usb_volumes, NULL);
}

/* The actions of a drive's menu, in order: "win.drive-open;…". With
 * `label`, the words of the last row instead. */
static gchar *
drive_menu_says (guint index, gboolean label)
{
  GMenuModel *menu = mc_window_get_drive_menu (window (), index);
  GString    *all = g_string_new (NULL);
  gchar      *last = NULL;
  gint        s, i;

  for (s = 0; s < g_menu_model_get_n_items (menu); s++)
    {
      GMenuModel *section = g_menu_model_get_item_link (menu, s,
                                                        G_MENU_LINK_SECTION);

      for (i = 0; section != NULL && i < g_menu_model_get_n_items (section); i++)
        {
          gchar *action = NULL;

          g_menu_model_get_item_attribute (section, i, G_MENU_ATTRIBUTE_ACTION,
                                           "s", &action);
          g_string_append_printf (all, "%s;", action);
          g_free (action);
          g_free (last);
          last = NULL;
          g_menu_model_get_item_attribute (section, i, G_MENU_ATTRIBUTE_LABEL,
                                           "s", &last);
        }
      g_clear_object (&section);
    }
  g_object_unref (menu);
  if (label)
    {
      g_string_free (all, TRUE);
      return last;
    }
  g_free (last);
  return g_string_free (all, FALSE);
}

static gboolean
drive_menu_is (guint index, const gchar *expected)
{
  gchar   *actions = drive_menu_says (index, FALSE);
  gboolean same = g_str_equal (actions, expected);

  if (!same)
    g_printerr ("drive %u: %s\n", index, actions);
  g_free (actions);
  return same;
}

/* The right button on a disk: open and mount, unmount and eject, and a USB
 * disk powered off with all its partitions. */
static void
test_drive_menu (void)
{
  gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  gchar *data = uri_of ("t7/data"), *boot = uri_of ("t7/boot");
  gchar *backup = uri_of ("backup");
  gchar *label;

  write_file ("t7/data/a.txt", "a");
  write_file ("t7/boot/b.txt", "b");
  write_file ("backup/c.txt", "c");
  mc_drives_set_power (&fake_power);
  mc_window_set_drives_source (usb_drives);
  mc_window_refresh_drives (window ());
  g_string_truncate (fake_asked, 0);

  CHECK (!settings_get ()->single_panel);
  CHECK (drive_menu_is (0, "win.drive-open;win.drive-open-tab;"
                           "win.drive-open-other;win.drive-unmount;"
                           "win.drive-eject;"));
  CHECK (drive_menu_is (1, "win.drive-open;win.drive-mount;"));
  CHECK (drive_menu_is (2, "win.drive-open;win.drive-open-tab;"
                           "win.drive-open-other;win.drive-unmount;"
                           "win.drive-power-off;"));
  CHECK (drive_menu_is (9, ""));
  /* the row says which disk, and an underscore of its name is not a key */
  label = drive_menu_says (2, TRUE);
  CHECK (label != NULL && strstr (label, "“Fake__T7”") != NULL);
  g_free (label);
  /* on top of the menu the disk it is a part of; none for a disk alone */
  {
    GMenuModel *menu = mc_window_get_drive_menu (window (), 3);
    gchar      *title = NULL;

    g_menu_model_get_item_attribute (menu, 0, G_MENU_ATTRIBUTE_LABEL, "s",
                                     &title);
    CHECK (g_strcmp0 (title, "Fake_T7") == 0);
    g_free (title);
    g_object_unref (menu);
    menu = mc_window_get_drive_menu (window (), 0);
    CHECK (!g_menu_model_get_item_attribute (menu, 0, G_MENU_ATTRIBUTE_LABEL,
                                             "s", &title));
    g_object_unref (menu);
  }
  /* the two parts of the disk stand under its name, in the bar and, with
   * one panel, in the column; the tip of each says the disk too */
  {
    GtkWidget *bar = find_widget (window (), is_named, "drive-bar");
    GtkWidget *part = find_widget (bar, is_button_labelled, "T7 boot");
    gchar     *tip = part != NULL ? gtk_widget_get_tooltip_text (part) : NULL;

    CHECK (find_widget (bar, is_label_containing, "Fake_T7") != NULL);
    CHECK (tip != NULL && strstr (tip, "On the disk “Fake_T7”") != NULL);
    g_free (tip);
    part = find_widget (bar, is_button_labelled, "STICK");
    tip = part != NULL ? gtk_widget_get_tooltip_text (part) : NULL;
    CHECK (tip != NULL && strstr (tip, "On the disk") == NULL);
    g_free (tip);
    g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                        g_variant_new_boolean (TRUE));
    wait_ms (300);
    take_snapshot ("34-disk-parts.png");
    g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                        g_variant_new_boolean (FALSE));
    wait_ms (300);
  }

  /* Mount: mounted, and the panels stay where they are */
  mc_panel_set_location (panel (0), home);
  mc_panel_set_location (panel (1), home);
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "drive-mount",
                                  g_variant_new_uint32 (1));
  wait_ms (200);
  CHECK (g_str_equal (fake_asked->str, "mount Backup disk;"));
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), home) == 0);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), home) == 0);
  CHECK (logged (window (), "Mounted “Backup disk”"));
  CHECK (drive_menu_is (1, "win.drive-open;win.drive-open-tab;"
                           "win.drive-open-other;win.drive-unmount;"));
  /* mounted already: nothing more is asked */
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "drive-mount",
                                  g_variant_new_uint32 (1));
  wait_ms (100);
  CHECK (g_str_equal (fake_asked->str, "mount Backup disk;"));

  /* Open: the active panel goes there */
  mc_panel_grab_focus (panel (0));
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "drive-open",
                                  g_variant_new_uint32 (1));
  wait_ms (100);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), backup) == 0);
  /* in the other panel: that one goes, this one stays and stays active */
  g_action_group_activate_action (G_ACTION_GROUP (window ()),
                                  "drive-open-other", g_variant_new_uint32 (2));
  wait_ms (100);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), data) == 0);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), backup) == 0);
  /* in a tab of its own, in front */
  {
    guint tabs = mc_panel_get_n_tabs (panel (0));

    g_action_group_activate_action (G_ACTION_GROUP (window ()),
                                    "drive-open-tab", g_variant_new_uint32 (3));
    wait_ms (100);
    CHECK (mc_panel_get_n_tabs (panel (0)) == tabs + 1);
    CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), boot) == 0);
    mc_panel_close_tab (panel (0), tabs);
    CHECK (mc_panel_get_n_tabs (panel (0)) == tabs);
  }

  /* a disk that cannot be powered off is not */
  g_action_group_activate_action (G_ACTION_GROUP (window ()),
                                  "drive-power-off", g_variant_new_uint32 (0));
  wait_ms (100);
  CHECK (g_str_equal (fake_asked->str, "mount Backup disk;"));

  /* Power off, asked on one partition: the panels leave both, both are
   * unmounted, then the disk is told */
  mc_panel_set_location (panel (0), data);
  mc_panel_set_location (panel (1), boot);
  g_action_group_activate_action (G_ACTION_GROUP (window ()),
                                  "drive-power-off", g_variant_new_uint32 (3));
  wait_ms (300);
  CHECK (g_str_equal (fake_asked->str,
                      "mount Backup disk;unmount T7_data;unmount T7 boot;"
                      "power off /disks/T7;"));
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), home) == 0);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), home) == 0);
  CHECK (logged (window (), "Powered off “Fake_T7”: it can be unplugged"));

  mc_drives_set_power (NULL);
  g_free (home);
  g_free (data);
  g_free (boot);
  g_free (backup);
}

/* How Modified is written: three ways, from the Preferences or the action,
 * and the rows shown follow at once. */
static void
test_dates (void)
{
  gchar *folder = uri_of ("dated");
  gchar *text;

  write_file ("dated/now.txt", "x");
  mc_panel_set_location (panel (0), folder);
  text = row_text (0, "now.txt", 3);
  CHECK (text != NULL && g_regex_match_simple (
      "^[0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}$", text, 0, 0));
  g_free (text);

  g_action_group_activate_action (G_ACTION_GROUP (app), "dates",
                                  g_variant_new_string ("near"));
  CHECK (g_str_equal (settings_get ()->dates, "near"));
  text = row_text (0, "now.txt", 3);
  CHECK (text != NULL && g_regex_match_simple ("^Today [0-9]{2}:[0-9]{2}$",
                                               text, 0, 0));
  g_free (text);
  /* a folder read afterwards is written the same way */
  mc_panel_reload (panel (0));
  text = row_text (0, "now.txt", 3);
  CHECK (text != NULL && g_str_has_prefix (text, "Today "));
  g_free (text);

  g_action_group_activate_action (G_ACTION_GROUP (app), "dates",
                                  g_variant_new_string ("words"));
  text = row_text (0, "now.txt", 3);
  CHECK (text != NULL && g_regex_match_simple (
      "^[0-9]{1,2} [A-Z][a-z]{2} [0-9]{4}, [0-9]{2}:[0-9]{2}$", text, 0, 0));
  g_free (text);

  /* what is not a style is the first one */
  g_action_group_activate_action (G_ACTION_GROUP (app), "dates",
                                  g_variant_new_string ("no such"));
  CHECK (g_str_equal (settings_get ()->dates, "iso"));
  text = row_text (0, "now.txt", 3);
  CHECK (text != NULL && g_ascii_isdigit (text[0]) && text[4] == '-');
  g_free (text);
  g_free (folder);
}

/* ---- the menu bar and the Preferences ------------------------------------ */

/* The keys (Alt+letter) of one menu are all different, and every row does
 * something the program has, found in one place only: `seen` holds the
 * actions met so far. Sections are walked with their menu. */
static void
check_menu (GMenuModel *menu, const gchar *title, GString *keys,
            GHashTable *seen)
{
  gint i;

  for (i = 0; i < g_menu_model_get_n_items (menu); i++)
    {
      GMenuModel *section = g_menu_model_get_item_link (menu, i, G_MENU_LINK_SECTION);
      GMenuModel *submenu = g_menu_model_get_item_link (menu, i, G_MENU_LINK_SUBMENU);
      gchar      *label = NULL, *action = NULL;
      const gchar *key;

      g_menu_model_get_item_attribute (menu, i, G_MENU_ATTRIBUTE_LABEL, "s", &label);
      g_menu_model_get_item_attribute (menu, i, G_MENU_ATTRIBUTE_ACTION, "s", &action);
      key = label != NULL ? strchr (label, '_') : NULL;
      if (key != NULL)
        {
          gunichar c = g_unichar_tolower (g_utf8_get_char (key + 1));

          if (g_utf8_strchr (keys->str, -1, c) != NULL)
            {
              g_printerr ("FAILED: the key of “%s” is taken, in %s\n", label, title);
              failures++;
            }
          g_string_append_unichar (keys, c);
        }
      if (action != NULL && !g_str_equal (action, "win.plugin-action"))
        {
          GActionMap *map = g_str_has_prefix (action, "app.")
                                ? G_ACTION_MAP (app) : G_ACTION_MAP (window ());

          if (g_action_map_lookup_action (map, action + 4) == NULL)
            {
              g_printerr ("FAILED: “%s” does nothing (%s)\n", label, action);
              failures++;
            }
          if (!g_hash_table_add (seen, g_strdup (action)))
            {
              g_printerr ("FAILED: %s is in the menus twice\n", action);
              failures++;
            }
        }
      if (section != NULL)
        check_menu (section, title, keys, seen);
      if (submenu != NULL)
        {
          GString *inside = g_string_new (NULL);

          check_menu (submenu, label, inside, seen);
          g_string_free (inside, TRUE);
        }
      g_clear_object (&section);
      g_clear_object (&submenu);
      g_free (label);
      g_free (action);
    }
}

static void
test_menus (void)
{
  /* What a person must be able to find in the menus. */
  static const gchar *const wanted[] = {
    "win.view", "win.edit", "win.copy", "win.move", "win.rename",
    "win.delete", "win.delete-for-good", "win.restore", "win.empty-trash",
    "win.undo-delete", "win.make-directory", "win.new-file",
    "win.folder-size", "win.properties", "app.quit", "win.go-back",
    "win.go-forward", "win.go-up", "win.go-home", "win.focus-path",
    "win.browse", "win.recent-folders", "win.clear-recent-folders",
    "win.go-trash", "win.disconnect", "win.new-tab", "win.close-tab",
    "win.swap", "win.add-bookmark", "win.same-folder", "app.show-hidden",
    "app.preview", "app.preview-box", "win.full-preview", "app.bookmark-bar",
    "app.drive-bar", "app.key-bar", "app.activity-log", "app.column-ext", "app.column-size",
    "app.column-modified", "app.column-permissions", "win.select-all",
    "win.filter", "win.refresh", "win.fullscreen", "win.find",
    "win.shortcuts", "win.multi-rename", "win.compare", "win.terminal", "win.shell",
    "app.plugins", "app.toolbar-buttons",
    "app.about", "app.preferences", "win.clip-cut", "win.clip-copy",
    "win.clip-paste", "app.single-panel", "app.icons-view",
  };
  GHashTable *seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  GString    *keys = g_string_new (NULL);
  gsize       i;

  check_menu (gtk_application_get_menubar (app), "the bar", keys, seen);
  for (i = 0; i < G_N_ELEMENTS (wanted); i++)
    if (!g_hash_table_contains (seen, wanted[i]))
      {
        g_printerr ("FAILED: %s is in no menu\n", wanted[i]);
        failures++;
      }
  CHECK (g_hash_table_size (seen) == G_N_ELEMENTS (wanted));
  g_string_free (keys, TRUE);
  g_hash_table_unref (seen);
}

static GtkWidget *
preferences (void)
{
  GList     *all = gtk_window_list_toplevels (), *l;
  GtkWidget *found = NULL;

  for (l = all; l != NULL; l = l->next)
    if (is_named (l->data, "preferences"))
      {
        CHECK (found == NULL);
        found = l->data;
      }
  g_list_free (all);
  return found;
}

static GtkWidget *
preference (const gchar *name)
{
  return find_widget (preferences (), is_named, name);
}

static gboolean
is_check_for (GtkWidget *widget, gconstpointer action)
{
  return GTK_IS_CHECK_BUTTON (widget) &&
         g_strcmp0 (gtk_actionable_get_action_name (GTK_ACTIONABLE (widget)),
                    action) == 0;
}

static void
picture_of_preferences (const gchar *name, gint page)
{
  GtkWidget       *pages = find_descendant (preferences (), GTK_TYPE_NOTEBOOK);
  GtkWidget       *inside;
  GtkAllocation    room;
  cairo_surface_t *surface;
  cairo_t         *cr;
  gchar           *path = g_build_filename (out_dir, name, NULL);

  gtk_notebook_set_current_page (GTK_NOTEBOOK (pages), page);
  wait_ms (150);
  inside = preferences ();
  gtk_widget_get_allocation (inside, &room);
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, room.width, room.height);
  cr = cairo_create (surface);
  gtk_widget_draw (inside, cr);
  CHECK (cairo_surface_write_to_png (surface, path) == CAIRO_STATUS_SUCCESS);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  g_free (path);
}

static void
choose_language (const gchar *language)
{
  gtk_combo_box_set_active_id (GTK_COMBO_BOX (preference ("language")), language);
  wait_ms (400);
}

/* The button of the toolbar with that drawing. */
static GtkWidget *
tool_named (const gchar *icon)
{
  GtkWidget *bar = find_descendant (window (), GTK_TYPE_TOOLBAR);
  gint       i;

  for (i = 0; i < gtk_toolbar_get_n_items (GTK_TOOLBAR (bar)); i++)
    {
      GtkToolItem    *item = gtk_toolbar_get_nth_item (GTK_TOOLBAR (bar), i);
      const ToolItem *tool = g_object_get_data (G_OBJECT (item), "mc-tool");

      if (tool != NULL && g_str_equal (tool->icon, icon))
        return GTK_WIDGET (item);
    }
  return NULL;
}

static guint
tools_in_sight (void)
{
  guint n = 0;
  gsize i;

  for (i = 0; i < n_tool_items; i++)
    n += gtk_widget_get_mapped (tool_named (tool_items[i].icon));
  return n;
}

static guint
lines_in_toolbar (void)
{
  GtkWidget *bar = find_descendant (window (), GTK_TYPE_TOOLBAR);
  guint      n = 0;
  gint       i;

  for (i = 0; i < gtk_toolbar_get_n_items (GTK_TOOLBAR (bar)); i++)
    {
      GtkToolItem *item = gtk_toolbar_get_nth_item (GTK_TOOLBAR (bar), i);

      n += GTK_IS_SEPARATOR_TOOL_ITEM (item) &&
           gtk_separator_tool_item_get_draw (GTK_SEPARATOR_TOOL_ITEM (item)) &&
           gtk_widget_get_visible (GTK_WIDGET (item));
    }
  return n;
}

static void
choose_tool (const gchar *icon, gboolean on)
{
  gchar *name = g_strconcat ("tool-", icon, NULL);

  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (preference (name)), on);
  g_free (name);
}

/* The toolbar: few buttons, what one sees at the right end; the others can
 * be chosen, all can go, and there is a way back. */
static void
test_toolbar (void)
{
  GtkWidget    *bar = find_descendant (window (), GTK_TYPE_TOOLBAR);
  GtkAllocation room, place;
  gsize         i;

  wait_ms (200);
  CHECK (settings_get ()->toolbar == NULL);
  CHECK (tools_in_sight () == 10 && lines_in_toolbar () == 1);
  gtk_widget_get_allocation (bar, &room);
  gtk_widget_get_allocation (tool_named ("terminal"), &place);
  CHECK (place.x + place.width > room.x + room.width - 12);
  gtk_widget_get_allocation (tool_named ("find"), &place);
  CHECK (place.x < room.x + room.width / 2);
  take_snapshot ("toolbar.png");

  g_action_group_activate_action (G_ACTION_GROUP (app), "toolbar-buttons", NULL);
  wait_ms (200);
  CHECK (preferences () != NULL);
  CHECK (gtk_widget_get_mapped (preference ("toolbar-page")));
  choose_tool ("copy", TRUE);
  wait_ms (100);
  CHECK (gtk_widget_get_mapped (tool_named ("copy")));
  CHECK (tools_in_sight () == 11 && lines_in_toolbar () == 2);
  CHECK (settings_get ()->toolbar != NULL);
  /* back by hand is the usual again: nothing to remember */
  choose_tool ("copy", FALSE);
  CHECK (settings_get ()->toolbar == NULL);
  /* none at all: no bar, and it stays so */
  for (i = 0; i < n_tool_items; i++)
    choose_tool (tool_items[i].icon, FALSE);
  wait_ms (100);
  CHECK (!gtk_widget_get_visible (bar));
  CHECK (settings_get ()->toolbar != NULL &&
         settings_get ()->toolbar[0] == NULL);
  gtk_button_clicked (GTK_BUTTON (preference ("toolbar-restore")));
  wait_ms (100);
  CHECK (gtk_widget_get_visible (bar) && tools_in_sight () == 10);
  CHECK (settings_get ()->toolbar == NULL);
  gtk_dialog_response (GTK_DIALOG (preferences ()), GTK_RESPONSE_CLOSE);
  wait_ms (100);
  /* the right button has the same way in */
  {
    GMenuModel *menu = tool_bars_menu ();

    CHECK (g_signal_has_handler_pending (
        bar, g_signal_lookup ("popup-context-menu", GTK_TYPE_TOOLBAR), 0,
        FALSE));
    CHECK (g_menu_model_get_n_items (menu) == 2);
    g_object_unref (menu);
  }
}

static void
test_preferences (void)
{
  Settings  *s = settings_get ();
  gboolean   dark = s->dark_theme;
  gchar     *editor = g_strdup (s->editor), *terminal = g_strdup (s->terminal);
  GtkWidget *check, *first;

  test_toolbar ();
  CHECK (has_accel ("app.preferences", "<Primary>comma"));
  CHECK (preferences () == NULL);
  g_action_group_activate_action (G_ACTION_GROUP (app), "preferences", NULL);
  wait_ms (200);
  first = preferences ();
  CHECK (first != NULL);
  if (first == NULL)
    return;
  /* asked for again: the same one */
  g_action_group_activate_action (G_ACTION_GROUP (app), "preferences", NULL);
  wait_ms (100);
  CHECK (preferences () == first);
  CHECK (window () != first);

  /* the colours, both ways */
  gtk_combo_box_set_active_id (GTK_COMBO_BOX (preference ("colours")), "ocean");
  wait_ms (200);
  CHECK (g_str_equal (s->colours, "ocean"));
  CHECK (points_of (0x2f7592) >= 40);
  g_action_group_activate_action (G_ACTION_GROUP (app), "colours",
                                  g_variant_new_string ("indigo"));
  CHECK (g_strcmp0 (gtk_combo_box_get_active_id (GTK_COMBO_BOX (preference ("colours"))), "indigo") == 0);

  /* how the dates are written, both ways */
  gtk_combo_box_set_active_id (GTK_COMBO_BOX (preference ("dates")), "near");
  wait_ms (200);
  CHECK (g_str_equal (s->dates, "near"));
  g_action_group_activate_action (G_ACTION_GROUP (app), "dates",
                                  g_variant_new_string ("iso"));
  CHECK (g_strcmp0 (gtk_combo_box_get_active_id (GTK_COMBO_BOX (preference ("dates"))), "iso") == 0);

  /* a check box is the action, sensitive and with its state */
  check = find_widget (first, is_check_for, "app.dark-theme");
  CHECK (check != NULL && gtk_widget_is_sensitive (check));
  CHECK (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (check)) == dark);
  gtk_button_clicked (GTK_BUTTON (check));
  wait_ms (100);
  CHECK (s->dark_theme == !dark);
  gtk_button_clicked (GTK_BUTTON (check));
  wait_ms (100);
  CHECK (s->dark_theme == dark);

  /* the programs: what is typed, and what an empty box means */
  gtk_entry_set_text (GTK_ENTRY (preference ("editor")), " nano ");
  CHECK (g_strcmp0 (s->editor, "nano") == 0);
  gtk_entry_set_text (GTK_ENTRY (preference ("editor")), "");
  CHECK (g_strcmp0 (s->editor, SETTINGS_DEFAULT_EDITOR) == 0);
  gtk_entry_set_text (GTK_ENTRY (preference ("terminal")), "xterm -fa Mono");
  CHECK (g_strcmp0 (s->terminal, "xterm -fa Mono") == 0);
  gtk_entry_set_text (GTK_ENTRY (preference ("terminal")), "");
  CHECK (s->terminal == NULL);

  picture_of_preferences ("23-preferences-appearance.png", 0);
  picture_of_preferences ("23-preferences-panels.png", 1);
  picture_of_preferences ("23-preferences-toolbar.png", 2);
  picture_of_preferences ("23-preferences-programs.png", 3);

  /* While something runs the language stays, and the box says so. */
  g_object_set_data (G_OBJECT (window ()), MC_WINDOW_JOBS_KEY, GINT_TO_POINTER (1));
  choose_language ("it");
  CHECK (g_str_equal (mc_language_get (), "en"));
  CHECK (g_strcmp0 (gtk_combo_box_get_active_id (GTK_COMBO_BOX (preference ("language"))), "en") == 0);
  g_object_set_data (G_OBJECT (window ()), MC_WINDOW_JOBS_KEY, NULL);

  /* Otherwise it changes, and the Preferences come back in it. */
  choose_language ("it");
  CHECK (g_str_equal (mc_language_get (), "it"));
  CHECK (preferences () != NULL &&
         g_strcmp0 (gtk_window_get_title (GTK_WINDOW (preferences ())), "Preferenze") == 0);
  test_menus ();
  picture_of_preferences ("23-preferenze.png", 0);
  picture_of_preferences ("23-preferenze-pulsantiera.png", 2);
  choose_language ("en");
  CHECK (g_str_equal (mc_language_get (), "en"));

  gtk_dialog_response (GTK_DIALOG (preferences ()), GTK_RESPONSE_CLOSE);
  wait_ms (100);
  CHECK (preferences () == NULL);
  g_free (s->editor);
  s->editor = editor;
  g_free (s->terminal);
  s->terminal = terminal;
}

/* View > Bookmarks Bar and Disks Bar, and a bar that does not fit
 * scrolling sideways with the wheel. */
static gboolean
shown (const gchar *name)
{
  GtkWidget *widget = find_widget (window (), is_named, name);

  return widget != NULL && gtk_widget_get_visible (widget);
}

/* An arrow of a bar that can be clicked: both are there while the bar
 * does not fit, the one with nothing more to see is off. */
static gboolean
arrow_on (GtkWidget *arrow)
{
  return gtk_widget_get_visible (arrow) && gtk_widget_get_sensitive (arrow);
}

static void
test_bars (void)
{
  GActionGroup  *app = G_ACTION_GROUP (g_application_get_default ());
  GtkWidget     *scroller = find_widget (window (), is_named, "bookmark-scroller");
  GtkAdjustment *h;
  GdkEvent      *event;

  CHECK (shown ("bookmark-strip") && shown ("drive-strip"));

  /* The bars split where the panels do, and follow their divider. */
  {
    GtkWidget *panels = find_widget (window (), is_named, "panels");
    GtkWidget *bars = find_widget (window (), is_named, "bars");
    gint       before = gtk_paned_get_position (GTK_PANED (panels));

    CHECK (gtk_paned_get_position (GTK_PANED (bars)) == before);
    gtk_paned_set_position (GTK_PANED (panels), before - 120);
    wait_ms (200);
    CHECK (gtk_paned_get_position (GTK_PANED (bars)) == before - 120);
    gtk_paned_set_position (GTK_PANED (panels), before);
    wait_ms (200);
    CHECK (gtk_paned_get_position (GTK_PANED (bars)) == before);
  }

  /* Size, date and rights as wide in both panels, whatever the files:
   * the left one has a single folder, the right one a stick. */
  {
    gint k;

    for (k = 1; k <= 3; k++)
      CHECK (gtk_tree_view_column_get_width (
                 gtk_tree_view_get_column (GTK_TREE_VIEW (list_of (0)), k)) ==
             gtk_tree_view_column_get_width (
                 gtk_tree_view_get_column (GTK_TREE_VIEW (list_of (1)), k)));
  }
  g_action_group_change_action_state (app, "bookmark-bar",
                                      g_variant_new_boolean (FALSE));
  CHECK (!shown ("bookmark-strip") && shown ("drive-strip"));
  CHECK (!settings_get ()->bookmark_bar);
  g_action_group_change_action_state (app, "drive-bar",
                                      g_variant_new_boolean (FALSE));
  CHECK (!shown ("drive-strip") && !shown ("bars"));
  g_action_group_change_action_state (app, "bookmark-bar",
                                      g_variant_new_boolean (TRUE));
  g_action_group_change_action_state (app, "drive-bar",
                                      g_variant_new_boolean (TRUE));
  CHECK (shown ("bookmark-strip") && shown ("drive-strip") && shown ("bars"));

  /* The function keys: hidden and back; no name of theirs is ever cut, beside
   * the key or, where there is no room, under it. */
  g_action_group_change_action_state (app, "key-bar",
                                      g_variant_new_boolean (FALSE));
  CHECK (!shown ("key-bar") && !settings_get ()->key_bar);
  g_action_group_change_action_state (app, "key-bar",
                                      g_variant_new_boolean (TRUE));
  CHECK (shown ("key-bar"));
  {
    GtkWidget *bar = find_widget (window (), is_named, "key-bar");
    GtkStyleContext *style = gtk_widget_get_style_context (bar);
    gint       width, height;

    gtk_window_get_size (GTK_WINDOW (window ()), &width, &height);
    wait_ms (200);
    CHECK (!gtk_style_context_has_class (style, "mc-stacked"));
    CHECK (!any_word_cut (bar));
    gtk_window_resize (GTK_WINDOW (window ()), 500, height);
    wait_ms (500);
    take_snapshot ("key-bar-narrow.png");
    CHECK (gtk_style_context_has_class (style, "mc-stacked"));
    CHECK (!any_word_cut (bar));
    gtk_window_resize (GTK_WINDOW (window ()), width, height);
    wait_ms (500);
    CHECK (!gtk_style_context_has_class (style, "mc-stacked"));
  }

  /* No gap: without the bookmarks the disks start at the left. */
  g_action_group_change_action_state (app, "bookmark-bar",
                                      g_variant_new_boolean (FALSE));
  wait_ms (200);
  {
    GtkAllocation bars, drives;

    gtk_widget_get_allocation (find_widget (window (), is_named, "bars"), &bars);
    gtk_widget_get_allocation (find_widget (window (), is_named,
                                            "drive-strip"), &drives);
    CHECK (drives.x - bars.x < 20);
  }
  g_action_group_change_action_state (app, "bookmark-bar",
                                      g_variant_new_boolean (TRUE));

  /* The look taken from Total Commander: the extension in a column of
   * its own, <DIR> for a folder, what is marked out of what there is
   * under the list, the room left on the disk over it. */
  {
    gchar             *before = g_strdup (mc_panel_get_location (panel (0)));
    gchar             *uri = uri_of ("look");
    GtkTreeView       *view = GTK_TREE_VIEW (list_of (0));
    GtkTreeModel      *model = gtk_tree_view_get_model (view);
    GtkTreeIter        iter;
    gchar             *text, *first = NULL;
    gint               k;

    g_mkdir_with_parents (path_of ("look/folder.d"), 0755);
    write_file ("look/report.pdf", "12345");
    write_file ("look/archive.tar.gz", "xyz");
    write_file ("look/README", "ab");
    mc_panel_set_location (panel (0), uri);
    mc_panel_grab_focus (panel (0));

    text = row_text (0, "report.pdf", 7);
    CHECK (g_strcmp0 (text, "report") == 0);
    g_free (text);
    text = row_text (0, "report.pdf", 8);
    CHECK (g_strcmp0 (text, "pdf") == 0);
    g_free (text);
    text = row_text (0, "archive.tar.gz", 7);
    CHECK (g_strcmp0 (text, "archive.tar") == 0);
    g_free (text);
    text = row_text (0, "archive.tar.gz", 8);
    CHECK (g_strcmp0 (text, "gz") == 0);
    g_free (text);
    text = row_text (0, "README", 8);
    CHECK (g_strcmp0 (text, "") == 0);
    g_free (text);
    /* A folder keeps its whole name, dot and all. */
    text = row_text (0, "folder.d", 7);
    CHECK (g_strcmp0 (text, "folder.d") == 0);
    g_free (text);
    text = row_text (0, "folder.d", 8);
    CHECK (g_strcmp0 (text, "") == 0);
    g_free (text);
    CHECK (size_cell_says (0, "folder.d", "<DIR>"));

    text = status_text (0);
    CHECK (g_strcmp0 (text, "0 bytes / 10 bytes in 0 / 3 files, 0 / 1 folder")
           == 0);
    g_free (text);
    mc_panel_select_name (panel (0), "report.pdf");
    press_key (0, GDK_KEY_Insert);
    text = status_text (0);
    CHECK (g_strcmp0 (text, "5 bytes / 10 bytes in 1 / 3 files, 0 / 1 folder")
           == 0);
    if (g_strcmp0 (text, "5 bytes / 10 bytes in 1 / 3 files, 0 / 1 folder") != 0)
      g_printerr ("status: %s\n", text);
    g_free (text);
    mc_panel_select_name (panel (0), "report.pdf");
    press_key (0, GDK_KEY_Insert);

    /* Space marks the row and stays there: it opens neither a file nor
     * a folder, as Enter does. */
    mc_panel_select_name (panel (0), "folder.d");
    press_list_key (0, GDK_KEY_space, 0);
    CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), uri) == 0);
    CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
           g_str_equal (mc_panel_get_cursor_entry (panel (0))->name,
                        "folder.d"));
    text = status_text (0);
    CHECK (g_strcmp0 (text, "0 bytes / 10 bytes in 0 / 3 files, 1 / 1 folder")
           == 0);
    if (g_strcmp0 (text, "0 bytes / 10 bytes in 0 / 3 files, 1 / 1 folder") != 0)
      g_printerr ("status: %s\n", text);
    g_free (text);
    press_list_key (0, GDK_KEY_space, 0);
    text = status_text (0);
    CHECK (g_strcmp0 (text, "0 bytes / 10 bytes in 0 / 3 files, 0 / 1 folder")
           == 0);
    g_free (text);

    /* Shift+click marks from the cursor to the row clicked, down or up;
     * Shift+Down and Shift+Up mark and move on. By name the rows are
     * folder.d, archive.tar.gz (3 bytes), README (2), report.pdf (5). */
    mc_panel_select_name (panel (0), "archive.tar.gz");
    mc_panel_mark_through (panel (0), "report.pdf");
    text = status_text (0);
    CHECK (g_strcmp0 (text, "10 bytes / 10 bytes in 3 / 3 files, 0 / 1 folder")
           == 0);
    g_free (text);
    CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
           g_str_equal (mc_panel_get_cursor_entry (panel (0))->name,
                        "report.pdf"));
    press_list_key (0, GDK_KEY_a, GDK_CONTROL_MASK);
    press_list_key (0, GDK_KEY_KP_Multiply, 0);         /* all, inverted: none */
    mc_panel_select_name (panel (0), "report.pdf");
    mc_panel_mark_through (panel (0), "README");
    text = status_text (0);
    CHECK (g_strcmp0 (text, "7 bytes / 10 bytes in 2 / 3 files, 0 / 1 folder")
           == 0);
    g_free (text);
    press_list_key (0, GDK_KEY_a, GDK_CONTROL_MASK);
    press_list_key (0, GDK_KEY_KP_Multiply, 0);
    mc_panel_select_name (panel (0), "archive.tar.gz");
    press_list_key (0, GDK_KEY_Down, GDK_SHIFT_MASK);
    press_list_key (0, GDK_KEY_Down, GDK_SHIFT_MASK);
    text = status_text (0);
    CHECK (g_strcmp0 (text, "5 bytes / 10 bytes in 2 / 3 files, 0 / 1 folder")
           == 0);
    g_free (text);
    CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
           g_str_equal (mc_panel_get_cursor_entry (panel (0))->name,
                        "report.pdf"));
    press_list_key (0, GDK_KEY_Up, GDK_SHIFT_MASK);
    text = status_text (0);
    CHECK (g_strcmp0 (text, "10 bytes / 10 bytes in 3 / 3 files, 0 / 1 folder")
           == 0);
    if (g_strcmp0 (text, "10 bytes / 10 bytes in 3 / 3 files, 0 / 1 folder") != 0)
      g_printerr ("status: %s\n", text);
    g_free (text);
    CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
           g_str_equal (mc_panel_get_cursor_entry (panel (0))->name,
                        "README"));
    press_list_key (0, GDK_KEY_a, GDK_CONTROL_MASK);
    press_list_key (0, GDK_KEY_KP_Multiply, 0);

    /* The Name column can be dragged, and a double click on its edge
     * makes it as wide as the longest name: wider than the panel for a
     * name that does not fit, and Ext as narrow as its title allows. */
    {
      GtkTreeViewColumn *name_column = gtk_tree_view_get_column (view, 0);
      GtkTreeViewColumn *ext_column = gtk_tree_view_get_column (view, 2);
      gint               before_fit, ext_before;

      CHECK (gtk_tree_view_column_get_resizable (name_column));
      write_file ("look/a name so long that no panel of this window can "
                  "show it whole without scrolling sideways, whatever the "
                  "font and the theme, and then some more words to be "
                  "sure.txt", "long");
      mc_panel_reload (panel (0));
      wait_ms (200);
      before_fit = gtk_tree_view_column_get_width (name_column);
      mc_panel_fit_column (panel (0), "Name");
      wait_ms (200);
      CHECK (gtk_tree_view_column_get_width (name_column) > before_fit + 100);
      CHECK (gtk_tree_view_column_get_width (name_column) >
             gtk_widget_get_allocated_width (GTK_WIDGET (view)));
      gtk_tree_view_column_set_fixed_width (ext_column, 200);
      wait_ms (200);
      ext_before = gtk_tree_view_column_get_width (ext_column);
      mc_panel_fit_column (panel (0), "Ext");
      wait_ms (200);
      CHECK (ext_before >= 200);
      CHECK (gtk_tree_view_column_get_width (ext_column) < 100);
      /* as it was: the long name gone, the columns sized by themselves */
      g_unlink (path_of ("look/a name so long that no panel of this window "
                         "can show it whole without scrolling sideways, "
                         "whatever the font and the theme, and then some "
                         "more words to be sure.txt"));
      gtk_tree_view_column_set_fixed_width (name_column, -1);
      gtk_tree_view_column_set_fixed_width (ext_column, -1);
      mc_panel_reload (panel (0));
      wait_ms (200);
    }

    /* The menu of a right click on the column titles, and a choice of
     * "Size" in it: the column goes away, and comes back. The menu is
     * not shown (Broadway cannot): its signals are sent in GTK's order. */
    for (k = 0; k < 2; k++)
      {
        GtkWidget *menu = mc_panel_columns_popup (panel (0));
        GList     *items = gtk_container_get_children (GTK_CONTAINER (menu));
        GList     *l;
        GtkWidget *size_item = NULL;

        for (l = items; l != NULL; l = l->next)
          if (GTK_IS_MENU_ITEM (l->data) &&
              g_strcmp0 (gtk_menu_item_get_label (l->data), "_Size") == 0)
            size_item = l->data;
        g_list_free (items);
        CHECK (size_item != NULL);
        if (size_item != NULL)
          {
            /* What GTK does on a click in a menu that is up: it says
             * "deactivate" first, then activates the item, then says
             * "selection-done". */
            g_object_ref (menu);
            g_object_ref (size_item);
            g_signal_emit_by_name (menu, "deactivate");
            if (gtk_widget_get_parent (size_item) != NULL)
              gtk_menu_shell_activate_item (GTK_MENU_SHELL (menu), size_item,
                                            TRUE);
            g_object_unref (size_item);
            g_object_unref (menu);
          }
        wait_ms (100);
        CHECK (settings_get ()->column_size == (k == 1));
        CHECK (mc_panel_column_shown (panel (0), "Size") == (k == 1));
      }
    if (!settings_get ()->column_size)      /* whatever happened, back on */
      g_action_group_change_action_state (app, "column-size",
                                          g_variant_new_boolean (TRUE));

    /* The disk answers in the background. */
    for (k = 0; k < 40 && find_widget (mc_panel_get_widget (panel (0)),
                                       is_label_containing, " free of ") == NULL;
         k++)
      wait_ms (50);
    CHECK (find_widget (mc_panel_get_widget (panel (0)), is_label_containing,
                        " free of ") != NULL);

    /* A click on Ext sorts by extension: the file without one first,
     * then gz, then pdf; by name it is archive, README, report. */
    gtk_tree_view_column_clicked (gtk_tree_view_get_column (view, 2));
    if (gtk_tree_model_iter_nth_child (model, &iter, NULL, 2))
      gtk_tree_model_get (model, &iter, 1, &first, -1);
    CHECK (g_strcmp0 (first, "README") == 0);
    g_clear_pointer (&first, g_free);
    gtk_tree_view_column_clicked (gtk_tree_view_get_column (view, 0));
    if (gtk_tree_model_iter_nth_child (model, &iter, NULL, 2))
      gtk_tree_model_get (model, &iter, 1, &first, -1);
    CHECK (g_strcmp0 (first, "archive.tar.gz") == 0);
    g_free (first);
    wait_ms (200);
    take_snapshot ("25-look-commander.png");

    /* View > Columns > Ext takes the column away, in both panels. */
    CHECK (mc_panel_column_shown (panel (0), "Ext"));
    g_action_group_change_action_state (app, "column-ext",
                                        g_variant_new_boolean (FALSE));
    CHECK (!mc_panel_column_shown (panel (0), "Ext"));
    CHECK (!mc_panel_column_shown (panel (1), "Ext"));
    CHECK (!settings_get ()->column_ext);
    g_action_group_change_action_state (app, "column-ext",
                                        g_variant_new_boolean (TRUE));
    CHECK (mc_panel_column_shown (panel (1), "Ext"));

    mc_panel_set_location (panel (0), before);
    g_free (uri);
    g_free (before);
  }

  /* View > Columns: each one goes away and comes back, in both panels. */
  {
    static const gchar *const actions[] = { "column-size", "column-modified",
                                            "column-permissions" };
    static const gchar *const titles[] = { "Size", "Modified", "Permissions" };
    gint k;

    for (k = 0; k < 3; k++)
      {
        CHECK (mc_panel_column_shown (panel (0), titles[k]));
        g_action_group_change_action_state (app, actions[k],
                                            g_variant_new_boolean (FALSE));
        CHECK (!mc_panel_column_shown (panel (0), titles[k]));
        CHECK (!mc_panel_column_shown (panel (1), titles[k]));
        CHECK (mc_panel_column_shown (panel (0), "Name"));
        CHECK (k == 2 || mc_panel_column_shown (panel (0), titles[k + 1]));
      }
    wait_ms (300);
    take_snapshot ("23-only-names.png");
    CHECK (!settings_get ()->column_size && !settings_get ()->column_date &&
           !settings_get ()->column_mode);
    for (k = 0; k < 3; k++)
      g_action_group_change_action_state (app, actions[k],
                                          g_variant_new_boolean (TRUE));
    CHECK (mc_panel_column_shown (panel (1), "Permissions"));
  }

  /* A bar that does not fit: an arrow on the side with more to see,
   * none on the other; a click goes that way. */
  if (scroller != NULL)
    {
      GtkAdjustment *bh = gtk_scrolled_window_get_hadjustment (
          GTK_SCROLLED_WINDOW (scroller));
      GtkWidget     *left = find_widget (window (), is_named, "bookmark-left");
      GtkWidget     *right = find_widget (window (), is_named, "bookmark-right");

      /* The bar takes half the row: the bookmarks are made wider than
       * that. */
      GtkWidget     *content = gtk_bin_get_child (GTK_BIN (
          gtk_bin_get_child (GTK_BIN (scroller))));

      CHECK (left != NULL && right != NULL);
      gtk_widget_set_size_request (content, 4000, -1);
      wait_ms (300);
      CHECK (!arrow_on (left) && arrow_on (right));
      /* at the start of the bar: no arrow at all before the first button */
      CHECK (!gtk_widget_get_visible (left));
      CHECK (!arrow_on (find_widget (window (), is_named,
                                                   "drive-left")));
      take_snapshot ("24-bar-arrows.png");
      gtk_button_clicked (GTK_BUTTON (right));
      wait_ms (300);
      CHECK (gtk_adjustment_get_value (bh) > 0);
      CHECK (arrow_on (left));
      gtk_adjustment_set_value (bh, gtk_adjustment_get_upper (bh));
      wait_ms (300);
      CHECK (arrow_on (left) && !arrow_on (right));
      CHECK (!gtk_widget_get_visible (right));
      gtk_button_clicked (GTK_BUTTON (left));
      wait_ms (300);
      CHECK (arrow_on (right));
      gtk_adjustment_set_value (bh, 0);
      gtk_widget_set_size_request (content, -1, -1);
      wait_ms (300);
      CHECK (!gtk_widget_get_visible (left) && !gtk_widget_get_visible (right));
    }

  /* the wheel, down: the bar goes right */
  CHECK (scroller != NULL);
  if (scroller == NULL)
    return;
  h = gtk_scrolled_window_get_hadjustment (GTK_SCROLLED_WINDOW (scroller));
  gtk_adjustment_configure (h, 0, 0, 1000, 10, 100, 200);
  event = gdk_event_new (GDK_SCROLL);
  event->scroll.window = g_object_ref (gtk_widget_get_window (scroller));
  event->scroll.direction = GDK_SCROLL_DOWN;
  gtk_widget_event (scroller, event);
  CHECK (gtk_adjustment_get_value (h) > 0);
  event->scroll.direction = GDK_SCROLL_UP;
  gtk_widget_event (scroller, event);
  CHECK (gtk_adjustment_get_value (h) == 0);
  gdk_event_free (event);
}

static void
test_drives (void)
{
  GtkWidget *stick, *bar;
  gchar     *uri = uri_of ("stick");
  gchar     *inside = uri_of ("stick/photos");
  gchar     *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  gchar     *text;

  write_file ("stick/photos/one.jpg", "x");
  mc_window_set_drives_source (fake_drives);
  mc_window_refresh_drives (window ());
  bar = find_widget (window (), is_named, "drive-bar");
  stick = bar != NULL ? find_widget (bar, is_button_labelled, "STICK") : NULL;
  CHECK (stick != NULL);
  CHECK (bar != NULL && find_widget (bar, is_button_labelled, "Backup disk") != NULL);
  /* beside its name the picture of its kind, the program's own: the
   * theme draws a USB disk, an NVMe one and a SATA one all alike */
  if (stick != NULL)
    {
      GtkWidget *image = gtk_button_get_image (GTK_BUTTON (stick));
      GIcon     *icon = NULL;

      if (image != NULL)
        gtk_image_get_gicon (GTK_IMAGE (image), &icon, NULL);
      CHECK (icon != NULL && G_IS_THEMED_ICON (icon) &&
             g_str_equal (g_themed_icon_get_names (G_THEMED_ICON (icon))[0],
                          "mc-drive-hdd-symbolic"));
    }

  /* a click: the active panel shows the stick */
  mc_panel_grab_focus (panel (1));
  if (stick != NULL)
    gtk_button_clicked (GTK_BUTTON (stick));
  CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), uri) == 0);

  test_menus ();
  test_preferences ();
  test_bars ();
  test_search_keys ();
  test_single_panel ();

  /* Eject, from the stick's menu: a panel inside it goes home first */
  mc_panel_set_location (panel (0), inside);
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "drive-eject",
                                  g_variant_new_uint32 (0));
  wait_ms (200);
  CHECK (fake_asked != NULL && g_str_equal (fake_asked->str, "eject STICK;"));
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), home) == 0);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), home) == 0);
  text = text_in_widget (activity_strip ());
  CHECK (text != NULL && strstr (text, "Ejected “STICK”") != NULL);
  g_free (text);

  /* the disk that is not mounted cannot be ejected or unmounted */
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "drive-unmount",
                                  g_variant_new_uint32 (1));
  g_action_group_activate_action (G_ACTION_GROUP (window ()), "drive-eject",
                                  g_variant_new_uint32 (1));
  wait_ms (100);
  CHECK (g_str_equal (fake_asked->str, "eject STICK;"));

  /* The language changes, or the window closes, before the answer comes. */
  {
    GtkWidget *other = mc_window_new (app);

    g_action_group_activate_action (G_ACTION_GROUP (other), "drive-eject",
                                    g_variant_new_uint32 (0));
    other = mc_window_replace (other);
    wait_ms (200);
    CHECK (logged (other, "Ejected “STICK”"));
    g_action_group_activate_action (G_ACTION_GROUP (other), "drive-eject",
                                    g_variant_new_uint32 (0));
    gtk_widget_destroy (other);
    wait_ms (200);
    CHECK (g_str_equal (fake_asked->str,
                        "eject STICK;eject STICK;eject STICK;"));
  }

  test_drive_menu ();
  test_dates ();

  mc_window_set_drives_source (NULL);
  g_free (uri);
  g_free (inside);
  g_free (home);
}

/* Another program changes the folder shown: the panel follows by itself. */
static void
test_auto_refresh (void)
{
  gchar *watched = uri_of ("watched");
  gchar *sub = uri_of ("watched/sub");
  gchar *x = path_of ("watched/sub/x");
  gchar *subdir = path_of ("watched/sub");
  guint  before;

  gchar *sub_gone_parent = uri_of ("elsewhere");
  guint  other_count;

  write_file ("elsewhere/one", "1\n");
  write_file ("watched/a.txt", "a\n");
  write_file ("watched/sub/x", "x\n");
  mc_panel_set_location (panel (0), sub_gone_parent);
  other_count = mc_panel_get_n_entries (panel (0));
  mc_panel_set_location (panel (0), watched);
  mc_panel_set_location (panel (1), sub);
  before = mc_panel_get_n_entries (panel (0));

  write_file ("watched/b.txt", "b\n");
  wait_ms (1500);
  CHECK (mc_panel_get_n_entries (panel (0)) == before + 1);

  /* the folder shown is deleted: the panel goes to the one above */
  g_remove (x);
  g_rmdir (subdir);
  wait_ms (1500);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (1)), watched) == 0);
  CHECK (mc_panel_get_n_entries (panel (0)) == before);   /* "sub" gone */

  /* read again in a worker thread: the change shows when it is read */
  write_file ("watched/c.txt", "c\n");
  mc_panel_refresh_in_background (panel (0));
  wait_ms (300);
  CHECK (mc_panel_get_n_entries (panel (0)) == before + 1);

  /* ... but not in a panel that went elsewhere meanwhile */
  write_file ("watched/d.txt", "d\n");
  mc_panel_refresh_in_background (panel (0));
  mc_panel_set_location (panel (0), sub_gone_parent);
  wait_ms (300);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), sub_gone_parent) == 0);
  CHECK (mc_panel_get_n_entries (panel (0)) == other_count);

  g_free (watched);
  g_free (sub);
  g_free (x);
  g_free (subdir);
  g_free (sub_gone_parent);
}

/* Drag and drop, through what the panel's handlers do with the mouse:
 * the locations a drag carries, and a drop on a panel or on a folder. */
static void
test_drag_and_drop (void)
{
  gchar  *here = uri_of ("dnd");
  gchar  *there = uri_of ("dnd2");
  gchar **uris;
  gchar  *moved;

  write_file ("dnd/a.txt", "a\n");
  write_file ("dnd/sub/.keep", "");
  write_file ("dnd2/.keep", "");
  mc_panel_set_location (panel (0), here);
  mc_panel_set_location (panel (1), there);
  mc_panel_grab_focus (panel (0));
  mc_panel_select_name (panel (0), "a.txt");

  uris = mc_panel_get_drag_uris (panel (0));
  CHECK (g_strv_length (uris) == 1 && g_str_has_suffix (uris[0], "/dnd/a.txt"));

  /* on the other panel: a copy */
  mc_panel_drop_uris (panel (1), (const gchar *const *) uris, NULL, FALSE);
  wait_ms (800);
  CHECK (has_content ("dnd2/a.txt", "a\n"));
  CHECK (has_content ("dnd/a.txt", "a\n"));

  /* on its own folder: nothing at all, not even a complaint */
  mc_panel_drop_uris (panel (0), (const gchar *const *) uris, NULL, TRUE);
  wait_ms (300);
  CHECK (open_dialog () == NULL);
  CHECK (!notice_says ("onto itself"));
  CHECK (has_content ("dnd/a.txt", "a\n"));

  /* on a folder of the list, with Shift: moved into it */
  mc_panel_drop_uris (panel (0), (const gchar *const *) uris, "sub", TRUE);
  wait_ms (800);
  CHECK (has_content ("dnd/sub/a.txt", "a\n"));
  CHECK (!exists ("dnd/a.txt"));
  g_strfreev (uris);

  /* already there: the question of F5, answered "Skip" */
  write_file ("dnd/sub/a.txt", "changed\n");
  moved = uri_of ("dnd/sub/a.txt");
  {
    const gchar *again[] = { moved, NULL };

    answer_later (300, GTK_RESPONSE_NO);
    mc_panel_drop_uris (panel (1), again, NULL, FALSE);
    wait_ms (800);
  }
  CHECK (has_content ("dnd2/a.txt", "a\n"));

  g_free (moved);
  g_free (here);
  g_free (there);
}

/* Ctrl+C, Ctrl+X and Ctrl+V: what is copied goes where it is pasted,
 * whichever panel that is, and the other panel has no say. */
static void
test_clipboard (void)
{
  gchar *here = uri_of ("clip");
  gchar *there = uri_of ("clip2");
  gchar *third = uri_of ("clip3");

  write_file ("clip/a.txt", "a\n");
  write_file ("clip/b.txt", "b\n");
  write_file ("clip2/.keep", "");
  write_file ("clip3/.keep", "");
  mc_panel_set_location (panel (0), here);
  mc_panel_set_location (panel (1), there);
  /* Through the other panel: a list that has the focus already does not
   * become the active one by being asked again. */
  send_window_focus (TRUE);
  mc_panel_grab_focus (panel (1));
  wait_ms (200);
  mc_panel_grab_focus (panel (0));
  wait_ms (200);

  /* copied in one folder, pasted in the same panel after going elsewhere:
   * not in the other panel */
  mc_panel_select_name (panel (0), "a.txt");
  wait_ms (200);     /* the commands follow the cursor a moment later */
  press_modified_key (0, GDK_KEY_c, GDK_CONTROL_MASK);
  CHECK (notice_says ("1 item copied"));
  mc_panel_set_location (panel (0), third);
  wait_ms (300);
  press_modified_key (0, GDK_KEY_v, GDK_CONTROL_MASK);
  wait_ms (800);
  CHECK (has_content ("clip3/a.txt", "a\n"));
  CHECK (has_content ("clip/a.txt", "a\n"));
  CHECK (!exists ("clip2/a.txt"));

  /* pasted where the original is: a copy beside it */
  mc_panel_set_location (panel (0), here);
  wait_ms (300);
  press_modified_key (0, GDK_KEY_v, GDK_CONTROL_MASK);
  wait_ms (800);
  CHECK (has_content ("clip/a (copy).txt", "a\n"));
  CHECK (has_content ("clip/a.txt", "a\n"));

  /* two at once, pasted where they are: a copy beside each */
  mc_panel_select_name (panel (0), "a.txt");
  press_key (0, GDK_KEY_Insert);
  mc_panel_select_name (panel (0), "b.txt");
  press_key (0, GDK_KEY_Insert);
  wait_ms (200);
  CHECK (selection_length (0) == 2);
  press_modified_key (0, GDK_KEY_c, GDK_CONTROL_MASK);
  CHECK (notice_says ("2 items copied"));
  press_modified_key (0, GDK_KEY_v, GDK_CONTROL_MASK);
  wait_ms (800);
  CHECK (has_content ("clip/a (copy 2).txt", "a\n"));
  CHECK (has_content ("clip/b (copy).txt", "b\n"));
  CHECK (has_content ("clip/a.txt", "a\n") && has_content ("clip/b.txt", "b\n"));
  CHECK (!notice_says ("onto itself"));
  /* the marks go with the folder: away and back */
  mc_panel_set_location (panel (0), third);
  mc_panel_set_location (panel (0), here);
  wait_ms (300);
  CHECK (selection_length (0) <= 1);

  /* cut, and pasted in the other panel: moved, once */
  mc_panel_select_name (panel (0), "b.txt");
  wait_ms (200);
  press_modified_key (0, GDK_KEY_x, GDK_CONTROL_MASK);
  CHECK (notice_says ("1 item cut"));
  mc_panel_grab_focus (panel (1));
  wait_ms (200);
  press_modified_key (1, GDK_KEY_v, GDK_CONTROL_MASK);
  wait_ms (800);
  CHECK (has_content ("clip2/b.txt", "b\n"));
  CHECK (!exists ("clip/b.txt"));
  CHECK (has_content ("clip/a.txt", "a\n"));      /* only what was cut */
  /* what was moved is no longer where the clipboard says: nothing more
   * comes */
  mc_panel_set_location (panel (1), third);
  wait_ms (300);
  press_modified_key (1, GDK_KEY_v, GDK_CONTROL_MASK);
  wait_ms (800);
  CHECK (!exists ("clip3/b.txt"));
  CHECK (has_content ("clip2/b.txt", "b\n"));

  /* on "..": nothing to copy, and the key says why */
  mc_panel_grab_focus (panel (0));
  press_key (0, GDK_KEY_Home);
  wait_ms (200);
  CHECK (!command_on ("clip-copy"));
  press_modified_key (0, GDK_KEY_c, GDK_CONTROL_MASK);
  CHECK (notice_says ("Nothing to act on"));

  g_free (here);
  g_free (there);
  g_free (third);
}

/* View > One Panel: the other panel goes, and the bookmarks and the disks
 * of the bars stand in a column at the left of the one that stays. */
/* The box of the search by name, when it is open. */
static GtkWidget *
search_box (void)
{
  GList     *all = gtk_window_list_toplevels (), *l;
  GtkWidget *found = NULL;

  for (l = all; l != NULL && found == NULL; l = l->next)
    if (gtk_window_get_window_type (l->data) == GTK_WINDOW_POPUP &&
        gtk_widget_get_visible (l->data) &&
        find_widget (l->data, is_type, GSIZE_TO_POINTER (GTK_TYPE_ENTRY)) != NULL)
      found = l->data;
  g_list_free (all);
  return found;
}

static void
search_key (GtkWidget *box, guint keyval)
{
  GdkEvent *event = gdk_event_new (GDK_KEY_PRESS);
  GdkSeat  *seat = gdk_display_get_default_seat (gdk_display_get_default ());
  GdkKeymapKey *keys = NULL;
  gint          n_keys;

  event->any.window = g_object_ref (gtk_widget_get_window (box));
  event->any.send_event = TRUE;
  gdk_event_set_device (event, gdk_seat_get_keyboard (seat));
  event->key.keyval = keyval;
  /* as a real key: the window matches its shortcuts on the hardware code */
  if (gdk_keymap_get_entries_for_keyval (
          gdk_keymap_get_for_display (gdk_display_get_default ()), keyval,
          &keys, &n_keys) && n_keys > 0)
    {
      event->key.hardware_keycode = keys[0].keycode;
      event->key.group = keys[0].group;
    }
  g_free (keys);
  gtk_widget_event (box, event);
  gdk_event_free (event);
}

/* A turn of the wheel over the grid of the large icons. */
static void
grid_wheel (GtkWidget *grid, GdkScrollDirection direction, gdouble delta_y,
            GdkModifierType state)
{
  GdkEvent *event = gdk_event_new (GDK_SCROLL);
  GdkSeat  *seat = gdk_display_get_default_seat (gdk_display_get_default ());

  event->any.window = g_object_ref (gtk_widget_get_window (grid));
  event->any.send_event = TRUE;
  gdk_event_set_device (event, gdk_seat_get_pointer (seat));
  event->scroll.direction = direction;
  event->scroll.delta_y = delta_y;
  event->scroll.state = state;
  event->scroll.x = 20;
  event->scroll.y = 20;
  gtk_widget_event (grid, event);
  gdk_event_free (event);
}

/* A key for the grid of the large icons. */
static void
grid_key_with (GtkWidget *grid, guint keyval, GdkModifierType state)
{
  GdkEvent *event = gdk_event_new (GDK_KEY_PRESS);
  GdkSeat  *seat = gdk_display_get_default_seat (gdk_display_get_default ());

  GdkKeymapKey *keys = NULL;
  gint          n_keys;

  event->any.window = g_object_ref (gtk_widget_get_window (grid));
  event->any.send_event = TRUE;
  gdk_event_set_device (event, gdk_seat_get_keyboard (seat));
  event->key.keyval = keyval;
  event->key.state = state;
  /* GTK finds what Enter does from the hardware code */
  if (gdk_keymap_get_entries_for_keyval (
          gdk_keymap_get_for_display (gdk_display_get_default ()), keyval,
          &keys, &n_keys) && n_keys > 0)
    {
      event->key.hardware_keycode = keys[0].keycode;
      event->key.group = keys[0].group;
    }
  g_free (keys);
  gtk_widget_event (grid, event);
  gdk_event_free (event);
}

static void
grid_key (GtkWidget *grid, guint keyval)
{
  grid_key_with (grid, keyval, 0);
}

/* Is the question open? Noted, and taken back. */
static gboolean
note_sheet_and_cancel (gpointer seen)
{
  if (open_sheet () != NULL)
    {
      *(gboolean *) seen = TRUE;
      mc_sheet_respond (open_sheet (), GTK_RESPONSE_CANCEL);
    }
  return G_SOURCE_REMOVE;
}

/* A few letters find a name, in a little box that keeps the keyboard: a
 * function key there closes the box and does what it does in the panel. F2
 * right after finding the name renames it. */
static void
test_search_keys (void)
{
  gchar     *folder = uri_of ("sinistra");
  GtkWidget *list = list_of (0), *box;
  gboolean   started = FALSE, asked = FALSE;

  write_file ("sinistra/quale.txt", "x\n");
  send_window_focus (TRUE);
  mc_panel_set_location (panel (0), folder);
  mc_panel_grab_focus (panel (0));
  wait_ms (300);
  mc_panel_select_name (panel (0), "quale.txt");
  wait_ms (100);
  CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
         g_strcmp0 (mc_panel_get_cursor_entry (panel (0))->name,
                    "quale.txt") == 0);
  CHECK (open_sheet () == NULL && search_box () == NULL);
  g_signal_emit_by_name (list, "start-interactive-search", &started);
  wait_ms (200);
  box = search_box ();
  CHECK (started && box != NULL);
  if (box != NULL)
    {
      /* a letter stays in the box */
      search_key (box, GDK_KEY_q);
      wait_ms (100);
      CHECK (search_box () == box && open_sheet () == NULL);
      g_timeout_add (600, note_sheet_and_cancel, &asked);
      search_key (box, GDK_KEY_F2);
      wait_ms (1000);
      CHECK (search_box () == NULL);
      CHECK (asked);                    /* Rename "quale.txt" */
      CHECK (open_sheet () == NULL);
      CHECK (exists ("sinistra/quale.txt"));
    }
  {
    gchar *path = path_of ("sinistra/quale.txt");

    g_remove (path);
    g_free (path);
  }
  mc_panel_reload (panel (0));
  wait_ms (200);
  g_free (folder);
}

static void
test_single_panel (void)
{
  GtkWidget *places = find_widget (window (), is_named, "places");
  GtkWidget *box = find_widget (window (), is_named, "places-box");
  GtkWidget *bars = find_widget (window (), is_named, "bars");
  GtkWidget *stick;
  gchar     *stick_uri = uri_of ("stick");
  gchar     *elsewhere = uri_of ("sinistra");

  CHECK (places != NULL && box != NULL && bars != NULL);
  if (places == NULL || box == NULL || bars == NULL)
    return;
  CHECK (!gtk_widget_get_visible (places) && gtk_widget_get_visible (bars));
  send_window_focus (TRUE);
  mc_panel_grab_focus (panel (1));
  wait_ms (200);
  mc_panel_grab_focus (panel (0));
  wait_ms (200);
  mc_panel_set_location (panel (0), elsewhere);

  g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                      g_variant_new_boolean (TRUE));
  wait_ms (400);
  CHECK (settings_get ()->single_panel);
  CHECK (gtk_widget_get_visible (places) && !gtk_widget_get_visible (bars));
  CHECK (gtk_widget_get_mapped (list_of (0)) && !gtk_widget_get_mapped (list_of (1)));
  CHECK (find_widget (box, is_place, "Home") != NULL);
  stick = find_widget (box, is_place, "STICK");
  CHECK (stick != NULL);
  CHECK (find_widget (box, is_place, "Backup disk") != NULL);
  /* what is not mounted says so, what is says how much room it has */
  CHECK (find_widget (find_widget (box, is_place, "Backup disk"),
                      is_label_containing, "Not mounted") != NULL);
  WAIT_FOR (find_widget (stick, is_label_containing, " free of ") != NULL);
  CHECK (find_widget (stick, is_label_containing, " free of ") != NULL);
  take_snapshot ("32-single-panel.png");

  /* the row of the folder the panel is in is marked, and only that one */
  {
    gchar     *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
    gchar     *was = g_strdup (mc_panel_get_location (panel (0)));
    GtkWidget *row = find_widget (box, is_place, "Home");

    CHECK (!is_here (row) && !is_here (stick));
    mc_panel_set_location (panel (0), home);
    WAIT_FOR (is_here (row));
    CHECK (is_here (row) && !is_here (stick));
    mc_panel_set_location (panel (0), stick_uri);
    WAIT_FOR (is_here (stick));
    CHECK (is_here (stick) && !is_here (row));
    mc_panel_set_location (panel (0), was);
    WAIT_FOR (!is_here (stick));
    CHECK (!is_here (stick) && !is_here (row));
    g_free (was);
    g_free (home);
  }

  /* the wastebasket is a place of its own, whatever bookmarks were saved */
  if (mc_op_trash_browsable ())
    {
      GtkWidget *trash = find_widget (box, is_place, "Wastebasket");

      CHECK (trash != NULL);
      CHECK (trash != NULL &&
             find_widget (trash, is_named, "trash-picture") != NULL);
    }

  /* a disk with two parts is one thing: its name once, how many parts are
   * mounted, one button that sends the whole disk away, its parts inside */
  {
    GtkWidget *away, *part;

    write_file ("t7/data/a.txt", "a");
    write_file ("t7/boot/b.txt", "b");
    mc_drives_set_power (&fake_power);
    mc_window_set_drives_source (usb_drives);
    mc_window_refresh_drives (window ());
    wait_ms (300);
    box = find_widget (window (), is_named, "places-box");
    CHECK (find_widget (box, is_label_containing, "Fake_T7") != NULL);
    CHECK (find_widget (box, is_label_containing, "2 of 2 mounted") != NULL);
    part = find_widget (box, is_place, "T7_data");
    CHECK (part != NULL && find_widget (box, is_place, "T7 boot") != NULL);
    away = find_widget (box, is_named, "disk-away");
    CHECK (away != NULL);
    if (away != NULL && part != NULL)
      {
        const gchar *action = g_object_get_data (G_OBJECT (away),
                                                 "mc-away-action");

        CHECK (g_strcmp0 (action, "drive-power-off") == 0);
        /* outside its parts: a click on it does not open one */
        CHECK (!gtk_widget_is_ancestor (away, part));
      }
    WAIT_FOR (find_widget (part, is_label_containing, " free of ") != NULL);
    take_snapshot ("32-single-panel-disk.png");
    CHECK (find_widget (part, is_label_containing, " free of ") != NULL);
    /* a click on the name of the disk hides its parts, and it is remembered;
     * the disk then says "you are here" for them; a click brings them back */
    {
      GtkWidget *toggle = find_widget (box, is_named, "disk-toggle");
      gchar     *inside = uri_of ("t7/data");
      gchar     *was = g_strdup (mc_panel_get_location (panel (0)));

      CHECK (toggle != NULL);
      if (toggle != NULL)
        {
          gtk_button_clicked (GTK_BUTTON (toggle));
          wait_ms (300);
          box = find_widget (window (), is_named, "places-box");
          toggle = find_widget (box, is_named, "disk-toggle");
          CHECK (toggle != NULL);
          CHECK (find_widget (box, is_place, "T7_data") == NULL);
          CHECK (find_widget (box, is_place, "T7 boot") == NULL);
          CHECK (find_widget (box, is_named, "disk-away") != NULL);
          CHECK (settings_get ()->closed_disks != NULL &&
                 g_strv_contains (
                     (const gchar *const *) settings_get ()->closed_disks,
                     "Fake_T7"));
          CHECK (!is_here (toggle));
          mc_panel_set_location (panel (0), inside);
          WAIT_FOR (is_here (toggle));
          CHECK (is_here (toggle));
          gtk_button_clicked (GTK_BUTTON (toggle));
          wait_ms (300);
          box = find_widget (window (), is_named, "places-box");
          toggle = find_widget (box, is_named, "disk-toggle");
          part = find_widget (box, is_place, "T7_data");
          away = find_widget (box, is_named, "disk-away");
          CHECK (part != NULL && away != NULL);
          WAIT_FOR (is_here (part));
          CHECK (is_here (part) && !is_here (toggle));
          CHECK (settings_get ()->closed_disks == NULL ||
                 settings_get ()->closed_disks[0] == NULL);
          mc_panel_set_location (panel (0), was);
          wait_ms (200);
        }
      g_free (was);
      g_free (inside);
    }
    /* the same with the keyboard: Tab is on the place one is in, the arrows
     * go through the column, Enter closes the disk and one stays on it */
    {
      gint k;

      press_key (0, GDK_KEY_Tab);
      CHECK (place_with_keyboard () != NULL);
      press_in (window (), GDK_KEY_Home);
      for (k = 0; k < 40 && g_strcmp0 (place_with_keyboard (), "Fake_T7") != 0;
           k++)
        press_in (window (), GDK_KEY_Down);
      CHECK (g_strcmp0 (place_with_keyboard (), "Fake_T7") == 0);
      take_snapshot ("places-keyboard.png");
      /* the Menu key: to send the disk away, and what a part of it can do */
      menu_key (GDK_KEY_Menu);
      CHECK (close_place_menu () == 1);
      press_in (window (), GDK_KEY_Down);
      menu_key (GDK_KEY_Menu);
      CHECK (close_place_menu () > 2);
      CHECK (g_strcmp0 (place_with_keyboard (), "T7_data") == 0);
      press_in (window (), GDK_KEY_Up);
      press_in (window (), GDK_KEY_Return);
      wait_ms (200);
      box = find_widget (window (), is_named, "places-box");
      CHECK (find_widget (box, is_place, "T7_data") == NULL);
      CHECK (g_strcmp0 (place_with_keyboard (), "Fake_T7") == 0);
      press_in (window (), GDK_KEY_Return);
      wait_ms (200);
      CHECK (g_strcmp0 (place_with_keyboard (), "Fake_T7") == 0);
      /* no command on the file of the panel from here */
      press_in (window (), GDK_KEY_F8);
      CHECK (open_sheet () == NULL);
      /* Enter on a part: the panel is there, and the keyboard with it */
      {
        gchar *was = g_strdup (mc_panel_get_location (panel (0)));
        gchar *inside = uri_of ("t7/data");

        press_in (window (), GDK_KEY_Down);
        CHECK (g_strcmp0 (place_with_keyboard (), "T7_data") == 0);
        press_in (window (), GDK_KEY_Return);
        wait_ms (300);
        CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), inside) == 0);
        CHECK (place_with_keyboard () == NULL);
        /* back in, on it; Esc leaves things as they are */
        press_key (0, GDK_KEY_Tab);
        CHECK (g_strcmp0 (place_with_keyboard (), "T7_data") == 0);
        press_in (window (), GDK_KEY_Down);
        press_in (window (), GDK_KEY_Escape);
        CHECK (place_with_keyboard () == NULL);
        CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), inside) == 0);
        mc_panel_set_location (panel (0), was);
        wait_ms (200);
        g_free (inside);
        g_free (was);
      }
      box = find_widget (window (), is_named, "places-box");
      part = find_widget (box, is_place, "T7_data");
      away = find_widget (box, is_named, "disk-away");
      CHECK (part != NULL && away != NULL);
    }
    /* under its disk a part says its state with the dot, not in words */
    CHECK (find_widget (part, is_label_containing, "Not mounted") == NULL);
    /* the button asks first, and Cancel leaves the disk where it is */
    if (away != NULL)
      {
        if (fake_asked == NULL)
          fake_asked = g_string_new (NULL);
        g_string_truncate (fake_asked, 0);
        g_free (captured);
        captured = NULL;
        answer_later (300, GTK_RESPONSE_CANCEL);
        gtk_button_clicked (GTK_BUTTON (away));
        wait_ms (300);
        CHECK (captured != NULL && strstr (captured, "T7_data") != NULL);
        CHECK (fake_asked->len == 0);
        answer_later (300, GTK_RESPONSE_YES);
        gtk_button_clicked (GTK_BUTTON (away));
        wait_ms (400);
        CHECK (strstr (fake_asked->str, "power off /disks/T7;") != NULL);
        g_string_truncate (fake_asked, 0);
      }
    /* the small button that unmounts a part: there when the mouse is on the
     * row, and it does not open what it unmounts */
    {
      GtkWidget *unmount;

      /* the column was made again when the disk went */
      mc_window_refresh_drives (window ());
      wait_ms (300);
      box = find_widget (window (), is_named, "places-box");
      part = find_widget (box, is_place, "T7_data");
      CHECK (part != NULL);
      unmount = part != NULL ? find_widget (gtk_widget_get_parent (part),
                                            is_named, "drive-unmount") : NULL;
      CHECK (unmount != NULL && !gtk_widget_is_ancestor (unmount, part));
      if (unmount != NULL)
        {
          GdkEvent *cross = gdk_event_new (GDK_ENTER_NOTIFY);
          gboolean  handled;

          cross->crossing.window = g_object_ref (gtk_widget_get_window (part));
          CHECK (gtk_widget_get_opacity (unmount) < 0.1);
          g_signal_emit_by_name (part, "enter-notify-event", cross, &handled);
          CHECK (gtk_widget_get_opacity (unmount) > 0.9);
          cross->type = GDK_LEAVE_NOTIFY;
          g_signal_emit_by_name (part, "leave-notify-event", cross, &handled);
          CHECK (gtk_widget_get_opacity (unmount) < 0.1);
          gdk_event_free (cross);
          g_string_truncate (fake_asked, 0);
          gtk_button_clicked (GTK_BUTTON (unmount));
          wait_ms (300);
          CHECK (g_str_equal (fake_asked->str, "unmount T7_data;"));
          g_string_truncate (fake_asked, 0);
        }
    }
    mc_drives_set_power (NULL);
    mc_window_refresh_drives (window ());
    wait_ms (300);
    box = find_widget (window (), is_named, "places-box");
    /* GIO does not say that this disk can be sent away: no button then */
    CHECK (find_widget (box, is_named, "disk-away") == NULL);
    mc_window_set_drives_source (fake_drives);
    mc_window_refresh_drives (window ());
    wait_ms (300);
    box = find_widget (window (), is_named, "places-box");
    stick = find_widget (box, is_place, "STICK");
    CHECK (stick != NULL);
  }

  /* Large icons, for the one panel: the same rows in a grid, with the same
   * cursor, marks and keys; a picture is shown as itself. */
  {
    GtkWidget *grid = find_widget (mc_panel_get_widget (panel (0)), is_named,
                                   "panel-icons");
    gchar     *folder = uri_of ("icone"), *png = path_of ("icone/foto.png");
    GdkPixbuf *picture = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 320, 200);
    guint      waited;

    write_file ("icone/uno.txt", "uno\n");
    write_file ("icone/sotto/dentro.txt", "dentro\n");
    gdk_pixbuf_fill (picture, 0x3366ccff);
    CHECK (gdk_pixbuf_save (picture, png, "png", NULL, NULL));
    g_object_unref (picture);
    mc_panel_set_location (panel (0), folder);
    wait_ms (300);
    mc_panel_select_name (panel (0), "uno.txt");
    CHECK (grid != NULL && !mc_panel_get_icons (panel (0)));
    CHECK (mc_panel_get_n_thumbnails (panel (0)) == 0);

    /* the selector of the toolbar: on with the one panel, and it says its
     * key; a click on it is the grid */
    {
      GtkWidget *button = find_widget (window (), is_tool_for,
                                       "app.icons-view");
      gchar     *tip = tooltip_of ("app.icons-view");

      CHECK (button != NULL && gtk_widget_get_sensitive (button));
      CHECK (tip != NULL && strstr (tip, "Ctrl+I") != NULL &&
             strstr (tip, "Ctrl+P") == NULL);
      g_free (tip);
      if (button != NULL)
        g_signal_emit_by_name (gtk_bin_get_child (GTK_BIN (button)),
                               "clicked");
    }
    wait_ms (400);
    CHECK (settings_get ()->icons_view);
    CHECK (mc_panel_get_icons (panel (0)));
    CHECK (grid != NULL && gtk_widget_get_mapped (grid) &&
           !gtk_widget_get_mapped (list_of (0)));
    /* the cursor is where it was */
    CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
           g_strcmp0 (mc_panel_get_cursor_entry (panel (0))->name,
                      "uno.txt") == 0);
    for (waited = 0; waited < 3000 &&
                     mc_panel_get_n_thumbnails (panel (0)) == 0; waited += 100)
      wait_ms (100);
    CHECK (mc_panel_get_n_thumbnails (panel (0)) == 1);
    take_snapshot ("33-large-icons.png");

    if (grid != NULL)
      {
        mc_panel_grab_focus (panel (0));
        CHECK (gtk_widget_has_focus (grid));
        /* Ctrl and +: larger, in four steps and no further; the picture is
         * drawn again for the new size; Ctrl and 0: as at first */
        CHECK (mc_panel_get_icon_size (panel (0)) == 64);
        grid_key_with (grid, GDK_KEY_plus, GDK_CONTROL_MASK);
        CHECK (mc_panel_get_icon_size (panel (0)) == 96);
        CHECK (settings_get ()->icon_size == 96);
        for (waited = 0; waited < 3000 &&
                         mc_panel_get_n_thumbnails (panel (0)) == 0;
             waited += 100)
          wait_ms (100);
        CHECK (mc_panel_get_n_thumbnails (panel (0)) == 1);
        CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
               g_strcmp0 (mc_panel_get_cursor_entry (panel (0))->name,
                          "uno.txt") == 0);
        grid_key_with (grid, GDK_KEY_plus, GDK_CONTROL_MASK);
        grid_key_with (grid, GDK_KEY_plus, GDK_CONTROL_MASK);
        CHECK (mc_panel_get_icon_size (panel (0)) == 128);
        wait_ms (300);
        take_snapshot ("33-large-icons-128.png");
        grid_key_with (grid, GDK_KEY_minus, GDK_CONTROL_MASK);
        grid_key_with (grid, GDK_KEY_minus, GDK_CONTROL_MASK);
        grid_key_with (grid, GDK_KEY_minus, GDK_CONTROL_MASK);
        grid_key_with (grid, GDK_KEY_minus, GDK_CONTROL_MASK);
        CHECK (mc_panel_get_icon_size (panel (0)) == 48);
        grid_key_with (grid, GDK_KEY_0, GDK_CONTROL_MASK);
        CHECK (mc_panel_get_icon_size (panel (0)) == 64);
        wait_ms (300);

        /* Ctrl and the wheel do the same: up is larger, down smaller, a
         * touchpad after a whole notch of small moves; without Ctrl the
         * wheel is the grid's, to scroll */
        grid_wheel (grid, GDK_SCROLL_UP, 0, GDK_CONTROL_MASK);
        CHECK (mc_panel_get_icon_size (panel (0)) == 96);
        CHECK (settings_get ()->icon_size == 96);
        grid_wheel (grid, GDK_SCROLL_DOWN, 0, GDK_CONTROL_MASK);
        grid_wheel (grid, GDK_SCROLL_DOWN, 0, GDK_CONTROL_MASK);
        CHECK (mc_panel_get_icon_size (panel (0)) == 48);
        grid_wheel (grid, GDK_SCROLL_DOWN, 0, GDK_CONTROL_MASK);
        CHECK (mc_panel_get_icon_size (panel (0)) == 48);
        grid_wheel (grid, GDK_SCROLL_SMOOTH, -0.5, GDK_CONTROL_MASK);
        CHECK (mc_panel_get_icon_size (panel (0)) == 48);
        grid_wheel (grid, GDK_SCROLL_SMOOTH, -0.5, GDK_CONTROL_MASK);
        CHECK (mc_panel_get_icon_size (panel (0)) == 64);
        grid_wheel (grid, GDK_SCROLL_UP, 0, 0);
        grid_wheel (grid, GDK_SCROLL_SMOOTH, -1, 0);
        CHECK (mc_panel_get_icon_size (panel (0)) == 64);
        wait_ms (300);

        /* Insert marks, Enter goes into a folder, Backspace comes back */
        grid_key (grid, GDK_KEY_Insert);
        wait_ms (100);
        CHECK (selection_length (0) == 1);
        grid_key (grid, GDK_KEY_KP_Multiply);     /* the marks the other way */
        grid_key (grid, GDK_KEY_KP_Multiply);
        mc_panel_select_name (panel (0), "sotto");
        wait_ms (100);
        grid_key (grid, GDK_KEY_Return);
        wait_ms (300);
        CHECK (g_str_has_suffix (mc_panel_get_location (panel (0)),
                                 "/icone/sotto"));
        grid_key (grid, GDK_KEY_BackSpace);
        wait_ms (300);
        CHECK (g_str_has_suffix (mc_panel_get_location (panel (0)), "/icone"));
        /* back on the folder one came out of, as in the list */
        CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
               g_strcmp0 (mc_panel_get_cursor_entry (panel (0))->name,
                          "sotto") == 0);
      }

    /* asked of a panel that is not on the screen yet, as the settings do
     * when the program starts: the grid is the face it shows */
    {
      McPanelCallbacks none = { 0 };
      McPanel         *fresh = mc_panel_new (&none);
      GtkWidget       *its = find_widget (mc_panel_get_widget (fresh), is_named,
                                          "panel-icons");

      mc_panel_set_icons (fresh, TRUE);
      CHECK (its != NULL &&
             gtk_stack_get_visible_child (GTK_STACK (gtk_widget_get_parent (
                 gtk_widget_get_parent (its)))) == gtk_widget_get_parent (its));
      mc_panel_free (fresh);
    }

    /* and back to the list, the cursor with it */
    g_action_group_change_action_state (G_ACTION_GROUP (app), "icons-view",
                                        g_variant_new_boolean (FALSE));
    wait_ms (300);
    CHECK (!mc_panel_get_icons (panel (0)) &&
           gtk_widget_get_mapped (list_of (0)));
    CHECK (mc_panel_get_cursor_entry (panel (0)) != NULL &&
           g_strcmp0 (mc_panel_get_cursor_entry (panel (0))->name,
                      "sotto") == 0);
    mc_panel_set_location (panel (0), elsewhere);
    wait_ms (300);
    g_free (png);
    g_free (folder);
    /* the column of the places was made again with the settings */
    stick = find_widget (box, is_place, "STICK");
    CHECK (stick != NULL);
  }

  /* its key is Ctrl+P, and its button is in the toolbar */
  {
    gchar **keys = gtk_application_get_accels_for_action (app, "app.single-panel");
    gchar  *tip = tooltip_of ("app.single-panel");

    CHECK (keys[0] != NULL && g_str_equal (keys[0], "<Primary>p"));
    CHECK (tip != NULL && strstr (tip, "Ctrl+P") != NULL);
    g_free (tip);
    g_strfreev (keys);
  }

  /* F5 and F6 ask where to: the keys say so, with no word of a panel that
   * is out of sight, and what needs two panels is off */
  {
    GtkWidget *keys = find_widget (window (), is_named, "key-bar");
    gchar     *here = uri_of ("solo/here"), *here_path = path_of ("solo/here");
    gchar     *there = path_of ("solo/there");
    gchar     *a = path_of ("solo/there/a.txt"), *b = path_of ("solo/there/b.txt");
    gchar     *left = path_of ("solo/here/a.txt");
    gchar     *was = g_strdup (mc_panel_get_location (panel (1)));
    gchar     *tip, *text = NULL;

    write_file ("solo/here/a.txt", "first");
    write_file ("solo/here/b.txt", "second");
    write_file ("solo/there/keep", "kept");
    /* the hidden panel in the same folder: it must not count */
    mc_panel_set_location (panel (1), here);
    mc_panel_set_location (panel (0), here);
    wait_ms (200);
    CHECK (keys != NULL &&
           find_widget (keys, is_label_containing, "Copy to…") != NULL &&
           find_widget (keys, is_label_containing, "Move to…") != NULL);
    tip = tooltip_of ("win.copy");
    CHECK (tip != NULL && strstr (tip, "another folder") != NULL &&
           strstr (tip, "panel") == NULL);
    g_free (tip);
    tip = tooltip_of ("win.move");
    CHECK (tip != NULL && strstr (tip, "another folder") != NULL &&
           strstr (tip, "panel") == NULL);
    g_free (tip);
    CHECK (!command_on ("swap") && !command_on ("same-folder") &&
           !command_on ("compare"));
    tip = tooltip_of ("win.swap");
    CHECK (tip != NULL && strstr (tip, "one panel only") != NULL);
    g_free (tip);

    mc_panel_select_all (panel (0));
    wait_ms (200);
    CHECK (command_on ("copy") && command_on ("move"));
    /* no folder is proposed, and nothing is done until there is one */
    g_timeout_add (300, answer_destination_as_is, NULL);
    win_action ("copy");
    CHECK (g_strcmp0 (proposed, "") == 0);
    CHECK (refused == NULL && left_open);
    /* this one written by hand: refused */
    to_type = here_path;
    g_timeout_add (300, answer_typing, NULL);
    win_action ("copy");
    CHECK (refused != NULL && g_str_equal (refused, "They are there already"));
    /* one thing, with another name and no folder: a copy beside it */
    {
      gchar *beside = path_of ("solo/here/c.txt");

      mc_panel_select_name (panel (0), "a.txt");
      mc_panel_reload (panel (0));
      mc_panel_select_name (panel (0), "a.txt");
      wait_ms (200);
      to_type = "c.txt";
      g_timeout_add (300, answer_typing, NULL);
      win_action ("copy");
      wait_ms (1000);
      CHECK (g_file_get_contents (beside, &text, NULL, NULL) &&
             g_str_equal (text, "first"));
      g_clear_pointer (&text, g_free);
      g_remove (beside);
      mc_panel_reload (panel (0));
      wait_ms (200);
      g_free (beside);
    }
    /* another one written there: that is where they go */
    mc_panel_select_all (panel (0));
    wait_ms (200);
    to_type = there;
    g_timeout_add (300, answer_typing, NULL);
    win_action ("move");
    to_type = NULL;
    CHECK (refused == NULL);
    wait_ms (1500);
    CHECK (g_file_get_contents (a, &text, NULL, NULL) &&
           g_str_equal (text, "first"));
    g_clear_pointer (&text, g_free);
    CHECK (g_file_get_contents (b, &text, NULL, NULL) &&
           g_str_equal (text, "second"));
    g_clear_pointer (&text, g_free);
    CHECK (!g_file_test (left, G_FILE_TEST_EXISTS));

    mc_panel_set_location (panel (1), was);
    g_free (here);
    g_free (here_path);
    g_free (there);
    g_free (a);
    g_free (b);
    g_free (left);
    g_free (was);
  }

  /* a click on a disk of the column: the panel shows it */
  if (stick != NULL)
    gtk_button_clicked (GTK_BUTTON (stick));
  wait_ms (200);
  CHECK (g_strcmp0 (mc_panel_get_location (panel (0)), stick_uri) == 0);

  /* Tab goes to the column, never to the panel out of sight: not even with
   * the preview beside this one */
  {
    gboolean preview;

    for (preview = FALSE; preview <= TRUE; preview++)
      {
        g_action_group_change_action_state (G_ACTION_GROUP (app), "preview",
                                            g_variant_new_boolean (preview));
        wait_ms (200);
        press_key (0, GDK_KEY_ISO_Left_Tab);
        wait_ms (100);
        CHECK (place_with_keyboard () != NULL);
        CHECK (!looks_active (0));
        CHECK (gtk_widget_get_mapped (list_of (0)) &&
               !gtk_widget_get_mapped (list_of (1)));
        press_in (window (), GDK_KEY_Tab);
        CHECK (place_with_keyboard () == NULL);
        CHECK (looks_active (0));
        CHECK (gtk_widget_has_focus (list_of (0)) ||
               gtk_window_get_focus (GTK_WINDOW (window ())) == list_of (0));
      }
    g_action_group_change_action_state (G_ACTION_GROUP (app), "preview",
                                        g_variant_new_boolean (FALSE));
    wait_ms (200);
  }
  /* the column goes: the keyboard is back in the panel */
  press_key (0, GDK_KEY_Tab);
  CHECK (place_with_keyboard () != NULL);
  g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                      g_variant_new_boolean (FALSE));
  wait_ms (200);
  CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) == list_of (0));
  g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                      g_variant_new_boolean (TRUE));
  wait_ms (200);

  /* without the bookmarks: only the disks are left in the column */
  g_action_group_change_action_state (G_ACTION_GROUP (app), "bookmark-bar",
                                      g_variant_new_boolean (FALSE));
  wait_ms (300);
  box = find_widget (window (), is_named, "places-box");
  CHECK (box != NULL && find_widget (box, is_place, "Home") == NULL);
  CHECK (box != NULL && find_widget (box, is_place, "Wastebasket") == NULL);
  CHECK (box != NULL && find_widget (box, is_place, "STICK") != NULL);
  g_action_group_change_action_state (G_ACTION_GROUP (app), "bookmark-bar",
                                      g_variant_new_boolean (TRUE));

  /* and back to two panels, with the bars */
  g_action_group_change_action_state (G_ACTION_GROUP (app), "single-panel",
                                      g_variant_new_boolean (FALSE));
  wait_ms (400);
  CHECK (!gtk_widget_get_visible (places) && gtk_widget_get_visible (bars));
  CHECK (gtk_widget_get_mapped (list_of (0)) && gtk_widget_get_mapped (list_of (1)));
  /* with two panels the large icons are off, and their icon says why */
  {
    gchar *tip = tooltip_of ("app.icons-view");

    CHECK (!g_action_group_get_action_enabled (G_ACTION_GROUP (app),
                                               "icons-view"));
    CHECK (tip != NULL && strstr (tip, "Ctrl+P") != NULL);
    g_free (tip);
  }
  /* the keys and the commands as they were */
  {
    GtkWidget *keys = find_widget (window (), is_named, "key-bar");
    gchar     *tip = tooltip_of ("win.copy");

    CHECK (keys != NULL &&
           find_widget (keys, is_label_containing, "Copy to…") == NULL &&
           find_widget (keys, is_label_containing, "Copy") != NULL);
    CHECK (tip != NULL && strstr (tip, "other panel") != NULL);
    CHECK (command_on ("swap") && command_on ("same-folder"));
    g_free (tip);
  }

  g_free (stick_uri);
  g_free (elsewhere);
}

/* A copy that lasts: the bar says how many bytes, and never goes back. */
static GArray  *seen_fractions;
static gchar   *seen_text;

static void
observe_job (gdouble fraction, const gchar *text)
{
  g_array_append_val (seen_fractions, fraction);
  g_free (seen_text);
  seen_text = g_strdup (text);
}

/* GIO may copy a local file in one go (copy_file_range, or a clone):
 * a long wait at the first block, so the bar has ticks to show. */
static gint slow_blocks;

static void
slow_block (void)
{
  g_usleep (g_atomic_int_add (&slow_blocks, 1) == 0 ? 400000 : 300);
}

static void
test_copy_progress (void)
{
  const gsize chunk = 4 * 1024 * 1024;
  gchar      *block = g_malloc0 (chunk);
  gchar      *src = uri_of ("big");
  gchar      *dst = uri_of ("big-copy");
  gchar      *total, *path;
  guint       i, n;

  write_file ("big-copy/.keep", "");
  write_file ("big/.keep", "");
  path = path_of ("big/data.bin");
  {
    FILE *f = fopen (path, "wb");

    for (i = 0; i < 64; i++)          /* 256 MiB */
      fwrite (block, 1, chunk, f);
    fclose (f);
  }
  total = g_format_size ((guint64) chunk * 64);

  seen_fractions = g_array_new (FALSE, FALSE, sizeof (gdouble));
  mc_window_set_job_observer (observe_job);
  slow_blocks = 0;
  mc_op_set_block_hook (slow_block);
  mc_panel_set_location (panel (0), src);
  mc_panel_set_location (panel (1), dst);
  {
    gchar       *file = uri_of ("big/data.bin");
    const gchar *one[] = { file, NULL };
    gchar       *copy = path_of ("big-copy/data.bin");
    GStatBuf     st;

    mc_panel_drop_uris (panel (1), one, NULL, FALSE);
    for (n = 0; n < 600; n++)
      {
        wait_ms (100);
        if (g_stat (copy, &st) == 0 && (guint64) st.st_size == (guint64) chunk * 64 &&
            open_dialog () == NULL)
          break;
      }
    wait_ms (300);
    g_free (copy);
    g_free (file);
  }
  mc_window_set_job_observer (NULL);
  mc_op_set_block_hook (NULL);

  n = seen_fractions->len;
  g_print ("copy progress: %u ticks, last “%s”\n", n,
           seen_text != NULL ? seen_text : "");
  CHECK (n >= 3);
  for (i = 0; i < n; i++)
    {
      gdouble f = g_array_index (seen_fractions, gdouble, i);

      CHECK (f > 0.0 && f <= 1.0);
      if (i > 0)
        CHECK (f >= g_array_index (seen_fractions, gdouble, i - 1));
    }
  CHECK (seen_text != NULL && g_str_has_suffix (seen_text, total));

  g_remove (path);
  {
    gchar *copy = path_of ("big-copy/data.bin");

    g_remove (copy);
    g_free (copy);
  }
  g_array_unref (seen_fractions);
  g_clear_pointer (&seen_text, g_free);
  g_free (total);
  g_free (path);
  g_free (block);
  g_free (src);
  g_free (dst);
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
  if (seconds >= 6)
    {
      g_printerr ("FAILED (step %u): nobody answered “%s” (%s)\n", step,
                  gtk_label_get_text (GTK_LABEL (find_widget (mc_sheet_get_widget (sheet), is_named, "sheet-title"))),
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
  /* The test's own cache: no picture of its files among the user's.
   * Before GLib reads it once and for all. */
  {
    gchar *cache = g_build_filename (root, "cache", NULL);

    g_setenv ("XDG_CACHE_HOME", cache, TRUE);
    g_free (cache);
  }
  write_fake_thumbnailers ();
  write_file ("sinistra/alfa.txt", "alfa\n");
  write_file ("sinistra/beta.txt", "beta\n");
  write_file ("sinistra/.nascosto", "x\n");
  write_file ("sinistra/documenti/dentro.txt", "dentro\n");
  write_file ("destra/.keep", "");
  write_file ("slow/.keep", "");
  {
    gchar *keep = path_of ("slow/.keep");

    g_remove (keep);
    g_free (keep);
  }
  {
    gchar *keep = path_of ("destra/.keep");

    g_remove (keep);
    g_free (keep);
  }

  app = mc_app_new (G_APPLICATION_NON_UNIQUE | G_APPLICATION_HANDLES_OPEN);
  g_signal_connect_after (app, "startup", G_CALLBACK (on_startup_done), NULL);
  /* A desktop with a dark theme: the program is light until its own dark
   * theme is turned on. */
  gtk_init (NULL, NULL);
  g_object_set (gtk_settings_get_default (), "gtk-theme-name", "Adwaita-dark",
                NULL);
  g_application_run (G_APPLICATION (app), 1, argv);
  g_object_unref (app);

  if (quit_while_compressing)
    {
      gchar       *slow = path_of ("slow");
      GDir        *d = g_dir_open (slow, 0, NULL);
      const gchar *name;
      GString     *left = g_string_new (NULL);

      while (d != NULL && (name = g_dir_read_name (d)) != NULL)
        if (!g_str_equal (name, "big.bin"))
          g_string_append_printf (left, " %s", name);
      if (d != NULL)
        g_dir_close (d);
      if (left->len > 0)
        {
          g_printerr ("FAILED: quitting while compressing left:%s\n",
                      left->str);
          failures++;
        }
      g_string_free (left, TRUE);
      g_free (slow);
    }

  remove_tree (root);
  g_free (root);
  g_free (captured);

  if (failures > 0)
    g_printerr ("%d check(s) failed\n", failures);
  return failures > 0 ? 1 : 0;
}
