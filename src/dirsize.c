/* dirsize.c - how much a folder holds. See dirsize.h. */
#include "dirsize.h"
#include "vfs.h"
#include "i18n.h"

static gboolean
walk (const gchar *uri, McDirSize *size, GCancellable *cancellable,
      GError **error)
{
  GPtrArray *entries = mc_vfs_for_uri (uri)->list (uri, cancellable, error);
  guint      i;

  if (entries == NULL)
    return FALSE;
  for (i = 0; i < entries->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (entries, i);

      if (g_cancellable_set_error_if_cancelled (cancellable, error))
        {
          g_ptr_array_unref (entries);
          return FALSE;
        }
      if (entry->is_dir && !entry->is_symlink)
        {
          GError *inner = NULL;

          size->dirs++;
          if (!walk (entry->uri, size, cancellable, &inner))
            {
              if (g_error_matches (inner, G_IO_ERROR, G_IO_ERROR_CANCELLED))
                {
                  g_propagate_error (error, inner);
                  g_ptr_array_unref (entries);
                  return FALSE;
                }
              size->unreadable++;
              g_error_free (inner);
            }
        }
      else
        {
          size->files++;
          size->bytes += entry->size;
        }
    }
  g_ptr_array_unref (entries);
  return TRUE;
}

gboolean
mc_dir_size (const gchar *uri, McDirSize *size, GCancellable *cancellable,
             GError **error)
{
  McDirSize counted = { 0 };

  if (!walk (uri, &counted, cancellable, error))
    return FALSE;
  *size = counted;
  return TRUE;
}

static void
run_in_thread (GTask *task, gpointer source, gpointer task_data,
               GCancellable *cancellable)
{
  McDirSize *size = g_new0 (McDirSize, 1);
  GError    *error = NULL;

  if (mc_dir_size (task_data, size, cancellable, &error))
    g_task_return_pointer (task, size, g_free);
  else
    {
      g_free (size);
      g_task_return_error (task, error);
    }
}

void
mc_dir_size_async (const gchar *uri, GCancellable *cancellable,
                   GAsyncReadyCallback callback, gpointer user_data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, user_data);

  g_task_set_task_data (task, g_strdup (uri), g_free);
  g_task_run_in_thread (task, run_in_thread);
  g_object_unref (task);
}

gboolean
mc_dir_size_finish (GAsyncResult *result, McDirSize *size, GError **error)
{
  McDirSize *counted = g_task_propagate_pointer (G_TASK (result), error);

  if (counted == NULL)
    return FALSE;
  *size = *counted;
  g_free (counted);
  return TRUE;
}

gchar *
mc_dir_size_describe (const McDirSize *size)
{
  GString *text = g_string_new (NULL);
  gchar   *bytes = g_format_size (size->bytes);

  g_string_append_printf (text, "%s — ", bytes);
  g_string_append_printf (text, size->files == 1 ? _("%u file") : _("%u files"),
                          size->files);
  g_string_append_printf (text, size->dirs == 1 ? _(", %u folder")
                                                : _(", %u folders"),
                          size->dirs);
  if (size->unreadable > 0)
    g_string_append_printf (text,
                            size->unreadable == 1
                                ? _(" (%u folder could not be read)")
                                : _(" (%u folders could not be read)"),
                            size->unreadable);
  g_free (bytes);
  return g_string_free (text, FALSE);
}
