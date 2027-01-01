/* pathbar.c - the strip with the path of a panel. See pathbar.h. */
#include <string.h>

#include "bookmarks.h"
#include "panel.h"
#include "i18n.h"
#include "pathbar.h"
#include "pathhints.h"
#include "remote.h"
#include "vfs.h"

#define RECENT_SHOWN 15
#define HINTS_SHOWN  40

struct _McPathBar {
  McPathBarCallbacks callbacks;
  GtkWidget *row;           /* the strip: icon, stack, arrow */
  GtkWidget *stack;         /* the buttons, or the field */
  GtkWidget *scroller;      /* holds the buttons, whatever their width */
  GtkWidget *crumbs;
  GtkWidget *more;          /* "…", for the folders with no room */
  GtkWidget *entry;
  GtkWidget *browse;
  GtkWidget          *unplug;           /* leaves the server */
  GtkFileChooserNative *chooser;    /* NULL when closed */
  GtkWidget *arrow;
  GtkWidget *popover;       /* NULL when closed */
  GtkWidget *popover_list;
  GtkListStore *hints;
  gchar     *uri;
  gint       fitted_width;
  guint      fit_idle;
  gboolean   show_hidden;
  gboolean   field;         /* always to type in: mc_path_bar_new_field() */
  gboolean   setting;       /* the text is changed by the program */
  gchar     *hint_folder;   /* whose folders are in hint_names */
  GPtrArray *hint_names;
};

enum { HINT_TEXT, HINT_URI, HINT_ICON, N_HINT_COLUMNS };

static gchar *
shown_name (const gchar *uri)
{
  return mc_vfs_for_uri (uri)->display_name (uri);
}

/* A chosen folder; everything given may be freed by the change it causes. */
static void
go (McPathBar *bar, const gchar *uri, const gchar *select_uri)
{
  McPathBarCallbacks callbacks = bar->callbacks;
  gchar             *target = g_strdup (uri);
  gchar             *select = g_strdup (select_uri);

  callbacks.focused (callbacks.user_data);
  callbacks.go (target, select, callbacks.user_data);
  callbacks.leave (callbacks.user_data);
  g_free (target);
  g_free (select);
}

/* ---- the folders of the path, as buttons ---------------------------------- */

static void
on_crumb_clicked (GtkButton *button, gpointer user_data)
{
  McPathBar   *bar = user_data;
  const gchar *uri = g_object_get_data (G_OBJECT (button), "uri");

  if (g_strcmp0 (uri, bar->uri) == 0)     /* the folder shown */
    {
      bar->callbacks.focused (bar->callbacks.user_data);
      mc_path_bar_edit (bar);
    }
  else
    go (bar, uri, g_object_get_data (G_OBJECT (button), "child"));
}

static GtkWidget *
crumb_button (McPathBar *bar, const gchar *text, const gchar *uri,
              const gchar *child)
{
  GtkWidget *label = gtk_label_new (text);
  GtkWidget *button = gtk_button_new ();
  gchar     *tip = shown_name (uri);

  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 40);
  gtk_container_add (GTK_CONTAINER (button), label);
  gtk_widget_set_can_focus (button, FALSE);
  gtk_widget_set_tooltip_text (button, tip);
  g_object_set_data_full (G_OBJECT (button), "uri", g_strdup (uri), g_free);
  g_object_set_data_full (G_OBJECT (button), "child", g_strdup (child), g_free);
  g_signal_connect (button, "clicked", G_CALLBACK (on_crumb_clicked), bar);
  g_free (tip);
  return button;
}

/* What `uri` adds to the path of the folder above it. */
static gchar *
crumb_text (const gchar *uri, const gchar *parent)
{
  gchar       *whole = shown_name (uri);
  gchar       *above = parent != NULL ? shown_name (parent) : NULL;
  const gchar *start = whole;
  gchar       *text;
  gsize        n;

  if (above != NULL && g_str_has_prefix (whole, above))
    start = whole + strlen (above);
  else if (above != NULL)
    {
      n = strlen (whole);
      while (n > 0 && G_IS_DIR_SEPARATOR (whole[n - 1]))
        whole[--n] = '\0';
      while (n > 0 && !G_IS_DIR_SEPARATOR (whole[n - 1]))
        n--;
      start = whole + n;
    }
  while (above != NULL && G_IS_DIR_SEPARATOR (*start))
    start++;
  text = g_strdup (*start != '\0' ? start : whole);
  /* The top of an archive is shown with one at the end. */
  n = strlen (text);
  while (above != NULL && n > 1 && G_IS_DIR_SEPARATOR (text[n - 1]))
    text[--n] = '\0';
  g_free (whole);
  g_free (above);
  return text;
}

