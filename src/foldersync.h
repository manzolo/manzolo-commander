/* foldersync.h - what differs between two folders, and the copies that make
 * them equal. Nothing is ever deleted. No GTK here. */
#ifndef MANZOLO_COMMANDER_FOLDERSYNC_H
#define MANZOLO_COMMANDER_FOLDERSYNC_H

#include "operations.h"

typedef enum {
  MC_SYNC_SAME,
  MC_SYNC_LEFT_ONLY,            /* a folder stands for all that is in it */
  MC_SYNC_RIGHT_ONLY,
  MC_SYNC_LEFT_NEWER,
  MC_SYNC_RIGHT_NEWER,
  MC_SYNC_DIFFERENT,            /* and nothing says which one is good */
  MC_SYNC_BLOCKED               /* a file here and a folder there, or a
                                 * folder that cannot be read: no copy */
} McSyncState;

typedef struct {
  gchar       *path;            /* under the two folders: "photos/sea.jpg" */
  McEntry     *left;            /* NULL: not there */
  McEntry     *right;
  McSyncState  state;
  gchar       *note;            /* why it is blocked, or NULL */
  gchar       *stamps[2];       /* of the two, where a copy may replace one */
  gboolean     leave_hidden;    /* compared without the hidden ones */
} McSyncItem;

typedef struct {
  gboolean subfolders;          /* FALSE: only the files of the two folders */
  gboolean content;             /* files of the same size are read, both:
                                 * then the dates do not matter */
  gboolean hidden;
} McSyncOptions;

typedef enum {
  MC_SYNC_SKIP,
  MC_SYNC_TO_RIGHT,
  MC_SYNC_TO_LEFT
} McSyncWay;

/* Compares two folders: McSyncItem*, sorted by path, the identical ones
 * too. Two dates within two seconds are the same (FAT counts by two).
 * `entering`, which may be NULL, is told each folder. Blocks: for a thread. */
GPtrArray *mc_sync_compare (const gchar *left_uri, const gchar *right_uri,
                            const McSyncOptions *options,
                            void (*entering) (const gchar *path,
                                              gpointer data),
                            gpointer data, GCancellable *cancellable,
                            GError **error);

/* Can it be copied this way? What is only on one side goes only to the
 * other. */
gboolean mc_sync_can_go (const McSyncItem *item, McSyncWay way);

/* The way proposed when only copies in the ways allowed are wanted: what is
 * missing, and the newer over the older. */
McSyncWay mc_sync_propose (const McSyncItem *item, gboolean to_right,
                           gboolean to_left);

/* One copy to do. */
typedef struct {
  McEntry *item;
  gchar   *dst_dir;
  McEntry *replaces;            /* what was there when compared, or NULL */
  gchar   *stamp;               /* of that one: mc_op_stamp() */
  gboolean leave_hidden;        /* of a folder: not what is hidden in it */
} McSyncCopy;

McSyncCopy *mc_sync_copy_new  (const McSyncItem *item, McSyncWay way,
                               const gchar *left_uri, const gchar *right_uri);
void        mc_sync_copy_free (McSyncCopy *copy);

/* Does it. If the destination is no longer what was compared, it is left
 * alone and counted in files_skipped. */
gboolean mc_sync_copy_run (const McSyncCopy *copy, McOpContext *context,
                           GError **error);

#endif
