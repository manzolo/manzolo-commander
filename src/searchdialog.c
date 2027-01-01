/* searchdialog.c - the window that finds files. See searchdialog.h. */
#include "searchdialog.h"

#include <string.h>

#include "dates.h"
#include "settings.h"
#include "i18n.h"
#include "preview.h"
#include "search.h"

/* More than this nobody reads: better to narrow the search. */
#define MAX_RESULTS 10000

/* From the last key to the search: what is in the files costs more. */
#define WAIT_NAMES    250
#define WAIT_CONTENTS 600

/* A row is a file found, or the folder the next ones are in. */
enum { COL_INDEX, COL_ICON, COL_TEXT, COL_SIZE, COL_DATE, N_COLS };

/* One search. The worker writes under the lock; the window reads there too,
 * many times a second. A search left behind (stopped, or the window gone)
 * frees itself when its worker ends. */
typedef struct {
  gint            refs;
  gchar          *folder;
  gchar          *names;
  gchar          *text;
  gboolean        match_case;
  gboolean        hidden;
  McKind          kind;
  gint64          since;
  guint64         min_size;
  guint64         max_size;
  GCancellable   *cancellable;
  GMutex          lock;
  GPtrArray      *fresh;        /* McEntry*, found and not shown yet */
  GPtrArray      *lines;        /* of each, where the text is; or NULL */
  gchar          *where;        /* the folder being looked into */
  guint           n_found;
  gboolean        full;         /* stopped at MAX_RESULTS */
  gboolean        finished;
  McSearchCount   count;
  GError         *error;
} Run;

struct _McSearchDialog {
  GtkWidget    *window;
  GtkWidget    *place;
  GtkWidget    *sought;         /* in the names, or in the files */
  GtkWidget    *by_name;
  GtkWidget    *by_text;
  GtkWidget    *names_row;      /* with by_text: in which files */
  GtkWidget    *names;
  GtkWidget    *kinds[7];       /* as McKind */
  GtkWidget    *when;
  GtkWidget    *size;
  GtkWidget    *match_case;
  GtkWidget    *hidden;
  GtkWidget    *stack;          /* the hint, or what was found */
  GtkWidget    *hint;
  GtkWidget    *view;
  GtkWidget    *status;
  GtkWidget    *stop;
  GtkWidget    *go_button;
  GtkWidget    *open_button;
  McPreview    *preview;
  GtkListStore *store;
  GPtrArray    *entries;        /* McEntry*, by COL_INDEX */
  gchar        *folder;         /* the one of what is shown */
  gchar        *next_folder;    /* where the next search looks, or NULL */
  GRegex       *marked;         /* the letters to show in what was found */
  gchar        *group;          /* the folder of the last rows */
  GtkTreeIter   group_row;
  guint         group_count;
  gboolean      stale;          /* the rows are of the search before */
  gboolean      quiet;          /* fields changed by the program */
  Run          *run;            /* the one running, or NULL */
  guint         timer;
  guint         delay;          /* from the last key */
  McSearchActions actions;
  gpointer      data;
};

/* ---- the search, in its thread --------------------------------------------- */

static void
run_unref (Run *run)
{
  if (!g_atomic_int_dec_and_test (&run->refs))
    return;
  g_ptr_array_unref (run->fresh);
  g_ptr_array_unref (run->lines);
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
  g_ptr_array_add (run->lines, mc_search_get_line ());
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
                              run->hidden, run->kind, run->since,
                              run->min_size, run->max_size };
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

/* ---- the rows ---------------------------------------------------------------- */

/* Where a folder is, from the one searched, which is called by its name. */
static gchar *
folder_text (const gchar *root, const gchar *folder)
{
  GFile *from = g_file_new_for_uri (root);
  GFile *to = g_file_new_for_uri (folder);
  gchar *relative = g_file_get_relative_path (from, to);
  gchar *text;

  if (relative != NULL)
    text = g_filename_display_name (relative);
  else if (g_file_equal (from, to))
    {
      gchar *shown = mc_vfs_for_uri (root)->display_name (root);

      text = g_path_get_basename (shown);
      g_free (shown);
    }
  else
    text = mc_vfs_for_uri (folder)->display_name (folder);
  g_free (relative);
  g_object_unref (from);
  g_object_unref (to);
  return text;
}

/* The accent, near enough to the colour of the text to be read. */
static gchar *
mark_colour (McSearchDialog *d)
{
  GtkStyleContext *style = gtk_widget_get_style_context (d->view);
  GdkRGBA          accent = { 0.36, 0.38, 0.79, 1 }, text;

  gtk_style_context_lookup_color (style, "theme_selected_bg_color", &accent);
  gtk_style_context_get_color (style, gtk_style_context_get_state (style),
                               &text);
  return g_strdup_printf ("#%02x%02x%02x",
                          (guint) ((accent.red * 0.6 + text.red * 0.4) * 255),
                          (guint) ((accent.green * 0.6 + text.green * 0.4) * 255),
                          (guint) ((accent.blue * 0.6 + text.blue * 0.4) * 255));
}

