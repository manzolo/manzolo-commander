/* operations.h - copy, move and delete, on any pair of providers.
 *
 * These functions block: the window runs them in a worker thread. They do
 * not touch GTK.
 */
#ifndef MANZOLO_COMMANDER_OPERATIONS_H
#define MANZOLO_COMMANDER_OPERATIONS_H

#include "vfs.h"

typedef struct {
  GCancellable *cancellable;      /* may be NULL */
  /* What to do with a file that is already there: replace it, or leave it
   * and go on (it is then counted in files_skipped). Folders are merged
   * either way. */
  gboolean      overwrite;
  /* A copy leaves out what is hidden inside the folders it copies. */
  gboolean      leave_hidden;
  /* Called, in the calling thread, with the name of each item as its turn
   * comes. May be NULL. */
  void        (*progress) (const gchar *name, gpointer user_data);
  gpointer      user_data;

  /* Filled in along the way. */
  guint         files_done;
  guint         files_skipped;
  guint64       bytes_done;

  /* Between mc_op_begin() and mc_op_end(): of this module. */
  guint         depth;
  GPtrArray    *leaving;
} McOpContext;

/* Around many operations that go together, in one thread. Where every change
 * costs much (an archive, see McVfsBatch) they are written all at the end,
 * or none if `ok` is FALSE or it cannot be done; what is moved there leaves
 * its place only then. Elsewhere there is nothing to wait for. The end gives
 * `ok`, or FALSE with `error`. */
void     mc_op_begin (McOpContext *context);
gboolean mc_op_end   (McOpContext *context, gboolean ok, GError **error);

/* How far a copy is, for the progress bar: "12.0 MB of 40.0 MB", and the
 * fraction done in `fraction` (0 to 1). NULL, with 0, when `total` is not
 * known (0): the bar then only shows that something is moving. */
gchar *mc_op_describe_progress (guint64 done, guint64 total,
                                gdouble *fraction);

/* What tells a file of this disk from itself changed, or from another put in
 * its place: finer than the seconds of McEntry. NULL if it is not there, or
 * is somewhere else. To be freed with g_free(). */
gchar *mc_op_stamp (const gchar *uri);

/* For the tests: called in the copying thread after each block written,
 * to make a copy last long enough to be watched. NULL to stop. */
void mc_op_set_block_hook (void (*hook) (void));

/* Copies `src_uri`, with everything inside it, into the folder
 * `dst_dir_uri`, under `new_name` or its own name when that is NULL. */
gboolean mc_op_copy (const gchar *src_uri, const gchar *dst_dir_uri,
                     const gchar *new_name, McOpContext *context,
                     GError **error);

/* The same, removing the source. Files that were skipped stay where they
 * are, with the folders that hold them. */
gboolean mc_op_move (const gchar *src_uri, const gchar *dst_dir_uri,
                     const gchar *new_name, McOpContext *context,
                     GError **error);

/* Deletes a file, or a folder with everything inside it. A link is removed
 * itself: what it points to is left alone. */
gboolean mc_op_delete (const gchar *uri, McOpContext *context,
                       GError **error);

/* The wastebasket (the freedesktop.org one, which the desktop's file
 * managers share). Moves `uri` there: a folder goes whole, with what is
 * inside. FALSE with G_IO_ERROR_NOT_SUPPORTED where the disk has none (a
 * stick that cannot hold one, a network location, a plugin's location):
 * the caller may then offer to delete for good. */
gboolean mc_op_trash (const gchar *uri, McOpContext *context, GError **error);

/* TRUE for a location inside the wastebasket ("trash:///..."). */
gboolean mc_op_in_trash (const gchar *uri);

/* TRUE when the wastebasket can be looked into (GVfs's "trash:" is there):
 * without it, files still go to the wastebasket, but it cannot be opened,
 * restored from or emptied here. */
gboolean mc_op_trash_browsable (void);

/* Puts an item of the wastebasket back where it was, making the folders
 * that are gone again; refuses if something is there now. `restored_uri`,
 * if not NULL, gets where it went back to. */
gboolean mc_op_restore (const gchar *uri, gchar **restored_uri,
                        GError **error);

/* Deletes for good everything in the wastebasket. */
gboolean mc_op_empty_trash (McOpContext *context, GError **error);

gboolean mc_op_make_directory (const gchar *dir_uri, const gchar *name,
                               GError **error);
gboolean mc_op_create_file    (const gchar *dir_uri, const gchar *name,
                               GError **error);
gboolean mc_op_rename         (const gchar *uri, const gchar *new_name,
                               GError **error);

/* TRUE if `dir_uri` already has an item called `name`. */
gboolean mc_op_exists (const gchar *dir_uri, const gchar *name);

#endif
