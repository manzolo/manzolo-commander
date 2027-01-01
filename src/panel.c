/* panel.c - one of the two panels. See panel.h.
 *
 * As in Midnight Commander there are a cursor and marks: the cursor is the
 * one highlighted row, moved with the arrows; Insert marks rows, which stay
 * marked while the cursor moves on. Commands act on the marked rows or,
 * with none marked, on the row under the cursor.
 */
#include "dates.h"
#include "dirsize.h"
#include "namematch.h"
#include "i18n.h"
#include "panel.h"
#include "plugin.h"
#include "pathbar.h"
#include "remote.h"
#include "pathhints.h"

#include <gdk/gdkkeysyms.h>
#ifdef G_OS_UNIX
#include <gio/gunixmounts.h>
#else
#include <windows.h>
#endif
#include <string.h>

enum {
  COL_ICON,
  COL_NAME,
  COL_SIZE,
  COL_DATE,
  COL_MODE,
  COL_MARKED,
  COL_WEIGHT,
  COL_STEM,       /* the name without its extension */
  COL_EXT,
  COL_ENTRY,      /* McEntry*, owned by the panel; NULL for ".." */
  COL_SIGN,       /* what a plugin says of it: a letter, and its McMarkKind */
  COL_SIGN_KIND,
  N_COLUMNS
};

struct _McPanel {
  McPanelCallbacks   callbacks;
  GtkWidget         *box;
  McPathBar         *path_bar;
  GtkWidget         *view;
  GtkWidget         *grid;              /* the same rows as large icons */
  GtkWidget         *views;             /* the stack of the two */
  gboolean           icons;             /* the grid is the one shown */
  gint               icon_size;
  const gchar       *dates;      /* the id of a McDateStyle */
  gdouble            wheel;      /* of a touchpad, not yet a whole step */
  GtkCellRenderer   *grid_picture, *grid_text;
  GHashTable        *thumbs;            /* "name/mtime" -> GdkPixbuf: the
                                         * pictures of the folder, small */
  gchar             *thumbs_uri;        /* the folder they are of */
  GCancellable      *thumbs_cancellable;
  GtkWidget         *status;
  GtkListStore      *store;
  GtkWidget         *disk_box;          /* the line over the path: how much
                                         * room the disk of the folder has */
  GtkWidget         *disk_label;
  GtkWidget         *disk_meter;
  GCancellable      *disk_cancellable;  /* the question still unanswered */
  GtkTreeViewColumn *sort_columns[4];   /* indexed by McSortColumn */
  GtkTreeViewColumn *name_column;
  GtkTreeViewColumn *ext_column;
  GtkCellRenderer   *name_renderer;
  gboolean           active;
  GtkTreeViewColumn *columns[3];        /* size, date, rights: may be hidden */
  guint              opening;           /* changes whenever a folder is shown:
                                         * a late answer for another one is
                                         * then ignored */

  gchar        *uri;            /* the folder shown, NULL before the first */
  GPtrArray    *entries;        /* McEntry*, everything in the folder */
  gboolean      show_hidden;
  McSortColumn  sort_column;
  gboolean      sort_descending;
  gchar        *error;          /* shown in the status line until the next
                                 * successful load */
  GCancellable *cancellable;    /* stops a mount still running at the end */

  /* Where the panel has been: Back and Forward. */
  GPtrArray    *back;           /* HistoryStep*, the last one most recent */
  GPtrArray    *forward;        /* HistoryStep*, the last one next */
  gboolean      travelling;     /* a move through them: not a new step */

  /* The tabs: Tab*, at least one. Of the one in front the folder and the
   * history are those above; in the list are those of the others. */
  GPtrArray    *tabs;
  guint         tab;            /* the one in front */
  gpointer      coming;         /* the Tab* asked for, until its folder is
                                 * shown; NULL: none */
  gboolean      closing;        /* and the one left then goes */
  GtkWidget    *tab_strip;

  /* Ctrl+F: only the names that match are shown. */
  GtkWidget    *filter_bar;
  GtkWidget    *filter_entry;
  McNameMatch  *filter;         /* NULL: every one */
  gchar        *filter_text;

  /* The signs of the plugins (git) beside the files of this folder. */
  GtkTreeViewColumn *sign_column;       /* in sight when there are any */
  GHashTable    *signs;                 /* name -> McMark*, or NULL */
  GtkWidget     *summary;               /* at the end of the status line */
  GCancellable  *signs_cancellable;     /* the reading under way */

  /* What Ctrl+Space measured in this folder: name -> FolderSize*. Kept
   * while the folder stays the same, reloads included. */
  GHashTable   *folder_sizes;
  GCancellable *sizes_cancellable;   /* replaced when the folder changes */

  /* Another program changes the folder: the panel follows, a moment after
   * the last change (a copy of many files is one refresh, not hundreds). */
  GFileMonitor *monitor;
  guint         refresh_timer;
  GCancellable *refresh_cancellable;   /* mc_panel_refresh_in_background() */

  /* The renderers of size, date and rights, drawn in a quieter colour. */
  GtkCellRenderer *quiet[3];
  guint            n_quiet;
  GdkRGBA          stripe;    /* the shade of every other row */
  GdkRGBA          accent;    /* of the mark beside the cursor */
  GdkRGBA          quiet_fg;  /* the colour of those three columns */
  GdkRGBA          mark;      /* the colour of a marked row: red, as in
                               * Total Commander */
};

typedef struct {
  gboolean  done;       /* FALSE while it is being counted */
  McDirSize size;
} FolderSize;

/* A folder left, and the row the cursor was on there. */
typedef struct {
  gchar *uri;
  gchar *name;
} HistoryStep;

typedef struct {
  gchar     *uri;       /* NULL: not known yet */
  gchar     *name;      /* where the cursor was */
  GPtrArray *back;      /* while it is not in front */
  GPtrArray *forward;
} Tab;

#define HISTORY_MAX 100

static void
history_step_free (gpointer data)
{
  HistoryStep *step = data;

  g_free (step->uri);
  g_free (step->name);
  g_free (step);
}

static HistoryStep *
history_step_new (const gchar *uri, const gchar *name)
{
  HistoryStep *step = g_new0 (HistoryStep, 1);

  step->uri = g_strdup (uri);
  step->name = g_strdup (name);
  return step;
}

static void
history_push (GPtrArray *steps, HistoryStep *step)
{
  g_ptr_array_add (steps, step);
  if (steps->len > HISTORY_MAX)
    g_ptr_array_remove_index (steps, 0);
}

/* ---- tabs --------------------------------------------------------------- */

static Tab *
tab_new (const gchar *uri)
{
  Tab *tab = g_new0 (Tab, 1);

  tab->uri = g_strdup (uri);
  tab->back = g_ptr_array_new_with_free_func (history_step_free);
  tab->forward = g_ptr_array_new_with_free_func (history_step_free);
  return tab;
}

static void
tab_free (gpointer data)
{
  Tab *tab = data;

  g_clear_pointer (&tab->back, g_ptr_array_unref);
  g_clear_pointer (&tab->forward, g_ptr_array_unref);
  g_free (tab->uri);
  g_free (tab->name);
  g_free (tab);
}

static void update_tabs (McPanel *p);

/* The panel goes elsewhere, or could not go there: no tab is waited for. */
static void
forget_coming (McPanel *p)
{
  p->coming = NULL;
  p->closing = FALSE;
}

/* ---- rows --------------------------------------------------------------- */

static gint
compare_entries (gconstpointer a, gconstpointer b, gpointer user_data)
{
  McPanel *p = user_data;

  return mc_entry_compare (*(McEntry *const *) a, *(McEntry *const *) b,
                           p->sort_column, p->sort_descending);
}


/* A folder shows nothing in the Size column until it is measured. */
static gchar *
size_text (McPanel *p, const McEntry *entry)
{
  FolderSize *measured;

  if (!entry->is_dir)
    return g_format_size (entry->size);
  measured = g_hash_table_lookup (p->folder_sizes, entry->name);
  if (measured == NULL)
    return g_strdup ("<DIR>");
  return measured->done ? g_format_size (measured->size.bytes)
                        : g_strdup ("…");
}

/* What a marked row adds to the total: a folder only once measured. */
static guint64
counted_size (McPanel *p, const McEntry *entry)
{
  FolderSize *measured;

  if (!entry->is_dir)
    return entry->size;
  measured = g_hash_table_lookup (p->folder_sizes, entry->name);
  return measured != NULL && measured->done ? measured->size.bytes : 0;
}

/* The grid: an icon of `icon_size`, a picture half as large again, and
 * room for the name beside and below. */
#define THUMB_SIZE(p)       ((p)->icon_size * 3 / 2)
#define ICON_ITEM_WIDTH(p)  (MAX (THUMB_SIZE (p), 96) + 22)

static void     load_thumbs (McPanel *p);
static void     stop_thumbs (McPanel *p);
static gboolean button_on (McPanel *p, GtkWidget *widget,
                           GdkEventButton *event, gboolean on_row,
                           GtkTreeIter *where);
static void     paint_picture (GtkCellLayout *layout, GtkCellRenderer *renderer,
                               GtkTreeModel *model, GtkTreeIter *iter,
                               gpointer data);
static void     paint_icon_name (GtkCellLayout *layout,
                                 GtkCellRenderer *renderer, GtkTreeModel *model,
                                 GtkTreeIter *iter, gpointer data);

/* The icons of the kinds of file, at the size of the grid: looked up once
 * each, until the theme changes. */
static GHashTable *large_icons;

/* The list, or the grid: the one of the two that is shown. */
static GtkWidget *
shown_view (McPanel *p)
{
  return p->icons ? p->grid : p->view;
}

static void
append_row (McPanel *p, McEntry *entry)
{
  GtkTreeIter iter;
  gchar      *name = g_filename_display_name (entry->name);
  gchar      *size = size_text (p, entry);
  gchar      *date = mc_date_text (entry->mtime, p->dates, NULL);
  gchar      *mode = mc_entry_format_mode (entry);
  /* "report.pdf" is written "report" and, in its own column, "pdf"; a
   * folder keeps its whole name. */
  const gchar *dot = entry->is_dir ? "" : mc_name_extension (entry->name);
  gchar      *ext = g_filename_display_name (dot);
  gchar      *raw = *dot != '\0'
      ? g_strndup (entry->name, dot - entry->name - 1) : NULL;
  gchar      *stem = raw != NULL ? g_filename_display_name (raw)
                                 : g_strdup (name);

  const McMark *sign = p->signs != NULL
      ? g_hash_table_lookup (p->signs, entry->name) : NULL;

  gtk_list_store_append (p->store, &iter);
  GIcon      *icon = mc_entry_get_icon (entry);

  gtk_list_store_set (p->store, &iter,
                      COL_ICON, icon,
                      COL_NAME, name,
                      COL_SIZE, size,
                      COL_DATE, date,
                      COL_MODE, mode,
                      COL_MARKED, FALSE,
                      COL_WEIGHT, PANGO_WEIGHT_NORMAL,
                      COL_STEM, stem,
                      COL_EXT, ext,
                      COL_ENTRY, entry,
                      COL_SIGN, sign != NULL ? sign->text : NULL,
                      COL_SIGN_KIND, sign != NULL ? (gint) sign->kind : 0,
                      -1);
  g_object_unref (icon);
  g_free (raw);
  g_free (stem);
  g_free (ext);
  g_free (name);
  g_free (size);
  g_free (date);
  g_free (mode);
}

static McEntry *
entry_at (McPanel *p, GtkTreeIter *iter)
{
  McEntry *entry = NULL;

  gtk_tree_model_get (GTK_TREE_MODEL (p->store), iter, COL_ENTRY, &entry, -1);
  return entry;
}

static gboolean
cursor_iter (McPanel *p, GtkTreeIter *iter)
{
  GtkTreePath *path = NULL;
  gboolean     ok;

  if (p->icons)
    {
      /* in the grid the cursor is the one item selected */
      GList *chosen = gtk_icon_view_get_selected_items (GTK_ICON_VIEW (p->grid));

      if (chosen != NULL)
        path = gtk_tree_path_copy (chosen->data);
      g_list_free_full (chosen, (GDestroyNotify) gtk_tree_path_free);
      if (path == NULL)
        gtk_icon_view_get_cursor (GTK_ICON_VIEW (p->grid), &path, NULL);
    }
  else
    gtk_tree_view_get_cursor (GTK_TREE_VIEW (p->view), &path, NULL);
  if (path == NULL)
    return FALSE;
  ok = gtk_tree_model_get_iter (GTK_TREE_MODEL (p->store), iter, path);
  gtk_tree_path_free (path);
  return ok;
}

static void
set_cursor (McPanel *p, GtkTreeIter *iter)
{
  GtkTreePath *path = gtk_tree_model_get_path (GTK_TREE_MODEL (p->store),
                                               iter);

  if (p->icons)
    {
      gtk_icon_view_select_path (GTK_ICON_VIEW (p->grid), path);
      gtk_icon_view_set_cursor (GTK_ICON_VIEW (p->grid), path, NULL, FALSE);
      gtk_icon_view_scroll_to_path (GTK_ICON_VIEW (p->grid), path, FALSE,
                                    0, 0);
    }
  else
    {
      gtk_tree_view_set_cursor (GTK_TREE_VIEW (p->view), path, NULL, FALSE);
      gtk_tree_view_scroll_to_cell (GTK_TREE_VIEW (p->view), path, NULL,
                                    FALSE, 0, 0);
    }
  gtk_tree_path_free (path);
}

/* Is this entry one of the rows? */
static gboolean
is_shown (McPanel *p, const McEntry *entry)
{
  return (p->show_hidden || !entry->is_hidden) &&
         (p->filter == NULL || mc_name_match_test (p->filter, entry->name));
}

/* ---- the status line ---------------------------------------------------- */

static void
update_status (McPanel *p)
{
  GtkStyleContext *context = gtk_widget_get_style_context (p->status);
  GtkTreeModel    *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter      iter;
  guint            files = 0, folders = 0, marked_files = 0;
  guint            marked_folders = 0;
  guint64          size = 0, marked_size = 0;
  gchar           *text, *all, *chosen;

  if (p->callbacks.marks_changed != NULL)
    p->callbacks.marks_changed (p, p->callbacks.user_data);
  if (p->error != NULL)
    {
      gtk_style_context_add_class (context, "mc-error");
      gtk_label_set_text (GTK_LABEL (p->status), p->error);
      return;
    }
  gtk_style_context_remove_class (context, "mc-error");

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      {
        McEntry *entry = NULL;
        gboolean is_marked = FALSE;
        guint64  bytes;

        gtk_tree_model_get (model, &iter, COL_ENTRY, &entry,
                            COL_MARKED, &is_marked, -1);
        if (entry == NULL)
          continue;
        bytes = counted_size (p, entry);
        size += bytes;
        if (entry->is_dir)
          folders++;
        else
          files++;
        if (is_marked)
          {
            marked_size += bytes;
            if (entry->is_dir)
              marked_folders++;
            else
              marked_files++;
          }
      }
    while (gtk_tree_model_iter_next (model, &iter));

  /* As Total Commander writes it: what is marked out of what there is,
   * bytes first, then files and folders. */
  all = g_format_size (size);
  chosen = g_format_size (marked_size);
  text = g_strdup_printf ("%s / %s in %u / %u %s, %u / %u %s",
                          chosen, all, marked_files, files,
                          files == 1 ? _("file") : _("files"),
                          marked_folders, folders,
                          folders == 1 ? _("folder") : _("folders"));
  if (p->filter != NULL)
    {
      gchar *with_filter = g_strdup_printf (_("%s — only “%s”"), text,
                                            p->filter_text);

      g_free (text);
      text = with_filter;
    }
  gtk_label_set_text (GTK_LABEL (p->status), text);
  g_free (text);
  g_free (all);
  g_free (chosen);
}

static void
set_error (McPanel *p, const gchar *message)
{
  g_free (p->error);
  p->error = g_strdup (message);
  update_status (p);
}

/* ---- marks -------------------------------------------------------------- */

static void
set_marked (McPanel *p, GtkTreeIter *iter, gboolean marked)
{
  if (entry_at (p, iter) == NULL)       /* ".." cannot be marked */
    return;
  gtk_list_store_set (p->store, iter,
                      COL_MARKED, marked,
                      COL_WEIGHT, marked ? PANGO_WEIGHT_BOLD
                                         : PANGO_WEIGHT_NORMAL,
                      -1);
}

static gboolean
is_marked (McPanel *p, GtkTreeIter *iter)
{
  gboolean marked = FALSE;

  gtk_tree_model_get (GTK_TREE_MODEL (p->store), iter, COL_MARKED, &marked,
                      -1);
  return marked;
}

typedef enum { MARK_ALL, MARK_INVERT } MarkMode;

static void
mark_rows (McPanel *p, MarkMode mode)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      set_marked (p, &iter, mode == MARK_ALL || !is_marked (p, &iter));
    while (gtk_tree_model_iter_next (model, &iter));
  update_status (p);
}

/* Insert: marks the row under the cursor, or takes the mark off, and moves
 * to the next one, so that holding the key marks a run of rows. */
static void
toggle_mark_and_advance (McPanel *p)
{
  GtkTreeIter iter;

  if (!cursor_iter (p, &iter))
    return;
  set_marked (p, &iter, !is_marked (p, &iter));
  if (gtk_tree_model_iter_next (GTK_TREE_MODEL (p->store), &iter))
    set_cursor (p, &iter);
  update_status (p);
}

/* Shift+Down and Shift+Up: as Insert, but the way of the arrow, so that
 * holding them marks a run of rows down or up. */
