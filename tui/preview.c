/* preview.c - see preview.h. */
#include "preview.h"
#include "viewer.h"

#include <string.h>

/* The cursor rests this long before a file is opened: going down a list
 * with the key held opens none. */
#define REST_US (120 * 1000)
/* A disk that does not answer keeps its thread: not more than these. */
#define THREADS_MAX 4

struct _TuiPreviewJob {
  gint           refs;
  gint           done;
  McEntry       *entry;
  gboolean       show_hidden;
  GCancellable  *cancellable;
  /* What came of it: written by the thread, read after `done`. */
  TuiPreviewKind kind;
  GPtrArray     *lines;
  gboolean       cut;
  gchar         *error;
};

static gint threads;

static void
job_unref (TuiPreviewJob *job)
{
  if (!g_atomic_int_dec_and_test (&job->refs))
    return;
  mc_entry_free (job->entry);
  g_object_unref (job->cancellable);
  g_clear_pointer (&job->lines, g_ptr_array_unref);
  g_free (job->error);
  g_free (job);
}

static gint
by_name (gconstpointer a, gconstpointer b)
{
  return mc_entry_compare (*(McEntry *const *) a, *(McEntry *const *) b,
                           MC_SORT_NAME, FALSE);
}

static void
read_folder (TuiPreviewJob *job, GError **error)
{
  GPtrArray *entries = mc_vfs_for_uri (job->entry->uri)->list (
      job->entry->uri, job->cancellable, error);
  guint      i;

  if (entries == NULL)
    return;
  g_ptr_array_sort (entries, by_name);
  job->kind = TUI_PREVIEW_FOLDER;
  job->lines = g_ptr_array_new_with_free_func (g_free);
  for (i = 0; i < entries->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (entries, i);
      gchar         *name;

      if (entry->is_hidden && !job->show_hidden)
        continue;
      if (job->lines->len == TUI_PREVIEW_NAMES)
        {
          job->cut = TRUE;
          break;
        }
      name = g_filename_display_name (entry->name);
      g_ptr_array_add (job->lines, entry->is_dir
                                       ? g_strconcat (name, "/", NULL)
                                       : g_strdup (name));
      g_free (name);
    }
  g_ptr_array_unref (entries);
}

/* Only a plain file is opened: a pipe or a device would wait for ever, or
 * do something. */
static gboolean
is_plain (TuiPreviewJob *job, GError **error)
{
  GFile     *file;
  GFileInfo *info;
  gboolean   plain;

  if (!g_str_has_prefix (job->entry->uri, "file://"))
    return TRUE;
  file = g_file_new_for_uri (job->entry->uri);
  info = g_file_query_info (file, G_FILE_ATTRIBUTE_STANDARD_TYPE,
                            G_FILE_QUERY_INFO_NONE, job->cancellable, error);
  g_object_unref (file);
  if (info == NULL)
    return FALSE;
  plain = g_file_info_get_file_type (info) == G_FILE_TYPE_REGULAR;
  if (!plain)
    job->kind = TUI_PREVIEW_SPECIAL;
  g_object_unref (info);
  return plain;
}

static gpointer
work (gpointer data)
{
  TuiPreviewJob *job = data;
  GError        *error = NULL;

  if (job->entry->is_dir)
    read_folder (job, &error);
  else if (is_plain (job, &error))
    {
      TuiDocument *document = tui_document_read (
          job->entry, TUI_PREVIEW_LIMIT, job->cancellable, &error);

      if (document != NULL)
        {
          job->kind = document->binary ? TUI_PREVIEW_FACTS : TUI_PREVIEW_TEXT;
          job->cut = document->cut;
          if (!document->binary)
            job->lines = g_ptr_array_ref (document->lines);
          tui_document_free (document);
        }
    }
  if (error != NULL)
    {
      job->kind = TUI_PREVIEW_ERROR;
      job->error = g_strdup (error->message);
      g_error_free (error);
    }
  g_atomic_int_set (&job->done, 1);
  job_unref (job);
  g_atomic_int_add (&threads, -1);
  return NULL;
}

/* Lets go of what is shown and of what is being read. */
static void
clear (TuiPreview *preview)
{
  if (preview->job != NULL)
    {
      g_cancellable_cancel (preview->job->cancellable);
      job_unref (preview->job);
      preview->job = NULL;
    }
  g_clear_pointer (&preview->entry, mc_entry_free);
  g_clear_pointer (&preview->lines, g_ptr_array_unref);
  g_clear_pointer (&preview->error, g_free);
  preview->cut = FALSE;
  preview->top = 0;
  preview->kind = TUI_PREVIEW_NOTHING;
}

TuiPreview *
tui_preview_new (void)
{
  return g_new0 (TuiPreview, 1);
}

void
tui_preview_free (TuiPreview *preview)
{
  if (preview == NULL)
    return;
  clear (preview);
  g_free (preview);
}

void
tui_preview_aim (TuiPreview *preview, const McEntry *entry,
                 gboolean show_hidden)
{
  const McEntry *now = preview->entry;

  if (entry == NULL && now == NULL)
    return;
  if (entry != NULL && now != NULL && strcmp (entry->uri, now->uri) == 0 &&
      entry->size == now->size && entry->mtime == now->mtime &&
      show_hidden == preview->show_hidden)
    return;
  clear (preview);
  preview->show_hidden = show_hidden;
  if (entry == NULL)
    return;
  preview->entry = mc_entry_copy (entry);
  preview->since = g_get_monotonic_time ();
  /* A server is not kept busy, nor waited for, for a glance. */
  preview->kind = g_str_has_prefix (entry->uri, "sftp://")
                      ? TUI_PREVIEW_REMOTE : TUI_PREVIEW_LOADING;
}

gboolean
tui_preview_tick (TuiPreview *preview)
{
  TuiPreviewJob *job = preview->job;

  if (preview->kind != TUI_PREVIEW_LOADING)
    return FALSE;
  if (job == NULL)
    {
      if (g_get_monotonic_time () - preview->since < REST_US ||
          g_atomic_int_get (&threads) >= THREADS_MAX)
        return TRUE;
      job = g_new0 (TuiPreviewJob, 1);
      job->refs = 2;
      job->entry = mc_entry_copy (preview->entry);
      job->show_hidden = preview->show_hidden;
      job->cancellable = g_cancellable_new ();
      preview->job = job;
      g_atomic_int_inc (&threads);
      g_thread_unref (g_thread_new ("preview", work, job));
      return TRUE;
    }
  if (!g_atomic_int_get (&job->done))
    return TRUE;
  preview->kind = job->kind;
  preview->lines = g_steal_pointer (&job->lines);
  preview->error = g_steal_pointer (&job->error);
  preview->cut = job->cut;
  job_unref (job);
  preview->job = NULL;
  return FALSE;
}

void
tui_preview_move (TuiPreview *preview, gint lines, gint rows)
{
  gint count = preview->lines != NULL ? (gint) preview->lines->len : 0;

  preview->top = CLAMP (preview->top + lines, 0, MAX (0, count - rows));
}