/* Hides folders from the left until the rest has room; the last one stays. */
static gboolean
fit_crumbs (gpointer user_data)
{
  McPathBar *bar = user_data;
  GList     *children = gtk_container_get_children (GTK_CONTAINER (bar->crumbs));
  GList     *l;
  gint       room = gtk_widget_get_allocated_width (bar->scroller);
  gint       width, needed = 0;
  gboolean   cut = FALSE;

  bar->fit_idle = 0;
  bar->fitted_width = room;
  for (l = children; l != NULL; l = l->next)
    {
      gtk_widget_show (l->data);
      gtk_widget_get_preferred_width (l->data, NULL, &width);
      if (l->data != bar->more)
        needed += width;
    }
  if (children != NULL && needed > room)
    {
      gtk_widget_get_preferred_width (bar->more, NULL, &width);
      needed += width;
      for (l = children->next; l != NULL && l->next != NULL && needed > room;
           l = l->next)
        {
          GtkWidget   *button = g_object_get_data (G_OBJECT (l->data), "button");
          const gchar *uri = g_object_get_data (G_OBJECT (button), "uri");
          const gchar *child = g_object_get_data (G_OBJECT (button), "child");

          gtk_widget_get_preferred_width (l->data, NULL, &width);
          needed -= width;
          gtk_widget_hide (l->data);
          /* "…" is the deepest of those hidden. */
          g_object_set_data_full (G_OBJECT (bar->more), "uri", g_strdup (uri),
                                  g_free);
          g_object_set_data_full (G_OBJECT (bar->more), "child",
                                  g_strdup (child), g_free);
          cut = TRUE;
        }
    }
  if (cut)
    {
      gchar *tip = shown_name (g_object_get_data (G_OBJECT (bar->more), "uri"));

      gtk_widget_set_tooltip_text (bar->more, tip);
      g_free (tip);
    }
  gtk_widget_set_visible (bar->more, cut);
  g_list_free (children);
  return G_SOURCE_REMOVE;
}

static void
fit_soon (McPathBar *bar)
{
  if (bar->fit_idle == 0)
    bar->fit_idle = g_idle_add_full (G_PRIORITY_HIGH_IDLE, fit_crumbs, bar,
                                     NULL);
}

static void
on_scroller_allocated (GtkWidget *widget, GdkRectangle *room,
                       gpointer user_data)
{
  McPathBar *bar = user_data;

  if (room->width != bar->fitted_width)
    fit_soon (bar);
}

static void
fill_crumbs (McPathBar *bar)
{
  GPtrArray *chain = g_ptr_array_new_with_free_func (g_free);
  GList     *children, *l;
  gchar     *uri;
  gint       i;
  gboolean   separator = FALSE;

  children = gtk_container_get_children (GTK_CONTAINER (bar->crumbs));
  for (l = children; l != NULL; l = l->next)
    gtk_widget_destroy (l->data);
  g_list_free (children);

  /* From the folder up to the top; the limit is for a provider that goes
   * around in circles. */
  for (uri = g_strdup (bar->uri); uri != NULL && chain->len < 100;
       uri = mc_vfs_for_uri (uri)->get_parent (uri))
    g_ptr_array_add (chain, uri);

  bar->more = crumb_button (bar, "…", bar->uri, NULL);
  gtk_box_pack_start (GTK_BOX (bar->crumbs), bar->more, FALSE, FALSE, 0);
  for (i = (gint) chain->len - 1; i >= 0; i--)
    {
      const gchar *at = g_ptr_array_index (chain, i);
      gchar       *text = crumb_text (
          at, i + 1 < (gint) chain->len ? g_ptr_array_index (chain, i + 1)
                                        : NULL);
      GtkWidget   *piece = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      GtkWidget   *button = crumb_button (
          bar, text, at, i > 0 ? g_ptr_array_index (chain, i - 1) : NULL);

      if (i == 0)                       /* the folder one is in */
        gtk_style_context_add_class (gtk_widget_get_style_context (button),
                                     "mc-path-here");
      if (separator)
        {
          GtkWidget *line = gtk_label_new (G_DIR_SEPARATOR_S);

          gtk_style_context_add_class (gtk_widget_get_style_context (line),
                                       "mc-path-separator");
          gtk_box_pack_start (GTK_BOX (piece), line, FALSE, FALSE, 0);
        }
      separator = !(*text != '\0'
                    && G_IS_DIR_SEPARATOR (text[strlen (text) - 1]));
      gtk_box_pack_start (GTK_BOX (piece), button, FALSE, FALSE, 0);
      g_object_set_data (G_OBJECT (piece), "button", button);
      gtk_box_pack_start (GTK_BOX (bar->crumbs), piece, FALSE, FALSE, 0);
      g_free (text);
    }
  gtk_widget_show_all (bar->crumbs);
  gtk_widget_hide (bar->more);
  g_ptr_array_unref (chain);
  fit_soon (bar);
}

