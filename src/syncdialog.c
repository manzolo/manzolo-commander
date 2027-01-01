/* syncdialog.c - the window that compares the folders of the two panels.
 * See syncdialog.h. */
#include "syncdialog.h"
#include "i18n.h"

#include <gdk/gdkkeysyms.h>

enum { COL_ITEM, COL_NAME, COL_LEFT, COL_WAY, COL_RIGHT, COL_ICON, N_COLS };

/* One comparison, in its thread. One left behind frees itself. */
typedef struct {
  gint          refs;
  gchar        *left;
  gchar        *right;
  McSyncOptions options;
  GCancellable *cancellable;
  GMutex        lock;
  gchar        *where;
  gboolean      finished;
  GPtrArray    *items;
  GError       *error;
} Run;

typedef struct {
  const gchar       *left;
  const gchar       *right;
  GtkWidget         *dialog;
  GtkWidget         *ways;      /* both, to the right, to the left */
  GtkWidget         *subfolders;
  GtkWidget         *content;
  GtkWidget         *hidden;
  GtkWidget         *identical;
  GtkWidget         *view;
  GtkWidget         *status;
  GtkTreeViewColumn *way_column;
  GtkListStore      *store;
  GPtrArray         *items;     /* McSyncItem*; NULL: not known yet */
  GHashTable        *chosen;    /* McSyncItem* → the way given by hand */
  GtkWidget         *menu;      /* the last one shown */
  Run               *run;
  guint              timer;
} Dialog;

/* ---- comparing, in its thread ------------------------------------------------ */

static void
run_unref (Run *run)
{
  if (!g_atomic_int_dec_and_test (&run->refs))
    return;
  g_clear_pointer (&run->items, g_ptr_array_unref);
  g_clear_error (&run->error);
  g_object_unref (run->cancellable);
  g_mutex_clear (&run->lock);
  g_free (run->where);
  g_free (run->left);
  g_free (run->right);
  g_free (run);
}

static void
on_entering (const gchar *path, gpointer data)
{
  Run *run = data;

  g_mutex_lock (&run->lock);
  g_free (run->where);
  run->where = g_filename_display_name (path);
  g_mutex_unlock (&run->lock);
}

static gpointer
run_thread (gpointer data)
{
  Run       *run = data;
  GError    *error = NULL;
  GPtrArray *items = mc_sync_compare (run->left, run->right, &run->options,
                                      on_entering, run, run->cancellable,
                                      &error);

  g_mutex_lock (&run->lock);
  run->items = items;
  run->error = error;
  run->finished = TRUE;
  g_mutex_unlock (&run->lock);
  run_unref (run);
  return NULL;
}

/* ---- the list ------------------------------------------------------------------ */

static McSyncWay
way_of (Dialog *d, GtkTreeIter *iter)
{
  gint way;

  gtk_tree_model_get (GTK_TREE_MODEL (d->store), iter, COL_WAY, &way, -1);
  return way;
}

static McSyncItem *
item_of (Dialog *d, GtkTreeIter *iter)
{
  McSyncItem *item;

  gtk_tree_model_get (GTK_TREE_MODEL (d->store), iter, COL_ITEM, &item, -1);
  return item;
}

static gchar *
describe (const McEntry *entry)
{
  GDateTime *when;
  gchar     *date, *size, *text;

  if (entry == NULL)
    return g_strdup ("—");
  when = g_date_time_new_from_unix_local (entry->mtime);
  date = when != NULL && entry->mtime != 0
      ? g_date_time_format (when, "%Y-%m-%d %H:%M:%S") : g_strdup ("");
  size = entry->is_dir ? g_strdup (_("folder")) : g_format_size (entry->size);
  text = g_strdup_printf ("%s   %s", date, size);
  g_free (size);
  g_free (date);
  if (when != NULL)
    g_date_time_unref (when);
  return text;
}

/* The file that a copy this way would replace, or NULL. */
static const McEntry *
replaced (const McSyncItem *item, McSyncWay way)
{
  return way == MC_SYNC_TO_RIGHT ? item->right
         : way == MC_SYNC_TO_LEFT ? item->left : NULL;
}

