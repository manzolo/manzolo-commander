/* compress-core.h - making a zip or a tar.gz of files and folders, with
 * libarchive. No GTK here: the tests use it on its own. */
#ifndef MC_COMPRESS_CORE_H
#define MC_COMPRESS_CORE_H

#include <gio/gio.h>

typedef enum {
  COMPRESS_ZIP,
  COMPRESS_TAR_GZ,
} CompressFormat;

/* ".zip" or ".tar.gz". */
const gchar *compress_extension (CompressFormat format);

/* A name for the archive of `names` (in `dir`) that is not taken yet:
 * the item's own name for one item (a file without its extension), the
 * folder's name for several; then " (2)", " (3)"... if needed. Free with
 * g_free(). */
gchar *compress_suggest_name (const gchar *dir, const gchar *const *names,
                              CompressFormat format);

/* Called now and then from the thread that compresses. */
typedef void (*CompressProgress) (guint64 done, guint64 total,
                                  gpointer user_data);

/* Puts `names` (files and folders in `dir`, folders with all they hold)
 * into a new archive at `archive_path`. Links are stored as links, never
 * followed, even if a file is swapped for one meanwhile. A file that
 * changes size while it is read stops the work with an error, rather than
 * a damaged archive. The archive is written aside and appears only when
 * complete; if a file of that name is there by then, nothing is replaced:
 * G_IO_ERROR_EXISTS. Cancelled or failed, nothing is left behind. */
gboolean compress_run (const gchar *archive_path, CompressFormat format,
                       const gchar *dir, const gchar *const *names,
                       CompressProgress progress, gpointer user_data,
                       GCancellable *cancellable, GError **error);

/* For the tests: the function that makes the hard link (linkat()). One
 * that fails with EPERM is a disk without hard links, as FAT. */
extern gint (*compress_link_at) (gint olddirfd, const char *oldpath,
                                 gint newdirfd, const char *newpath,
                                 gint flags);
/* For the tests: called with a file's path after it was looked at and
 * before it is opened, the moment a swap would go unseen. NULL: nothing. */
extern void (*compress_before_open) (const gchar *path);

#endif
