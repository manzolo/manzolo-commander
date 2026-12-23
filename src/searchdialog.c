/* searchdialog.c - the window that finds files. See searchdialog.h. */
#include "searchdialog.h"

#include "i18n.h"
#include "search.h"

/* More than this nobody reads: better to narrow the search. */
#define MAX_RESULTS 10000

enum { COL_ICON, COL_NAME, COL_FOLDER, COL_SIZE, COL_DATE, COL_URI, N_COLS };

/* One search. The worker writes under the lock; the window reads there too,
 * ten times a second. A search left behind (stopped, or the window gone)
 * frees itself when its worker ends. */
typedef struct {
  gint            refs;
  gchar          *folder;
  gchar          *names;
  gchar          *text;
  gboolean        match_case;
  gboolean        hidden;
  GCancellable   *cancellable;
  GMutex          lock;
  GPtrArray      *fresh;        /* McEntry*, found and not shown yet */
  gchar          *where;        /* the folder being looked into */
  guint           n_found;
  gboolean        full;         /* stopped at MAX_RESULTS */
  gboolean        finished;
  McSearchCount   count;
  GError         *error;
} Run;

struct _McSearchDialog {
  GtkWidget    *window;
  GtkWidget    *names;
  GtkWidget    *text;
  GtkWidget    *match_case;
  GtkWidget    *hidden;
  GtkWidget    *place;
  GtkWidget    *start;          /* Search, then Stop */
  GtkWidget    *go_button;
  GtkWidget    *view;
  GtkWidget    *status;
  GtkListStore *store;
  gchar        *folder;
  Run          *run;            /* the one running, or NULL */
  guint         timer;
  guint         shown;
  void        (*go) (const gchar *uri, gpointer data);
  gpointer      data;
};

/* ---- the search, in its thread --------------------------------------------- */

static void
run_unref (Run *run)
{
  if (!g_atomic_int_dec_and_test (&run->refs))
    return;
  g_ptr_array_unref (run->fresh);
  g_object_unref (run->cancellable);
  g_mutex_clear (&run->lock);
  g_clear_error (&run->error);
  g_free (run->where);
  g_free (run->folder);
  g_free (run->names);
  g_free (run->text);
  g_free (run);
}

static gboolean
on_found (const McEntry *entry, gpointer data)
{
  Run     *run = data;
  gboolean more;

  g_mutex_lock (&run->lock);
  g_ptr_array_add (run->fresh, mc_entry_copy (entry));
  more = ++run->n_found < MAX_RESULTS;
  run->full = !more;
  g_mutex_unlock (&run->lock);
  return more;
}

static void
on_entering (const gchar *folder_uri, gpointer data)
{
  Run *run = data;

  g_mutex_lock (&run->lock);
  g_free (run->where);
  run->where = g_strdup (folder_uri);
  g_mutex_unlock (&run->lock);
}

static gpointer
run_thread (gpointer data)
{
  Run            *run = data;
  McSearchOptions options = { run->names, run->text, run->match_case,
                              run->hidden };
  McSearchCount   count;
  GError         *error = NULL;

  mc_search (run->folder, &options, on_found, on_entering, run, &count,
             run->cancellable, &error);
  g_mutex_lock (&run->lock);
  run->count = count;
  run->error = error;
  run->finished = TRUE;
  g_mutex_unlock (&run->lock);
  run_unref (run);
  return NULL;
}

/* ---- the window ------------------------------------------------------------- */

/* Where it is, from the folder searched: "." is not worth writing. */
static gchar *
folder_text (const gchar *root, const McEntry *entry)
{
  const McVfs *vfs = mc_vfs_for_uri (entry->uri);
  gchar       *parent = vfs->get_parent (entry->uri);
  gchar       *text;
  GFile       *from = g_file_new_for_uri (root);
  GFile       *to = g_file_new_for_uri (parent != NULL ? parent : root);
  gchar       *relative = g_file_get_relative_path (from, to);

  if (relative != NULL)
    text = g_filename_display_name (relative);
  else if (g_file_equal (from, to) || parent == NULL)
    text = g_strdup ("");
  else
    text = vfs->display_name (parent);
  g_free (relative);
  g_object_unref (from);
  g_object_unref (to);
  g_free (parent);
  return text;
}