static void
update_status (Dialog *d)
{
  GtkStyleContext *context = gtk_widget_get_style_context (d->status);
  GtkTreeModel    *model = GTK_TREE_MODEL (d->store);
  GtkTreeIter      iter;
  guint            to_right = 0, to_left = 0, over = 0, same = 0, i;
  gchar           *text;

  gtk_style_context_remove_class (context, "mc-error");
  for (i = 0; i < d->items->len; i++)
    if (((McSyncItem *) g_ptr_array_index (d->items, i))->state == MC_SYNC_SAME)
      same++;
  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      {
        McSyncWay way = way_of (d, &iter);

        to_right += way == MC_SYNC_TO_RIGHT;
        to_left += way == MC_SYNC_TO_LEFT;
        over += replaced (item_of (d, &iter), way) != NULL;
      }
    while (gtk_tree_model_iter_next (model, &iter));
  if (d->items->len == same)
    text = g_strdup_printf (_("The two folders are the same (%u identical)"), same);
  else
    text = g_strdup_printf (_("%u to copy → right, %u ← left: %u new, %u over "
                            "another file; %u left alone, %u identical"),
                            to_right, to_left, to_right + to_left - over, over,
                            d->items->len - same - to_right - to_left, same);
  gtk_label_set_text (GTK_LABEL (d->status), text);
  g_free (text);
  gtk_dialog_set_response_sensitive (GTK_DIALOG (d->dialog), GTK_RESPONSE_OK,
                                     to_right + to_left > 0);
}

/* The rows, each with the way chosen for it, or else the one proposed. */
static void
show_items (Dialog *d)
{
  gint     ways = gtk_combo_box_get_active (GTK_COMBO_BOX (d->ways));
  gboolean identical = gtk_toggle_button_get_active (
      GTK_TOGGLE_BUTTON (d->identical));
  guint    i;

  if (d->items == NULL)
    return;
  gtk_tree_view_set_model (GTK_TREE_VIEW (d->view), NULL);
  gtk_list_store_clear (d->store);
  for (i = 0; i < d->items->len; i++)
    {
      McSyncItem *item = g_ptr_array_index (d->items, i);
      gchar      *name, *left, *right;
      GIcon      *icon;
      gpointer    chosen;
      McSyncWay   way = mc_sync_propose (item, ways != 2, ways != 1);

      if (g_hash_table_lookup_extended (d->chosen, item, NULL, &chosen))
        way = GPOINTER_TO_INT (chosen);
      if (item->state == MC_SYNC_SAME && !identical)
        continue;
      name = g_filename_display_name (item->path);
      left = describe (item->left);
      right = describe (item->right);
      icon = mc_entry_get_icon (item->left != NULL ? item->left : item->right);
      gtk_list_store_insert_with_values (
          d->store, NULL, -1, COL_ITEM, item, COL_NAME, name, COL_LEFT, left,
          COL_WAY, (gint) way,
          COL_RIGHT, right, COL_ICON, icon, -1);
      g_object_unref (icon);
      g_free (name);
      g_free (left);
      g_free (right);
    }
  gtk_tree_view_set_model (GTK_TREE_VIEW (d->view), GTK_TREE_MODEL (d->store));
  update_status (d);
}

/* A new proposal for all: what was chosen one by one goes. */
static void
on_ways_changed (Dialog *d)
{
  g_hash_table_remove_all (d->chosen);
  show_items (d);
}

static void
set_way (Dialog *d, GtkTreeIter *iter, McSyncWay way)
{
  g_hash_table_insert (d->chosen, item_of (d, iter), GINT_TO_POINTER (way));
  gtk_list_store_set (d->store, iter, COL_WAY, (gint) way, -1);
}

/* →, ←, not at all, and round again, among those that can be. */
static void
turn_way (Dialog *d, GtkTreeIter *iter)
{
  const McSyncItem *item = item_of (d, iter);
  McSyncWay         way = way_of (d, iter);

  do
    way = (way + 1) % 3;
  while (!mc_sync_can_go (item, way));
  set_way (d, iter, way);
}