static gboolean
on_crumbs_pressed (GtkWidget *widget, GdkEventButton *event,
                   gpointer user_data)
{
  McPathBar *bar = user_data;

  if (event->button != GDK_BUTTON_PRIMARY)
    return FALSE;
  bar->callbacks.focused (bar->callbacks.user_data);
  mc_path_bar_edit (bar);
  return TRUE;
}

/* ---- the field, and its hints ---------------------------------------------- */

static void
set_text (McPathBar *bar, const gchar *text)
{
  bar->setting = TRUE;
  gtk_entry_set_text (GTK_ENTRY (bar->entry), text);
  bar->setting = FALSE;
}

static void
show_buttons (McPathBar *bar)
{
  gtk_stack_set_visible_child (GTK_STACK (bar->stack),
                               gtk_widget_get_parent (bar->scroller));
  gtk_style_context_remove_class (gtk_widget_get_style_context (bar->row),
                                  "mc-typing");
  gtk_list_store_clear (bar->hints);
}

static void
forget_folders (McPathBar *bar)
{
  g_clear_pointer (&bar->hint_folder, g_free);
  g_clear_pointer (&bar->hint_names, g_ptr_array_unref);
}

/* The folders the text may mean, and the folder they are in; NULL if it is
 * not a path here. Only on a disk that answers at once. */
static GPtrArray *
matching_folders (McPathBar *bar, const gchar *text)
{
  gchar     *folder, *beginning, *uri;
  GPtrArray *matching = NULL;

  if (!mc_hint_split (text, &folder, &beginning))
    return NULL;
  if (g_strcmp0 (folder, bar->hint_folder) != 0)
    {
      forget_folders (bar);
      uri = g_filename_to_uri (folder, NULL, NULL);
      if (uri != NULL && !mc_panel_location_may_wait (uri))
        {
          bar->hint_folder = g_strdup (folder);
          bar->hint_names = mc_hint_folders (folder);
        }
      g_free (uri);
    }
  if (bar->hint_names != NULL)
    matching = mc_hint_match (bar->hint_names, beginning, bar->show_hidden);
  g_free (folder);
  g_free (beginning);
  return matching;
}

static void
add_hint (McPathBar *bar, const gchar *uri, const gchar *icon)
{
  gchar *text = shown_name (uri);

  gtk_list_store_insert_with_values (bar->hints, NULL, -1, HINT_TEXT, text,
                                     HINT_URI, uri, HINT_ICON, icon, -1);
  g_free (text);
}

static void
on_entry_changed (GtkEditable *editable, gpointer user_data)
{
  McPathBar       *bar = user_data;
  const gchar     *text = gtk_entry_get_text (GTK_ENTRY (bar->entry));
  const GPtrArray *recent = mc_recent_list ();
  GPtrArray       *folders;
  GHashTable      *seen;
  guint            i;

  if (bar->setting)
    return;
  gtk_list_store_clear (bar->hints);
  seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  folders = matching_folders (bar, text);
  for (i = 0; folders != NULL && i < folders->len && i < HINTS_SHOWN; i++)
    {
      gchar *path = g_build_filename (bar->hint_folder,
                                      g_ptr_array_index (folders, i), NULL);
      gchar *uri = g_filename_to_uri (path, NULL, NULL);

      if (uri != NULL)
        {
          add_hint (bar, uri, "folder-symbolic");
          g_hash_table_add (seen, uri);
        }
      g_free (path);
    }
  if (g_utf8_strlen (text, -1) >= 2)
    for (i = 0; i < recent->len; i++)
      {
        const gchar *uri = g_ptr_array_index (recent, i);
        gchar       *name = shown_name (uri);

        if (!g_hash_table_contains (seen, uri) && mc_hint_contains (name, text)
            && g_utf8_collate (name, text) != 0)
          add_hint (bar, uri, "document-open-recent-symbolic");
        g_free (name);
      }
  if (folders != NULL)
    g_ptr_array_unref (folders);
  g_hash_table_unref (seen);
}

/* Tab: as much of the name as the folders that match have in common, and
 * the separator when there is just one. */
static void
complete (McPathBar *bar)
{
  const gchar *text = gtk_entry_get_text (GTK_ENTRY (bar->entry));
  GPtrArray   *folders = matching_folders (bar, text);
  gchar       *common, *folder, *beginning, *longer;

  if (folders == NULL)
    return;
  common = mc_hint_common (folders);
  if (common != NULL && mc_hint_split (text, &folder, &beginning))
    {
      if (strlen (common) >= strlen (beginning))
        {
          longer = g_strconcat (folder, common,
                                folders->len == 1 ? G_DIR_SEPARATOR_S : "",
                                NULL);
          gtk_entry_set_text (GTK_ENTRY (bar->entry), longer);
          g_free (longer);
        }
      gtk_editable_set_position (GTK_EDITABLE (bar->entry), -1);
      g_free (folder);
      g_free (beginning);
    }
  g_free (common);
  g_ptr_array_unref (folders);
}