/* `text` as markup, what was sought in it in the colour. */
static void
append_marked (GString *out, const gchar *text, const GRegex *marked,
               const gchar *colour)
{
  GMatchInfo *info = NULL;
  gint        done = 0, from, to;
  gchar      *part;

  if (marked != NULL)
    g_regex_match (marked, text, 0, &info);
  while (info != NULL && g_match_info_matches (info) &&
         g_match_info_fetch_pos (info, 0, &from, &to) && to > from)
    {
      part = g_markup_escape_text (text + done, from - done);
      g_string_append (out, part);
      g_free (part);
      part = g_markup_escape_text (text + from, to - from);
      g_string_append_printf (out, "<span weight=\"bold\" foreground=\"%s\">"
                              "%s</span>", colour, part);
      g_free (part);
      done = to;
      g_match_info_next (info, NULL);
    }
  g_match_info_free (info);
  part = g_markup_escape_text (text + done, -1);
  g_string_append (out, part);
  g_free (part);
}

/* What append_marked() looks for: the words of a search by name, without
 * those with a wildcard, or the text sought in the files. */
static GRegex *
marked_of (const Run *run)
{
  gboolean  in_files = *run->text != '\0';
  gchar   **parts = in_files ? NULL : g_strsplit (run->names, ";", -1);
  GString  *all = g_string_new (NULL);
  GRegex   *regex = NULL;
  gchar    *escaped;
  guint     i;

  if (in_files)
    {
      escaped = g_regex_escape_string (run->text, -1);
      g_string_append (all, escaped);
      g_free (escaped);
    }
  for (i = 0; parts != NULL && parts[i] != NULL; i++)
    {
      g_strstrip (parts[i]);
      if (*parts[i] == '\0' || strpbrk (parts[i], "*?") != NULL)
        continue;
      escaped = g_regex_escape_string (parts[i], -1);
      g_string_append_printf (all, "%s%s", all->len > 0 ? "|" : "", escaped);
      g_free (escaped);
    }
  if (all->len > 0)
    regex = g_regex_new (all->str, in_files && run->match_case
                                       ? 0 : G_REGEX_CASELESS, 0, NULL);
  g_string_free (all, TRUE);
  g_strfreev (parts);
  return regex;
}

static void
clear_rows (McSearchDialog *d)
{
  d->stale = FALSE;
  gtk_list_store_clear (d->store);
  g_ptr_array_set_size (d->entries, 0);
  g_clear_pointer (&d->group, g_free);
  d->group_count = 0;
}

static void
count_group (McSearchDialog *d)
{
  gchar *count;

  if (d->group == NULL)
    return;
  count = g_strdup_printf ("<span alpha=\"65%%\">%u</span>", d->group_count);
  gtk_list_store_set (d->store, &d->group_row, COL_SIZE, count, -1);
  g_free (count);
}

/* The files of a folder come one after the other: see mc_search(). */
static void
add_row (McSearchDialog *d, McEntry *entry, const gchar *line,
         const gchar *colour)
{
  gchar   *parent = mc_vfs_for_uri (entry->uri)->get_parent (entry->uri);
  GString *text = g_string_new (NULL);
  gchar   *name = g_filename_display_name (entry->name);
  GIcon   *icon = mc_entry_get_icon (entry);
  gchar   *size, *date, *markup;

  if (d->group == NULL || g_strcmp0 (d->group, parent) != 0)
    {
      GIcon *folder = g_themed_icon_new ("folder-symbolic");
      gchar *shown = folder_text (d->folder,
                                  parent != NULL ? parent : d->folder);

      count_group (d);
      g_free (d->group);
      d->group = g_strdup (parent != NULL ? parent : "");
      d->group_count = 0;
      markup = g_markup_printf_escaped (
          "<span size=\"small\" weight=\"600\" alpha=\"70%%\">%s</span>", shown);
      gtk_list_store_insert_with_values (d->store, &d->group_row, -1,
                                         COL_INDEX, -1, COL_ICON, folder,
                                         COL_TEXT, markup, -1);
      g_free (markup);
      g_free (shown);
      g_object_unref (folder);
    }
  d->group_count++;
  append_marked (text, name, line == NULL ? d->marked : NULL, colour);
  if (line != NULL)
    {
      g_string_append (text, "\n<span size=\"small\">");
      append_marked (text, line, d->marked, colour);
      g_string_append (text, "</span>");
    }
  size = entry->is_dir ? g_strdup ("&lt;DIR&gt;") : g_format_size (entry->size);
  date = mc_date_text (entry->mtime, settings_get ()->dates, NULL);
  gtk_list_store_insert_with_values (d->store, NULL, -1,
                                     COL_INDEX, (gint) d->entries->len,
                                     COL_ICON, icon, COL_TEXT, text->str,
                                     COL_SIZE, size, COL_DATE, date, -1);
  g_ptr_array_add (d->entries, entry);
  g_free (date);
  g_free (size);
  g_object_unref (icon);
  g_free (name);
  g_string_free (text, TRUE);
  g_free (parent);
}