static void
add_row (McSearchDialog *d, const McEntry *entry, const gchar *root)
{
  GIcon     *icon = mc_entry_get_icon (entry);
  gchar     *name = g_filename_display_name (entry->name);
  gchar     *folder = folder_text (root, entry);
  gchar     *size = entry->is_dir ? g_strdup ("<DIR>")
                                  : g_format_size (entry->size);
  GDateTime *when = entry->mtime != 0
      ? g_date_time_new_from_unix_local (entry->mtime) : NULL;
  gchar     *date = when != NULL ? g_date_time_format (when, "%Y-%m-%d %H:%M")
                                 : g_strdup ("");

  gtk_list_store_insert_with_values (d->store, NULL, -1, COL_ICON, icon,
                                     COL_NAME, name, COL_FOLDER, folder,
                                     COL_SIZE, size, COL_DATE, date,
                                     COL_URI, entry->uri, -1);
  d->shown++;
  if (when != NULL)
    g_date_time_unref (when);
  g_free (date);
  g_free (size);
  g_free (folder);
  g_free (name);
  g_object_unref (icon);
}

static void
set_running (McSearchDialog *d, gboolean running)
{
  gtk_button_set_label (GTK_BUTTON (d->start), running ? _("_Stop") : _("_Search"));
}

static void
forget_run (McSearchDialog *d)
{
  if (d->timer != 0)
    g_source_remove (d->timer);
  d->timer = 0;
  if (d->run != NULL)
    {
      g_cancellable_cancel (d->run->cancellable);
      run_unref (d->run);
    }
  d->run = NULL;
  set_running (d, FALSE);
}