/* ---- the menu of the marked rows ------------------------------------------------- */

/* All the marked rows that can go this way; with `apply` FALSE it only says
 * whether there is one. */
static gboolean
send_marked (Dialog *d, McSyncWay way, gboolean apply)
{
  GList   *rows, *l;
  gboolean any = FALSE;

  rows = gtk_tree_selection_get_selected_rows (
      gtk_tree_view_get_selection (GTK_TREE_VIEW (d->view)), NULL);
  for (l = rows; l != NULL; l = l->next)
    {
      GtkTreeIter iter;

      if (!gtk_tree_model_get_iter (GTK_TREE_MODEL (d->store), &iter, l->data) ||
          !mc_sync_can_go (item_of (d, &iter), way))
        continue;
      any = TRUE;
      if (apply)
        set_way (d, &iter, way);
    }
  g_list_free_full (rows, (GDestroyNotify) gtk_tree_path_free);
  if (apply)
    update_status (d);
  return any;
}

static void
on_way_chosen (GtkMenuItem *item, gpointer data)
{
  send_marked (data, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (item),
                                                         "way")), TRUE);
}

GtkWidget *
mc_sync_dialog_menu (GtkWidget *view)
{
  Dialog *d = g_object_get_data (G_OBJECT (view), "mc-sync");
  static const struct { const gchar *label; McSyncWay way; } choices[] = {
    { N_ ("Copy Left → _Right"), MC_SYNC_TO_RIGHT },
    { N_ ("Copy _Left ← Right"), MC_SYNC_TO_LEFT },
    { N_ ("Leave _Alone"), MC_SYNC_SKIP },
  };
  guint i;

  if (d->menu != NULL)
    gtk_widget_destroy (d->menu);
  d->menu = gtk_menu_new ();
  gtk_menu_attach_to_widget (GTK_MENU (d->menu), d->view, NULL);
  g_signal_connect (d->menu, "destroy", G_CALLBACK (gtk_widget_destroyed),
                    &d->menu);
  for (i = 0; i < G_N_ELEMENTS (choices); i++)
    {
      GtkWidget *item = gtk_menu_item_new_with_mnemonic (_(choices[i].label));

      g_object_set_data (G_OBJECT (item), "way",
                         GINT_TO_POINTER (choices[i].way));
      gtk_widget_set_sensitive (item, send_marked (d, choices[i].way, FALSE));
      g_signal_connect (item, "activate", G_CALLBACK (on_way_chosen), d);
      gtk_menu_shell_append (GTK_MENU_SHELL (d->menu), item);
    }
  gtk_widget_show_all (d->menu);
  return d->menu;
}

static void
show_menu (Dialog *d, const GdkEvent *event)
{
  mc_sync_dialog_menu (d->view);
  if (event != NULL)
    gtk_menu_popup_at_pointer (GTK_MENU (d->menu), event);
  else
    {
      GtkTreePath *path = NULL;
      GdkRectangle row = { 0, 0, 1, 1 };

      /* By the keyboard: under the row at the cursor. */
      gtk_tree_view_get_cursor (GTK_TREE_VIEW (d->view), &path, NULL);
      if (path != NULL)
        {
          gtk_tree_view_scroll_to_cell (GTK_TREE_VIEW (d->view), path, NULL,
                                        FALSE, 0, 0);
          gtk_tree_view_get_background_area (
              GTK_TREE_VIEW (d->view), path,
              gtk_tree_view_get_column (GTK_TREE_VIEW (d->view), 0), &row);
          gtk_tree_path_free (path);
        }
      gtk_menu_popup_at_rect (
          GTK_MENU (d->menu),
          gtk_tree_view_get_bin_window (GTK_TREE_VIEW (d->view)), &row,
          GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, NULL);
    }
}

static gboolean
on_popup_menu (GtkWidget *view, gpointer data)
{
  show_menu (data, NULL);
  return TRUE;
}