/* The file of a row; NULL for the folders between them. */
static const McEntry *
entry_at (McSearchDialog *d, GtkTreeIter *iter)
{
  gint index = -1;

  gtk_tree_model_get (GTK_TREE_MODEL (d->store), iter, COL_INDEX, &index, -1);
  return index >= 0 && (guint) index < d->entries->len
             ? g_ptr_array_index (d->entries, index) : NULL;
}

static const McEntry *
chosen (McSearchDialog *d)
{
  GtkTreeIter iter;

  return gtk_tree_selection_get_selected (
             gtk_tree_view_get_selection (GTK_TREE_VIEW (d->view)), NULL, &iter)
             ? entry_at (d, &iter) : NULL;
}

static gboolean
can_select (GtkTreeSelection *selection, GtkTreeModel *model,
            GtkTreePath *path, gboolean selected, gpointer data)
{
  GtkTreeIter iter;

  return selected || (gtk_tree_model_get_iter (model, &iter, path) &&
                      entry_at (data, &iter) != NULL);
}

/* The cursor `by` files further on, the folders between them skipped. */
static void
move_cursor (McSearchDialog *d, gint by)
{
  GtkTreeSelection *selection =
      gtk_tree_view_get_selection (GTK_TREE_VIEW (d->view));
  GtkTreeModel     *model = GTK_TREE_MODEL (d->store);
  gint              n = gtk_tree_model_iter_n_children (model, NULL);
  gint              step = by < 0 ? -1 : 1, left = ABS (by), at = -1, row;
  GtkTreeIter       iter;
  GtkTreePath      *path;
  gint              last = -1;

  if (gtk_tree_selection_get_selected (selection, NULL, &iter))
    {
      path = gtk_tree_model_get_path (model, &iter);
      at = gtk_tree_path_get_indices (path)[0];
      gtk_tree_path_free (path);
    }
  else
    step = 1;
  for (row = at + step; row >= 0 && row < n && left > 0; row += step)
    if (gtk_tree_model_iter_nth_child (model, &iter, NULL, row) &&
        entry_at (d, &iter) != NULL)
      {
        last = row;
        left--;
      }
  if (last < 0)
    return;
  path = gtk_tree_path_new_from_indices (last, -1);
  gtk_tree_view_set_cursor (GTK_TREE_VIEW (d->view), path, NULL, FALSE);
  /* the first file: with its folder over it */
  if (last == 1)
    gtk_tree_view_scroll_to_point (GTK_TREE_VIEW (d->view), -1, 0);
  gtk_tree_path_free (path);
}

/* ---- searching ----------------------------------------------------------------- */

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
  gtk_widget_hide (d->stop);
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
      g_string_append_printf (text, _("%u found in %u %s"), d->entries->len,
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
  GPtrArray      *fresh, *lines;
  gchar          *where;
  gboolean        finished;
  guint           i;

  g_mutex_lock (&run->lock);
  fresh = run->fresh;
  lines = run->lines;
  run->fresh = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  run->lines = g_ptr_array_new_with_free_func (g_free);
  where = run->where;
  run->where = NULL;
  finished = run->finished;
  g_mutex_unlock (&run->lock);

  /* Until there is something else to show, what was there stays: typing
   * does not make the list flash. */
  if (d->stale && (fresh->len > 0 || finished))
    clear_rows (d);
  if (fresh->len > 0)
    {
      gchar   *colour = mark_colour (d);
      gboolean first = d->entries->len == 0;

      g_ptr_array_set_free_func (fresh, NULL);  /* the rows' from now on */
      for (i = 0; i < fresh->len; i++)
        add_row (d, g_ptr_array_index (fresh, i), g_ptr_array_index (lines, i),
                 colour);
      count_group (d);
      g_free (colour);
      if (first)
        move_cursor (d, 1);
    }
  g_ptr_array_unref (lines);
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
      gchar *text = g_strdup_printf (_("%u found — %s"),
                                     d->stale ? 0 : d->entries->len, shown);

      gtk_label_set_text (GTK_LABEL (d->status), text);
      g_free (text);
      g_free (shown);
      g_free (where);
    }
  return G_SOURCE_CONTINUE;
}

static gint64
since_of (gint choice)
{
  GDateTime *now = g_date_time_new_now_local ();
  GDateTime *day = g_date_time_new_local (g_date_time_get_year (now),
                                          choice == 4 ? 1 : g_date_time_get_month (now),
                                          choice == 4 ? 1 : g_date_time_get_day_of_month (now),
                                          0, 0, 0);
  GDateTime *from = g_date_time_add_days (day, choice == 2 ? -6
                                               : choice == 3 ? -29 : 0);
  gint64     since = choice > 0 ? g_date_time_to_unix (from) : 0;

  g_date_time_unref (from);
  g_date_time_unref (day);
  g_date_time_unref (now);
  return since;
}

static gboolean
in_files (McSearchDialog *d)
{
  return gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (d->by_text));
}

static McKind
kind_chosen (McSearchDialog *d)
{
  guint i;

  for (i = 0; i < G_N_ELEMENTS (d->kinds); i++)
    if (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (d->kinds[i])))
      return i;
  return MC_KIND_ANY;
}