static void
say_end (McSearchDialog *d, const Run *run)
{
  GString *text = g_string_new (NULL);

  if (run->error != NULL &&
      !g_error_matches (run->error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_string_append (text, run->error->message);
  else
    {
      g_string_append_printf (text, _("%u found in %u %s"), d->shown,
                              run->count.folders,
                              run->count.folders == 1 ? _("folder") : _("folders"));
      if (run->error != NULL)
        g_string_append (text, _(", stopped"));
      if (run->full)
        g_string_append (text, _(": there are more, narrow the search"));
      if (run->count.unreadable > 0)
        g_string_append_printf (text, _(" (%u could not be read)"),
                                run->count.unreadable);
    }
  gtk_label_set_text (GTK_LABEL (d->status), text->str);
  g_string_free (text, TRUE);
}

static gboolean
on_tick (gpointer data)
{
  McSearchDialog *d = data;
  Run            *run = d->run;
  GPtrArray      *fresh;
  gchar          *where;
  gboolean        finished;
  guint           i;

  g_mutex_lock (&run->lock);
  fresh = run->fresh;
  run->fresh = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  where = run->where;
  run->where = NULL;
  finished = run->finished;
  g_mutex_unlock (&run->lock);

  for (i = 0; i < fresh->len; i++)
    add_row (d, g_ptr_array_index (fresh, i), run->folder);
  g_ptr_array_unref (fresh);
  if (finished)
    {
      say_end (d, run);
      d->timer = 0;
      forget_run (d);
      g_free (where);
      return G_SOURCE_REMOVE;
    }
  if (where != NULL)
    {
      gchar *shown = mc_vfs_for_uri (where)->display_name (where);
      gchar *text = g_strdup_printf (_("%u found — %s"), d->shown, shown);

      gtk_label_set_text (GTK_LABEL (d->status), text);
      g_free (text);
      g_free (shown);
      g_free (where);
    }
  return G_SOURCE_CONTINUE;
}

static void
start (McSearchDialog *d)
{
  const gchar *names = gtk_entry_get_text (GTK_ENTRY (d->names));
  const gchar *text = gtk_entry_get_text (GTK_ENTRY (d->text));
  Run         *run;

  forget_run (d);
  gtk_list_store_clear (d->store);
  d->shown = 0;
  gtk_widget_set_sensitive (d->go_button, FALSE);
  run = g_new0 (Run, 1);
  run->refs = 2;                /* the window's and the worker's */
  run->folder = g_strdup (d->folder);
  run->names = g_strdup (names);
  run->text = g_strdup (text);
  run->match_case = gtk_toggle_button_get_active (
      GTK_TOGGLE_BUTTON (d->match_case));
  run->hidden = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (d->hidden));
  run->cancellable = g_cancellable_new ();
  run->fresh = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  g_mutex_init (&run->lock);
  d->run = run;
  set_running (d, TRUE);
  gtk_label_set_text (GTK_LABEL (d->status), _("Searching…"));
  g_thread_unref (g_thread_new ("mc-search", run_thread, run));
  d->timer = g_timeout_add (100, on_tick, d);
}

static void
on_start_clicked (GtkButton *button, gpointer data)
{
  McSearchDialog *d = data;

  /* Stopped, the worker says how far it got: on_tick() ends it. */
  if (d->run != NULL)
    g_cancellable_cancel (d->run->cancellable);
  else
    start (d);
}

static void
on_entry_activate (GtkEntry *entry, gpointer data)
{
  start (data);
}

static void
choose (McSearchDialog *d, GtkTreeIter *iter)
{
  gchar *uri = NULL;

  gtk_tree_model_get (GTK_TREE_MODEL (d->store), iter, COL_URI, &uri, -1);
  gtk_widget_hide (d->window);
  d->go (uri, d->data);
  g_free (uri);
}

static void
on_row_activated (GtkTreeView *view, GtkTreePath *path,
                  GtkTreeViewColumn *column, gpointer data)
{
  McSearchDialog *d = data;
  GtkTreeIter     iter;

  if (gtk_tree_model_get_iter (GTK_TREE_MODEL (d->store), &iter, path))
    choose (d, &iter);
}

static void
on_go_clicked (GtkButton *button, gpointer data)
{
  McSearchDialog *d = data;
  GtkTreeIter     iter;

  if (gtk_tree_selection_get_selected (
          gtk_tree_view_get_selection (GTK_TREE_VIEW (d->view)), NULL, &iter))
    choose (d, &iter);
}

static void
on_selection_changed (GtkTreeSelection *selection, gpointer data)
{
  McSearchDialog *d = data;

  gtk_widget_set_sensitive (
      d->go_button, gtk_tree_selection_get_selected (selection, NULL, NULL));
}

/* Hidden, a search goes on: opening it again shows what it found. */
static void
on_close_clicked (GtkButton *button, gpointer data)
{
  gtk_widget_hide (((McSearchDialog *) data)->window);
}

static gboolean
on_key_press (GtkWidget *widget, GdkEventKey *event, gpointer data)
{
  McSearchDialog *d = data;

  if (event->keyval != GDK_KEY_Escape)
    return FALSE;
  gtk_widget_hide (d->window);
  return TRUE;
}

static GtkWidget *
field (GtkWidget *grid, gint row, const gchar *label, const gchar *hint)
{
  GtkWidget *name = gtk_label_new_with_mnemonic (label);
  GtkWidget *entry = gtk_entry_new ();

  gtk_label_set_xalign (GTK_LABEL (name), 1.0);
  gtk_label_set_mnemonic_widget (GTK_LABEL (name), entry);
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), hint);
  gtk_widget_set_hexpand (entry, TRUE);
  gtk_grid_attach (GTK_GRID (grid), name, 0, row, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), entry, 1, row, 1, 1);
  return entry;
}

static void
add_column (McSearchDialog *d, const gchar *title, gint column, gint width,
            gfloat xalign)
{
  GtkTreeViewColumn *view_column = gtk_tree_view_column_new ();
  GtkCellRenderer   *renderer;

  gtk_tree_view_column_set_title (view_column, title);
  if (column == COL_NAME)
    {
      renderer = gtk_cell_renderer_pixbuf_new ();
      gtk_tree_view_column_pack_start (view_column, renderer, FALSE);
      gtk_tree_view_column_add_attribute (view_column, renderer, "gicon",
                                          COL_ICON);
      gtk_tree_view_column_set_spacing (view_column, 6);
    }
  renderer = gtk_cell_renderer_text_new ();
  g_object_set (renderer, "xalign", xalign, "ellipsize",
                column == COL_FOLDER ? PANGO_ELLIPSIZE_MIDDLE
                                     : PANGO_ELLIPSIZE_END, NULL);
  gtk_tree_view_column_pack_start (view_column, renderer, TRUE);
  gtk_tree_view_column_add_attribute (view_column, renderer, "text", column);
  /* Fixed: thousands of rows are not measured one by one. */
  gtk_tree_view_column_set_sizing (view_column, GTK_TREE_VIEW_COLUMN_FIXED);
  gtk_tree_view_column_set_fixed_width (view_column, width);
  gtk_tree_view_column_set_resizable (view_column, TRUE);
  gtk_tree_view_column_set_expand (view_column, column == COL_FOLDER);
  gtk_tree_view_append_column (GTK_TREE_VIEW (d->view), view_column);
}

