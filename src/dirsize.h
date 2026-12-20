/* dirsize.h - how much a folder holds, everything inside it counted. */
#ifndef MANZOLO_COMMANDER_DIRSIZE_H
#define MANZOLO_COMMANDER_DIRSIZE_H

#include <gio/gio.h>

typedef struct {
  guint64 bytes;       /* the sizes of the files, links included as links */
  guint   files;       /* everything that is not a folder */
  guint   dirs;        /* the folders inside, the one counted excluded */
  guint   unreadable;  /* folders inside that could not be listed: their
                        * contents are missing from the count */
} McDirSize;

/* Walks the folder at `uri` through its provider, without following links,
 * so that a link to a folder counts as a link and a loop cannot run
 * forever. Folders inside that cannot be listed are counted in
 * `unreadable` and skipped. FALSE, with `error` set, if the folder itself
 * cannot be listed or the walk was cancelled. May run in a worker thread. */
gboolean mc_dir_size (const gchar *uri, McDirSize *size,
                      GCancellable *cancellable, GError **error);

/* Runs mc_dir_size() in a worker thread. */
void     mc_dir_size_async  (const gchar *uri, GCancellable *cancellable,
                             GAsyncReadyCallback callback,
                             gpointer user_data);
gboolean mc_dir_size_finish (GAsyncResult *result, McDirSize *size,
                             GError **error);

/* "1.4 MB — 12 files, 3 folders", with "(2 folders could not be read)"
 * when some were not counted. */
gchar *mc_dir_size_describe (const McDirSize *size);

#endif