static gboolean
every_hint_matches (GtkEntryCompletion *completion, const gchar *key,
                    GtkTreeIter *iter, gpointer user_data)
{
  return TRUE;      /* only those that do are in the list */
}

static gboolean
on_hint_chosen (GtkEntryCompletion *completion, GtkTreeModel *model,
                GtkTreeIter *iter, gpointer user_data)
{
  gchar *uri;

  gtk_tree_model_get (model, iter, HINT_URI, &uri, -1);
  go (user_data, uri, NULL);
  g_free (uri);
  return TRUE;
}

static void
reset_entry (McPathBar *bar)
{
  gchar *shown;

  if (bar->field)
    return;
  shown = bar->uri != NULL ? shown_name (bar->uri) : g_strdup ("");
  set_text (bar, shown);
  g_free (shown);
  show_buttons (bar);
}

static void
on_entry_activate (GtkEntry *entry, gpointer user_data)
{
  McPathBar *bar = user_data;
  gchar     *uri;

  if (bar->field)
    return;
  uri = mc_vfs_uri_from_input (gtk_entry_get_text (entry));
  reset_entry (bar);
  if (uri != NULL)
    go (bar, uri, bar->uri);
  else
    bar->callbacks.leave (bar->callbacks.user_data);
  g_free (uri);
}

static gboolean
on_entry_key_press (GtkWidget *widget, GdkEventKey *event, gpointer user_data)
{
  McPathBar *bar = user_data;

  if (event->keyval == GDK_KEY_Tab && !(event->state & GDK_CONTROL_MASK))
    {
      gchar   *before = g_strdup (gtk_entry_get_text (GTK_ENTRY (bar->entry)));
      gboolean more;

      complete (bar);
      more = !g_str_equal (before,
                           gtk_entry_get_text (GTK_ENTRY (bar->entry)));
      g_free (before);
      /* In a question, with nothing to add, it goes to what comes next. */
      return more || !bar->field;
    }
  if (bar->field && event->keyval == GDK_KEY_Down &&
      (event->state & GDK_MOD1_MASK))
    {
      mc_path_bar_show_recent (bar);
      return TRUE;
    }
  if (bar->field || event->keyval != GDK_KEY_Escape)
    return FALSE;
  reset_entry (bar);
  bar->callbacks.leave (bar->callbacks.user_data);
  return TRUE;
}

static gboolean
on_entry_focus_in (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  McPathBar *bar = user_data;

  bar->callbacks.focused (bar->callbacks.user_data);
  return FALSE;
}

/* The keyboard went elsewhere in the window: the buttons come back. Not when
 * the whole window lost it, to copy a path from another one. */
static gboolean
on_entry_focus_out (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  GtkWidget *window = gtk_widget_get_toplevel (widget);

  if (!GTK_IS_WINDOW (window)
      || gtk_window_get_focus (GTK_WINDOW (window)) != widget)
    reset_entry (user_data);
  return FALSE;
}

void
mc_path_bar_edit (McPathBar *bar)
{
  gchar *shown = bar->uri != NULL ? shown_name (bar->uri) : g_strdup ("");

  forget_folders (bar);         /* what they hold may have changed */
  set_text (bar, shown);
  g_free (shown);
  gtk_stack_set_visible_child (GTK_STACK (bar->stack), bar->entry);
  gtk_style_context_add_class (gtk_widget_get_style_context (bar->row),
                               "mc-typing");
  gtk_widget_grab_focus (bar->entry);
}

/* ---- the list of the arrow --------------------------------------------------- */

static void
add_place (McPathBar *bar, const gchar *uri, const gchar *name,
           const gchar *icon, gboolean bookmark)
{
  GtkWidget *row = gtk_list_box_row_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *title, *where;
  gchar     *path = shown_name (uri);
  gchar     *base = name != NULL ? g_strdup (name) : NULL;
  gchar     *parent = NULL;

  if (base == NULL)
    {
      parent = mc_vfs_for_uri (uri)->get_parent (uri);
      base = crumb_text (uri, parent);
    }
  title = gtk_label_new (base);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_max_width_chars (GTK_LABEL (title), 28);
  where = gtk_label_new (path);
  gtk_label_set_ellipsize (GTK_LABEL (where), PANGO_ELLIPSIZE_START);
  gtk_label_set_xalign (GTK_LABEL (where), 1);
  gtk_style_context_add_class (gtk_widget_get_style_context (where),
                               "dim-label");
  gtk_box_pack_start (GTK_BOX (box),
                      gtk_image_new_from_icon_name (icon, GTK_ICON_SIZE_MENU),
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), title, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (box), where, TRUE, TRUE, 0);
  gtk_container_add (GTK_CONTAINER (row), box);
  gtk_widget_set_tooltip_text (row, path);
  g_object_set_data_full (G_OBJECT (row), "uri", g_strdup (uri), g_free);
  g_object_set_data_full (G_OBJECT (row), "search",
                          g_strconcat (base, "\n", path, NULL), g_free);
  g_object_set_data (G_OBJECT (row), "bookmark", GINT_TO_POINTER (bookmark));
  gtk_container_add (GTK_CONTAINER (bar->popover_list), row);
  g_free (path);
  g_free (base);
  g_free (parent);
}