static void
toggle_mark_and_step (McPanel *p, gboolean down)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;

  if (!cursor_iter (p, &iter))
    return;
  set_marked (p, &iter, !is_marked (p, &iter));
  if (down ? gtk_tree_model_iter_next (model, &iter)
           : gtk_tree_model_iter_previous (model, &iter))
    set_cursor (p, &iter);
  update_status (p);
}

/* Shift+click: marks every row from the cursor to this one, both
 * included, whichever comes first, and takes the cursor there. Rows
 * marked before stay marked. */
static void
mark_through (McPanel *p, GtkTreeIter *to)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   from, iter;
  GtkTreePath  *a, *b, *last;

  if (!cursor_iter (p, &from))
    from = *to;
  a = gtk_tree_model_get_path (model, &from);
  b = gtk_tree_model_get_path (model, to);
  if (gtk_tree_path_compare (a, b) <= 0)
    {
      iter = from;
      last = b;
    }
  else
    {
      iter = *to;
      last = a;
    }
  for (;;)
    {
      GtkTreePath *here = gtk_tree_model_get_path (model, &iter);
      gboolean     done = gtk_tree_path_compare (here, last) >= 0;

      gtk_tree_path_free (here);
      set_marked (p, &iter, TRUE);
      if (done || !gtk_tree_model_iter_next (model, &iter))
        break;
    }
  gtk_tree_path_free (a);
  gtk_tree_path_free (b);
  set_cursor (p, to);
  update_status (p);
}

void
mc_panel_mark_through (McPanel *p, const gchar *name)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;

  g_return_if_fail (p != NULL && name != NULL);
  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      {
        McEntry *entry = entry_at (p, &iter);

        if (entry != NULL && g_str_equal (entry->name, name))
          {
            mark_through (p, &iter);
            return;
          }
      }
    while (gtk_tree_model_iter_next (model, &iter));
}

/* ---- loading a folder --------------------------------------------------- */

/* Fills the list from p->entries. The cursor goes on the entry of that
 * location or, failing that, of that name, or on the first row. */
static void
fill (McPanel *p, const gchar *select_uri, const gchar *select_name)
{
  const McVfs  *vfs = mc_vfs_for_uri (p->uri);
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter, chosen;
  gboolean      found = FALSE;
  gchar        *parent;
  guint         i;

  g_ptr_array_sort_with_data (p->entries, compare_entries, p);

  gtk_list_store_clear (p->store);
  parent = vfs->get_parent (p->uri);
  if (parent != NULL)
    {
      GIcon *up = g_themed_icon_new ("mc-folder-up-symbolic");

      gtk_list_store_append (p->store, &iter);
      gtk_list_store_set (p->store, &iter,
                          COL_ICON, up,
                          COL_NAME, "..",
                          COL_STEM, "..",
                          COL_WEIGHT, PANGO_WEIGHT_NORMAL,
                          -1);
      g_object_unref (up);
      g_free (parent);
    }
  for (i = 0; i < p->entries->len; i++)
    {
      McEntry *entry = g_ptr_array_index (p->entries, i);

      if (is_shown (p, entry))
        append_row (p, entry);
    }

  if (gtk_tree_model_get_iter_first (model, &iter))
    {
      chosen = iter;
      do
        {
          McEntry *entry = entry_at (p, &iter);

          if (entry == NULL)
            continue;
          if (select_uri != NULL && g_str_equal (entry->uri, select_uri))
            {
              chosen = iter;
              found = TRUE;
            }
          else if (!found && select_name != NULL &&
                   g_str_equal (entry->name, select_name))
            chosen = iter;
        }
      while (gtk_tree_model_iter_next (model, &iter));
      set_cursor (p, &chosen);
    }
  update_status (p);
  load_thumbs (p);
}

/* Another folder: what was measured, or is being, belongs to the old one. */
static void
forget_folder_sizes (McPanel *p)
{
  g_cancellable_cancel (p->sizes_cancellable);
  g_object_unref (p->sizes_cancellable);
  p->sizes_cancellable = g_cancellable_new ();
  g_hash_table_remove_all (p->folder_sizes);
}

/* ---- the signs of the plugins ---------------------------------------------- */

static void
decoration_free (gpointer data)
{
  McDecoration *d = data;

  g_clear_pointer (&d->marks, g_hash_table_unref);
  g_free (d->summary);
  g_free (d);
}

/* In the worker: what the plugins say of the folder, all together. NULL if
 * none has a word on it. */
static void
read_signs (GTask *task, gpointer source, gpointer uri,
            GCancellable *cancellable)
{
  const GPtrArray *all = g_object_get_data (G_OBJECT (task), "mc-decorators");
  McDecoration    *result = NULL;
  guint            i;

  for (i = 0; i < all->len && !g_cancellable_is_cancelled (cancellable); i++)
    {
      const McDecorator *decorator = g_ptr_array_index (all, i);
      McDecoration      *one = decorator->read (uri, cancellable,
                                                decorator->user_data);

      if (one == NULL)
        continue;
      if (result == NULL)
        result = one;
      else
        {
          GHashTableIter iter;
          gpointer       name, mark;

          g_hash_table_iter_init (&iter, one->marks);
          while (g_hash_table_iter_next (&iter, &name, &mark))
            if (!g_hash_table_contains (result->marks, name))
              {
                McMark *copy = g_new (McMark, 1);

                *copy = *(const McMark *) mark;
                g_hash_table_insert (result->marks, g_strdup (name), copy);
              }
          decoration_free (one);
        }
    }
  g_task_return_pointer (task, result, decoration_free);
}

static void
show_signs (McPanel *p, McDecoration *d)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;
  gboolean      any = d != NULL && g_hash_table_size (d->marks) > 0;

  g_clear_pointer (&p->signs, g_hash_table_unref);
  if (any)
    p->signs = g_hash_table_ref (d->marks);
  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      {
        McEntry      *entry = NULL;
        const McMark *sign;

        gtk_tree_model_get (model, &iter, COL_ENTRY, &entry, -1);
        sign = any && entry != NULL
            ? g_hash_table_lookup (p->signs, entry->name) : NULL;
        gtk_list_store_set (p->store, &iter,
                            COL_SIGN, sign != NULL ? sign->text : NULL,
                            COL_SIGN_KIND, sign != NULL ? (gint) sign->kind : 0,
                            -1);
      }
    while (gtk_tree_model_iter_next (model, &iter));
  gtk_tree_view_column_set_visible (p->sign_column, any);
  gtk_label_set_text (GTK_LABEL (p->summary),
                      d != NULL && d->summary != NULL ? d->summary : "");
  gtk_widget_set_tooltip_text (p->summary, d != NULL ? d->summary : NULL);
  gtk_widget_set_visible (p->summary, d != NULL && d->summary != NULL);
}

static void
on_signs (GObject *source, GAsyncResult *result, gpointer user_data)
{
  GError       *error = NULL;
  McDecoration *d = g_task_propagate_pointer (G_TASK (result), &error);

  /* Cancelled: the panel is gone, or shows another folder. */
  if (error != NULL)
    {
      g_error_free (error);
      return;
    }
  show_signs (user_data, d);
  if (d != NULL)
    decoration_free (d);
}

static void
stop_signs (McPanel *p)
{
  if (p->signs_cancellable != NULL)
    g_cancellable_cancel (p->signs_cancellable);
  g_clear_object (&p->signs_cancellable);
}

/* Asks the plugins again; what is shown stays until they answer. */
static void
update_signs (McPanel *p)
{
  const GPtrArray *all = mc_plugins_get_decorators ();
  GTask           *task;

  stop_signs (p);
  if (all->len == 0 || p->uri == NULL ||
      !g_str_has_prefix (p->uri, "file://") ||
      mc_panel_location_may_wait (p->uri))
    return;
  p->signs_cancellable = g_cancellable_new ();
  task = g_task_new (NULL, p->signs_cancellable, on_signs, p);
  g_object_set_data (G_OBJECT (task), "mc-decorators", (gpointer) all);
  g_task_set_task_data (task, g_strdup (p->uri), g_free);
  g_task_run_in_thread (task, read_signs);
  g_object_unref (task);
}

/* Another folder: all of it is shown. */
static void
forget_filter (McPanel *p)
{
  g_clear_pointer (&p->filter, mc_name_match_free);
  g_clear_pointer (&p->filter_text, g_free);
  gtk_widget_hide (p->filter_bar);
}

static void watch (McPanel *p);

/* ---- the disk line ------------------------------------------------------- */

static void
on_disk_info (GObject *source, GAsyncResult *result, gpointer user_data)
{
  McPanel         *p = user_data;
  GError          *error = NULL;
  GFileInfo       *info = g_file_query_filesystem_info_finish (
      G_FILE (source), result, &error);
  GtkStyleContext *context;
  guint64          size = 0, free_bytes = 0;

  /* Stopped: the panel asked again, or is gone. Nothing to touch. */
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      g_error_free (error);
      return;
    }
  g_clear_error (&error);
  if (info != NULL &&
      g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE) &&
      g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE))
    {
      size = g_file_info_get_attribute_uint64 (
          info, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE);
      free_bytes = g_file_info_get_attribute_uint64 (
          info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE);
    }
  g_clear_object (&info);

  context = gtk_widget_get_style_context (p->disk_box);
  if (size > 0 && free_bytes <= size)
    {
      gchar  *room = g_format_size (free_bytes);
      gchar  *whole = g_format_size (size);
      gchar  *text = g_strdup_printf (_("%s free of %s"), room, whole);
      gdouble used = (gdouble) (size - free_bytes) / (gdouble) size;

      gtk_label_set_text (GTK_LABEL (p->disk_label), text);
      gtk_level_bar_set_value (GTK_LEVEL_BAR (p->disk_meter), used);
      gtk_widget_show (p->disk_meter);
      /* Nearly full: the meter turns red. */
      if (used >= 0.9)
        gtk_style_context_add_class (context, "mc-full");
      else
        gtk_style_context_remove_class (context, "mc-full");
      g_free (text);
      g_free (whole);
      g_free (room);
    }
  else
    {
      /* A place that has no size to tell (the wastebasket, an archive). */
      gtk_label_set_text (GTK_LABEL (p->disk_label), "");
      gtk_widget_hide (p->disk_meter);
      gtk_style_context_remove_class (context, "mc-full");
    }
}

/* Asks the disk of the folder shown how much room it has: in the
 * background, a network place may take its time to answer. */
static void
update_disk (McPanel *p)
{
  GFile *file;

  if (p->uri == NULL)
    return;
  if (p->disk_cancellable != NULL)
    {
      g_cancellable_cancel (p->disk_cancellable);
      g_object_unref (p->disk_cancellable);
    }
  p->disk_cancellable = g_cancellable_new ();
  file = g_file_new_for_uri (p->uri);
  g_file_query_filesystem_info_async (
      file,
      G_FILE_ATTRIBUTE_FILESYSTEM_SIZE "," G_FILE_ATTRIBUTE_FILESYSTEM_FREE,
      G_PRIORITY_DEFAULT, p->disk_cancellable, on_disk_info, p);
  g_object_unref (file);
}

/* Where the cursor goes when `entries` replace the rows shown: the name it
 * is on or, if that is gone (deleted, moved away), the nearest one below
 * that is still there, else the nearest above. NULL: the first row. */
static gchar *
name_to_keep (McPanel *p, GPtrArray *entries)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   at, iter;
  GHashTable   *there;
  gchar        *name = NULL;
  gboolean      more;
  guint         i;

  if (!cursor_iter (p, &at) || entry_at (p, &at) == NULL)
    return NULL;
  there = g_hash_table_new (g_str_hash, g_str_equal);
  for (i = 0; i < entries->len; i++)
    {
      McEntry *entry = g_ptr_array_index (entries, i);

      if (is_shown (p, entry))
        g_hash_table_add (there, entry->name);
    }
  iter = at;
  for (more = TRUE; more && name == NULL;
       more = gtk_tree_model_iter_next (model, &iter))
    if (g_hash_table_contains (there, entry_at (p, &iter)->name))
      name = g_strdup (entry_at (p, &iter)->name);
  iter = at;
  while (name == NULL && gtk_tree_model_iter_previous (model, &iter) &&
         entry_at (p, &iter) != NULL)
    if (g_hash_table_contains (there, entry_at (p, &iter)->name))
      name = g_strdup (entry_at (p, &iter)->name);
  g_hash_table_unref (there);
  return name;
}

/* The tab in front, kept as it is until it comes back; its lists go with
 * it. With `closing` it goes for good. */
static void
put_tab_away (McPanel *p)
{
  Tab        *tab = g_ptr_array_index (p->tabs, p->tab);
  GtkTreeIter iter;
  McEntry    *at = cursor_iter (p, &iter) ? entry_at (p, &iter) : NULL;

  if (p->closing)
    {
      p->closing = FALSE;
      g_ptr_array_set_size (p->back, 0);
      g_ptr_array_set_size (p->forward, 0);
      g_ptr_array_remove_index (p->tabs, p->tab);
      return;
    }
  g_free (tab->uri);
  tab->uri = g_strdup (p->uri);
  g_free (tab->name);
  tab->name = at != NULL ? g_strdup (at->name) : NULL;
  {
    GPtrArray *back = tab->back, *forward = tab->forward;

    tab->back = p->back;
    tab->forward = p->forward;
    p->back = back;             /* empty: those of a tab in front are */
    p->forward = forward;
  }
}

static void
bring_tab (McPanel *p)
{
  Tab       *tab = p->coming;
  GPtrArray *back = p->back, *forward = p->forward;

  p->back = tab->back;
  p->forward = tab->forward;
  tab->back = back;
  tab->forward = forward;
  g_ptr_array_find (p->tabs, tab, &p->tab);
  p->coming = NULL;
}

/* Shows `entries`, the listing of `uri`, which the panel now owns. */
static void
show_listing (McPanel *p, const gchar *uri, GPtrArray *entries,
              const gchar *select_uri, const gchar *select_name)
{
  gboolean moved = g_strcmp0 (p->uri, uri) != 0;

  /* Wherever the panel goes, a folder still being opened in the
   * background no longer matters. */
  p->opening++;

  /* The tab asked for is here: the one left keeps its way back. */
  if (p->coming != NULL && g_strcmp0 (uri, ((Tab *) p->coming)->uri) == 0)
    {
      put_tab_away (p);
      bring_tab (p);
      moved = TRUE;
    }
  /* Another folder: the one left is a step back, and the way forward is
   * forgotten, unless this is Back or Forward itself. */
  else if (p->uri != NULL && g_strcmp0 (p->uri, uri) != 0 && !p->travelling)
    {
      GtkTreeIter iter;
      McEntry    *at = cursor_iter (p, &iter) ? entry_at (p, &iter) : NULL;

      history_push (p->back,
                    history_step_new (p->uri, at != NULL ? at->name : NULL));
      g_ptr_array_set_size (p->forward, 0);
    }

  /* The store points into the old entries: empty it before they go. */
  gtk_list_store_clear (p->store);
  g_clear_pointer (&p->entries, g_ptr_array_unref);
  p->entries = entries;

  if (moved)
    {
      forget_folder_sizes (p);
      forget_filter (p);
      stop_signs (p);
      show_signs (p, NULL);
    }
  if (p->uri != uri)
    {
      g_free (p->uri);
      p->uri = g_strdup (uri);
      if (moved || p->monitor == NULL)
        watch (p);
    }
  g_clear_pointer (&p->error, g_free);

  mc_recent_add (p->uri);
  mc_path_bar_set_location (p->path_bar, p->uri);
  /* What is mounted with sshfs in the folder of the program is its own, even
   * when it was there from another time. */
  if (moved && g_str_has_prefix (p->uri, "file:"))
    mc_remote_opened (p->uri);

  fill (p, select_uri, select_name);
  update_disk (p);
  if (moved)
    update_tabs (p);
  update_signs (p);
  /* Another folder: the window must hear of it also when the cursor does
   * not move, as in a place with no line at all (an empty wastebasket). */
  if (moved && p->callbacks.cursor_moved != NULL)
    p->callbacks.cursor_moved (p, p->callbacks.user_data);
}

static gboolean
load (McPanel *p, const gchar *uri, const gchar *select_uri,
      const gchar *select_name, GError **error)
{
  GPtrArray *entries = mc_vfs_for_uri (uri)->list (uri, NULL, error);

  if (entries == NULL)
    return FALSE;
  show_listing (p, uri, entries, select_uri, select_name);
  return TRUE;
}

/* ---- places that may not answer -------------------------------------------- */

/* How long a place on the network gets to answer, a question to the
 * person (a password, a server's key) not counted. */
static guint
answer_timeout_ms (void)
{
  const gchar *test = g_getenv ("MC_TEST_ANSWER_TIMEOUT_MS");

  return test != NULL ? (guint) g_ascii_strtoull (test, NULL, 10) : 15000;
}

/* One wait for a place: its own cancellable, cancelled by the panel going
 * away or by the clock running out (then `timed_out`). */
typedef struct {
  McPanel         *panel;
  gchar           *uri;
  gchar           *select_uri;   /* where the cursor lands, as in load() */
  gchar           *select_name;  /* or on this name; may be NULL */
  guint            opening;      /* the panel's count when it started */
  gboolean         noted;        /* a folder of last time: failures logged */
  gboolean         mounted;      /* already connected once: no second try */
  GCancellable    *cancel;
  GCancellable    *panel_cancel;
  gulong           chained;
  guint            timer;
  gboolean         timed_out;
  GMountOperation *operation;
} Wait;

static void
cancel_other (GCancellable *cancellable, gpointer other)
{
  g_cancellable_cancel (other);
}