static gboolean
on_view_button_press (GtkWidget *view, GdkEventButton *event, gpointer data)
{
  Dialog            *d = data;
  GtkTreePath       *path;
  GtkTreeViewColumn *column;
  GtkTreeIter        iter;
  gboolean           on_way;

  if (event->type != GDK_BUTTON_PRESS ||
      (event->button != GDK_BUTTON_PRIMARY &&
       event->button != GDK_BUTTON_SECONDARY) ||
      event->window != gtk_tree_view_get_bin_window (GTK_TREE_VIEW (view)) ||
      !gtk_tree_view_get_path_at_pos (GTK_TREE_VIEW (view), event->x, event->y,
                                      &path, &column, NULL, NULL))
    return FALSE;
  if (event->button == GDK_BUTTON_SECONDARY)
    {
      GtkTreeSelection *marked = gtk_tree_view_get_selection (
          GTK_TREE_VIEW (view));

      if (!gtk_tree_selection_path_is_selected (marked, path))
        gtk_tree_view_set_cursor (GTK_TREE_VIEW (view), path, NULL, FALSE);
      gtk_tree_path_free (path);
      show_menu (d, (const GdkEvent *) event);
      return TRUE;
    }
  on_way = column == d->way_column &&
           gtk_tree_model_get_iter (GTK_TREE_MODEL (d->store), &iter, path);
  if (on_way)
    {
      turn_way (d, &iter);
      update_status (d);
    }
  gtk_tree_path_free (path);
  return on_way;
}

/* Space turns the marked rows. */
static gboolean
on_view_key_press (GtkWidget *view, GdkEventKey *event, gpointer data)
{
  Dialog *d = data;
  GList  *rows, *l;

  if (event->keyval != GDK_KEY_space ||
      (event->state & gtk_accelerator_get_default_mod_mask ()) != 0)
    return FALSE;
  rows = gtk_tree_selection_get_selected_rows (
      gtk_tree_view_get_selection (GTK_TREE_VIEW (view)), NULL);
  for (l = rows; l != NULL; l = l->next)
    {
      GtkTreeIter iter;

      if (gtk_tree_model_get_iter (GTK_TREE_MODEL (d->store), &iter, l->data))
        turn_way (d, &iter);
    }
  g_list_free_full (rows, (GDestroyNotify) gtk_tree_path_free);
  update_status (d);
  return TRUE;
}

static gboolean
on_view_tooltip (GtkWidget *view, gint x, gint y, gboolean keyboard,
                 GtkTooltip *tooltip, gpointer data)
{
  Dialog      *d = data;
  GtkTreePath *path;
  GtkTreeIter  iter;
  McSyncItem  *item;
  const McEntry *over;

  if (!gtk_tree_view_get_tooltip_context (GTK_TREE_VIEW (view), &x, &y,
                                          keyboard, NULL, &path, &iter))
    return FALSE;
  item = item_of (d, &iter);
  gtk_tree_view_set_tooltip_row (GTK_TREE_VIEW (view), tooltip, path);
  gtk_tree_path_free (path);
  over = replaced (item, way_of (d, &iter));
  if (over != NULL)
    {
      gchar *what = describe (over);
      gchar *text = g_strdup_printf (_("It replaces the one that is there: %s"),
                                     what);

      gtk_tooltip_set_text (tooltip, text);
      g_free (text);
      g_free (what);
      return TRUE;
    }
  if (item->note == NULL)
    return FALSE;
  gtk_tooltip_set_text (tooltip, item->note);
  return TRUE;
}

