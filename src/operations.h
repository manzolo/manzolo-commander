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
  /* Called, in the calling thread, with the name of each item as its turn
   * comes. May be NULL. */
  void        (*progress) (const gchar *name, gpointer user_data);
  gpointer      user_data;

  /* Filled in along the way. */
  guint         files_done;
  guint         files_skipped;
  guint64       bytes_done;
} McOpContext;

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

gboolean mc_op_make_directory (const gchar *dir_uri, const gchar *name,
                               GError **error);
gboolean mc_op_create_file    (const gchar *dir_uri, const gchar *name,
                               GError **error);
gboolean mc_op_rename         (const gchar *uri, const gchar *new_name,
                               GError **error);

/* TRUE if `dir_uri` already has an item called `name`. */
gboolean mc_op_exists (const gchar *dir_uri, const gchar *name);

#endif