McSearchDialog *
mc_search_dialog_new (GtkWindow *parent,
                      void (*go) (const gchar *uri, gpointer data),
                      gpointer data)
{
  McSearchDialog *d = g_new0 (McSearchDialog, 1);
  GtkWidget      *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  GtkWidget      *grid = gtk_grid_new ();
  GtkWidget      *checks = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  GtkWidget      *scroller = gtk_scrolled_window_new (NULL, NULL);
  GtkWidget      *bottom = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget      *close = gtk_button_new_with_mnemonic (_("_Close"));

  d->go = go;
  d->data = data;
  d->window = g_object_ref_sink (gtk_window_new (GTK_WINDOW_TOPLEVEL));
  gtk_window_set_title (GTK_WINDOW (d->window), _("Find Files"));
  gtk_window_set_transient_for (GTK_WINDOW (d->window), parent);
  gtk_window_set_type_hint (GTK_WINDOW (d->window),
                            GDK_WINDOW_TYPE_HINT_DIALOG);
  gtk_window_set_position (GTK_WINDOW (d->window),
                           GTK_WIN_POS_CENTER_ON_PARENT);
  gtk_window_set_default_size (GTK_WINDOW (d->window), 780, 520);
  g_object_set (box, "margin", 12, NULL);
  gtk_container_add (GTK_CONTAINER (d->window), box);

  gtk_grid_set_row_spacing (GTK_GRID (grid), 8);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 10);
  d->names = field (grid, 0, _("_Name:"), _("report, or *.pdf;*.odt; empty: any"));
  d->text = field (grid, 1, _("Containing _text:"), _("empty: any file"));
  d->place = gtk_label_new ("");
  gtk_label_set_xalign (GTK_LABEL (d->place), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (d->place), PANGO_ELLIPSIZE_MIDDLE);
  {
    GtkWidget *in = gtk_label_new (_("In:"));

    gtk_label_set_xalign (GTK_LABEL (in), 1.0);
    gtk_grid_attach (GTK_GRID (grid), in, 0, 2, 1, 1);
    gtk_grid_attach (GTK_GRID (grid), d->place, 1, 2, 1, 1);
  }
  d->match_case = gtk_check_button_new_with_mnemonic (_("_Match case in the text"));
  d->hidden = gtk_check_button_new_with_mnemonic (_("_Hidden files too"));
  gtk_box_pack_start (GTK_BOX (checks), d->match_case, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (checks), d->hidden, FALSE, FALSE, 0);
  gtk_grid_attach (GTK_GRID (grid), checks, 1, 3, 1, 1);
  d->start = gtk_button_new_with_mnemonic (_("_Search"));
  gtk_style_context_add_class (gtk_widget_get_style_context (d->start),
                               "suggested-action");
  gtk_widget_set_valign (d->start, GTK_ALIGN_START);
  gtk_grid_attach (GTK_GRID (grid), d->start, 2, 0, 1, 2);
  gtk_box_pack_start (GTK_BOX (box), grid, FALSE, FALSE, 0);

  d->store = gtk_list_store_new (N_COLS, G_TYPE_ICON, G_TYPE_STRING,
                                 G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                 G_TYPE_STRING);
  d->view = gtk_tree_view_new_with_model (GTK_TREE_MODEL (d->store));
  gtk_tree_view_set_fixed_height_mode (GTK_TREE_VIEW (d->view), FALSE);
  gtk_tree_view_set_search_column (GTK_TREE_VIEW (d->view), COL_NAME);
  add_column (d, _("Name"), COL_NAME, 240, 0.0);
  add_column (d, _("Folder"), COL_FOLDER, 220, 0.0);
  add_column (d, _("Size"), COL_SIZE, 90, 1.0);
  add_column (d, _("Modified"), COL_DATE, 140, 0.0);
  gtk_scrolled_window_set_shadow_type (GTK_SCROLLED_WINDOW (scroller),
                                       GTK_SHADOW_IN);
  gtk_container_add (GTK_CONTAINER (scroller), d->view);
  gtk_box_pack_start (GTK_BOX (box), scroller, TRUE, TRUE, 0);

  d->status = gtk_label_new ("");
  gtk_label_set_xalign (GTK_LABEL (d->status), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (d->status), PANGO_ELLIPSIZE_MIDDLE);
  d->go_button = gtk_button_new_with_mnemonic (_("_Go to It"));
  gtk_widget_set_sensitive (d->go_button, FALSE);
  gtk_box_pack_start (GTK_BOX (bottom), d->status, TRUE, TRUE, 0);
  gtk_box_pack_end (GTK_BOX (bottom), close, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (bottom), d->go_button, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), bottom, FALSE, FALSE, 0);

  g_signal_connect (d->names, "activate", G_CALLBACK (on_entry_activate), d);
  g_signal_connect (d->text, "activate", G_CALLBACK (on_entry_activate), d);
  g_signal_connect (d->start, "clicked", G_CALLBACK (on_start_clicked), d);
  g_signal_connect (d->go_button, "clicked", G_CALLBACK (on_go_clicked), d);
  g_signal_connect (close, "clicked", G_CALLBACK (on_close_clicked), d);
  g_signal_connect (d->view, "row-activated", G_CALLBACK (on_row_activated),
                    d);
  g_signal_connect (gtk_tree_view_get_selection (GTK_TREE_VIEW (d->view)),
                    "changed", G_CALLBACK (on_selection_changed), d);
  g_signal_connect (d->window, "key-press-event", G_CALLBACK (on_key_press),
                    d);
  g_signal_connect (d->window, "delete-event",
                    G_CALLBACK (gtk_widget_hide_on_delete), NULL);
  gtk_widget_show_all (box);
  return d;
}

