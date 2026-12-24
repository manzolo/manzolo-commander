/* compress-job.h - what compress-core.c gives to the part that reads the
 * files, which each system has its own of: compress-unix.c and
 * compress-windows.c, where compress_run() is. */
#ifndef MC_COMPRESS_JOB_H
#define MC_COMPRESS_JOB_H

#include "compress-core.h"

#include <archive.h>
#include <archive_entry.h>

#define CHUNK (256 * 1024)

typedef struct {
  struct archive   *out;
  struct archive   *disk;       /* Unix only */
  CompressProgress  progress;
  gpointer          user_data;
  GCancellable     *cancellable;
  guint64           done, total;
  guchar           *buffer;
} Job;

gboolean compress_failed_errno (GError **error, gint saved, const gchar *what);
/* The file is not as it was when the work began. */
gboolean compress_changed (GError **error, const gchar *what);
gboolean compress_archive_failed (struct archive *a, const gchar *what,
                                  GError **error);

/* For g_ptr_array_sort(), of strings. */
gint compress_compare_names (gconstpointer a, gconstpointer b);

/* What is in the file `fd`, exactly `size` bytes, into the archive. */
gboolean compress_copy_data (Job *job, gint fd, guint64 size,
                             const gchar *inside, GError **error);

/* What makes the archive, set as the options say. */
struct archive *compress_new_writer (const CompressOptions *options,
                                     GError **error);

#endif