static void
show_place (McSearchDialog *d)
{
  gchar *shown = mc_vfs_for_uri (d->folder)->display_name (d->folder);
  gchar *name = g_path_get_basename (shown);
  gchar *title = g_strdup_printf (_("Find Files — %s"), name);

  gtk_label_set_text (GTK_LABEL (d->place), shown);
  gtk_window_set_title (GTK_WINDOW (d->window), title);
  g_free (title);
  g_free (name);
  g_free (shown);
}

static void
start (McSearchDialog *d)
{
  static const guint64 least[] = { 0, 0, 1000000, 100000000, 1000000000 };
  const gchar *sought = gtk_entry_get_text (GTK_ENTRY (d->sought));
  gint         size = gtk_combo_box_get_active (GTK_COMBO_BOX (d->size));
  Run         *run;

  if (d->delay != 0)
    g_source_remove (d->delay);
  d->delay = 0;
  forget_run (d);
  if (d->next_folder != NULL)
    {
      g_free (d->folder);
      d->folder = g_steal_pointer (&d->next_folder);
      show_place (d);
    }
  run = g_new0 (Run, 1);
  run->refs = 2;                /* the window's and the worker's */
  run->folder = g_strdup (d->folder);
  run->names = g_strdup (in_files (d)
                             ? gtk_entry_get_text (GTK_ENTRY (d->names))
                             : sought);
  run->text = g_strdup (in_files (d) ? sought : "");
  run->match_case = gtk_toggle_button_get_active (
      GTK_TOGGLE_BUTTON (d->match_case));
  run->hidden = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (d->hidden));
  run->kind = kind_chosen (d);
  run->since = since_of (gtk_combo_box_get_active (GTK_COMBO_BOX (d->when)));
  run->min_size = size > 1 ? least[size] : 0;
  run->max_size = size == 1 ? 1000000 : 0;
  run->cancellable = g_cancellable_new ();
  run->fresh = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  run->lines = g_ptr_array_new_with_free_func (g_free);
  g_mutex_init (&run->lock);
  g_clear_pointer (&d->marked, g_regex_unref);
  d->marked = marked_of (run);
  d->run = run;
  d->stale = TRUE;
  gtk_stack_set_visible_child_name (GTK_STACK (d->stack), "found");
  gtk_widget_show (d->stop);
  gtk_label_set_text (GTK_LABEL (d->status), _("Searching…"));
  g_thread_unref (g_thread_new ("mc-search", run_thread, run));
  d->timer = g_timeout_add (60, on_tick, d);
}

/* Nothing asked: everything there is would be no answer. */
static gboolean
is_asked (McSearchDialog *d)
{
  const gchar *sought = gtk_entry_get_text (GTK_ENTRY (d->sought));

  /* one letter is in every file */
  return in_files (d) ? g_utf8_strlen (sought, -1) > 1
                      : *sought != '\0' || kind_chosen (d) != MC_KIND_ANY ||
             gtk_combo_box_get_active (GTK_COMBO_BOX (d->when)) > 0 ||
             gtk_combo_box_get_active (GTK_COMBO_BOX (d->size)) > 0;
}

static void
show_hint (McSearchDialog *d)
{
  forget_run (d);
  clear_rows (d);
  gtk_label_set_text (GTK_LABEL (d->hint),
                      in_files (d)
                          ? _("Type some words: the files they are written in "
                              "come here, each with its line.")
                          : _("Type a part of the name, or choose a kind: what "
                              "is found comes here as you type."));
  gtk_label_set_text (GTK_LABEL (d->status), "");
  gtk_stack_set_visible_child_name (GTK_STACK (d->stack), "hint");
}

static gboolean
on_delay (gpointer data)
{
  McSearchDialog *d = data;

  d->delay = 0;
  start (d);
  return G_SOURCE_REMOVE;
}

static void
ask_after (McSearchDialog *d, guint ms)
{
  if (d->quiet)
    return;
  if (d->delay != 0)
    g_source_remove (d->delay);
  d->delay = 0;
  if (is_asked (d))
    d->delay = g_timeout_add (ms, on_delay, d);
  else
    show_hint (d);
}

static void
on_typed (GtkEditable *editable, gpointer data)
{
  ask_after (data, in_files (data) ? WAIT_CONTENTS : WAIT_NAMES);
}

/* A filter narrows what is shown: the folder stays the one it was. */
static void
on_filter (GtkWidget *widget, gpointer data)
{
  McSearchDialog *d = data;

  /* of a group of buttons the one let go says it too */
  if (GTK_IS_RADIO_BUTTON (widget) &&
      !gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (widget)))
    return;
  if (!d->quiet && gtk_tree_model_iter_n_children (GTK_TREE_MODEL (d->store),
                                                   NULL) > 0)
    g_clear_pointer (&d->next_folder, g_free);
  ask_after (d, 1);
}

static void
show_mode (McSearchDialog *d)
{
  gboolean text = in_files (d);

  gtk_entry_set_placeholder_text (GTK_ENTRY (d->sought),
                                  text ? _("Words written in the files")
                                       : _("report, or *.pdf;*.odt"));
  gtk_widget_set_visible (d->names_row, text);
  gtk_widget_set_visible (d->match_case, text);
  /* A folder has no text. */
  gtk_widget_set_sensitive (d->kinds[MC_KIND_FOLDER], !text);
  if (text && kind_chosen (d) == MC_KIND_FOLDER)
    gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (d->kinds[MC_KIND_ANY]),
                                  TRUE);
}