static gboolean
on_wait_timeout (gpointer data)
{
  Wait *w = data;

  w->timer = 0;
  w->timed_out = TRUE;
  g_cancellable_cancel (w->cancel);
  return G_SOURCE_REMOVE;
}

static void
wait_clock_start (Wait *w)
{
  if (w->timer == 0)
    w->timer = g_timeout_add (answer_timeout_ms (), on_wait_timeout, w);
}

static void
wait_clock_stop (Wait *w)
{
  if (w->timer != 0)
    g_source_remove (w->timer);
  w->timer = 0;
}

static Wait *
wait_new (McPanel *p, const gchar *uri, const gchar *select_uri,
          gboolean noted)
{
  Wait *w = g_new0 (Wait, 1);

  w->panel = p;
  w->uri = g_strdup (uri);
  w->select_uri = g_strdup (select_uri);
  w->noted = noted;
  w->opening = ++p->opening;
  w->cancel = g_cancellable_new ();
  w->panel_cancel = g_object_ref (p->cancellable);
  w->chained = g_cancellable_connect (p->cancellable, G_CALLBACK (cancel_other),
                                      g_object_ref (w->cancel), g_object_unref);
  wait_clock_start (w);
  return w;
}

static void
wait_free (gpointer data)
{
  Wait *w = data;

  wait_clock_stop (w);
  if (w->operation != NULL)
    {
      g_signal_handlers_disconnect_by_data (w->operation, w);
      g_object_unref (w->operation);
    }
  g_cancellable_disconnect (w->panel_cancel, w->chained);
  g_object_unref (w->panel_cancel);
  g_object_unref (w->cancel);
  g_free (w->uri);
  g_free (w->select_uri);
  g_free (w->select_name);
  g_free (w);
}

/* The panel is gone, or went elsewhere meanwhile: not a word to it. */
static gboolean
wait_still_wanted (Wait *w)
{
  return !g_cancellable_is_cancelled (w->panel_cancel) &&
         w->panel->opening == w->opening;
}

static void
note_not_opened (McPanel *p, const gchar *uri, const gchar *why)
{
  gchar *shown = mc_vfs_for_uri (uri)->display_name (uri);
  gchar *text = g_strdup_printf (_("Could not open %s (%s): the panel shows %s "
                                 "instead"), shown, why,
                                 p->uri != NULL ? p->uri : "nothing");

  if (p->callbacks.note != NULL)
    p->callbacks.note (p, text, p->callbacks.user_data);
  g_free (text);
  g_free (shown);
}

static void
wait_failed (Wait *w, const GError *error)
{
  gchar *why = w->timed_out
      ? g_strdup_printf (_("No answer in %u seconds"), (answer_timeout_ms () + 999) / 1000)
      : g_strdup (error != NULL ? error->message : _("cannot reach the location"));

  set_error (w->panel, why);
  forget_coming (w->panel);
  if (w->noted)
    note_not_opened (w->panel, w->uri, why);
  g_free (why);
}

static void open_later (Wait *w);

static void
on_mounted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Wait   *w = user_data;
  GError *error = NULL;

  g_file_mount_enclosing_volume_finish (G_FILE (source), result, &error);
  wait_clock_stop (w);
  if (!wait_still_wanted (w))
    ;
  else if (error == NULL ||
           g_error_matches (error, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED))
    {
      Wait *next = wait_new (w->panel, w->uri, w->select_uri, w->noted);

      if (error == NULL)
        mc_remote_opened (w->uri);
      next->mounted = TRUE;
      next->select_name = g_strdup (w->select_name);
      open_later (next);
    }
  else
    wait_failed (w, error);
  g_clear_error (&error);
  wait_free (w);
}

/* A question to the person stops the clock until it is answered. The two
 * signals carry different things: swapped, only the Wait is looked at. */
static void
on_asking (Wait *w)
{
  wait_clock_stop (w);
}

static void
on_answered (GMountOperation *operation, GMountOperationResult result,
             gpointer data)
{
  wait_clock_start (data);
}

/* A network location that is not connected yet: connect, asking for the
 * password if it takes one, then show it. */
static void
mount_later (Wait *w)
{
  GtkWidget *toplevel = gtk_widget_get_toplevel (w->panel->box);
  GFile     *file = g_file_new_for_uri (w->uri);

  w->operation = gtk_mount_operation_new (GTK_IS_WINDOW (toplevel)
                                              ? GTK_WINDOW (toplevel) : NULL);
  g_signal_connect_swapped (w->operation, "ask-password",
                            G_CALLBACK (on_asking), w);
  g_signal_connect_swapped (w->operation, "ask-question",
                            G_CALLBACK (on_asking), w);
  g_signal_connect (w->operation, "reply", G_CALLBACK (on_answered), w);
  set_error (w->panel, _("Connecting…"));
  g_file_mount_enclosing_volume (file, G_MOUNT_MOUNT_NONE, w->operation,
                                 w->cancel, on_mounted, w);
  g_object_unref (file);
}

static void
open_in_thread (GTask *task, gpointer source, gpointer data,
                GCancellable *cancellable)
{
  Wait      *w = data;
  GError    *error = NULL;
  GPtrArray *entries = mc_vfs_for_uri (w->uri)->list (w->uri, cancellable,
                                                      &error);

  if (entries == NULL)
    g_task_return_error (task, error);
  else
    g_task_return_pointer (task, entries, (GDestroyNotify) g_ptr_array_unref);
}

static void
on_opened (GObject *source, GAsyncResult *result, gpointer user_data)
{
  GTask     *task = G_TASK (result);
  Wait      *w = g_task_get_task_data (task);
  GError    *error = NULL;
  GPtrArray *entries = g_task_propagate_pointer (task, &error);

  wait_clock_stop (w);
  if (!wait_still_wanted (w))
    g_clear_pointer (&entries, g_ptr_array_unref);
  else if (entries != NULL)
    show_listing (w->panel, w->uri, entries, w->select_uri, w->select_name);
  else if (!w->mounted && !w->timed_out &&
           g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_MOUNTED) &&
           mc_vfs_for_uri (w->uri) == mc_vfs_gio ())
    {
      Wait *next = wait_new (w->panel, w->uri, w->select_uri, w->noted);

      next->select_name = g_strdup (w->select_name);
      mount_later (next);
    }
  /* A folder of last time does not ask: nobody wanted it now. */
  else if (!w->noted && w->panel->callbacks.unlock != NULL &&
           mc_vfs_get_lock (w->uri) != NULL)
    {
      set_error (w->panel, error->message);
      if (w->panel->callbacks.unlock (w->panel, w->uri,
                                      w->panel->callbacks.user_data) &&
          wait_still_wanted (w))
        {
          Wait *next = wait_new (w->panel, w->uri, w->select_uri, FALSE);

          next->select_name = g_strdup (w->select_name);
          open_later (next);
        }
      else if (wait_still_wanted (w))
        wait_failed (w, error);
    }
  else
    wait_failed (w, error);
  g_clear_error (&error);
}

/* Lists the place from a worker thread, the panel staying where it is
 * meanwhile; the Wait goes with the task. */
static void
open_later (Wait *w)
{
  GTask *task = g_task_new (NULL, w->cancel, on_opened, NULL);

  if (mc_vfs_get_batch (mc_vfs_for_uri (w->uri)) != NULL)
    {
      /* An archive of this disk: a large one takes the time it takes. */
      set_error (w->panel, _("Reading…"));
      wait_clock_stop (w);
    }
  else
    set_error (w->panel, _("Connecting…"));
  g_task_set_task_data (task, w, wait_free);
  /* Cancelled (the clock ran out, the panel went), the answer is given at
   * once: the thread may stay stuck in a mount that never answers. */
  g_task_set_return_on_cancel (task, TRUE);
  g_task_run_in_thread (task, open_in_thread);
  g_object_unref (task);
}

void
mc_panel_open_in_background (McPanel *p, const gchar *uri)
{
  forget_coming (p);
  open_later (wait_new (p, uri, NULL, TRUE));
}

static void
go_waiting (McPanel *p, void (*how) (Wait *), const gchar *uri,
            const gchar *select_uri, const gchar *select_name)
{
  Wait *w = wait_new (p, uri, select_uri, FALSE);

  w->select_name = g_strdup (select_name);
  how (w);
}

/* Shows a folder, the cursor on `select_uri` or `select_name` if it is in
 * there. */
static void
open_folder (McPanel *p, const gchar *uri, const gchar *select_uri,
             const gchar *select_name)
{
  GError *error = NULL;
  gchar  *previous = g_strdup (select_uri);
  gchar  *target = g_strdup (uri);    /* `uri` may be an entry's, freed
                                       * while loading */

  /* A place on the network is never waited for: the window stays alive,
   * and gives up after a while. */
  if (mc_panel_location_may_wait (target))
    go_waiting (p, open_later, target, previous, select_name);
  /* Coming up from a folder, the cursor lands on the folder just left. */
  else if (!load (p, target, previous, select_name, &error))
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_MOUNTED) &&
          mc_vfs_for_uri (target) == mc_vfs_gio ())
        go_waiting (p, mount_later, target, previous, select_name);
      else
        {
          set_error (p, error->message);
          forget_coming (p);
        }
      g_error_free (error);
    }
  g_free (target);
  g_free (previous);
}

/* The same, for all but a change of tab: one still waited for is not
 * wanted any more. */
static void
go_to (McPanel *p, const gchar *uri, const gchar *select_uri)
{
  forget_coming (p);
  open_folder (p, uri, select_uri, NULL);
}

/* ---- the strip of the tabs ------------------------------------------------ */

static guint
tab_of_button (GtkWidget *button)
{
  return GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (button), "mc-tab"));
}

static gboolean
on_tab_pressed (GtkWidget *button, GdkEventButton *event, gpointer data)
{
  McPanel *p = data;

  if (event->type != GDK_BUTTON_PRESS ||
      (event->button != GDK_BUTTON_PRIMARY &&
       event->button != GDK_BUTTON_MIDDLE))
    return FALSE;
  /* The strip is made anew by either: nothing more about this button. */
  if (event->button == GDK_BUTTON_MIDDLE)
    mc_panel_close_tab (p, tab_of_button (button));
  else
    {
      mc_panel_select_tab (p, tab_of_button (button));
      mc_panel_grab_focus (p);
    }
  return TRUE;
}

static void
on_tab_close (GtkWidget *button, gpointer data)
{
  mc_panel_close_tab (data, tab_of_button (button));
}

static void
on_tab_new (GtkWidget *button, gpointer data)
{
  mc_panel_add_tab (data, NULL, FALSE);
  mc_panel_grab_focus (data);
}

static GtkWidget *
strip_button (const gchar *icon, const gchar *tip)
{
  GtkWidget *button = gtk_button_new_from_icon_name (icon, GTK_ICON_SIZE_MENU);

  gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
  gtk_widget_set_can_focus (button, FALSE);
  gtk_widget_set_tooltip_text (button, tip);
  return button;
}

static GtkWidget *
tab_widget (McPanel *p, guint n)
{
  const gchar *uri = n == p->tab && p->uri != NULL
      ? p->uri : ((Tab *) g_ptr_array_index (p->tabs, n))->uri;
  gchar       *shown = uri != NULL ? mc_vfs_for_uri (uri)->display_name (uri)
                                   : g_strdup ("");
  gchar       *name = g_path_get_basename (shown);
  GtkWidget   *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget   *label = gtk_label_new (name);
  GtkWidget   *press = gtk_event_box_new ();
  GtkWidget   *close = strip_button ("window-close-symbolic",
                                     _("Close this tab (Ctrl+W)"));

  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 24);
  gtk_container_add (GTK_CONTAINER (press), label);
  gtk_event_box_set_visible_window (GTK_EVENT_BOX (press), FALSE);
  gtk_widget_set_tooltip_text (press, shown);
  g_object_set_data (G_OBJECT (press), "mc-tab", GUINT_TO_POINTER (n));
  g_object_set_data (G_OBJECT (close), "mc-tab", GUINT_TO_POINTER (n));
  g_signal_connect (press, "button-press-event", G_CALLBACK (on_tab_pressed), p);
  g_signal_connect (close, "clicked", G_CALLBACK (on_tab_close), p);
  gtk_box_pack_start (GTK_BOX (box), press, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), close, FALSE, FALSE, 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (box), "mc-tab");
  if (n == p->tab)
    gtk_style_context_add_class (gtk_widget_get_style_context (box),
                                 "mc-front");
  g_free (name);
  g_free (shown);
  return box;
}

/* Made anew whenever a tab comes, goes or changes folder: they are few. */
static void
update_tabs (McPanel *p)
{
  GtkWidget *more;
  guint      i;

  if (p->callbacks.marks_changed != NULL)       /* what the commands can do */
    p->callbacks.marks_changed (p, p->callbacks.user_data);

  gtk_container_foreach (GTK_CONTAINER (p->tab_strip),
                         (GtkCallback) (void (*) (void)) gtk_widget_destroy,
                         NULL);
  if (p->tabs->len < 2)
    {
      gtk_widget_hide (p->tab_strip);
      return;
    }
  for (i = 0; i < p->tabs->len; i++)
    gtk_box_pack_start (GTK_BOX (p->tab_strip), tab_widget (p, i), FALSE, TRUE,
                        0);
  more = strip_button ("list-add-symbolic", _("Another tab (Ctrl+T)"));
  g_signal_connect (more, "clicked", G_CALLBACK (on_tab_new), p);
  gtk_box_pack_start (GTK_BOX (p->tab_strip), more, FALSE, FALSE, 0);
  gtk_container_foreach (GTK_CONTAINER (p->tab_strip),
                         (GtkCallback) (void (*) (void)) gtk_widget_show_all,
                         NULL);
  gtk_widget_show (p->tab_strip);
}

guint
mc_panel_get_n_tabs (McPanel *p)
{
  return p->tabs->len;
}

guint
mc_panel_get_tab (McPanel *p)
{
  return p->tab;
}

/* With `closing` the one in front goes when the other has been opened: the
 * panel always shows something. */
static void
switch_to (McPanel *p, guint n, gboolean closing)
{
  Tab *tab;

  forget_coming (p);
  if (n >= p->tabs->len || n == p->tab)
    return;
  tab = g_ptr_array_index (p->tabs, n);
  if (tab->uri == NULL)
    return;
  p->coming = tab;
  p->closing = closing;
  open_folder (p, tab->uri, NULL, tab->name);
}

void
mc_panel_select_tab (McPanel *p, guint n)
{
  switch_to (p, n, FALSE);
}

void
mc_panel_add_tab (McPanel *p, const gchar *uri, gboolean background)
{
  if (p->uri == NULL)
    return;
  g_ptr_array_insert (p->tabs, p->tab + 1, tab_new (uri != NULL ? uri : p->uri));
  if (background)
    update_tabs (p);
  else
    {
      GtkTreeIter iter;
      McEntry    *at = cursor_iter (p, &iter) ? entry_at (p, &iter) : NULL;
      Tab        *tab = g_ptr_array_index (p->tabs, p->tab + 1);

      if (uri == NULL && at != NULL)
        tab->name = g_strdup (at->name);
      mc_panel_select_tab (p, p->tab + 1);
      update_tabs (p);
    }
}

void
mc_panel_close_tab (McPanel *p, guint n)
{
  if (p->tabs->len < 2 || n >= p->tabs->len)
    return;
  if (n == p->tab)
    {
      switch_to (p, n + 1 < p->tabs->len ? n + 1 : n - 1, TRUE);
      return;
    }
  if (p->coming == g_ptr_array_index (p->tabs, n))
    forget_coming (p);
  g_ptr_array_remove_index (p->tabs, n);
  if (n < p->tab)
    p->tab--;
  update_tabs (p);
}

gchar **
mc_panel_get_tabs (McPanel *p)
{
  GPtrArray *uris = g_ptr_array_new ();
  guint      i;

  for (i = 0; i < p->tabs->len; i++)
    {
      const Tab *tab = g_ptr_array_index (p->tabs, i);

      g_ptr_array_add (uris, g_strdup (i == p->tab && p->uri != NULL
                                           ? p->uri
                                           : tab->uri != NULL ? tab->uri : ""));
    }
  g_ptr_array_add (uris, NULL);
  return (gchar **) g_ptr_array_free (uris, FALSE);
}

void
mc_panel_set_tabs (McPanel *p, const gchar *const *uris, guint current)
{
  guint i, n = g_strv_length ((gchar **) uris);

  if (n == 0 || p->uri != NULL)
    return;
  g_ptr_array_set_size (p->tabs, 0);
  for (i = 0; i < n; i++)
    g_ptr_array_add (p->tabs, tab_new (uris[i]));
  p->tab = MIN (current, n - 1);
  update_tabs (p);
}

#ifdef G_OS_UNIX
/* GLib 2.84 renamed the mount entries; Debian 13 has it, older ones not. */
#if GLIB_CHECK_VERSION (2, 84, 0)
#define mount_entries_get          g_unix_mount_entries_get
#define mount_entry_get_mount_path g_unix_mount_entry_get_mount_path
#define mount_entry_get_fs_type    g_unix_mount_entry_get_fs_type
#define mount_entry_free           g_unix_mount_entry_free
#else
#define mount_entries_get          g_unix_mounts_get
#define mount_entry_get_mount_path g_unix_mount_get_mount_path
#define mount_entry_get_fs_type    g_unix_mount_get_fs_type
#define mount_entry_free           g_unix_mount_free
#endif
#endif

/* Reading it might wait on the network: another protocol than the local
 * disk, or a local folder on a network or FUSE file system (sshfs, NFS,
 * SMB). Told from the list of mounts, without touching the folder. */
