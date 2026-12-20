/* checksums.c - checksums of a file. See checksums.h. */
#include "checksums.h"

#include <string.h>

#include "vfs.h"

#define CHUNK (1024 * 1024)

const gchar *const mc_checksum_names[MC_N_CHECKSUMS] = {
  "MD5", "SHA-1", "SHA-256", "SHA-512"
};

static const GChecksumType types[MC_N_CHECKSUMS] = {
  G_CHECKSUM_MD5, G_CHECKSUM_SHA1, G_CHECKSUM_SHA256, G_CHECKSUM_SHA512
};

gchar **
mc_checksums_compute (GInputStream *in, guint64 total, gint *permille,
                      GCancellable *cancellable, GError **error)
{
  GChecksum *sums[MC_N_CHECKSUMS];
  guchar    *chunk = g_malloc (CHUNK);
  guint64    done = 0;
  gchar    **values = NULL;
  gint       i;

  for (i = 0; i < MC_N_CHECKSUMS; i++)
    sums[i] = g_checksum_new (types[i]);
  for (;;)
    {
      gssize n;

      /* Not every stream looks at the cancellable itself. */
      if (g_cancellable_set_error_if_cancelled (cancellable, error))
        goto out;
      n = g_input_stream_read (in, chunk, CHUNK, cancellable, error);
      if (n < 0)
        goto out;
      if (n == 0)
        break;
      for (i = 0; i < MC_N_CHECKSUMS; i++)
        g_checksum_update (sums[i], chunk, n);
      done += (guint64) n;
      if (permille != NULL && total > 0)
        g_atomic_int_set (permille,
                          (gint) MIN (1000, done * 1000 / total));
    }
  values = g_new0 (gchar *, MC_N_CHECKSUMS + 1);
  for (i = 0; i < MC_N_CHECKSUMS; i++)
    values[i] = g_strdup (g_checksum_get_string (sums[i]));
  if (permille != NULL)
    g_atomic_int_set (permille, 1000);
out:
  for (i = 0; i < MC_N_CHECKSUMS; i++)
    g_checksum_free (sums[i]);
  g_free (chunk);
  return values;
}

typedef struct {
  gchar   *uri;
  guint64  total;
  gint    *permille;
} Job;

static void
job_free (gpointer data)
{
  Job *job = data;

  g_free (job->uri);
  g_free (job);
}

static void
run_in_thread (GTask *task, gpointer source, gpointer task_data,
               GCancellable *cancellable)
{
  Job          *job = task_data;
  GError       *error = NULL;
  GInputStream *in = mc_vfs_for_uri (job->uri)->open_read (job->uri,
                                                           cancellable,
                                                           &error);
  gchar       **values;

  if (in == NULL)
    {
      g_task_return_error (task, error);
      return;
    }
  values = mc_checksums_compute (in, job->total, job->permille, cancellable,
                                 &error);
  g_object_unref (in);
  if (values != NULL)
    g_task_return_pointer (task, values, (GDestroyNotify) g_strfreev);
  else
    g_task_return_error (task, error);
}

void
mc_checksums_async (const gchar *uri, guint64 total, gint *permille,
                    GCancellable *cancellable, GAsyncReadyCallback callback,
                    gpointer user_data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, user_data);
  Job   *job = g_new0 (Job, 1);

  job->uri = g_strdup (uri);
  job->total = total;
  job->permille = permille;
  g_task_set_task_data (task, job, job_free);
  g_task_run_in_thread (task, run_in_thread);
  g_object_unref (task);
}

gchar **
mc_checksums_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

gint
mc_checksum_match (const gchar *pasted, gchar *const *values)
{
  gchar  *text, *word;
  gchar **words;
  gint    i, found = -1;

  if (pasted == NULL || values == NULL)
    return -1;
  text = g_ascii_strdown (pasted, -1);
  words = g_strsplit_set (g_strstrip (text), " \t*", 2);
  word = words[0] != NULL ? words[0] : "";
  for (i = 0; values[i] != NULL && found < 0; i++)
    if (*word != '\0' && g_str_equal (word, values[i]))
      found = i;
  g_strfreev (words);
  g_free (text);
  return found;
}