static void
on_mode (GtkToggleButton *button, gpointer data)
{
  McSearchDialog *d = data;

  show_mode (d);
  ask_after (d, 1);
  if (!d->quiet)
    gtk_widget_grab_focus (d->sought);
}

static void
on_stop (GtkButton *button, gpointer data)
{
  McSearchDialog *d = data;

  /* Stopped, the worker says how far it got: on_tick() ends it. */
  if (d->run != NULL)
    g_cancellable_cancel (d->run->cancellable);
}

/* ---- what one does with a file found ------------------------------------------------ */

static void
go_to (McSearchDialog *d, const McEntry *entry)
{
  gchar *uri = g_strdup (entry->uri);

  gtk_widget_hide (d->window);
  d->actions.go (uri, d->data);
  g_free (uri);
}

static void
open_entry (McSearchDialog *d, const McEntry *entry)
{
  McEntry *copy = mc_entry_copy (entry);

  if (copy->is_dir)
    gtk_widget_hide (d->window);
  d->actions.open (copy, d->data);
  mc_entry_free (copy);
}

static void
on_go (GtkButton *button, gpointer data)
{
  const McEntry *entry = chosen (data);

  if (entry != NULL)
    go_to (data, entry);
}

static void
on_open (GtkButton *button, gpointer data)
{
  const McEntry *entry = chosen (data);

  if (entry != NULL)
    open_entry (data, entry);
}

static void
on_row_activated (GtkTreeView *view, GtkTreePath *path,
                  GtkTreeViewColumn *column, gpointer data)
{
  on_go (NULL, data);
}

static void
on_selection_changed (GtkTreeSelection *selection, gpointer data)
{
  McSearchDialog *d = data;
  const McEntry  *entry = chosen (d);

  gtk_widget_set_sensitive (d->go_button, entry != NULL);
  gtk_widget_set_sensitive (d->open_button, entry != NULL);
  if (gtk_widget_get_visible (d->window))
    mc_preview_show (d->preview, entry);
}

/* Out of sight nothing plays; the search goes on, and is there when the
 * window comes back. */
static void
on_hide (GtkWidget *window, gpointer data)
{
  mc_preview_show_now (((McSearchDialog *) data)->preview, NULL);
}

static void
on_show (GtkWidget *window, gpointer data)
{
  McSearchDialog *d = data;

  mc_preview_show (d->preview, chosen (d));
}

/* The keyboard may stay where one types: the arrows move in the list. */
static gboolean
on_key_press (GtkWidget *widget, GdkEventKey *event, gpointer data)
{
  McSearchDialog *d = data;
  GtkWidget      *focus = gtk_window_get_focus (GTK_WINDOW (d->window));
  gboolean        control = (event->state & GDK_CONTROL_MASK) != 0;
  gboolean        typing = focus == d->sought || focus == d->names;

  switch (event->keyval)
    {
    case GDK_KEY_Escape:
      gtk_widget_hide (d->window);
      return TRUE;
    case GDK_KEY_F3:
      on_open (NULL, d);
      return TRUE;
    case GDK_KEY_Up:
    case GDK_KEY_Down:
    case GDK_KEY_Page_Up:
    case GDK_KEY_Page_Down:
      if (!typing && focus != d->view)
        return FALSE;
      move_cursor (d, event->keyval == GDK_KEY_Up ? -1
                      : event->keyval == GDK_KEY_Down ? 1
                      : event->keyval == GDK_KEY_Page_Up ? -10 : 10);
      return TRUE;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
      if (!typing && focus != d->view)
        return FALSE;
      if (control)
        on_open (NULL, d);
      /* typed and not looked for yet: not the rows of before */
      else if (d->delay != 0 || d->stale || chosen (d) == NULL)
        {
          if (d->run == NULL || d->delay != 0)
            start (d);
        }
      else
        on_go (NULL, d);
      return TRUE;
    default:
      return FALSE;
    }
}

/* ---- the window ------------------------------------------------------------- */

static void
add_column (McSearchDialog *d, gint column, gint width, gfloat xalign)
{
  GtkTreeViewColumn *view_column = gtk_tree_view_column_new ();
  GtkCellRenderer   *renderer;

  if (column == COL_TEXT)
    {
      renderer = gtk_cell_renderer_pixbuf_new ();
      g_object_set (renderer, "xpad", 6, NULL);
      gtk_tree_view_column_pack_start (view_column, renderer, FALSE);
      gtk_tree_view_column_add_attribute (view_column, renderer, "gicon",
                                          COL_ICON);
    }
  renderer = gtk_cell_renderer_text_new ();
  g_object_set (renderer, "xalign", xalign, "ypad", 3, "ellipsize",
                PANGO_ELLIPSIZE_END, NULL);
  gtk_tree_view_column_pack_start (view_column, renderer, TRUE);
  gtk_tree_view_column_add_attribute (view_column, renderer,
                                      column == COL_DATE ? "text" : "markup",
                                      column);
  /* Fixed: thousands of rows are not measured one by one. */
  gtk_tree_view_column_set_sizing (view_column, GTK_TREE_VIEW_COLUMN_FIXED);
  gtk_tree_view_column_set_fixed_width (view_column, width);
  gtk_tree_view_column_set_expand (view_column, column == COL_TEXT);
  gtk_tree_view_append_column (GTK_TREE_VIEW (d->view), view_column);
}