gboolean
mc_panel_location_may_wait (const gchar *uri)
{
  gchar    *path;
#ifdef G_OS_UNIX
  GList    *mounts, *l;
  gsize     best = 0;
#endif
  gboolean  slow = FALSE;

  /* Archives and the wastebasket are on this disk. */
  if (g_str_has_prefix (uri, "archive://") || g_str_has_prefix (uri, "trash://") ||
      g_str_has_prefix (uri, "recent://"))
    return FALSE;
  if (!g_str_has_prefix (uri, "file://"))
    return TRUE;
  path = g_filename_from_uri (uri, NULL, NULL);
  if (path == NULL)
    return TRUE;
#ifdef G_OS_UNIX
  mounts = mount_entries_get (NULL);
  for (l = mounts; l != NULL; l = l->next)
    {
      const gchar *at = mount_entry_get_mount_path (l->data);
      const gchar *type = mount_entry_get_fs_type (l->data);
      gsize        n = strlen (at);

      if (n < best || !g_str_has_prefix (path, at) ||
          (n > 1 && path[n] != '\0' && path[n] != '/'))
        continue;
      best = n;
      slow = g_str_has_prefix (type, "fuse") || g_str_equal (type, "nfs") ||
             g_str_equal (type, "nfs4") || g_str_equal (type, "cifs") ||
             g_str_equal (type, "smb3") || g_str_equal (type, "9p");
    }
  g_list_free_full (mounts, (GDestroyNotify) mount_entry_free);
#else
  /* On Windows: a share (\\\\server\\folder) or a drive of the network. */
  slow = g_str_has_prefix (path, "\\\\");
  if (!slow && g_ascii_isalpha (path[0]) && path[1] == ':')
    {
      gchar root[] = { path[0], ':', '\\', '\0' };

      slow = GetDriveTypeA (root) == DRIVE_REMOTE;
    }
#endif
  g_free (path);
  return slow;
}

GtkWidget *
mc_panel_get_widget (McPanel *p)
{
  return p->box;
}

const gchar *
mc_panel_get_location (McPanel *p)
{
  return p->uri;
}

void
mc_panel_reload (McPanel *p)
{
  GtkAdjustment *scroll;
  GPtrArray     *entries;
  GError        *error = NULL;
  gchar         *name;
  gdouble        offset;

  if (p->uri == NULL)
    return;
  entries = mc_vfs_for_uri (p->uri)->list (p->uri, NULL, &error);
  if (entries == NULL)
    {
      set_error (p, error->message);
      g_error_free (error);
      return;
    }
  g_ptr_array_sort_with_data (entries, compare_entries, p);
  name = name_to_keep (p, entries);
  scroll = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (shown_view (p)));
  offset = gtk_adjustment_get_value (scroll);
  show_listing (p, p->uri, entries, NULL, name);
  gtk_adjustment_set_value (scroll, offset);
  g_free (name);
}

/* The same entries, in the same order, with the same details? */
static gboolean
same_listing (GPtrArray *a, GPtrArray *b)
{
  guint i;

  if (a->len != b->len)
    return FALSE;
  for (i = 0; i < a->len; i++)
    {
      const McEntry *x = g_ptr_array_index (a, i);
      const McEntry *y = g_ptr_array_index (b, i);

      if (g_strcmp0 (x->name, y->name) != 0 || x->size != y->size ||
          x->mtime != y->mtime || x->mode != y->mode ||
          x->is_dir != y->is_dir || x->is_symlink != y->is_symlink ||
          x->is_hidden != y->is_hidden)
        return FALSE;
    }
  return TRUE;
}

/* ---- following the folder ------------------------------------------------ */

static void
stop_watching (McPanel *p)
{
  if (p->refresh_timer != 0)
    g_source_remove (p->refresh_timer);
  p->refresh_timer = 0;
  if (p->monitor != NULL)
    {
      g_signal_handlers_disconnect_by_data (p->monitor, p);
      g_file_monitor_cancel (p->monitor);
      g_clear_object (&p->monitor);
    }
}

/* The folder shown is gone (deleted, moved away): the nearest folder above
 * it that is still there. */
static void
climb_out (McPanel *p)
{
  const McVfs *vfs = mc_vfs_for_uri (p->uri);
  gchar       *up = vfs->get_parent (p->uri);

  while (up != NULL)
    {
      McEntry *entry = vfs->stat (up, NULL, NULL);
      gboolean there = entry != NULL && entry->is_dir;
      gchar   *next;

      mc_entry_free (entry);
      if (there)
        {
          mc_panel_set_location (p, up);
          break;
        }
      next = vfs->get_parent (up);
      g_free (up);
      up = next;
    }
  g_free (up);
}

static gboolean
on_refresh_timer (gpointer user_data)
{
  McPanel     *p = user_data;
  McEntry     *here;

  p->refresh_timer = 0;
  here = p->uri != NULL ? mc_vfs_for_uri (p->uri)->stat (p->uri, NULL, NULL)
                        : NULL;
  if (here == NULL)
    climb_out (p);
  else
    mc_panel_refresh_in_background (p);
  mc_entry_free (here);
  return G_SOURCE_REMOVE;
}

static void
on_folder_changed (GFileMonitor *monitor, GFile *file, GFile *other,
                   GFileMonitorEvent event, gpointer user_data)
{
  McPanel *p = user_data;

  if (event == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT ||
      event == G_FILE_MONITOR_EVENT_PRE_UNMOUNT)
    return;
  if (p->refresh_timer != 0)
    g_source_remove (p->refresh_timer);
  p->refresh_timer = g_timeout_add (250, on_refresh_timer, p);
}

/* Only the built-in provider's folders can be watched (GIO's monitors):
 * a plugin's location is read again with Ctrl+R, or on coming back. */
static void
watch (McPanel *p)
{
  GFile *folder;

  stop_watching (p);
  if (p->uri == NULL || mc_vfs_for_uri (p->uri) != mc_vfs_gio ())
    return;
  folder = g_file_new_for_uri (p->uri);
  p->monitor = g_file_monitor_directory (folder, G_FILE_MONITOR_WATCH_MOVES,
                                         NULL, NULL);
  g_object_unref (folder);
  if (p->monitor != NULL)
    g_signal_connect (p->monitor, "changed", G_CALLBACK (on_folder_changed), p);
}

/* ---- drag and drop -------------------------------------------------------- */

gchar **
mc_panel_get_drag_uris (McPanel *p)
{
  GPtrArray *items = mc_panel_get_selection (p);
  GStrvBuilder *b = g_strv_builder_new ();
  gchar    **uris;
  guint      i;

  for (i = 0; i < items->len; i++)
    g_strv_builder_add (b, ((McEntry *) g_ptr_array_index (items, i))->uri);
  uris = g_strv_builder_end (b);
  g_strv_builder_unref (b);
  g_ptr_array_unref (items);
  return uris;
}

void
mc_panel_drop_uris (McPanel *p, const gchar *const *uris, const gchar *on_name,
                    gboolean move)
{
  gchar *dest = NULL;
  guint  i;

  if (uris == NULL || uris[0] == NULL || p->uri == NULL ||
      p->callbacks.dropped == NULL)
    return;
  if (on_name != NULL)
    for (i = 0; i < p->entries->len && dest == NULL; i++)
      {
        McEntry *e = g_ptr_array_index (p->entries, i);

        if (e->is_dir && g_str_equal (e->name, on_name))
          dest = g_strdup (e->uri);
      }
  if (dest == NULL)
    dest = g_strdup (p->uri);
  p->callbacks.dropped (p, uris, dest, move, p->callbacks.user_data);
  g_free (dest);
}

static void
on_drag_data_get (GtkWidget *view, GdkDragContext *context,
                  GtkSelectionData *data, guint info, guint time,
                  gpointer user_data)
{
  gchar **uris = mc_panel_get_drag_uris (user_data);

  if (uris[0] != NULL)
    gtk_selection_data_set_uris (data, uris);
  g_strfreev (uris);
}

/* Moved away by whoever took them: the folder's monitor shows it. The rows
 * are not removed by the list itself. */
static void
on_drag_data_delete (GtkWidget *view, GdkDragContext *context,
                     gpointer user_data)
{
  g_signal_stop_emission_by_name (view, "drag-data-delete");
}

static void
on_drag_data_received (GtkWidget *view, GdkDragContext *context, gint x,
                       gint y, GtkSelectionData *data, guint info, guint time,
                       gpointer user_data)
{
  McPanel     *p = user_data;
  gchar      **uris = gtk_selection_data_get_uris (data);
  GtkTreePath *path = NULL;
  gchar       *on_name = NULL;
  gint         bx, by;

  /* The folder under the pointer, if it is on one. */
  gtk_tree_view_convert_widget_to_bin_window_coords (GTK_TREE_VIEW (view), x,
                                                     y, &bx, &by);
  if (gtk_tree_view_get_path_at_pos (GTK_TREE_VIEW (view), bx, by, &path,
                                     NULL, NULL, NULL))
    {
      GtkTreeIter iter;

      if (gtk_tree_model_get_iter (GTK_TREE_MODEL (p->store), &iter, path))
        {
          McEntry *e = entry_at (p, &iter);

          if (e != NULL && e->is_dir)
            on_name = g_strdup (e->name);
        }
      gtk_tree_path_free (path);
    }
  if (uris != NULL)
    mc_panel_drop_uris (p, (const gchar *const *) uris, on_name,
                        gdk_drag_context_get_selected_action (context)
                            == GDK_ACTION_MOVE);
  g_strfreev (uris);
  g_free (on_name);
  /* The rows of the list are not the files: the list store must not take
   * the drop as rows of its own. */
  g_signal_stop_emission_by_name (view, "drag-data-received");
}

/* The names of the marked rows, and the marks put back on the rows that are
 * (still) there. */
static GHashTable *
marked_names (McPanel *p)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;
  GHashTable   *marked = g_hash_table_new_full (g_str_hash, g_str_equal,
                                                g_free, NULL);

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      if (is_marked (p, &iter))
        g_hash_table_add (marked, g_strdup (entry_at (p, &iter)->name));
    while (gtk_tree_model_iter_next (model, &iter));
  return marked;
}

static void
mark_names (McPanel *p, GHashTable *marked)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      {
        McEntry *entry = entry_at (p, &iter);

        if (entry != NULL && g_hash_table_contains (marked, entry->name))
          set_marked (p, &iter, TRUE);
      }
    while (gtk_tree_model_iter_next (model, &iter));
  update_status (p);
}

/* Shows `entries` (taken), the folder read again, keeping the cursor, the
 * marks and the scrolling. FALSE if nothing changed. */
static gboolean
apply_listing (McPanel *p, GPtrArray *entries)
{
  GtkAdjustment *scroll;
  GHashTable    *marked;
  gchar         *name;
  gdouble        offset;

  /* Even with nothing new here: a commit changes no file. */
  update_signs (p);
  g_ptr_array_sort_with_data (entries, compare_entries, p);
  if (same_listing (p->entries, entries))
    {
      g_ptr_array_unref (entries);
      return FALSE;
    }

  marked = marked_names (p);
  name = name_to_keep (p, entries);
  scroll = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (shown_view (p)));
  offset = gtk_adjustment_get_value (scroll);

  gtk_list_store_clear (p->store);
  g_ptr_array_unref (p->entries);
  p->entries = entries;
  fill (p, NULL, name);

  mark_names (p, marked);
  gtk_adjustment_set_value (scroll, offset);
  update_disk (p);      /* what changed may have taken room, or freed it */

  g_hash_table_unref (marked);
  g_free (name);
  return TRUE;
}

gboolean
mc_panel_refresh (McPanel *p)
{
  GPtrArray *entries;

  if (p->uri == NULL)
    return FALSE;
  entries = mc_vfs_for_uri (p->uri)->list (p->uri, NULL, NULL);
  if (entries == NULL)
    return FALSE;   /* gone or unreadable: Ctrl+R says why */
  return apply_listing (p, entries);
}

/* ---- reading again without waiting ----------------------------------------- */

static void
list_in_thread_with_uri (GTask *task, gpointer source, gpointer uri,
                         GCancellable *cancellable)
{
  GError    *error = NULL;
  GPtrArray *entries = mc_vfs_for_uri (uri)->list (uri, cancellable, &error);

  if (entries == NULL)
    g_task_return_error (task, error);
  else
    g_task_return_pointer (task, entries, (GDestroyNotify) g_ptr_array_unref);
}

static void
on_listed (GObject *source, GAsyncResult *result, gpointer user_data)
{
  GTask     *task = G_TASK (result);
  GPtrArray *entries = g_task_propagate_pointer (task, NULL);
  McPanel   *p;

  /* Cancelled: the panel is gone, or went elsewhere. Not a word to it. */
  if (entries == NULL)
    return;
  p = user_data;
  if (g_strcmp0 (p->uri, g_task_get_task_data (task)) == 0)
    apply_listing (p, entries);
  else
    g_ptr_array_unref (entries);
}

void
mc_panel_refresh_in_background (McPanel *p)
{
  GTask *task;

  if (p->uri == NULL)
    return;
  /* One reading at a time: a newer one replaces the one still running. */
  if (p->refresh_cancellable != NULL)
    {
      g_cancellable_cancel (p->refresh_cancellable);
      g_object_unref (p->refresh_cancellable);
    }
  p->refresh_cancellable = g_cancellable_new ();
  task = g_task_new (NULL, p->refresh_cancellable, on_listed, p);
  g_task_set_task_data (task, g_strdup (p->uri), g_free);
  g_task_run_in_thread (task, list_in_thread_with_uri);
  g_object_unref (task);
}

/* ---- the size of folders ------------------------------------------------ */

typedef struct {
  McPanel *panel;
  gchar   *name;
} SizeRequest;

static void
show_folder_size (McPanel *p, const gchar *name)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      {
        McEntry *entry = entry_at (p, &iter);

        if (entry != NULL && g_str_equal (entry->name, name))
          {
            gchar *size = size_text (p, entry);

            gtk_list_store_set (p->store, &iter, COL_SIZE, size, -1);
            g_free (size);
            break;
          }
      }
    while (gtk_tree_model_iter_next (model, &iter));
  update_status (p);
}

static void
on_size_counted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SizeRequest *request = user_data;
  McDirSize    size;
  GError      *error = NULL;
  gboolean     ok = mc_dir_size_finish (result, &size, &error);

  /* Cancelled: the folder changed or the panel is gone. Touch nothing. */
  if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      McPanel    *p = request->panel;
      FolderSize *measured = g_hash_table_lookup (p->folder_sizes,
                                                  request->name);

      if (ok && measured != NULL)
        {
          measured->size = size;
          measured->done = TRUE;
        }
      else
        g_hash_table_remove (p->folder_sizes, request->name);
      show_folder_size (p, request->name);
      if (!ok)
        set_error (p, error->message);
    }
  g_clear_error (&error);
  g_free (request->name);
  g_free (request);
}

static void
measure (McPanel *p, const McEntry *entry)
{
  SizeRequest *request = g_new0 (SizeRequest, 1);

  g_hash_table_insert (p->folder_sizes, g_strdup (entry->name),
                       g_new0 (FolderSize, 1));
  show_folder_size (p, entry->name);
  request->panel = p;
  request->name = g_strdup (entry->name);
  mc_dir_size_async (entry->uri, p->sizes_cancellable, on_size_counted,
                     request);
}

guint
mc_panel_measure_folders (McPanel *p)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;
  GPtrArray    *chosen = g_ptr_array_new ();
  gboolean      any_marked = FALSE;
  guint         i, n;

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      if (is_marked (p, &iter))
        {
          McEntry *entry = entry_at (p, &iter);

          any_marked = TRUE;
          if (entry->is_dir && !entry->is_symlink)
            g_ptr_array_add (chosen, entry);
        }
    while (gtk_tree_model_iter_next (model, &iter));
  if (!any_marked && cursor_iter (p, &iter))
    {
      McEntry *entry = entry_at (p, &iter);

      if (entry != NULL && entry->is_dir && !entry->is_symlink)
        g_ptr_array_add (chosen, entry);
    }

  /* One already being counted is left to finish. */
  for (i = 0, n = 0; i < chosen->len; i++)
    {
      McEntry    *entry = g_ptr_array_index (chosen, i);
      FolderSize *measured = g_hash_table_lookup (p->folder_sizes,
                                                  entry->name);

      if (measured == NULL || measured->done)
        {
          measure (p, entry);
          n++;
        }
    }
  g_ptr_array_unref (chosen);
  return n;
}

gboolean
mc_panel_get_folder_size (McPanel *p, const gchar *name, McDirSize *size)
{
  FolderSize *measured = g_hash_table_lookup (p->folder_sizes, name);

  if (measured == NULL || !measured->done)
    return FALSE;
  *size = measured->size;
  return TRUE;
}

void
mc_panel_set_location (McPanel *p, const gchar *uri)
{
  go_to (p, uri, p->uri);
}

void
mc_panel_go_up (McPanel *p)
{
  gchar *parent;

  if (p->uri == NULL)
    return;
  parent = mc_vfs_for_uri (p->uri)->get_parent (p->uri);
  if (parent != NULL && mc_vfs_for_uri (parent) != mc_vfs_for_uri (p->uri))
    {
      /* Out of an archive: the cursor on its file, which has a location of
       * another kind. */
      gchar *shown = mc_vfs_for_uri (p->uri)->display_name (p->uri);
      gchar *name = g_path_get_basename (shown);

      forget_coming (p);
      open_folder (p, parent, NULL, name);
      g_free (name);
      g_free (shown);
    }
  else if (parent != NULL)
    mc_panel_set_location (p, parent);
  g_free (parent);
}