static void
place_header (GtkListBoxRow *row, GtkListBoxRow *before, gpointer user_data)
{
  gboolean   bookmark = g_object_get_data (G_OBJECT (row), "bookmark") != NULL;
  GtkWidget *label;

  if (before != NULL
      && bookmark == (g_object_get_data (G_OBJECT (before), "bookmark") != NULL))
    {
      gtk_list_box_row_set_header (row, NULL);
      return;
    }
  label = gtk_label_new (bookmark ? _("Bookmarks") : _("Recent folders"));
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (label),
                               "mc-place-title");
  gtk_widget_show (label);
  gtk_list_box_row_set_header (row, label);
}

static gboolean
place_matches (GtkListBoxRow *row, gpointer user_data)
{
  return mc_hint_contains (g_object_get_data (G_OBJECT (row), "search"),
                           gtk_entry_get_text (GTK_ENTRY (user_data)));
}

/* The row `step` places from the one selected, among those shown. */
static void
move_selection (GtkListBox *list, gint step)
{
  GtkListBoxRow *row = gtk_list_box_get_selected_row (list);
  gint           i = row != NULL ? gtk_list_box_row_get_index (row) + step : 0;
  GtkWidget     *scroller = gtk_widget_get_ancestor (GTK_WIDGET (list),
                                                     GTK_TYPE_SCROLLED_WINDOW);

  for (; (row = gtk_list_box_get_row_at_index (list, i)) != NULL && i >= 0;
       i += step)
    if (gtk_widget_get_child_visible (GTK_WIDGET (row)))
      {
        GtkAllocation at;

        gtk_list_box_select_row (list, row);
        gtk_widget_get_allocation (GTK_WIDGET (row), &at);
        gtk_adjustment_clamp_page (
            gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroller)),
            at.y, at.y + at.height);
        return;
      }
}

static void
on_place_search (GtkEditable *entry, gpointer user_data)
{
  GtkListBox *list = GTK_LIST_BOX (user_data);

  gtk_list_box_invalidate_filter (list);
  gtk_list_box_unselect_all (list);
  move_selection (list, 1);
}

static void
on_place_activated (GtkListBox *list, GtkListBoxRow *row, gpointer user_data)
{
  McPathBar *bar = user_data;
  gchar     *uri = g_strdup (g_object_get_data (G_OBJECT (row), "uri"));

  gtk_popover_popdown (GTK_POPOVER (bar->popover));
  go (bar, uri, NULL);
  g_free (uri);
}

static gboolean
on_place_key_press (GtkWidget *entry, GdkEventKey *event, gpointer user_data)
{
  McPathBar     *bar = user_data;
  GtkListBox    *list = GTK_LIST_BOX (bar->popover_list);
  GtkListBoxRow *row;

  switch (event->keyval)
    {
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
      move_selection (list, 1);
      return TRUE;
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
      move_selection (list, -1);
      return TRUE;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
      row = gtk_list_box_get_selected_row (list);
      if (row != NULL)
        on_place_activated (list, row, bar);
      return TRUE;
    case GDK_KEY_Escape:
      gtk_popover_popdown (GTK_POPOVER (bar->popover));
      return TRUE;
    default:
      return FALSE;
    }
}

static void
on_clear_recent (GtkButton *button, gpointer user_data)
{
  McPathBar *bar = user_data;

  mc_recent_clear ();
  gtk_popover_popdown (GTK_POPOVER (bar->popover));
}

static void
on_popover_closed (GtkPopover *popover, gpointer user_data)
{
  McPathBar *bar = user_data;

  if (bar->popover != GTK_WIDGET (popover))
    return;
  bar->popover = NULL;
  bar->popover_list = NULL;
  /* After its own handlers are done with it. */
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, G_SOURCE_FUNC (gtk_widget_destroy),
                   g_object_ref (popover), g_object_unref);
  bar->callbacks.leave (bar->callbacks.user_data);
}