static void
way_data (GtkTreeViewColumn *column, GtkCellRenderer *renderer,
          GtkTreeModel *model, GtkTreeIter *iter, gpointer data)
{
  static const gchar *const states[] = { "=", "·", "·", "·", "·", "≠", "!" };
  McSyncItem *item;
  gint        way;

  gtk_tree_model_get (model, iter, COL_ITEM, &item, COL_WAY, &way, -1);
  g_object_set (renderer, "text",
                way == MC_SYNC_TO_RIGHT ? "→" : way == MC_SYNC_TO_LEFT
                    ? "←" : states[item->state],
                "weight", PANGO_WEIGHT_BOLD, "foreground",
                /* green: new there; orange: over another one */
                way != MC_SYNC_SKIP
                    ? replaced (item, way) != NULL ? "#d9730d" : "#2e8b57"
                    : item->state == MC_SYNC_DIFFERENT ||
                              item->state == MC_SYNC_BLOCKED ? "#d9363e"
                                                             : "#888888",
                NULL);
}

/* ---- the comparison, seen from here ------------------------------------------------ */

static void
stop (Dialog *d)
{
  if (d->timer != 0)
    g_source_remove (d->timer);
  d->timer = 0;
  if (d->run != NULL)
    {
      g_cancellable_cancel (d->run->cancellable);
      g_clear_pointer (&d->run, run_unref);
    }
}

static gboolean
on_tick (gpointer data)
{
  Dialog *d = data;
  Run    *run = d->run;

  g_mutex_lock (&run->lock);
  if (!run->finished)
    {
      gchar *text = g_strdup_printf (_("Comparing… %s"),
                                     run->where != NULL ? run->where : "");

      gtk_label_set_text (GTK_LABEL (d->status), text);
      g_free (text);
      g_mutex_unlock (&run->lock);
      return G_SOURCE_CONTINUE;
    }
  g_mutex_unlock (&run->lock);
  d->items = g_steal_pointer (&run->items);
  if (d->items != NULL)
    show_items (d);
  else
    {
      gtk_label_set_text (GTK_LABEL (d->status), run->error->message);
      gtk_style_context_add_class (gtk_widget_get_style_context (d->status),
                                   "mc-error");
    }
  g_clear_pointer (&d->run, run_unref);
  d->timer = 0;
  return G_SOURCE_REMOVE;
}

/* When it opens, and when what to compare changes. */
static void
compare (Dialog *d)
{
  Run *run = g_new0 (Run, 1);

  stop (d);
  gtk_list_store_clear (d->store);
  g_hash_table_remove_all (d->chosen);
  g_clear_pointer (&d->items, g_ptr_array_unref);
  gtk_dialog_set_response_sensitive (GTK_DIALOG (d->dialog), GTK_RESPONSE_OK,
                                     FALSE);
  run->refs = 2;
  run->left = g_strdup (d->left);
  run->right = g_strdup (d->right);
  run->options.subfolders = gtk_toggle_button_get_active (
      GTK_TOGGLE_BUTTON (d->subfolders));
  run->options.content = gtk_toggle_button_get_active (
      GTK_TOGGLE_BUTTON (d->content));
  run->options.hidden = gtk_toggle_button_get_active (
      GTK_TOGGLE_BUTTON (d->hidden));
  run->cancellable = g_cancellable_new ();
  g_mutex_init (&run->lock);
  d->run = run;
  g_thread_unref (g_thread_new ("mc-compare", run_thread, run));
  d->timer = g_timeout_add (60, on_tick, d);
}

/* ---- the window ---------------------------------------------------------------------- */

static GtkTreeViewColumn *
add_text_column (Dialog *d, const gchar *title, gint column, gint width)
{
  GtkCellRenderer   *renderer = gtk_cell_renderer_text_new ();
  GtkTreeViewColumn *view_column = gtk_tree_view_column_new ();

  gtk_tree_view_column_set_title (view_column, title);
  if (column == COL_NAME)
    {
      GtkCellRenderer *icon = gtk_cell_renderer_pixbuf_new ();

      gtk_tree_view_column_pack_start (view_column, icon, FALSE);
      gtk_tree_view_column_add_attribute (view_column, icon, "gicon", COL_ICON);
    }
  gtk_tree_view_column_pack_start (view_column, renderer, TRUE);
  g_object_set (renderer, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, NULL);
  gtk_tree_view_column_add_attribute (view_column, renderer, "text", column);
  gtk_tree_view_column_set_resizable (view_column, TRUE);
  gtk_tree_view_column_set_sizing (view_column, GTK_TREE_VIEW_COLUMN_FIXED);
  gtk_tree_view_column_set_fixed_width (view_column, width);
  gtk_tree_view_column_set_expand (view_column, column == COL_NAME);
  gtk_tree_view_append_column (GTK_TREE_VIEW (d->view), view_column);
  return view_column;
}