/* Back (forward = FALSE) or Forward: the folder of the step, with the
 * cursor where it was; the folder left goes on the other list. */
static gboolean
travel (McPanel *p, gboolean forward)
{
  GPtrArray   *from = forward ? p->forward : p->back;
  GPtrArray   *to = forward ? p->back : p->forward;
  HistoryStep *step;
  GtkTreeIter  iter;
  McEntry     *at;
  gchar       *left_uri, *left_name;
  GError      *error = NULL;
  gboolean     ok;

  if (from->len == 0 || p->uri == NULL)
    return FALSE;
  forget_coming (p);
  step = g_ptr_array_steal_index (from, from->len - 1);
  at = cursor_iter (p, &iter) ? entry_at (p, &iter) : NULL;
  left_uri = g_strdup (p->uri);
  left_name = at != NULL ? g_strdup (at->name) : NULL;

  /* On the other list before the load, which tells the window: it then
   * sees both lists as they will be. */
  history_push (to, history_step_new (left_uri, left_name));
  p->travelling = TRUE;
  ok = load (p, step->uri, NULL, step->name, &error);
  p->travelling = FALSE;
  if (ok)
    history_step_free (step);
  else
    {
      g_ptr_array_remove_index (to, to->len - 1);
      /* Gone, or out of reach: say so, and leave the step out. */
      set_error (p, error->message);
      g_error_free (error);
      history_step_free (step);
      if (p->callbacks.cursor_moved != NULL)
        p->callbacks.cursor_moved (p, p->callbacks.user_data);
    }
  g_free (left_uri);
  g_free (left_name);
  return ok;
}

gboolean
mc_panel_go_back (McPanel *p)
{
  return travel (p, FALSE);
}

gboolean
mc_panel_go_forward (McPanel *p)
{
  return travel (p, TRUE);
}

gboolean
mc_panel_can_go_back (McPanel *p)
{
  return p->back->len > 0;
}

gboolean
mc_panel_can_go_forward (McPanel *p)
{
  return p->forward->len > 0;
}

void
mc_panel_set_show_hidden (McPanel *p, gboolean show)
{
  GtkTreeIter iter;
  gchar      *name = NULL;

  if (p->show_hidden == show)
    return;
  p->show_hidden = show;
  mc_path_bar_set_show_hidden (p->path_bar, show);
  if (p->uri == NULL)
    return;

  if (cursor_iter (p, &iter) && entry_at (p, &iter) != NULL)
    name = g_strdup (entry_at (p, &iter)->name);
  fill (p, NULL, name);
  g_free (name);
}

/* ---- the filter ----------------------------------------------------------- */

/* A mark on a row that is no longer shown is taken off: a command never
 * touches what one does not see. */
void
mc_panel_set_filter (McPanel *p, const gchar *text)
{
  GHashTable *marked;
  gchar      *name;

  if (text != NULL && *text == '\0')
    text = NULL;
  if (g_strcmp0 (text, p->filter_text) == 0)
    return;
  g_free (p->filter_text);
  p->filter_text = g_strdup (text);
  g_clear_pointer (&p->filter, mc_name_match_free);
  if (text != NULL)
    {
      p->filter = mc_name_match_new (text);
      gtk_widget_show (p->filter_bar);
    }
  if (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (p->filter_entry)),
                 text != NULL ? text : "") != 0)
    gtk_entry_set_text (GTK_ENTRY (p->filter_entry),
                        text != NULL ? text : "");
  if (p->uri == NULL)
    return;
  marked = marked_names (p);
  name = name_to_keep (p, p->entries);
  fill (p, NULL, name);
  /* The first that matches, not "..", for Enter to open it. */
  if (name == NULL && p->filter != NULL)
    {
      GtkTreeIter iter;

      if (cursor_iter (p, &iter) && entry_at (p, &iter) == NULL &&
          gtk_tree_model_iter_next (GTK_TREE_MODEL (p->store), &iter))
        set_cursor (p, &iter);
    }
  mark_names (p, marked);
  g_free (name);
  g_hash_table_unref (marked);
}

const gchar *
mc_panel_get_filter (McPanel *p)
{
  return p->filter_text;
}

void
mc_panel_edit_filter (McPanel *p)
{
  gtk_entry_set_text (GTK_ENTRY (p->filter_entry),
                      p->filter_text != NULL ? p->filter_text : "");
  gtk_widget_show (p->filter_bar);
  gtk_widget_grab_focus (p->filter_entry);
}

static void
end_filter (McPanel *p)
{
  mc_panel_set_filter (p, NULL);
  gtk_widget_hide (p->filter_bar);
  mc_panel_grab_focus (p);
}

static void
on_filter_changed (GtkEditable *entry, gpointer user_data)
{
  mc_panel_set_filter (user_data, gtk_entry_get_text (GTK_ENTRY (entry)));
}

/* The arrows move the cursor of the list while one types; Enter goes to
 * the list, which stays as it is; Esc shows every row again. */
static gboolean
on_filter_key_press (GtkWidget *widget, GdkEventKey *event, gpointer user_data)
{
  McPanel    *p = user_data;
  GtkTreeIter iter;

  switch (event->keyval)
    {
    case GDK_KEY_Escape:
      end_filter (p);
      return TRUE;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
      if (p->filter == NULL)
        end_filter (p);
      else
        mc_panel_grab_focus (p);
      return TRUE;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
      if (cursor_iter (p, &iter) &&
          (event->keyval == GDK_KEY_Down || event->keyval == GDK_KEY_KP_Down
               ? gtk_tree_model_iter_next (GTK_TREE_MODEL (p->store), &iter)
               : gtk_tree_model_iter_previous (GTK_TREE_MODEL (p->store),
                                               &iter)))
        set_cursor (p, &iter);
      return TRUE;
    default:
      return FALSE;
    }
}

static void
on_filter_closed (GtkButton *button, gpointer user_data)
{
  end_filter (user_data);
}

/* ---- what the window asks ----------------------------------------------- */

GPtrArray *
mc_panel_get_selection (McPanel *p)
{
  GPtrArray    *selection =
      g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      if (is_marked (p, &iter))
        g_ptr_array_add (selection, mc_entry_copy (entry_at (p, &iter)));
    while (gtk_tree_model_iter_next (model, &iter));

  if (selection->len == 0 && cursor_iter (p, &iter) &&
      entry_at (p, &iter) != NULL)
    g_ptr_array_add (selection, mc_entry_copy (entry_at (p, &iter)));
  return selection;
}

const GPtrArray *
mc_panel_get_entries (McPanel *p)
{
  return p->entries;
}

guint
mc_panel_get_n_entries (McPanel *p)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;
  guint         n = 0;

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      if (entry_at (p, &iter) != NULL)
        n++;
    while (gtk_tree_model_iter_next (model, &iter));
  return n;
}

void
mc_panel_select_name (McPanel *p, const gchar *name)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      {
        McEntry *entry = entry_at (p, &iter);

        if (entry != NULL && g_str_equal (entry->name, name))
          {
            set_cursor (p, &iter);
            return;
          }
      }
    while (gtk_tree_model_iter_next (model, &iter));
}

gboolean
mc_panel_step_file (McPanel *p, gboolean forward)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;

  if (!cursor_iter (p, &iter))
    return FALSE;
  while (forward ? gtk_tree_model_iter_next (model, &iter)
                 : gtk_tree_model_iter_previous (model, &iter))
    {
      McEntry *entry = entry_at (p, &iter);

      if (entry != NULL && !entry->is_dir)
        {
          set_cursor (p, &iter);
          return TRUE;
        }
    }
  return FALSE;
}

void
mc_panel_select_all (McPanel *p)
{
  mark_rows (p, MARK_ALL);
}

void
mc_panel_grab_focus (McPanel *p)
{
  gtk_widget_grab_focus (shown_view (p));
}

void
mc_panel_focus_path (McPanel *p)
{
  mc_path_bar_edit (p->path_bar);
}

void
mc_panel_browse (McPanel *p)
{
  mc_path_bar_browse (p->path_bar);
}

void
mc_panel_show_recent (McPanel *p)
{
  mc_path_bar_show_recent (p->path_bar);
}

void
mc_panel_set_active (McPanel *p, gboolean active)
{
  GtkStyleContext *context = gtk_widget_get_style_context (p->box);

  if (active)
    gtk_style_context_add_class (context, "mc-active");
  else
    gtk_style_context_remove_class (context, "mc-active");
  /* The cursor of the other panel is only a shade: a marked row under it
   * is red there, and not here. */
  p->active = active;
  gtk_widget_queue_draw (p->view);
  gtk_widget_queue_draw (p->grid);
}

/* ---- signals ------------------------------------------------------------ */

static void
activate_path (McPanel *p, GtkTreePath *path);

static void
on_row_activated (GtkTreeView *view, GtkTreePath *path,
                  GtkTreeViewColumn *column, gpointer user_data)
{
  activate_path (user_data, path);
}

static void
on_item_activated (GtkIconView *grid, GtkTreePath *path, gpointer user_data)
{
  activate_path (user_data, path);
}

static void
activate_path (McPanel *p, GtkTreePath *path)
{
  GtkTreeIter iter;
  McEntry    *entry;

  if (!gtk_tree_model_get_iter (GTK_TREE_MODEL (p->store), &iter, path))
    return;
  entry = entry_at (p, &iter);

  if (entry == NULL)
    mc_panel_go_up (p);
  else if (entry->is_dir)
    mc_panel_set_location (p, entry->uri);
  else if (p->callbacks.file_activated != NULL)
    p->callbacks.file_activated (p, entry, p->callbacks.user_data);
}

static gboolean
on_view_key_press (GtkWidget *widget, GdkEventKey *event, gpointer user_data)
{
  McPanel *p = user_data;
  guint    modifiers = event->state & gtk_accelerator_get_default_mod_mask ();

  switch (event->keyval)
    {
    case GDK_KEY_Insert:
    case GDK_KEY_KP_Insert:
      toggle_mark_and_advance (p);
      return TRUE;

    /* Space marks the row and stays on it, as in Total Commander: it
     * does not open what is under the cursor, which is what Enter is for
     * (and what GTK's lists do with Space on their own). */
    case GDK_KEY_space:
    case GDK_KEY_KP_Space:
      if (modifiers == 0)
        {
          GtkTreeIter iter;

          if (cursor_iter (p, &iter))
            {
              set_marked (p, &iter, !is_marked (p, &iter));
              update_status (p);
            }
          return TRUE;
        }
      break;

    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
      if (modifiers == GDK_SHIFT_MASK)
        {
          toggle_mark_and_step (p, event->keyval == GDK_KEY_Down ||
                                   event->keyval == GDK_KEY_KP_Down);
          return TRUE;
        }
      break;

    case GDK_KEY_Tab:
    case GDK_KEY_ISO_Left_Tab:
    case GDK_KEY_Page_Down:
    case GDK_KEY_KP_Page_Down:
    case GDK_KEY_Page_Up:
    case GDK_KEY_KP_Page_Up:
      /* Ctrl: the next tab, or the one before; round and round. */
      if ((modifiers & ~GDK_SHIFT_MASK) == GDK_CONTROL_MASK)
        {
          gboolean before = (modifiers & GDK_SHIFT_MASK) != 0 ||
                            event->keyval == GDK_KEY_Page_Up ||
                            event->keyval == GDK_KEY_KP_Page_Up;

          mc_panel_select_tab (p, (p->tab + (before ? p->tabs->len - 1 : 1)) %
                                      p->tabs->len);
          return TRUE;
        }
      break;

    case GDK_KEY_Escape:
      if (p->filter == NULL)
        break;
      end_filter (p);
      return TRUE;

    case GDK_KEY_BackSpace:
      mc_panel_go_up (p);
      return TRUE;

    case GDK_KEY_KP_Multiply:
      mark_rows (p, MARK_INVERT);
      return TRUE;

    case GDK_KEY_a:
      if (modifiers == GDK_CONTROL_MASK)
        {
          mark_rows (p, MARK_ALL);
          return TRUE;
        }
      break;

    /* Shift+F10 is the key of the menu where the keyboard has none. */
    case GDK_KEY_F10:
      if (modifiers != GDK_SHIFT_MASK)
        break;
      /* fall through */
    case GDK_KEY_Menu:
      if (p->callbacks.context_menu != NULL)
        p->callbacks.context_menu (p, NULL, p->callbacks.user_data);
      return TRUE;

    default:
      break;
    }

  if (p->callbacks.key_pressed != NULL)
    return p->callbacks.key_pressed (p, event, p->callbacks.user_data);
  return FALSE;
}

/* A column as wide as the widest thing in it, title included: what a
 * double click on the edge of its title does. */
static void
fit_column (McPanel *p, GtkTreeViewColumn *column)
{
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;
  gint          widest = 0, title = 0;
  /* The natural width of the cells, asked of the column's own area: a
   * name that is cut short with "…" says how wide it would be whole. */
  GtkCellArea        *area = gtk_cell_layout_get_area (GTK_CELL_LAYOUT (column));
  GtkCellAreaContext *context = gtk_cell_area_create_context (area);

  if (gtk_tree_model_get_iter_first (model, &iter))
    do
      {
        gint natural = 0;

        gtk_tree_view_column_cell_set_cell_data (column, model, &iter,
                                                 FALSE, FALSE);
        gtk_cell_area_context_reset (context);
        gtk_cell_area_get_preferred_width (area, context, p->view, NULL,
                                           &natural);
        widest = MAX (widest, natural);
      }
    while (gtk_tree_model_iter_next (model, &iter));
  g_object_unref (context);
  gtk_widget_get_preferred_width (gtk_tree_view_column_get_button (column),
                                  NULL, &title);
  gtk_tree_view_column_set_fixed_width (column, MAX (widest, title) + 2);
}

void
mc_panel_fit_column (McPanel *p, const gchar *title)
{
  GList *all, *l;

  g_return_if_fail (p != NULL && title != NULL);
  all = gtk_tree_view_get_columns (GTK_TREE_VIEW (p->view));
  for (l = all; l != NULL; l = l->next)
    if (g_strcmp0 (gtk_tree_view_column_get_title (l->data), title) == 0)
      fit_column (p, l->data);
  g_list_free (all);
}

/* A double click on the edge between two titles, where a column is
 * dragged wider or narrower: the column at its left fits its contents. */
static gboolean
fit_column_at_edge (McPanel *p, GdkEventButton *event)
{
  GtkAdjustment *h = gtk_scrollable_get_hadjustment (GTK_SCROLLABLE (p->view));
  GList         *all, *l;
  gint           origin_x = 0, x;
  gboolean       found = FALSE;

  gdk_window_get_origin (gtk_widget_get_window (p->view), &origin_x, NULL);
  x = (gint) event->x_root - origin_x + (gint) gtk_adjustment_get_value (h);
  all = gtk_tree_view_get_columns (GTK_TREE_VIEW (p->view));
  for (l = all; l != NULL && !found; l = l->next)
    {
      GtkAllocation title;

      if (!gtk_tree_view_column_get_visible (l->data))
        continue;
      gtk_widget_get_allocation (gtk_tree_view_column_get_button (l->data),
                                 &title);
      if (ABS (title.x + title.width - x) <= 6)
        {
          fit_column (p, l->data);
          found = TRUE;
        }
    }
  g_list_free (all);
  return found;
}

/* Ctrl and the wheel over the large icons: larger and smaller, as Ctrl with
 * + and - do. The window has those keys, so it is told as if they were
 * pressed. */
static gboolean
on_grid_scroll (GtkWidget *widget, GdkEventScroll *event, gpointer user_data)
{
  McPanel            *p = user_data;
  GdkScrollDirection  direction;
  gdouble             dx, dy;
  gint                steps = 0;

  if ((event->state & gtk_accelerator_get_default_mod_mask ()) !=
          GDK_CONTROL_MASK ||
      p->callbacks.key_pressed == NULL)
    return FALSE;
  if (gdk_event_get_pointer_emulated ((GdkEvent *) event))
    return TRUE;                /* the same turn, told a second time */

  if (gdk_event_get_scroll_direction ((GdkEvent *) event, &direction))
    {
      if (direction == GDK_SCROLL_UP)
        steps = 1;
      else if (direction == GDK_SCROLL_DOWN)
        steps = -1;
    }
  else if (gdk_event_get_scroll_deltas ((GdkEvent *) event, &dx, &dy))
    {
      /* a wheel says 1 at each notch, a touchpad many small ones */
      p->wheel -= dy;
      steps = (gint) p->wheel;
      p->wheel -= steps;
    }

  for (; steps != 0; steps += steps > 0 ? -1 : 1)
    {
      GdkEvent *key = gdk_event_new (GDK_KEY_PRESS);

      key->key.window = g_object_ref (gtk_widget_get_window (widget));
      key->key.send_event = TRUE;
      key->key.time = event->time;
      key->key.state = GDK_CONTROL_MASK;
      key->key.keyval = steps > 0 ? GDK_KEY_plus : GDK_KEY_minus;
      p->callbacks.key_pressed (p, &key->key, p->callbacks.user_data);
      gdk_event_free (key);
    }
  return TRUE;                  /* and the grid does not scroll */
}