void
mc_path_bar_show_recent (McPathBar *bar)
{
  const GPtrArray *recent = mc_recent_list ();
  const GPtrArray *bookmarks;
  GtkWidget       *box, *search, *scroller, *clear;
  guint            i, n = 0;

  if (bar->popover != NULL)
    return;
  bar->callbacks.focused (bar->callbacks.user_data);

  bar->popover = gtk_popover_new (bar->arrow);
  gtk_popover_set_position (GTK_POPOVER (bar->popover), GTK_POS_BOTTOM);
  gtk_style_context_add_class (gtk_widget_get_style_context (bar->popover),
                               "mc-places");
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  search = gtk_search_entry_new ();
  bar->popover_list = gtk_list_box_new ();
  gtk_list_box_set_selection_mode (GTK_LIST_BOX (bar->popover_list),
                                   GTK_SELECTION_BROWSE);
  gtk_list_box_set_header_func (GTK_LIST_BOX (bar->popover_list), place_header,
                                NULL, NULL);
  gtk_list_box_set_filter_func (GTK_LIST_BOX (bar->popover_list),
                                place_matches, search, NULL);

  for (i = 0; i < recent->len && n < RECENT_SHOWN; i++)
    {
      const gchar *uri = g_ptr_array_index (recent, i);
      gchar       *path = g_str_has_prefix (uri, "file://")
                              ? g_filename_from_uri (uri, NULL, NULL) : NULL;

      /* Not the folder shown, nor one that is gone; a place on the network
       * is not asked. */
      if (g_strcmp0 (uri, bar->uri) != 0
          && (path == NULL || mc_panel_location_may_wait (uri)
              || g_file_test (path, G_FILE_TEST_IS_DIR)))
        {
          add_place (bar, uri, NULL, "folder", FALSE);
          n++;
        }
      g_free (path);
    }
  bookmarks = bar->callbacks.bookmarks (bar->callbacks.user_data);
  for (i = 0; bookmarks != NULL && i < bookmarks->len; i++)
    {
      const McBookmark *b = g_ptr_array_index (bookmarks, i);

      add_place (bar, b->uri, b->name, b->icon, TRUE);
    }

  scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (
      GTK_SCROLLED_WINDOW (scroller), TRUE);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroller),
                                              320);
  gtk_widget_set_size_request (scroller, 420, -1);
  gtk_container_add (GTK_CONTAINER (scroller), bar->popover_list);
  clear = gtk_button_new_with_label (_("Clear Recent Folders"));
  gtk_button_set_relief (GTK_BUTTON (clear), GTK_RELIEF_NONE);
  gtk_widget_set_sensitive (clear, recent->len > 0);

  gtk_entry_set_placeholder_text (GTK_ENTRY (search), _("Type to filter"));
  gtk_box_pack_start (GTK_BOX (box), search, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), scroller, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), clear, FALSE, FALSE, 0);
  gtk_container_set_border_width (GTK_CONTAINER (box), 8);
  gtk_container_add (GTK_CONTAINER (bar->popover), box);
  gtk_widget_show_all (box);

  g_signal_connect (search, "changed", G_CALLBACK (on_place_search),
                    bar->popover_list);
  g_signal_connect (search, "key-press-event", G_CALLBACK (on_place_key_press),
                    bar);
  g_signal_connect (bar->popover_list, "row-activated",
                    G_CALLBACK (on_place_activated), bar);
  g_signal_connect (clear, "clicked", G_CALLBACK (on_clear_recent), bar);
  g_signal_connect (bar->popover, "closed", G_CALLBACK (on_popover_closed),
                    bar);
  gtk_popover_popup (GTK_POPOVER (bar->popover));
  gtk_widget_grab_focus (search);
  move_selection (GTK_LIST_BOX (bar->popover_list), 1);
}

/* ---- the dialog to choose a folder ------------------------------------------- */

static void
on_browse_response (GtkNativeDialog *dialog, gint response, gpointer user_data)
{
  McPathBar *bar = user_data;
  gchar     *uri = response == GTK_RESPONSE_ACCEPT
                       ? gtk_file_chooser_get_uri (GTK_FILE_CHOOSER (dialog))
                       : NULL;

  bar->chooser = NULL;
  gtk_native_dialog_destroy (dialog);
  g_object_unref (dialog);
  if (uri != NULL)
    go (bar, uri, NULL);
  else
    bar->callbacks.leave (bar->callbacks.user_data);
  g_free (uri);
}

void
mc_path_bar_browse (McPathBar *bar)
{
  if (bar->chooser != NULL)
    return;
  bar->callbacks.focused (bar->callbacks.user_data);
  bar->chooser = gtk_file_chooser_native_new (
      bar->field ? _("Choose a Folder") : _("Go to Folder"),
      GTK_WINDOW (gtk_widget_get_toplevel (bar->row)),
      GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
      bar->field ? _("_Choose") : _("_Open"), _("_Cancel"));
  gtk_native_dialog_set_modal (GTK_NATIVE_DIALOG (bar->chooser), TRUE);
  gtk_file_chooser_set_show_hidden (GTK_FILE_CHOOSER (bar->chooser),
                                    bar->show_hidden);
  /* From the folder shown; an archive, or a place on the network that may
   * not answer, is not for the dialog: it starts where it likes. */
  if (bar->uri != NULL && g_str_has_prefix (bar->uri, "file://")
      && !mc_panel_location_may_wait (bar->uri))
    gtk_file_chooser_set_current_folder_uri (GTK_FILE_CHOOSER (bar->chooser),
                                             bar->uri);
  g_signal_connect (bar->chooser, "response", G_CALLBACK (on_browse_response),
                    bar);
  gtk_native_dialog_show (GTK_NATIVE_DIALOG (bar->chooser));
}

