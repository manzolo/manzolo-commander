/* usage-scan.h - what a folder holds, as a tree with the size of every
 * branch: what the Disk Usage window draws. No GTK here. */
#ifndef USAGE_SCAN_H
#define USAGE_SCAN_H

#include <gio/gio.h>

typedef enum {
  USAGE_DIR,
  USAGE_FILE,
  USAGE_REST            /* the smaller files of a folder, as one */
} UsageKind;

typedef struct _UsageNode UsageNode;
struct _UsageNode {
  UsageNode  *parent;
  UsageNode **children;         /* the largest first */
  const gchar *name;            /* as on the disk; NULL for USAGE_REST */
  guint64     size;             /* bytes, everything inside counted */
  guint       n_children;
  guint       files;            /* what is not a folder, inside; the files
                                 * a USAGE_REST stands for */
  guint8      kind;
  guint8      unreadable;       /* a folder that could not be listed, or not
                                 * to its end: something is missing */
  guint8      elsewhere;        /* a folder on another disk: not entered */
  guint64     length;           /* the lengths of the files and of the links
                                 * inside, whatever `size` counts: what a
                                 * file manager shows as their size */
};

typedef struct {
  UsageNode    *root;
  gchar        *path;           /* of the root */
  GStringChunk *names;
  guint         dirs;           /* folders inside, the root excluded */
  guint         unreadable;
  guint         elsewhere;
  gboolean      stopped;        /* cancelled: this is what was counted */
} UsageTree;

/* Read by the window while the count goes on: take the lock. */
typedef struct {
  GMutex  lock;
  guint64 bytes;
  guint   files;
  guint   dirs;
  gchar  *where;                /* the folder being read, to show */
} UsageProgress;

/* Counts what the folder at `path` holds. Links are counted as links and
 * never followed; a file with several names is counted once; folders on
 * another disk are noted and left alone. The size is the room taken on the
 * disk, the folders' own entries included, or, with `apparent`, the length
 * of the files and of the links alone. Of the files of each
 * folder the `keep` largest get a node of their own, the others one
 * USAGE_REST together.
 *
 * Cancelled, it gives what it has counted till then, with `stopped` set.
 * NULL, with `error`, only if `path` itself cannot be listed. `progress`
 * may be NULL. To be called in a worker thread. */
UsageTree *usage_scan (const gchar *path, gboolean apparent, guint keep,
                       UsageProgress *progress, GCancellable *cancellable,
                       GError **error);
void       usage_tree_free (UsageTree *tree);

/* Where a node is: for a USAGE_REST, the folder it is in. To be freed. */
gchar *usage_node_path (const UsageTree *tree, const UsageNode *node);

/* The sizes of the children together: the folder's own entry left out. */
guint64 usage_children_size (const UsageNode *node);

/* Is the length far enough from the room taken to be worth saying? A file
 * with holes (the disk of a virtual machine) or a compressed one takes less
 * than its length, many small files take more. A block more or less is
 * not: a tenth and a megabyte at least. */
gboolean usage_sizes_differ (guint64 size, guint64 length);

#endif