static gboolean
on_view_button_press (GtkWidget *widget, GdkEventButton *event,
                      gpointer user_data)
{
  McPanel     *p = user_data;
  GtkTreePath *path = NULL;
  GtkTreeIter  iter;
  gboolean     on_row;

  if (widget == p->grid)
    {
      if (event->type != GDK_BUTTON_PRESS)
        return FALSE;
      path = gtk_icon_view_get_path_at_pos (GTK_ICON_VIEW (widget),
                                            (gint) event->x, (gint) event->y);
      on_row = path != NULL &&
               gtk_tree_model_get_iter (GTK_TREE_MODEL (p->store), &iter, path);
      g_clear_pointer (&path, gtk_tree_path_free);
      return button_on (p, widget, event, on_row, &iter);
    }

  if (event->type == GDK_2BUTTON_PRESS &&
      event->button == GDK_BUTTON_PRIMARY &&
      event->window != gtk_tree_view_get_bin_window (GTK_TREE_VIEW (widget)))
    return fit_column_at_edge (p, event);

  if (event->type != GDK_BUTTON_PRESS ||
      event->window != gtk_tree_view_get_bin_window (GTK_TREE_VIEW (widget)))
    return FALSE;

  on_row = gtk_tree_view_get_path_at_pos (GTK_TREE_VIEW (widget), event->x,
                                          event->y, &path, NULL, NULL, NULL) &&
           gtk_tree_model_get_iter (GTK_TREE_MODEL (p->store), &iter, path);
  g_clear_pointer (&path, gtk_tree_path_free);
  return button_on (p, widget, event, on_row, &iter);
}

/* A button of the mouse on a row, or on an icon, or beside them. */
static gboolean
button_on (McPanel *p, GtkWidget *widget, GdkEventButton *event,
           gboolean on_row, GtkTreeIter *where)
{
  GtkTreeIter iter = { 0 };

  if (on_row)
    iter = *where;

  /* The side buttons of a mouse: back and forward. */
  if (event->button == 8 || event->button == 9)
    {
      travel (p, event->button == 9);
      return TRUE;
    }

  /* The wheel pressed on a folder: a tab for it, for later. */
  if (event->button == GDK_BUTTON_MIDDLE)
    {
      const McEntry *entry = on_row ? entry_at (p, &iter) : NULL;

      if (entry != NULL && entry->is_dir)
        mc_panel_add_tab (p, entry->uri, TRUE);
      return TRUE;
    }

  /* Shift+click marks from the cursor to the row clicked. */
  if (event->button == GDK_BUTTON_PRIMARY &&
      (event->state & GDK_SHIFT_MASK) != 0)
    {
      gtk_widget_grab_focus (widget);
      if (on_row)
        mark_through (p, &iter);
      return TRUE;
    }

  /* Ctrl+click marks, like Insert. */
  if (event->button == GDK_BUTTON_PRIMARY &&
      (event->state & GDK_CONTROL_MASK) != 0)
    {
      gtk_widget_grab_focus (widget);
      if (on_row)
        {
          set_marked (p, &iter, !is_marked (p, &iter));
          update_status (p);
        }
      return TRUE;
    }

  if (event->button == GDK_BUTTON_SECONDARY)
    {
      gtk_widget_grab_focus (widget);
      if (on_row)
        set_cursor (p, &iter);
      if (p->callbacks.context_menu != NULL)
        p->callbacks.context_menu (p, (const GdkEvent *) event,
                                   p->callbacks.user_data);
      return TRUE;
    }
  return FALSE;
}

static gboolean
on_focus_in (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  McPanel *p = user_data;

  if (p->callbacks.focused != NULL)
    p->callbacks.focused (p, p->callbacks.user_data);
  return FALSE;
}

static void
on_cursor_changed (GtkTreeView *view, gpointer user_data)
{
  McPanel *p = user_data;

  if (!p->icons && p->callbacks.cursor_moved != NULL)
    p->callbacks.cursor_moved (p, p->callbacks.user_data);
}

static void
on_grid_selection_changed (GtkIconView *grid, gpointer user_data)
{
  McPanel *p = user_data;

  if (p->icons && p->callbacks.cursor_moved != NULL)
    p->callbacks.cursor_moved (p, p->callbacks.user_data);
}

const McEntry *
mc_panel_get_cursor_entry (McPanel *p)
{
  GtkTreeIter iter;

  return cursor_iter (p, &iter) ? entry_at (p, &iter) : NULL;
}

/* The list scrolled at once to where `top`, as high as `height`, is in sight:
 * GTK's own way goes there little by little, and a menu would open where the
 * row is passing. Also stops such a move. */
static void
bring_in_sight (GtkWidget *widget, gint top, gint height)
{
  GtkAdjustment *bar = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (widget));
  gdouble        at = gtk_adjustment_get_value (bar);
  gdouble        page = gtk_adjustment_get_page_size (bar);

  if (top + height > at + page)
    at = top + height - page;
  if (top < at)
    at = top;
  gtk_adjustment_set_value (bar, at);
}

static void
row_area (McPanel *p, GtkTreePath *path, GdkRectangle *area)
{
  GtkTreeView *view = GTK_TREE_VIEW (p->view);

  gtk_tree_view_get_background_area (view, path,
                                     gtk_tree_view_get_column (view, 0), area);
}

/* A menu asked for with the keyboard opens on what it is about, not in the
 * middle: see panel.h. */
GtkWidget *
mc_panel_get_cursor_place (McPanel *p, GdkRectangle *place)
{
  GtkWidget   *widget = p->icons ? p->grid : p->view;
  GtkTreePath *path = NULL;
  GtkTreeIter  iter;
  gint         x, y;

  *place = (GdkRectangle) { 0, 0, 1, 1 };
  if (!cursor_iter (p, &iter))
    return widget;
  path = gtk_tree_model_get_path (GTK_TREE_MODEL (p->store), &iter);
  if (p->icons)
    {
      GtkIconView   *grid = GTK_ICON_VIEW (widget);
      GtkAdjustment *bar = gtk_scrollable_get_vadjustment (
          GTK_SCROLLABLE (widget));

      gtk_icon_view_get_cell_rect (grid, path, NULL, place);
      bring_in_sight (widget, place->y + (gint) gtk_adjustment_get_value (bar),
                      place->height);
      gtk_icon_view_get_cell_rect (grid, path, NULL, place);
    }
  else
    {
      GtkTreeView *view = GTK_TREE_VIEW (widget);

      row_area (p, path, place);
      gtk_tree_view_convert_bin_window_to_tree_coords (view, place->x,
                                                       place->y, &x, &y);
      bring_in_sight (widget, y, place->height);
      row_area (p, path, place);
      gtk_tree_view_convert_bin_window_to_widget_coords (view, place->x,
                                                         place->y, &x, &y);
      /* from the name, its icon left in sight */
      place->x = x + 28;
      place->y = y;
      place->width = MAX (place->width - 28, 1);
    }
  gtk_tree_path_free (path);
  return widget;
}

/* ---- the strip with the path --------------------------------------------- */

static void
on_path_go (const gchar *uri, const gchar *select_uri, gpointer user_data)
{
  go_to (user_data, uri, select_uri);
}

static void
on_path_focused (gpointer user_data)
{
  McPanel *p = user_data;

  if (p->callbacks.focused != NULL)
    p->callbacks.focused (p, p->callbacks.user_data);
}

static void
on_path_leave (gpointer user_data)
{
  mc_panel_grab_focus (user_data);
}

static const GPtrArray *
on_path_bookmarks (gpointer user_data)
{
  McPanel *p = user_data;

  return p->callbacks.bookmarks != NULL
             ? p->callbacks.bookmarks (p, p->callbacks.user_data) : NULL;
}

static void
on_column_clicked (GtkTreeViewColumn *column, gpointer user_data)
{
  McPanel     *p = user_data;
  GtkTreeIter  iter;
  gchar       *name = NULL;
  McSortColumn clicked = MC_SORT_NAME;
  guint        i;

  for (i = 0; i < G_N_ELEMENTS (p->sort_columns); i++)
    if (p->sort_columns[i] == column)
      clicked = i;

  p->sort_descending = clicked == p->sort_column ? !p->sort_descending
                                                 : FALSE;
  p->sort_column = clicked;

  for (i = 0; i < G_N_ELEMENTS (p->sort_columns); i++)
    {
      gtk_tree_view_column_set_sort_indicator (p->sort_columns[i],
                                               i == p->sort_column);
      gtk_tree_view_column_set_sort_order (
          p->sort_columns[i],
          p->sort_descending ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING);
    }

  if (p->uri == NULL)
    return;
  if (cursor_iter (p, &iter) && entry_at (p, &iter) != NULL)
    name = g_strdup (entry_at (p, &iter)->name);
  fill (p, NULL, name);
  g_free (name);
}

/* ---- construction ------------------------------------------------------- */

/* The theme's text colour, a little faded, for the secondary columns: set
 * again when the theme changes (light, dark). A selected row keeps the
 * colour of the selection for all its cells. */
static void
on_view_style_updated (GtkWidget *view, gpointer user_data)
{
  McPanel         *p = user_data;
  GtkStyleContext *style = gtk_widget_get_style_context (view);
  GdkRGBA          fg;
  guint            i;

  /* another theme, other icons */
  g_clear_pointer (&large_icons, g_hash_table_unref);
  gtk_style_context_get_color (style, GTK_STATE_FLAG_NORMAL, &fg);
  p->stripe = fg;
  p->stripe.alpha *= 0.025;
  if (!gtk_style_context_lookup_color (style, "theme_selected_bg_color",
                                       &p->accent))
    p->accent = fg;
  /* Marked rows in red, lighter on a dark theme (light text). */
  gdk_rgba_parse (&p->mark,
                  0.299 * fg.red + 0.587 * fg.green + 0.114 * fg.blue > 0.5
                      ? "#ff8a80" : "#c62828");
  fg.alpha *= 0.80;
  p->quiet_fg = fg;

  /* Size, date and rights as wide as their widest value can be, in the
   * font in use: the columns stand at the same place in both panels, what
   * ever the files, and the two lists can be compared at a glance. */
  {
    gchar       *size = g_format_size (G_GUINT64_CONSTANT (999900000));
    const gchar *widest[][2] = { { size, "999 bytes" },
                                 { "8888-88-88 88:88", NULL },
                                 { "drwxrwxrwx", NULL } };

    for (i = 0; i < p->n_quiet && i < G_N_ELEMENTS (widest); i++)
      {
        gint width = 0, natural, k;

        for (k = 0; k < 2 && widest[i][k] != NULL; k++)
          {
            /* bold: as a marked file is written */
            g_object_set (p->quiet[i], "text", widest[i][k],
                          "weight", PANGO_WEIGHT_BOLD, NULL);
            gtk_cell_renderer_get_preferred_width (p->quiet[i], view, NULL,
                                                   &natural);
            width = MAX (width, natural);
          }
        g_object_set (p->quiet[i], "text", NULL, "weight", PANGO_WEIGHT_NORMAL,
                      NULL);
        gtk_tree_view_column_set_min_width (p->columns[i], width + 4);
      }
    g_free (size);
  }
}

/* The row of the cursor is only tinted (app.c), so that its colours are read
 * as on the others; what the eye finds at once is a bar at its left, full of
 * the accent, in the panel where the keyboard is. In the other panel, a thin
 * line around the row: the place kept. */
static void
draw_cursor_mark (McPanel *p, cairo_t *cr)
{
  GtkTreeView *tree = GTK_TREE_VIEW (p->view);
  GtkTreePath *path;
  GtkTreeIter  iter;
  GdkRectangle row;
  gint         y, unused;

  if (!gtk_tree_selection_get_selected (gtk_tree_view_get_selection (tree),
                                        NULL, &iter))
    return;
  path = gtk_tree_model_get_path (GTK_TREE_MODEL (p->store), &iter);
  gtk_tree_view_get_background_area (tree, path, NULL, &row);
  gtk_tree_path_free (path);
  gtk_tree_view_convert_bin_window_to_widget_coords (tree, 0, row.y, &unused,
                                                     &y);
  if (p->active)
    {
      gdk_cairo_set_source_rgba (cr, &p->accent);
      cairo_rectangle (cr, 0, y, 3, row.height);
      cairo_fill (cr);
    }
  else
    {
      cairo_set_source_rgba (cr, p->accent.red, p->accent.green,
                             p->accent.blue, 0.55);
      cairo_set_line_width (cr, 1);
      cairo_rectangle (cr, 0.5, y + 0.5,
                       gtk_widget_get_allocated_width (p->view) - 1,
                       row.height - 1);
      cairo_stroke (cr);
    }
}

/* Every other row a shade darker, just enough to follow a line from the
 * name to its date; not the selected one, which has its own colour. GTK 3
 * has no CSS for the rows of a tree view, so the shade is laid over them
 * once they are drawn, the whole width of the row. */
static gboolean
on_view_draw_stripes (GtkWidget *view, cairo_t *cr, gpointer user_data)
{
  McPanel          *p = user_data;
  GtkTreeView      *tree = GTK_TREE_VIEW (view);
  GtkTreeSelection *selection = gtk_tree_view_get_selection (tree);
  GtkTreePath      *start, *end;
  gint              top, unused;

  if (!gtk_tree_view_get_visible_range (tree, &start, &end))
    return FALSE;
  /* Below the column titles only. */
  gtk_tree_view_convert_bin_window_to_widget_coords (tree, 0, 0, &unused, &top);
  cairo_save (cr);
  cairo_rectangle (cr, 0, top, gtk_widget_get_allocated_width (view),
                   gtk_widget_get_allocated_height (view) - top);
  cairo_clip (cr);
  gdk_cairo_set_source_rgba (cr, &p->stripe);
  while (gtk_tree_path_compare (start, end) <= 0)
    {
      if (gtk_tree_path_get_indices (start)[0] % 2 == 1 &&
          !gtk_tree_selection_path_is_selected (selection, start))
        {
          GdkRectangle row;
          gint         y;

          gtk_tree_view_get_background_area (tree, start, NULL, &row);
          gtk_tree_view_convert_bin_window_to_widget_coords (tree, 0, row.y,
                                                             &unused, &y);
          cairo_rectangle (cr, 0, y, gtk_widget_get_allocated_width (view),
                           row.height);
        }
      gtk_tree_path_next (start);
    }
  cairo_fill (cr);
  draw_cursor_mark (p, cr);
  cairo_restore (cr);
  gtk_tree_path_free (start);
  gtk_tree_path_free (end);
  return FALSE;
}

/* The colour of a text, or the one of the style with NULL. GTK does not use
 * the renderer's own on a selected row: said as an attribute of the text, it
 * stands there too. */
static void
paint_text (GtkCellRenderer *renderer, const GdkRGBA *colour)
{
  PangoAttrList *list = NULL;

  if (colour != NULL)
    {
      list = pango_attr_list_new ();
      pango_attr_list_insert (list, pango_attr_foreground_new (
          (guint16) (colour->red * 65535), (guint16) (colour->green * 65535),
          (guint16) (colour->blue * 65535)));
      pango_attr_list_insert (list, pango_attr_foreground_alpha_new (
          (guint16) MAX (1, colour->alpha * 65535)));
    }
  g_object_set (renderer, "attributes", list, NULL);
  if (list != NULL)
    pango_attr_list_unref (list);
}

/* The colour of a cell: red on a marked row, under the cursor too; quieter in
 * every column but the name. */
static void
paint_cell (GtkTreeViewColumn *column, GtkCellRenderer *renderer,
            GtkTreeModel *model, GtkTreeIter *iter, gpointer data)
{
  McPanel *p = data;
  gboolean marked = FALSE;

  gtk_tree_model_get (model, iter, COL_MARKED, &marked, -1);
  paint_text (renderer, marked ? &p->mark
                        : renderer != p->name_renderer ? &p->quiet_fg : NULL);
}

static void
paint_sign (GtkTreeViewColumn *column, GtkCellRenderer *renderer,
            GtkTreeModel *model, GtkTreeIter *iter, gpointer data)
{
  static const gchar *const colours[] = {
    "#7a8a99", "#2e9e5b", "#d98200", "#d9363e"
  };
  gchar  *text = NULL;
  gint    kind = 0;
  GdkRGBA colour;

  gtk_tree_model_get (model, iter, COL_SIGN, &text, COL_SIGN_KIND, &kind, -1);
  g_object_set (renderer, "text", text, NULL);
  gdk_rgba_parse (&colour, colours[CLAMP (kind, 0, (gint) G_N_ELEMENTS (colours)
                                                     - 1)]);
  paint_text (renderer, &colour);
  g_free (text);
}

static GtkTreeViewColumn *
add_text_column (McPanel *p, const gchar *title, gint column, gfloat xalign)
{
  GtkCellRenderer   *renderer = gtk_cell_renderer_text_new ();
  GtkTreeViewColumn *view_column;

  /* A little room between the columns, the same in each; size, date and
   * rights a step smaller and quieter than the name, which is what one
   * reads. Their colour follows the theme (see on_view_style_updated). */
  g_object_set (renderer, "xalign", xalign, "xpad", 6, "ypad", 1,
                "scale", 0.92, NULL);
  if (column == COL_MODE)
    g_object_set (renderer, "family", "monospace", "scale", 0.88, NULL);
  p->quiet[p->n_quiet++] = renderer;
  view_column = gtk_tree_view_column_new_with_attributes (
      title, renderer, "text", column, "weight", COL_WEIGHT, NULL);
  gtk_tree_view_column_set_cell_data_func (view_column, renderer,
                                           paint_cell, p, NULL);
  gtk_tree_view_column_set_alignment (view_column, xalign);
  gtk_tree_view_column_set_resizable (view_column, TRUE);
  gtk_tree_view_append_column (GTK_TREE_VIEW (p->view), view_column);
  return view_column;
}