static GtkWidget *
add_check (Dialog *d, GtkWidget *box, const gchar *text, gboolean on,
           void (*changed) (Dialog *d))
{
  GtkWidget *check = gtk_check_button_new_with_mnemonic (text);

  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (check), on);
  g_signal_connect_swapped (check, "toggled", G_CALLBACK (changed), d);
  gtk_box_pack_start (GTK_BOX (box), check, FALSE, FALSE, 0);
  return check;
}

/* "Left: photos": of a long path the end is what tells the two apart. */
static gchar *
side_title (const gchar *side, const gchar *uri)
{
  gchar *shown = mc_vfs_for_uri (uri)->display_name (uri);
  gchar *name = g_path_get_basename (shown);
  gchar *title = g_strdup_printf ("%s: %s", side, name);

  g_free (name);
  g_free (shown);
  return title;
}

GPtrArray *
mc_sync_dialog_run (GtkWindow *parent, const gchar *left_uri,
                    const gchar *right_uri, gboolean hidden)
{
  Dialog     d = { left_uri, right_uri };
  GtkWidget *content, *box, *scroller;
  gchar     *left = side_title (_("Left"), left_uri);
  gchar     *right = side_title (_("Right"), right_uri);
  GPtrArray *copies = NULL;

  d.dialog = gtk_dialog_new_with_buttons (
      _("Compare Folders"), parent,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, _("_Close"),
      GTK_RESPONSE_CANCEL, _("Co_py What Is Marked"), GTK_RESPONSE_OK, NULL);
  gtk_window_set_default_size (GTK_WINDOW (d.dialog), 900, 580);
  gtk_style_context_add_class (
      gtk_widget_get_style_context (gtk_dialog_get_widget_for_response (
          GTK_DIALOG (d.dialog), GTK_RESPONSE_OK)), "suggested-action");
  content = gtk_dialog_get_content_area (GTK_DIALOG (d.dialog));
  g_object_set (content, "margin", 12, "spacing", 10, NULL);
  d.status = gtk_label_new ("");
  d.chosen = g_hash_table_new (NULL, NULL);
  d.store = gtk_list_store_new (N_COLS, G_TYPE_POINTER, G_TYPE_STRING,
                                G_TYPE_STRING, G_TYPE_INT, G_TYPE_STRING,
                                G_TYPE_ICON);

  box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  d.ways = gtk_combo_box_text_new ();
  gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (d.ways), _("Both ways ⇄"));
  gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (d.ways),
                                  _("Only left → right"));
  gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (d.ways),
                                  _("Only left ← right"));
  gtk_combo_box_set_active (GTK_COMBO_BOX (d.ways), 0);
  g_signal_connect_swapped (d.ways, "changed", G_CALLBACK (on_ways_changed), &d);
  gtk_box_pack_start (GTK_BOX (box), d.ways, FALSE, FALSE, 0);
  d.subfolders = add_check (&d, box, _("_Subfolders"), TRUE, compare);
  d.content = add_check (&d, box, _("By co_ntent"), FALSE, compare);
  gtk_widget_set_tooltip_text (d.content,
                               _("Reads the files of the same size, on both "
                               "sides: slower, but the dates do not matter"));
  d.hidden = add_check (&d, box, _("_Hidden files too"), hidden, compare);
  d.identical = add_check (&d, box, _("Show the _identical ones"), FALSE,
                           show_items);
  gtk_box_pack_start (GTK_BOX (content), box, FALSE, FALSE, 0);

  d.view = gtk_tree_view_new_with_model (GTK_TREE_MODEL (d.store));
  gtk_tree_view_set_enable_search (GTK_TREE_VIEW (d.view), FALSE);
  gtk_tree_selection_set_mode (
      gtk_tree_view_get_selection (GTK_TREE_VIEW (d.view)),
      GTK_SELECTION_MULTIPLE);
  add_text_column (&d, _("Name"), COL_NAME, 240);
  add_text_column (&d, left, COL_LEFT, 230);
  {
    GtkCellRenderer *renderer = gtk_cell_renderer_text_new ();

    d.way_column = gtk_tree_view_column_new ();
    g_object_set (renderer, "xalign", 0.5, "scale", 1.2, NULL);
    gtk_tree_view_column_pack_start (d.way_column, renderer, TRUE);
    gtk_tree_view_column_set_cell_data_func (d.way_column, renderer, way_data,
                                             NULL, NULL);
    gtk_tree_view_column_set_min_width (d.way_column, 48);
    gtk_tree_view_append_column (GTK_TREE_VIEW (d.view), d.way_column);
  }
  add_text_column (&d, right, COL_RIGHT, 230);
  g_signal_connect (d.view, "button-press-event",
                    G_CALLBACK (on_view_button_press), &d);
  g_signal_connect (d.view, "key-press-event", G_CALLBACK (on_view_key_press),
                    &d);
  g_object_set_data (G_OBJECT (d.view), "mc-sync", &d);
  g_signal_connect (d.view, "popup-menu", G_CALLBACK (on_popup_menu), &d);
  gtk_widget_set_has_tooltip (d.view, TRUE);
  g_signal_connect (d.view, "query-tooltip", G_CALLBACK (on_view_tooltip), &d);
  scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_scrolled_window_set_shadow_type (GTK_SCROLLED_WINDOW (scroller),
                                       GTK_SHADOW_IN);
  gtk_container_add (GTK_CONTAINER (scroller), d.view);
  gtk_box_pack_start (GTK_BOX (content), scroller, TRUE, TRUE, 0);
  gtk_label_set_xalign (GTK_LABEL (d.status), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (d.status), PANGO_ELLIPSIZE_MIDDLE);
  gtk_box_pack_start (GTK_BOX (content), d.status, FALSE, FALSE, 0);
  {
    GtkWidget *hint = gtk_label_new (_("Click an arrow, or press Space, to turn "
                                     "it; the right button has all the "
                                     "choices. Green: new there. Orange: it "
                                     "replaces the file that is there, for "
                                     "good."));

    gtk_label_set_xalign (GTK_LABEL (hint), 0.0);
    gtk_label_set_line_wrap (GTK_LABEL (hint), TRUE);
    gtk_label_set_max_width_chars (GTK_LABEL (hint), 90);
    gtk_style_context_add_class (gtk_widget_get_style_context (hint),
                                 "dim-label");
    gtk_box_pack_start (GTK_BOX (content), hint, FALSE, FALSE, 0);
  }
  gtk_widget_show_all (content);
  gtk_widget_grab_focus (d.view);
  compare (&d);

  if (gtk_dialog_run (GTK_DIALOG (d.dialog)) == GTK_RESPONSE_OK &&
      d.items != NULL)
    {
      GtkTreeIter iter;

      copies = g_ptr_array_new_with_free_func (
          (GDestroyNotify) mc_sync_copy_free);
      if (gtk_tree_model_get_iter_first (GTK_TREE_MODEL (d.store), &iter))
        do
          if (way_of (&d, &iter) != MC_SYNC_SKIP)
            g_ptr_array_add (copies, mc_sync_copy_new (item_of (&d, &iter),
                                                       way_of (&d, &iter),
                                                       left_uri, right_uri));
        while (gtk_tree_model_iter_next (GTK_TREE_MODEL (d.store), &iter));
    }
  stop (&d);
  gtk_widget_destroy (d.dialog);
  g_object_unref (d.store);
  g_hash_table_unref (d.chosen);
  g_clear_pointer (&d.items, g_ptr_array_unref);
  g_free (left);
  g_free (right);
  return copies;
}