/* ---- the strip ------------------------------------------------------------- */

void
mc_path_bar_set_location (McPathBar *bar, const gchar *uri)
{
  gboolean moved = g_strcmp0 (bar->uri, uri) != 0;
  gchar   *copy = g_strdup (uri);

  g_free (bar->uri);
  bar->uri = copy;
  if (moved)
    {
      gchar *server = bar->callbacks.disconnect != NULL ? mc_remote_root (uri)
                                                        : NULL;

      gtk_widget_set_visible (bar->unplug, server != NULL);
      g_free (server);
      fill_crumbs (bar);
    }
  /* A folder read again, by itself, does not take away what is typed. */
  if (moved || !gtk_widget_has_focus (bar->entry))
    reset_entry (bar);
}

void
mc_path_bar_set_show_hidden (McPathBar *bar, gboolean show)
{
  bar->show_hidden = show;
}

GtkWidget *
mc_path_bar_get_widget (McPathBar *bar)
{
  return bar->row;
}

static void
on_unplug (McPathBar *bar)
{
  bar->callbacks.focused (bar->callbacks.user_data);
  bar->callbacks.disconnect (bar->callbacks.user_data);
}

McPathBar *
mc_path_bar_new (const McPathBarCallbacks *callbacks)
{
  McPathBar          *bar = g_new0 (McPathBar, 1);
  GtkWidget          *events = gtk_event_box_new ();
  GtkEntryCompletion *completion;
  GtkCellRenderer    *icon;
  GList              *cells;

  bar->callbacks = *callbacks;
  bar->hints = gtk_list_store_new (N_HINT_COLUMNS, G_TYPE_STRING,
                                   G_TYPE_STRING, G_TYPE_STRING);

  bar->crumbs = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  bar->scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (bar->scroller),
                                  GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_container_add (GTK_CONTAINER (bar->scroller), bar->crumbs);
  gtk_container_add (GTK_CONTAINER (events), bar->scroller);

  bar->entry = gtk_entry_new ();
  gtk_entry_set_width_chars (GTK_ENTRY (bar->entry), 4);

  bar->stack = gtk_stack_new ();
  gtk_container_add (GTK_CONTAINER (bar->stack), events);
  gtk_container_add (GTK_CONTAINER (bar->stack), bar->entry);

  bar->browse = gtk_button_new_from_icon_name ("document-open-symbolic",
                                               GTK_ICON_SIZE_MENU);
  gtk_widget_set_can_focus (bar->browse, FALSE);
  gtk_widget_set_tooltip_text (bar->browse, _("Browse for a folder"));

  bar->unplug = gtk_button_new_from_icon_name ("network-disconnect-symbolic",
                                               GTK_ICON_SIZE_MENU);
  gtk_widget_set_name (bar->unplug, "path-disconnect");
  gtk_widget_set_can_focus (bar->unplug, FALSE);
  gtk_widget_set_no_show_all (bar->unplug, TRUE);
  gtk_widget_set_tooltip_text (bar->unplug, _("Disconnect from the server"));

  bar->arrow = gtk_button_new_from_icon_name ("pan-down-symbolic",
                                              GTK_ICON_SIZE_MENU);
  gtk_widget_set_can_focus (bar->arrow, FALSE);
  gtk_widget_set_tooltip_text (bar->arrow,
                               _("Recent folders and bookmarks (Alt+Down)"));

  bar->row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (bar->row),
                               "mc-path");
  gtk_box_pack_start (GTK_BOX (bar->row),
                      gtk_image_new_from_icon_name ("folder-symbolic",
                                                    GTK_ICON_SIZE_MENU),
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (bar->row), bar->stack, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (bar->row), bar->unplug, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (bar->row), bar->browse, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (bar->row), bar->arrow, FALSE, FALSE, 0);
  gtk_widget_show_all (bar->row);
  g_object_ref_sink (bar->row);

  g_signal_connect (events, "button-press-event",
                    G_CALLBACK (on_crumbs_pressed), bar);
  g_signal_connect (bar->scroller, "size-allocate",
                    G_CALLBACK (on_scroller_allocated), bar);
  g_signal_connect_swapped (bar->browse, "clicked",
                            G_CALLBACK (mc_path_bar_browse), bar);
  g_signal_connect_swapped (bar->unplug, "clicked",
                            G_CALLBACK (on_unplug), bar);
  g_signal_connect_swapped (bar->arrow, "clicked",
                            G_CALLBACK (mc_path_bar_show_recent), bar);
  /* Before the completion's own handlers: Tab is ours, and the hints are
   * ready when it looks at them. */
  g_signal_connect (bar->entry, "key-press-event",
                    G_CALLBACK (on_entry_key_press), bar);
  g_signal_connect (bar->entry, "changed", G_CALLBACK (on_entry_changed), bar);
  g_signal_connect (bar->entry, "activate", G_CALLBACK (on_entry_activate),
                    bar);
  g_signal_connect (bar->entry, "focus-in-event",
                    G_CALLBACK (on_entry_focus_in), bar);
  g_signal_connect (bar->entry, "focus-out-event",
                    G_CALLBACK (on_entry_focus_out), bar);

  completion = gtk_entry_completion_new ();
  gtk_entry_completion_set_model (completion, GTK_TREE_MODEL (bar->hints));
  gtk_entry_completion_set_text_column (completion, HINT_TEXT);
  /* Of a long path the end is what tells it from the others. */
  cells = gtk_cell_layout_get_cells (GTK_CELL_LAYOUT (completion));
  g_object_set (cells->data, "ellipsize", PANGO_ELLIPSIZE_START, "weight",
                PANGO_WEIGHT_NORMAL, NULL);
  g_list_free (cells);
  icon = gtk_cell_renderer_pixbuf_new ();
  gtk_cell_layout_pack_start (GTK_CELL_LAYOUT (completion), icon, FALSE);
  gtk_cell_layout_add_attribute (GTK_CELL_LAYOUT (completion), icon,
                                 "icon-name", HINT_ICON);
  gtk_cell_layout_reorder (GTK_CELL_LAYOUT (completion), icon, 0);
  gtk_entry_completion_set_match_func (completion, every_hint_matches, NULL,
                                       NULL);
  g_signal_connect (completion, "match-selected", G_CALLBACK (on_hint_chosen),
                    bar);
  gtk_entry_set_completion (GTK_ENTRY (bar->entry), completion);
  g_object_unref (completion);

  /* References of our own: the container may be destroyed first. */
  g_object_ref (bar->crumbs);
  g_object_ref (bar->scroller);
  g_object_ref (bar->entry);
  g_object_ref (bar->browse);
  g_object_ref (bar->unplug);
  g_object_ref (bar->arrow);
  return bar;
}