void
mc_search_dialog_free (McSearchDialog *d)
{
  if (d == NULL)
    return;
  g_signal_handlers_disconnect_by_data (
      gtk_tree_view_get_selection (GTK_TREE_VIEW (d->view)), d);
  forget_run (d);
  gtk_widget_destroy (d->window);
  g_object_unref (d->window);
  g_object_unref (d->store);
  g_free (d->folder);
  g_free (d);
}

void
mc_search_dialog_show (McSearchDialog *d, const gchar *folder_uri,
                       gboolean hidden)
{
  gchar *shown = mc_vfs_for_uri (folder_uri)->display_name (folder_uri);

  if (d->folder == NULL)        /* the first time: as the panels are */
    gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (d->hidden), hidden);
  g_free (d->folder);
  d->folder = g_strdup (folder_uri);
  gtk_label_set_text (GTK_LABEL (d->place), shown);
  g_free (shown);
  gtk_window_present (GTK_WINDOW (d->window));
  gtk_widget_grab_focus (d->names);
}

GtkWidget *
mc_search_dialog_get_window (McSearchDialog *d)
{
  return d->window;
}

void
mc_search_dialog_start (McSearchDialog *d, const gchar *names,
                        const gchar *text)
{
  gtk_entry_set_text (GTK_ENTRY (d->names), names);
  gtk_entry_set_text (GTK_ENTRY (d->text), text);
  start (d);
}

gboolean
mc_search_dialog_is_running (McSearchDialog *d)
{
  return d->run != NULL;
}

guint
mc_search_dialog_n_found (McSearchDialog *d)
{
  return d->shown;
}

void
mc_search_dialog_choose (McSearchDialog *d, guint row)
{
  GtkTreeIter iter;

  if (gtk_tree_model_iter_nth_child (GTK_TREE_MODEL (d->store), &iter, NULL,
                                     row))
    choose (d, &iter);
}