static void
add_class (GtkWidget *widget, const gchar *name)
{
  gtk_style_context_add_class (gtk_widget_get_style_context (widget), name);
}

static GtkWidget *
choice (GtkWidget *box, GtkWidget *group, const gchar *label)
{
  GtkWidget *button = group == NULL
      ? gtk_radio_button_new_with_mnemonic (NULL, label)
      : gtk_radio_button_new_with_mnemonic_from_widget (
            GTK_RADIO_BUTTON (group), label);

  gtk_toggle_button_set_mode (GTK_TOGGLE_BUTTON (button), FALSE);
  gtk_box_pack_start (GTK_BOX (box), button, FALSE, FALSE, 0);
  return button;
}

static GtkWidget *
menu_of (const gchar *const *labels, gsize n, const gchar *name)
{
  GtkWidget *combo = gtk_combo_box_text_new ();
  gsize      i;

  for (i = 0; i < n; i++)
    gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (combo), _(labels[i]));
  gtk_combo_box_set_active (GTK_COMBO_BOX (combo), 0);
  gtk_widget_set_name (combo, name);
  return combo;
}

static GtkWidget *
build_head (McSearchDialog *d)
{
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *modes = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *label;

  add_class (head, "mc-find-head");
  d->place = gtk_label_new ("");
  gtk_label_set_xalign (GTK_LABEL (d->place), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (d->place), PANGO_ELLIPSIZE_MIDDLE);
  add_class (d->place, "mc-sheet-detail");
  gtk_box_pack_start (GTK_BOX (head), d->place, FALSE, FALSE, 0);

  d->sought = gtk_entry_new ();
  gtk_widget_set_name (d->sought, "find-sought");
  gtk_entry_set_icon_from_icon_name (GTK_ENTRY (d->sought),
                                     GTK_ENTRY_ICON_PRIMARY,
                                     "edit-find-symbolic");
  gtk_entry_set_icon_activatable (GTK_ENTRY (d->sought),
                                  GTK_ENTRY_ICON_PRIMARY, FALSE);
  gtk_box_pack_start (GTK_BOX (row), d->sought, TRUE, TRUE, 0);
  add_class (modes, GTK_STYLE_CLASS_LINKED);
  add_class (modes, "mc-choice");
  d->by_name = choice (modes, NULL, _("In the _Names"));
  d->by_text = choice (modes, d->by_name, _("In the _Files"));
  gtk_widget_set_name (d->by_text, "find-by-text");
  gtk_box_pack_start (GTK_BOX (row), modes, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (head), row, FALSE, FALSE, 0);

  d->names_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  label = gtk_label_new (_("Only in the files named:"));
  add_class (label, "mc-sheet-label");
  d->names = gtk_entry_new ();
  gtk_widget_set_name (d->names, "find-names");
  gtk_entry_set_placeholder_text (GTK_ENTRY (d->names), _("any; or *.txt;*.md"));
  gtk_box_pack_start (GTK_BOX (d->names_row), label, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (d->names_row), d->names, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (head), d->names_row, FALSE, FALSE, 0);
  return head;
}

static GtkWidget *
build_filters (McSearchDialog *d)
{
  static const gchar *const kinds[] = {
    N_("All"), N_("Folders"), N_("Documents"), N_("Images"), N_("Music"),
    N_("Videos"), N_("Archives")
  };
  static const gchar *const when[] = {
    N_("Any date"), N_("Today"), N_("Last 7 days"), N_("Last 30 days"),
    N_("This year")
  };
  static const gchar *const size[] = {
    N_("Any size"), N_("Up to 1 MB"), N_("Over 1 MB"), N_("Over 100 MB"),
    N_("Over 1 GB")
  };
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 5);
  guint      i;

  add_class (bar, "mc-chips");
  add_class (bar, "mc-find-filters");
  for (i = 0; i < G_N_ELEMENTS (kinds); i++)
    {
      d->kinds[i] = choice (bar, i > 0 ? d->kinds[0] : NULL, _(kinds[i]));
      g_signal_connect (d->kinds[i], "toggled", G_CALLBACK (on_filter), d);
    }
  d->size = menu_of (size, G_N_ELEMENTS (size), "find-size");
  d->when = menu_of (when, G_N_ELEMENTS (when), "find-when");
  d->hidden = gtk_toggle_button_new_with_label (_("Hidden too"));
  gtk_widget_set_tooltip_text (d->hidden, _("Hidden files and folders too"));
  d->match_case = gtk_toggle_button_new_with_label ("Aa");
  gtk_widget_set_tooltip_text (d->match_case, _("Match case in the text"));
  gtk_box_pack_end (GTK_BOX (bar), d->hidden, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (bar), d->match_case, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (bar), d->size, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (bar), d->when, FALSE, FALSE, 0);
  g_signal_connect (d->size, "changed", G_CALLBACK (on_filter), d);
  g_signal_connect (d->when, "changed", G_CALLBACK (on_filter), d);
  g_signal_connect (d->hidden, "toggled", G_CALLBACK (on_filter), d);
  g_signal_connect (d->match_case, "toggled", G_CALLBACK (on_filter), d);
  return bar;
}

