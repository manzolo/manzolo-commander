/* untrash.h - puts back what this program moved to the wastebasket.
 *
 * The wastebasket is read as it is on the disk (the freedesktop.org folders,
 * or the Recycle Bin of Windows), not through GVfs: it works where GVfs is
 * missing and on Windows, where "trash:" does not exist.
 *
 * These functions do not touch GTK. */
#ifndef MANZOLO_COMMANDER_UNTRASH_H
#define MANZOLO_COMMANDER_UNTRASH_H

#include <gio/gio.h>

typedef struct _McTrashIndex McTrashIndex;

/* Looks once in the wastebaskets where `uris` (gchar*, the locations the
 * items had) can have gone, for what was moved there from `since` on
 * (seconds, as g_get_real_time() / G_USEC_PER_SEC): an older item that had
 * the same name is not the one meant. */
McTrashIndex *mc_trash_index_new  (GPtrArray *uris, gint64 since);
void          mc_trash_index_free (McTrashIndex *index);

/* Puts the item that was at `uri` back there, making the folders that are
 * gone again. Never replaces anything: G_IO_ERROR_EXISTS if something is
 * there now; G_IO_ERROR_NOT_FOUND if it is not in the wastebasket. */
gboolean mc_op_untrash (McTrashIndex *index, const gchar *uri,
                        GError **error);

/* For the tests: this folder counts as the top of a disk. NULL to stop. */
void mc_trash_set_top (const gchar *folder);

#endif