GMenuModel *
mc_panel_columns_menu (void)
{
  GMenu *menu = g_menu_new ();

  g_menu_append (menu, _("_Ext"), "app.column-ext");
  g_menu_append (menu, _("_Size"), "app.column-size");
  g_menu_append (menu, _("_Modified"), "app.column-modified");
  g_menu_append (menu, _("_Permissions"), "app.column-permissions");
  return G_MENU_MODEL (menu);
}

GtkWidget *
mc_panel_columns_popup (McPanel *p)
{
  GMenuModel *model = mc_panel_columns_menu ();
  GtkWidget  *menu = gtk_menu_new_from_model (model);

  g_object_unref (model);
  gtk_menu_attach_to_widget (GTK_MENU (menu), p->view, NULL);
  /* Destroyed once the choice is made, not at "deactivate": that comes
   * before the item is activated, and the click then did nothing. */
  g_signal_connect (menu, "selection-done", G_CALLBACK (gtk_widget_destroy),
                    NULL);
  return menu;
}

static gboolean
on_header_pressed (GtkWidget *button, GdkEventButton *event, gpointer user_data)
{
  if (event->type != GDK_BUTTON_PRESS || event->button != GDK_BUTTON_SECONDARY)
    return FALSE;
  gtk_menu_popup_at_pointer (GTK_MENU (mc_panel_columns_popup (user_data)),
                             (GdkEvent *) event);
  return TRUE;
}

void
mc_panel_set_columns (McPanel *panel, gboolean ext, gboolean size,
                      gboolean date, gboolean mode)
{
  g_return_if_fail (panel != NULL);
  /* Without the Ext column the name is whole again. */
  gtk_tree_view_column_set_attributes (panel->name_column,
                                       panel->name_renderer,
                                       "text", ext ? COL_STEM : COL_NAME,
                                       "weight", COL_WEIGHT, NULL);
  gtk_tree_view_column_set_visible (panel->ext_column, ext);
  gtk_tree_view_column_set_visible (panel->columns[0], size);
  gtk_tree_view_column_set_visible (panel->columns[1], date);
  gtk_tree_view_column_set_visible (panel->columns[2], mode);
}

gboolean
mc_panel_column_shown (McPanel *panel, const gchar *title)
{
  GList   *all = gtk_tree_view_get_columns (GTK_TREE_VIEW (panel->view));
  GList   *l;
  gboolean shown = FALSE;

  for (l = all; l != NULL; l = l->next)
    if (g_strcmp0 (gtk_tree_view_column_get_title (l->data), title) == 0)
      shown = gtk_tree_view_column_get_visible (l->data);
  g_list_free (all);
  return shown;
}

static void
make_sortable (McPanel *p, GtkTreeViewColumn *column, McSortColumn sort)
{
  /* A reference of our own: the view drops its columns when it is
   * destroyed, which may be before mc_panel_free(). */
  p->sort_columns[sort] = g_object_ref (column);
  gtk_tree_view_column_set_clickable (column, TRUE);
  g_signal_connect (column, "clicked", G_CALLBACK (on_column_clicked), p);
}

static void
on_path_disconnect (gpointer user_data)
{
  McPanel *p = user_data;

  p->callbacks.disconnect (p, p->callbacks.user_data);
}

/* ---- large icons --------------------------------------------------------- */

static GdkPixbuf *
large_icon (GtkWidget *widget, GIcon *icon, gint size)
{
  gchar       *key;
  GdkPixbuf   *pixbuf;
  GtkIconInfo *info;

  if (icon == NULL)
    return NULL;
  if (large_icons == NULL)
    large_icons = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                         g_object_unref);
  {
    gchar *name = g_icon_to_string (icon);

    if (name == NULL)
      return NULL;
    key = g_strdup_printf ("%d %s", size, name);
    g_free (name);
  }
  pixbuf = g_hash_table_lookup (large_icons, key);
  if (pixbuf != NULL)
    {
      g_free (key);
      return pixbuf;
    }
  info = gtk_icon_theme_lookup_by_gicon (
      gtk_icon_theme_get_for_screen (gtk_widget_get_screen (widget)), icon,
      size, GTK_ICON_LOOKUP_FORCE_SIZE);
  if (info != NULL)
    {
      pixbuf = gtk_icon_info_load_icon (info, NULL);
      g_object_unref (info);
    }
  if (pixbuf == NULL)
    {
      g_free (key);
      return NULL;
    }
  g_hash_table_insert (large_icons, key, pixbuf);
  return pixbuf;
}

static gchar *
thumb_key (const McEntry *entry)
{
  return g_strdup_printf ("%s/%" G_GINT64_FORMAT, entry->name,
                          (gint64) entry->mtime);
}

/* The files gdk-pixbuf draws by itself: the pictures. */
static gboolean
is_picture (const McEntry *entry)
{
  static const gchar *const kinds[] = { "jpg", "jpeg", "png", "gif", "webp",
                                        "bmp", "svg", "tif", "tiff", "ico" };
  const gchar *ext;
  guint        i;

  if (entry->is_dir)
    return FALSE;
  ext = mc_name_extension (entry->name);
  for (i = 0; i < G_N_ELEMENTS (kinds); i++)
    if (g_ascii_strcasecmp (ext, kinds[i]) == 0)
      return TRUE;
  return FALSE;
}

static void
paint_picture (GtkCellLayout *layout, GtkCellRenderer *renderer,
               GtkTreeModel *model, GtkTreeIter *iter, gpointer data)
{
  McPanel   *p = data;
  McEntry   *entry = NULL;
  GIcon     *icon = NULL;
  GdkPixbuf *pixbuf = NULL;

  gtk_tree_model_get (model, iter, COL_ENTRY, &entry, COL_ICON, &icon, -1);
  if (entry != NULL && g_hash_table_size (p->thumbs) > 0)
    {
      gchar *key = thumb_key (entry);

      pixbuf = g_hash_table_lookup (p->thumbs, key);
      g_free (key);
    }
  if (pixbuf == NULL)
    pixbuf = large_icon (p->grid, icon, p->icon_size);
  if (pixbuf != NULL)
    g_object_set (renderer, "gicon", NULL, "pixbuf", pixbuf, NULL);
  else
    g_object_set (renderer, "pixbuf", NULL, "gicon", icon,
                  "stock-size", GTK_ICON_SIZE_DIALOG, NULL);
  g_clear_object (&icon);
}

/* A marked name is red here too. */
static void
paint_icon_name (GtkCellLayout *layout, GtkCellRenderer *renderer,
                 GtkTreeModel *model, GtkTreeIter *iter, gpointer data)
{
  McPanel *p = data;
  gboolean marked = FALSE;

  gtk_tree_model_get (model, iter, COL_MARKED, &marked, -1);
  paint_text (renderer, marked ? &p->mark : NULL);
}

typedef struct {
  McPanel      *panel;          /* not to be touched once cancelled */
  GCancellable *cancellable;
  gint          size;
  GPtrArray    *paths;          /* of the pictures still to draw */
  GPtrArray    *keys;
} ThumbJob;

typedef struct {
  McPanel      *panel;          /* as in the job, which may be gone by now */
  GCancellable *cancellable;
  gchar        *key;
  GdkPixbuf    *pixbuf;
} ThumbDone;

static void
thumb_job_free (ThumbJob *job)
{
  g_object_unref (job->cancellable);
  g_ptr_array_unref (job->paths);
  g_ptr_array_unref (job->keys);
  g_free (job);
}

/* One picture is ready: its row is drawn again. */
static gboolean
thumb_arrived (gpointer data)
{
  ThumbDone *done = data;

  if (!g_cancellable_is_cancelled (done->cancellable))
    {
      McPanel      *p = done->panel;
      GtkTreeModel *model = GTK_TREE_MODEL (p->store);
      GtkTreeIter   iter;
      gboolean      more = gtk_tree_model_get_iter_first (model, &iter);

      g_hash_table_insert (p->thumbs, g_strdup (done->key),
                           g_object_ref (done->pixbuf));
      while (more)
        {
          McEntry *entry = entry_at (p, &iter);
          gchar   *key = entry != NULL ? thumb_key (entry) : NULL;

          if (g_strcmp0 (key, done->key) == 0)
            {
              GtkTreePath *path = gtk_tree_model_get_path (model, &iter);

              gtk_tree_model_row_changed (model, path, &iter);
              gtk_tree_path_free (path);
              more = FALSE;
            }
          else
            more = gtk_tree_model_iter_next (model, &iter);
          g_free (key);
        }
    }
  g_object_unref (done->cancellable);
  g_object_unref (done->pixbuf);
  g_free (done->key);
  g_free (done);
  return G_SOURCE_REMOVE;
}

static void
thumbs_thread (GTask *task, gpointer source, gpointer data,
               GCancellable *cancellable)
{
  ThumbJob *job = data;
  guint     i;

  for (i = 0; i < job->paths->len && !g_cancellable_is_cancelled (cancellable);
       i++)
    {
      GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale (
          g_ptr_array_index (job->paths, i), job->size, job->size, TRUE,
          NULL);

      if (pixbuf != NULL)
        {
          ThumbDone *done = g_new0 (ThumbDone, 1);

          done->panel = job->panel;
          done->cancellable = g_object_ref (job->cancellable);
          done->key = g_strdup (g_ptr_array_index (job->keys, i));
          done->pixbuf = pixbuf;
          g_main_context_invoke_full (NULL, G_PRIORITY_DEFAULT_IDLE,
                                      thumb_arrived, done, NULL);
        }
    }
  g_task_return_boolean (task, TRUE);
}

static void
stop_thumbs (McPanel *p)
{
  if (p->thumbs_cancellable == NULL)
    return;
  g_cancellable_cancel (p->thumbs_cancellable);
  g_clear_object (&p->thumbs_cancellable);
}

/* The pictures of the folder shown, drawn small in the background: only
 * for the grid, only for files of this computer, and only those that are
 * not there already. */
static void
load_thumbs (McPanel *p)
{
  ThumbJob *job;
  GTask    *task;
  guint     i;

  stop_thumbs (p);
  if (g_strcmp0 (p->thumbs_uri, p->uri) != 0)
    {
      g_hash_table_remove_all (p->thumbs);
      g_free (p->thumbs_uri);
      p->thumbs_uri = g_strdup (p->uri);
    }
  if (!p->icons || p->entries == NULL)
    return;

  job = g_new0 (ThumbJob, 1);
  job->panel = p;
  job->size = THUMB_SIZE (p);
  job->cancellable = g_cancellable_new ();
  job->paths = g_ptr_array_new_with_free_func (g_free);
  job->keys = g_ptr_array_new_with_free_func (g_free);
  for (i = 0; i < p->entries->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (p->entries, i);
      gchar         *key, *path;

      if (!is_picture (entry) || !is_shown (p, entry))
        continue;
      key = thumb_key (entry);
      path = g_hash_table_contains (p->thumbs, key)
                 ? NULL : g_filename_from_uri (entry->uri, NULL, NULL);
      if (path == NULL)
        {
          g_free (key);
          continue;
        }
      g_ptr_array_add (job->paths, path);
      g_ptr_array_add (job->keys, key);
    }
  if (job->paths->len == 0)
    {
      thumb_job_free (job);
      return;
    }
  p->thumbs_cancellable = g_object_ref (job->cancellable);
  task = g_task_new (NULL, job->cancellable, NULL, NULL);
  g_task_set_task_data (task, job, (GDestroyNotify) thumb_job_free);
  g_task_run_in_thread (task, thumbs_thread);
  g_object_unref (task);
}

void
mc_panel_set_icons (McPanel *p, gboolean icons)
{
  GtkTreeIter iter;
  gboolean    had, focus;

  if (p->icons == !!icons)
    return;
  had = cursor_iter (p, &iter);
  focus = gtk_widget_has_focus (shown_view (p));
  p->icons = !!icons;
  gtk_stack_set_visible_child_name (GTK_STACK (p->views),
                                    p->icons ? "icons" : "list");
  if (had)
    set_cursor (p, &iter);
  if (focus)
    gtk_widget_grab_focus (shown_view (p));
  load_thumbs (p);
}

gboolean
mc_panel_get_icons (McPanel *p)
{
  return p->icons;
}

/* The sizes of the grid to its cells. */
static void
size_grid (McPanel *p)
{
  gtk_icon_view_set_item_width (GTK_ICON_VIEW (p->grid), ICON_ITEM_WIDTH (p));
  gtk_cell_renderer_set_fixed_size (p->grid_picture, -1, THUMB_SIZE (p) + 4);
  g_object_set (p->grid_text, "wrap-width", ICON_ITEM_WIDTH (p) - 8, NULL);
}

void
mc_panel_set_dates (McPanel *p, const gchar *style)
{
  const gchar  *id = mc_date_style_find (style)->id;
  GtkTreeModel *model = GTK_TREE_MODEL (p->store);
  GtkTreeIter   iter;
  gboolean      more;

  if (id == p->dates)
    return;
  p->dates = id;
  for (more = gtk_tree_model_get_iter_first (model, &iter); more;
       more = gtk_tree_model_iter_next (model, &iter))
    {
      McEntry *entry = NULL;
      gchar   *date;

      gtk_tree_model_get (model, &iter, COL_ENTRY, &entry, -1);
      if (entry == NULL)
        continue;               /* ".." */
      date = mc_date_text (entry->mtime, p->dates, NULL);
      gtk_list_store_set (p->store, &iter, COL_DATE, date, -1);
      g_free (date);
    }
}

void
mc_panel_set_icon_size (McPanel *p, gint size)
{
  static const gint sizes[] = { 48, 64, 96, 128 };
  gint              best = sizes[0];
  guint             i;
  GtkTreeIter       iter;

  for (i = 0; i < G_N_ELEMENTS (sizes); i++)
    if (ABS (sizes[i] - size) < ABS (best - size))
      best = sizes[i];
  if (best == p->icon_size)
    return;
  p->icon_size = best;
  size_grid (p);
  /* the pictures were drawn for the other size */
  stop_thumbs (p);
  g_hash_table_remove_all (p->thumbs);
  gtk_widget_queue_resize (p->grid);
  load_thumbs (p);
  if (p->icons && cursor_iter (p, &iter))
    set_cursor (p, &iter);
}

gint
mc_panel_get_icon_size (McPanel *p)
{
  return p->icon_size;
}

guint
mc_panel_get_n_thumbnails (McPanel *p)
{
  return g_hash_table_size (p->thumbs);
}

/* ---- the search by name ------------------------------------------------- */

/* The function key that closed the search, given to the window as if the
 * search had not been there. */
static gboolean
key_for_the_window (gpointer data)
{
  GdkEvent  *event = data;
  GtkWidget *top = NULL;

  gdk_window_get_user_data (event->any.window, (gpointer *) &top);
  if (top != NULL)
    gtk_widget_event (top, event);
  gdk_event_free (event);
  return G_SOURCE_REMOVE;
}

/* The little box of the search keeps the keyboard while it is open, and a
 * function key did nothing there: one found the name, pressed F2 and
 * nothing happened. Now the box closes and the key does what it does. */
static gboolean
on_search_key (GtkWidget *box, GdkEventKey *event, gpointer user_data)
{
  McPanel   *p = user_data;
  GtkWidget *top = gtk_widget_get_toplevel (p->view);
  GdkEvent  *esc, *again;

  if (event->keyval < GDK_KEY_F1 || event->keyval > GDK_KEY_F12 ||
      !gtk_widget_is_toplevel (top) || gtk_widget_get_window (top) == NULL)
    return FALSE;
  again = gdk_event_copy ((GdkEvent *) event);
  g_set_object (&again->any.window, gtk_widget_get_window (top));
  /* Esc is how GTK closes it, with all it has to put back. */
  esc = gdk_event_copy ((GdkEvent *) event);
  esc->key.keyval = GDK_KEY_Escape;
  esc->key.state = 0;
  gtk_widget_event (box, esc);
  gdk_event_free (esc);
  g_idle_add (key_for_the_window, again);
  return TRUE;
}

/* Where GTK puts the box by itself, under the list at its right: asked
 * for only because this is where the box is handed over. */
static void
place_search (GtkTreeView *view, GtkWidget *box, gpointer user_data)
{
  GdkWindow     *list = gtk_widget_get_window (GTK_WIDGET (view));
  GdkRectangle   area;
  GtkRequisition size;
  gint           x, y, list_x, list_y, width, height;

  if (g_object_get_data (G_OBJECT (box), "mc-search-keys") == NULL)
    {
      g_object_set_data (G_OBJECT (box), "mc-search-keys", user_data);
      g_signal_connect (box, "key-press-event", G_CALLBACK (on_search_key),
                        user_data);
    }
  if (list == NULL)
    return;
  gdk_monitor_get_workarea (
      gdk_display_get_monitor_at_window (gdk_window_get_display (list), list),
      &area);
  gtk_widget_realize (box);
  gdk_window_get_origin (list, &list_x, &list_y);
  width = gdk_window_get_width (list);
  height = gdk_window_get_height (list);
  gtk_widget_get_preferred_size (box, &size, NULL);
  x = list_x + width - size.width;
  x = CLAMP (x, area.x, MAX (area.x, area.x + area.width - size.width));
  y = list_y + height;
  if (y + size.height > area.y + area.height)
    y = area.y + area.height - size.height;
  gtk_window_move (GTK_WINDOW (box), x, MAX (y, area.y));
}