static GtkWidget *
build_found (McSearchDialog *d)
{
  GtkWidget *split = gtk_paned_new (GTK_ORIENTATION_HORIZONTAL);
  GtkWidget *scroller = gtk_scrolled_window_new (NULL, NULL);
  GtkWidget *frame = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  d->store = gtk_list_store_new (N_COLS, G_TYPE_INT, G_TYPE_ICON,
                                 G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
  d->view = gtk_tree_view_new_with_model (GTK_TREE_MODEL (d->store));
  gtk_widget_set_name (d->view, "find-list");
  gtk_tree_view_set_headers_visible (GTK_TREE_VIEW (d->view), FALSE);
  gtk_tree_view_set_enable_search (GTK_TREE_VIEW (d->view), FALSE);
  add_column (d, COL_TEXT, 300, 0.0);
  add_column (d, COL_SIZE, 84, 1.0);
  add_column (d, COL_DATE, 136, 0.0);
  gtk_tree_selection_set_select_function (
      gtk_tree_view_get_selection (GTK_TREE_VIEW (d->view)), can_select, d,
      NULL);
  add_class (scroller, "mc-panel");
  add_class (scroller, "mc-active");
  gtk_container_add (GTK_CONTAINER (scroller), d->view);
  d->preview = mc_preview_new ();
  add_class (frame, "mc-preview-frame");
  gtk_box_pack_start (GTK_BOX (frame), mc_preview_get_widget (d->preview),
                      TRUE, TRUE, 0);
  gtk_widget_set_size_request (scroller, 320, 200);
  gtk_widget_set_size_request (frame, 200, 200);
  gtk_paned_pack1 (GTK_PANED (split), scroller, TRUE, FALSE);
  gtk_paned_pack2 (GTK_PANED (split), frame, FALSE, FALSE);
  gtk_paned_set_position (GTK_PANED (split), 620);
  return split;
}

static GtkWidget *
build_hint (McSearchDialog *d)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *lens = gtk_image_new_from_icon_name ("edit-find-symbolic",
                                                  GTK_ICON_SIZE_DIALOG);

  gtk_image_set_pixel_size (GTK_IMAGE (lens), 64);
  add_class (box, "mc-find-hint");
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  d->hint = gtk_label_new ("");
  gtk_label_set_line_wrap (GTK_LABEL (d->hint), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (d->hint), 48);
  gtk_label_set_justify (GTK_LABEL (d->hint), GTK_JUSTIFY_CENTER);
  gtk_box_pack_start (GTK_BOX (box), lens, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), d->hint, FALSE, FALSE, 0);
  return box;
}

static GtkWidget *
build_foot (McSearchDialog *d)
{
  GtkWidget *foot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);

  add_class (foot, "mc-status");
  add_class (foot, "mc-find-foot");
  d->status = gtk_label_new ("");
  gtk_label_set_xalign (GTK_LABEL (d->status), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (d->status), PANGO_ELLIPSIZE_MIDDLE);
  d->stop = gtk_button_new_with_mnemonic (_("_Stop"));
  d->go_button = gtk_button_new_with_mnemonic (_("Show in the _Panel"));
  gtk_widget_set_tooltip_text (d->go_button, _("Enter"));
  d->open_button = gtk_button_new_with_mnemonic (_("_Open"));
  gtk_widget_set_tooltip_text (d->open_button, _("F3, or Ctrl+Enter"));
  gtk_widget_set_sensitive (d->go_button, FALSE);
  gtk_widget_set_sensitive (d->open_button, FALSE);
  gtk_box_pack_start (GTK_BOX (foot), d->status, TRUE, TRUE, 0);
  gtk_box_pack_end (GTK_BOX (foot), d->open_button, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (foot), d->go_button, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (foot), d->stop, FALSE, FALSE, 0);
  g_signal_connect (d->stop, "clicked", G_CALLBACK (on_stop), d);
  g_signal_connect (d->go_button, "clicked", G_CALLBACK (on_go), d);
  g_signal_connect (d->open_button, "clicked", G_CALLBACK (on_open), d);
  return foot;
}