McPathBar *
mc_path_bar_new_field (const McPathBarCallbacks *callbacks)
{
  McPathBar *bar = mc_path_bar_new (callbacks);

  bar->field = TRUE;
  gtk_stack_set_visible_child (GTK_STACK (bar->stack), bar->entry);
  gtk_style_context_add_class (gtk_widget_get_style_context (bar->row),
                               "mc-typing");
  return bar;
}

GtkWidget *
mc_path_bar_get_entry (McPathBar *bar)
{
  return bar->entry;
}

void
mc_path_bar_set_text (McPathBar *bar, const gchar *uri)
{
  gchar *shown = shown_name (uri);

  g_free (bar->uri);
  bar->uri = g_strdup (uri);    /* where Browse starts from */
  set_text (bar, shown);
  gtk_editable_set_position (GTK_EDITABLE (bar->entry), -1);
  g_free (shown);
}

void
mc_path_bar_free (McPathBar *bar)
{
  GtkEntryCompletion *completion;

  if (bar->fit_idle != 0)
    g_source_remove (bar->fit_idle);
  if (bar->popover != NULL)
    {
      g_signal_handlers_disconnect_by_data (bar->popover, bar);
      gtk_widget_destroy (bar->popover);
    }
  g_signal_handlers_disconnect_by_data (bar->scroller, bar);
  g_signal_handlers_disconnect_by_data (bar->entry, bar);
  g_signal_handlers_disconnect_by_data (bar->browse, bar);
  g_signal_handlers_disconnect_by_data (bar->unplug, bar);
  g_signal_handlers_disconnect_by_data (bar->arrow, bar);
  if (bar->chooser != NULL)
    {
      g_signal_handlers_disconnect_by_data (bar->chooser, bar);
      gtk_native_dialog_destroy (GTK_NATIVE_DIALOG (bar->chooser));
      g_object_unref (bar->chooser);
    }
  completion = gtk_entry_get_completion (GTK_ENTRY (bar->entry));
  if (completion != NULL)
    g_signal_handlers_disconnect_by_data (completion, bar);
  gtk_widget_destroy (bar->row);
  g_object_unref (bar->crumbs);
  g_object_unref (bar->scroller);
  g_object_unref (bar->entry);
  g_object_unref (bar->browse);
  g_object_unref (bar->unplug);
  g_object_unref (bar->arrow);
  g_object_unref (bar->row);
  g_object_unref (bar->hints);
  forget_folders (bar);
  g_free (bar->uri);
  g_free (bar);
}