McPanel *
mc_panel_new (const McPanelCallbacks *callbacks)
{
  McPanel           *p = g_new0 (McPanel, 1);
  GtkCellRenderer   *renderer;
  GtkTreeViewColumn *column;
  GtkWidget         *scroller;

  if (callbacks != NULL)
    p->callbacks = *callbacks;
  p->cancellable = g_cancellable_new ();
  p->sizes_cancellable = g_cancellable_new ();
  p->folder_sizes = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                           g_free);
  p->back = g_ptr_array_new_with_free_func (history_step_free);
  p->tabs = g_ptr_array_new_with_free_func (tab_free);
  g_ptr_array_add (p->tabs, tab_new (NULL));
  p->tab_strip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (p->tab_strip),
                               "mc-tabs");
  gtk_widget_set_no_show_all (p->tab_strip, TRUE);
  p->forward = g_ptr_array_new_with_free_func (history_step_free);
  p->entries = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);

  p->store = gtk_list_store_new (N_COLUMNS, G_TYPE_ICON, G_TYPE_STRING,
                                 G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                 G_TYPE_BOOLEAN, G_TYPE_INT, G_TYPE_STRING,
                                 G_TYPE_STRING, G_TYPE_POINTER, G_TYPE_STRING,
                                 G_TYPE_INT);

  {
    McPathBarCallbacks path_callbacks = {
      on_path_go, on_path_focused, on_path_leave, on_path_bookmarks,
      p->callbacks.disconnect != NULL ? on_path_disconnect : NULL, p
    };

    p->path_bar = mc_path_bar_new (&path_callbacks);
  }

  p->view = gtk_tree_view_new_with_model (GTK_TREE_MODEL (p->store));
  gtk_tree_selection_set_mode (
      gtk_tree_view_get_selection (GTK_TREE_VIEW (p->view)),
      GTK_SELECTION_BROWSE);
  /* Typing a few letters jumps to the name that starts with them. */
  gtk_tree_view_set_search_column (GTK_TREE_VIEW (p->view), COL_NAME);
  gtk_tree_view_set_search_position_func (GTK_TREE_VIEW (p->view),
                                          place_search, p, NULL);

  /* Name: an icon and the text, in one column that takes the spare room. */
  column = gtk_tree_view_column_new ();
  gtk_tree_view_column_set_title (column, _("Name"));
  renderer = gtk_cell_renderer_pixbuf_new ();
  g_object_set (renderer, "xpad", 6, NULL);
  gtk_tree_view_column_set_spacing (column, 2);
  gtk_tree_view_column_pack_start (column, renderer, FALSE);
  gtk_tree_view_column_add_attribute (column, renderer, "gicon", COL_ICON);
  renderer = gtk_cell_renderer_text_new ();
  /* Rows close to one another, as in Total Commander: more files in the
   * same window. */
  g_object_set (renderer, "ellipsize", PANGO_ELLIPSIZE_END, "ypad", 2, NULL);
  gtk_tree_view_column_pack_start (column, renderer, TRUE);
  gtk_tree_view_column_set_attributes (column, renderer, "text", COL_STEM,
                                       "weight", COL_WEIGHT, NULL);
  gtk_tree_view_column_set_cell_data_func (column, renderer, paint_cell, p,
                                           NULL);
  p->name_renderer = renderer;
  p->name_column = column;
  gtk_tree_view_column_set_expand (column, TRUE);
  /* It takes the room the others leave, and can be dragged wider than
   * that, for names that do not fit: the list then scrolls sideways. */
  gtk_tree_view_column_set_resizable (column, TRUE);
  gtk_tree_view_column_set_min_width (column, 120);
  gtk_tree_view_append_column (GTK_TREE_VIEW (p->view), column);
  make_sortable (p, column, MC_SORT_NAME);

  /* The sign of a plugin, right after the name. */
  renderer = gtk_cell_renderer_text_new ();
  g_object_set (renderer, "xalign", 0.5, "ypad", 1, "scale", 0.92, "weight",
                PANGO_WEIGHT_BOLD, NULL);
  p->sign_column = gtk_tree_view_column_new ();
  gtk_tree_view_column_pack_start (p->sign_column, renderer, TRUE);
  gtk_tree_view_column_set_cell_data_func (p->sign_column, renderer,
                                           paint_sign, p, NULL);
  gtk_tree_view_column_set_min_width (p->sign_column, 26);
  gtk_tree_view_column_set_visible (p->sign_column, FALSE);
  gtk_tree_view_append_column (GTK_TREE_VIEW (p->view), p->sign_column);

  /* Ext: the extension in a column of its own, to sort by kind. */
  renderer = gtk_cell_renderer_text_new ();
  g_object_set (renderer, "xpad", 6, "ypad", 1, "scale", 0.92, NULL);
  p->ext_column = gtk_tree_view_column_new_with_attributes (
      _("Ext"), renderer, "text", COL_EXT, "weight", COL_WEIGHT, NULL);
  gtk_tree_view_column_set_cell_data_func (p->ext_column, renderer,
                                           paint_cell, p, NULL);
  gtk_tree_view_column_set_resizable (p->ext_column, TRUE);
  gtk_tree_view_column_set_min_width (p->ext_column, 44);
  gtk_tree_view_append_column (GTK_TREE_VIEW (p->view), p->ext_column);
  make_sortable (p, p->ext_column, MC_SORT_EXT);

  p->columns[0] = add_text_column (p, _("Size"), COL_SIZE, 1.0);
  p->columns[1] = add_text_column (p, _("Modified"), COL_DATE, 0.0);
  p->columns[2] = add_text_column (p, _("Permissions"), COL_MODE, 0.0);
  make_sortable (p, p->columns[0], MC_SORT_SIZE);
  make_sortable (p, p->columns[1], MC_SORT_DATE);
  /* A right click on any header: which columns to show. */
  {
    GList *all = gtk_tree_view_get_columns (GTK_TREE_VIEW (p->view));
    GList *l;

    for (l = all; l != NULL; l = l->next)
      g_signal_connect (gtk_tree_view_column_get_button (l->data),
                        "button-press-event", G_CALLBACK (on_header_pressed), p);
    g_list_free (all);
  }
  gtk_tree_view_column_set_sort_indicator (p->sort_columns[MC_SORT_NAME],
                                           TRUE);

  scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
  gtk_container_add (GTK_CONTAINER (scroller), p->view);

  /* The same rows as large icons, the pictures as themselves: the other
   * face of the list, for one panel used as a file manager. */
  {
    GtkWidget       *grid_scroller = gtk_scrolled_window_new (NULL, NULL);
    GtkCellRenderer *picture = gtk_cell_renderer_pixbuf_new ();
    GtkCellRenderer *text = gtk_cell_renderer_text_new ();

    p->thumbs = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                       g_object_unref);
    p->grid = gtk_icon_view_new_with_model (GTK_TREE_MODEL (p->store));
    gtk_widget_set_name (p->grid, "panel-icons");
    gtk_icon_view_set_selection_mode (GTK_ICON_VIEW (p->grid),
                                      GTK_SELECTION_BROWSE);
    p->icon_size = 64;
    p->dates = mc_date_style_find (NULL)->id;
    p->grid_picture = picture;
    p->grid_text = text;
    gtk_icon_view_set_row_spacing (GTK_ICON_VIEW (p->grid), 4);
    gtk_icon_view_set_column_spacing (GTK_ICON_VIEW (p->grid), 4);
    gtk_icon_view_set_margin (GTK_ICON_VIEW (p->grid), 8);
    gtk_icon_view_set_activate_on_single_click (GTK_ICON_VIEW (p->grid), FALSE);
    gtk_cell_layout_pack_start (GTK_CELL_LAYOUT (p->grid), picture, FALSE);
    gtk_cell_layout_set_cell_data_func (GTK_CELL_LAYOUT (p->grid), picture,
                                        paint_picture, p, NULL);
    g_object_set (text, "wrap-mode", PANGO_WRAP_WORD_CHAR,
                  "alignment", PANGO_ALIGN_CENTER, "xalign", 0.5, "yalign", 0.0,
                  NULL);
    gtk_cell_layout_pack_start (GTK_CELL_LAYOUT (p->grid), text, FALSE);
    gtk_cell_layout_set_attributes (GTK_CELL_LAYOUT (p->grid), text,
                                    "text", COL_NAME, "weight", COL_WEIGHT,
                                    NULL);
    gtk_cell_layout_set_cell_data_func (GTK_CELL_LAYOUT (p->grid), text,
                                        paint_icon_name, p, NULL);
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (grid_scroller),
                                    GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add (GTK_CONTAINER (grid_scroller), p->grid);
    size_grid (p);

    p->views = gtk_stack_new ();
    /* shown now: a stack does not turn to a child that is not shown yet,
     * and the settings may ask for the icons before the window is shown */
    gtk_widget_show_all (scroller);
    gtk_widget_show_all (grid_scroller);
    gtk_stack_add_named (GTK_STACK (p->views), scroller, "list");
    gtk_stack_add_named (GTK_STACK (p->views), grid_scroller, "icons");
  }

  p->status = gtk_label_new ("");
  gtk_style_context_add_class (gtk_widget_get_style_context (p->status),
                               "mc-status");
  gtk_label_set_xalign (GTK_LABEL (p->status), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (p->status), PANGO_ELLIPSIZE_END);

  /* Ctrl+F: the field under the list. */
  p->filter_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (p->filter_bar),
                               "mc-filter");
  {
    GtkWidget *close = gtk_button_new_from_icon_name ("window-close-symbolic",
                                                      GTK_ICON_SIZE_MENU);

    p->filter_entry = gtk_entry_new ();
    gtk_entry_set_icon_from_icon_name (GTK_ENTRY (p->filter_entry),
                                       GTK_ENTRY_ICON_PRIMARY,
                                       "edit-find-symbolic");
    gtk_entry_set_placeholder_text (GTK_ENTRY (p->filter_entry),
                                    _("Show only: report, or *.pdf;*.odt"));
    gtk_button_set_relief (GTK_BUTTON (close), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus (close, FALSE);
    gtk_widget_set_tooltip_text (close, _("Show every file again (Esc)"));
    gtk_box_pack_start (GTK_BOX (p->filter_bar), p->filter_entry, TRUE, TRUE, 0);
    gtk_box_pack_start (GTK_BOX (p->filter_bar), close, FALSE, FALSE, 0);
    gtk_widget_show_all (p->filter_bar);
    gtk_widget_hide (p->filter_bar);
    gtk_widget_set_no_show_all (p->filter_bar, TRUE);
    g_signal_connect (p->filter_entry, "changed",
                      G_CALLBACK (on_filter_changed), p);
    g_signal_connect (p->filter_entry, "key-press-event",
                      G_CALLBACK (on_filter_key_press), p);
    g_signal_connect (p->filter_entry, "focus-in-event",
                      G_CALLBACK (on_focus_in), p);
    g_signal_connect (close, "clicked", G_CALLBACK (on_filter_closed), p);
    g_object_ref (p->filter_entry);
  }

  /* Over the path, as in Total Commander: the room left on the disk of
   * the folder, in words and as a small meter. */
  p->disk_label = gtk_label_new ("");
  gtk_label_set_xalign (GTK_LABEL (p->disk_label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (p->disk_label), PANGO_ELLIPSIZE_END);
  p->disk_meter = gtk_level_bar_new ();
  gtk_widget_set_valign (p->disk_meter, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (p->disk_meter, 96, -1);
  gtk_widget_set_no_show_all (p->disk_meter, TRUE);
  p->disk_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_style_context_add_class (gtk_widget_get_style_context (p->disk_box),
                               "mc-disk");
  gtk_box_pack_start (GTK_BOX (p->disk_box), p->disk_label, TRUE, TRUE, 0);
  gtk_box_pack_end (GTK_BOX (p->disk_box), p->disk_meter, FALSE, FALSE, 0);

  p->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (p->box),
                               "mc-panel");
  gtk_box_pack_start (GTK_BOX (p->box), p->tab_strip, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (p->box), p->disk_box, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (p->box), mc_path_bar_get_widget (p->path_bar), FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (p->box), p->views, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (p->box), p->filter_bar, FALSE, FALSE, 0);
  {
    GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

    p->summary = gtk_label_new ("");
    gtk_style_context_add_class (gtk_widget_get_style_context (p->summary),
                                 "mc-status");
    gtk_label_set_ellipsize (GTK_LABEL (p->summary), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign (GTK_LABEL (p->summary), 1.0);
    gtk_widget_set_no_show_all (p->summary, TRUE);
    gtk_box_pack_start (GTK_BOX (line), p->status, TRUE, TRUE, 0);
    gtk_box_pack_start (GTK_BOX (line), p->summary, FALSE, TRUE, 0);
    gtk_box_pack_start (GTK_BOX (p->box), line, FALSE, FALSE, 0);
  }
  /* References of our own: a container lets go of its children when it is
   * destroyed, which may be before mc_panel_free(). */
  g_object_ref_sink (p->box);
  g_object_ref (p->view);
  g_object_ref (p->grid);

  /* Drag and drop: locations (text/uri-list), as file managers and
   * browsers give and take them: a copy, or a move with Shift. */
  {
    static const GtkTargetEntry uris[] = { { (gchar *) "text/uri-list", 0, 0 } };

    gtk_tree_view_enable_model_drag_source (GTK_TREE_VIEW (p->view),
                                            GDK_BUTTON1_MASK, uris, 1,
                                            GDK_ACTION_COPY | GDK_ACTION_MOVE);
    gtk_drag_dest_set (p->view, GTK_DEST_DEFAULT_ALL, uris, 1,
                       GDK_ACTION_COPY | GDK_ACTION_MOVE);
    g_signal_connect (p->view, "drag-data-get",
                      G_CALLBACK (on_drag_data_get), p);
    g_signal_connect (p->view, "drag-data-received",
                      G_CALLBACK (on_drag_data_received), p);
    g_signal_connect (p->view, "drag-data-delete",
                      G_CALLBACK (on_drag_data_delete), p);

    gtk_icon_view_enable_model_drag_source (GTK_ICON_VIEW (p->grid),
                                            GDK_BUTTON1_MASK, uris, 1,
                                            GDK_ACTION_COPY | GDK_ACTION_MOVE);
    gtk_drag_dest_set (p->grid, GTK_DEST_DEFAULT_ALL, uris, 1,
                       GDK_ACTION_COPY | GDK_ACTION_MOVE);
    g_signal_connect (p->grid, "drag-data-get",
                      G_CALLBACK (on_drag_data_get), p);
    g_signal_connect (p->grid, "drag-data-received",
                      G_CALLBACK (on_drag_data_received), p);
    g_signal_connect (p->grid, "drag-data-delete",
                      G_CALLBACK (on_drag_data_delete), p);
  }
  g_signal_connect (p->grid, "item-activated",
                    G_CALLBACK (on_item_activated), p);
  g_signal_connect (p->grid, "key-press-event",
                    G_CALLBACK (on_view_key_press), p);
  g_signal_connect (p->grid, "button-press-event",
                    G_CALLBACK (on_view_button_press), p);
  g_signal_connect (p->grid, "scroll-event", G_CALLBACK (on_grid_scroll), p);
  g_signal_connect (p->grid, "focus-in-event", G_CALLBACK (on_focus_in), p);
  g_signal_connect (p->grid, "selection-changed",
                    G_CALLBACK (on_grid_selection_changed), p);
  g_signal_connect (p->view, "style-updated",
                    G_CALLBACK (on_view_style_updated), p);
  g_signal_connect_after (p->view, "draw",
                          G_CALLBACK (on_view_draw_stripes), p);
  g_signal_connect (p->view, "row-activated",
                    G_CALLBACK (on_row_activated), p);
  g_signal_connect (p->view, "key-press-event",
                    G_CALLBACK (on_view_key_press), p);
  g_signal_connect (p->view, "button-press-event",
                    G_CALLBACK (on_view_button_press), p);
  g_signal_connect (p->view, "focus-in-event", G_CALLBACK (on_focus_in), p);
  g_signal_connect (p->view, "cursor-changed",
                    G_CALLBACK (on_cursor_changed), p);

  return p;
}

void
mc_panel_free (McPanel *p)
{
  guint i;

  if (p == NULL)
    return;

  stop_watching (p);
  if (p->refresh_cancellable != NULL)
    {
      g_cancellable_cancel (p->refresh_cancellable);
      g_object_unref (p->refresh_cancellable);
    }
  if (p->disk_cancellable != NULL)
    {
      g_cancellable_cancel (p->disk_cancellable);
      g_object_unref (p->disk_cancellable);
    }
  g_cancellable_cancel (p->cancellable);
  g_cancellable_cancel (p->sizes_cancellable);
  g_object_unref (p->sizes_cancellable);
  g_hash_table_unref (p->folder_sizes);
  g_ptr_array_unref (p->back);
  g_ptr_array_unref (p->tabs);
  stop_signs (p);
  g_clear_pointer (&p->signs, g_hash_table_unref);
  g_ptr_array_unref (p->forward);
  g_signal_handlers_disconnect_by_data (p->view, p);
  g_signal_handlers_disconnect_by_data (p->grid, p);
  stop_thumbs (p);
  g_hash_table_unref (p->thumbs);
  g_free (p->thumbs_uri);
  g_signal_handlers_disconnect_by_data (p->filter_entry, p);
  g_object_unref (p->filter_entry);
  mc_name_match_free (p->filter);
  g_free (p->filter_text);
  mc_path_bar_free (p->path_bar);
  for (i = 0; i < G_N_ELEMENTS (p->sort_columns); i++)
    {
      g_signal_handlers_disconnect_by_data (p->sort_columns[i], p);
      g_object_unref (p->sort_columns[i]);
    }

  gtk_list_store_clear (p->store);
  g_object_unref (p->store);
  g_object_unref (p->view);
  g_object_unref (p->grid);
  g_object_unref (p->box);
  g_object_unref (p->cancellable);
  g_ptr_array_unref (p->entries);
  g_free (p->uri);
  g_free (p->error);
  g_free (p);
}