McSearchDialog *
mc_search_dialog_new (GtkWindow *parent, const McSearchActions *actions,
                      gpointer data)
{
  McSearchDialog *d = g_new0 (McSearchDialog, 1);
  GtkWidget      *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  d->actions = *actions;
  d->data = data;
  d->quiet = TRUE;
  d->entries = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  d->window = g_object_ref_sink (gtk_window_new (GTK_WINDOW_TOPLEVEL));
  gtk_widget_set_name (d->window, "find-window");
  gtk_window_set_title (GTK_WINDOW (d->window), _("Find Files"));
  gtk_window_set_transient_for (GTK_WINDOW (d->window), parent);
  gtk_window_set_position (GTK_WINDOW (d->window),
                           GTK_WIN_POS_CENTER_ON_PARENT);
  gtk_window_set_default_size (GTK_WINDOW (d->window), 980, 620);
  gtk_container_add (GTK_CONTAINER (d->window), box);

  gtk_box_pack_start (GTK_BOX (box), build_head (d), FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), build_filters (d), FALSE, FALSE, 0);
  d->stack = gtk_stack_new ();
  gtk_widget_set_name (d->stack, "find-stack");
  gtk_stack_add_named (GTK_STACK (d->stack), build_hint (d), "hint");
  gtk_stack_add_named (GTK_STACK (d->stack), build_found (d), "found");
  gtk_box_pack_start (GTK_BOX (box), d->stack, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), build_foot (d), FALSE, FALSE, 0);

  g_signal_connect (d->sought, "changed", G_CALLBACK (on_typed), d);
  g_signal_connect (d->names, "changed", G_CALLBACK (on_typed), d);
  g_signal_connect (d->by_text, "toggled", G_CALLBACK (on_mode), d);
  g_signal_connect (d->view, "row-activated", G_CALLBACK (on_row_activated),
                    d);
  g_signal_connect (gtk_tree_view_get_selection (GTK_TREE_VIEW (d->view)),
                    "changed", G_CALLBACK (on_selection_changed), d);
  g_signal_connect (d->window, "key-press-event", G_CALLBACK (on_key_press),
                    d);
  g_signal_connect (d->window, "hide", G_CALLBACK (on_hide), d);
  g_signal_connect (d->window, "show", G_CALLBACK (on_show), d);
  g_signal_connect (d->window, "delete-event",
                    G_CALLBACK (gtk_widget_hide_on_delete), NULL);
  gtk_widget_show_all (box);
  show_mode (d);
  show_hint (d);
  d->quiet = FALSE;
  return d;
}

void
mc_search_dialog_free (McSearchDialog *d)
{
  if (d == NULL)
    return;
  g_signal_handlers_disconnect_by_data (
      gtk_tree_view_get_selection (GTK_TREE_VIEW (d->view)), d);
  g_signal_handlers_disconnect_by_data (d->window, d);
  if (d->delay != 0)
    g_source_remove (d->delay);
  forget_run (d);
  gtk_widget_destroy (mc_preview_get_widget (d->preview));
  mc_preview_free (d->preview);
  gtk_widget_destroy (d->window);
  g_object_unref (d->window);
  g_object_unref (d->store);
  g_ptr_array_unref (d->entries);
  g_clear_pointer (&d->marked, g_regex_unref);
  g_free (d->group);
  g_free (d->next_folder);
  g_free (d->folder);
  g_free (d);
}

static gboolean
is_inside (const gchar *uri, const gchar *folder)
{
  GFile   *file = g_file_new_for_uri (uri);
  GFile   *root = g_file_new_for_uri (folder);
  gboolean is = g_file_equal (file, root) || g_file_has_prefix (file, root);

  g_object_unref (root);
  g_object_unref (file);
  return is;
}

void
mc_search_dialog_show (McSearchDialog *d, const gchar *folder_uri,
                       gboolean hidden)
{
  gboolean first = d->folder == NULL;
  gboolean found = d->entries->len > 0 || d->run != NULL;

  g_clear_pointer (&d->next_folder, g_free);
  if (first)                    /* as the panels are */
    {
      d->quiet = TRUE;
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (d->hidden), hidden);
      d->quiet = FALSE;
    }
  /* Back from a file found: the others are still there, to go to the next.
   * What is typed from now on is looked for where one is. */
  if (found && is_inside (folder_uri, d->folder))
    d->next_folder = g_strcmp0 (d->folder, folder_uri) != 0
                         ? g_strdup (folder_uri) : NULL;
  else
    {
      g_free (d->folder);
      d->folder = g_strdup (folder_uri);
      show_place (d);
      ask_after (d, 1);
    }
  gtk_window_present (GTK_WINDOW (d->window));
  gtk_widget_grab_focus (d->sought);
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
  gboolean in_text = *text != '\0';

  d->quiet = TRUE;
  gtk_toggle_button_set_active (
      GTK_TOGGLE_BUTTON (in_text ? d->by_text : d->by_name), TRUE);
  gtk_entry_set_text (GTK_ENTRY (d->sought), in_text ? text : names);
  gtk_entry_set_text (GTK_ENTRY (d->names), in_text ? names : "");
  d->quiet = FALSE;
  start (d);
}

gboolean
mc_search_dialog_is_running (McSearchDialog *d)
{
  return d->run != NULL || d->delay != 0;
}

guint
mc_search_dialog_n_found (McSearchDialog *d)
{
  return d->entries->len;
}

void
mc_search_dialog_choose (McSearchDialog *d, guint row)
{
  if (row < d->entries->len)
    go_to (d, g_ptr_array_index (d->entries, row));
}
