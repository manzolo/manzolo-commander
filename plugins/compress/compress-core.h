/* compress-core.h - making an archive of files and folders, with
 * libarchive. No GTK here: the tests use it on its own. */
#ifndef MC_COMPRESS_CORE_H
#define MC_COMPRESS_CORE_H

#include <gio/gio.h>

typedef enum {
  COMPRESS_ZIP,
  COMPRESS_7Z,
  COMPRESS_TAR_ZST,
  COMPRESS_TAR_XZ,
  COMPRESS_TAR_GZ,
  COMPRESS_TAR_BZ2,
  COMPRESS_N_FORMATS
} CompressFormat;

typedef enum {
  COMPRESS_FAST,
  COMPRESS_NORMAL,
  COMPRESS_BEST
} CompressLevel;

typedef struct {
  CompressFormat format;
  CompressLevel  level;
  const gchar   *password;      /* NULL: none */
} CompressOptions;

/* ".zip", ".tar.gz"... */
const gchar *compress_extension (CompressFormat format);

/* Whether this format can have a password: a zip always, a 7z only where
 * the program 7z is installed, a tar never. */
gboolean compress_can_lock (CompressFormat format);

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
 * a damaged archive. (A 7z is made by the program 7z, where there is one:
 * it stores links as links too, but does not look out for the swaps.) With a
 * password, only the contents of a zip are encrypted (AES-256), and also the
 * names of a 7z. The archive is written aside and appears only when
 * complete; if a file of that name is there by then, nothing is replaced:
 * G_IO_ERROR_EXISTS. Cancelled or failed, nothing is left behind. */
gboolean compress_run (const gchar *archive_path, const CompressOptions *options,
                       const gchar *dir, const gchar *const *names,
                       CompressProgress progress, gpointer user_data,
                       GCancellable *cancellable, GError **error);

#ifdef G_OS_UNIX
/* For the tests: the function that makes the hard link (linkat()). One
 * that fails with EPERM is a disk without hard links, as FAT. */
extern gint (*compress_link_at) (gint olddirfd, const char *oldpath,
                                 gint newdirfd, const char *newpath,
                                 gint flags);
/* For the tests: called with a file's path after it was looked at and
 * before it is opened, the moment a swap would go unseen. NULL: nothing. */
extern void (*compress_before_open) (const gchar *path);
#endif

#endif
