/* vfs.h - the virtual file system: which provider serves a location. */
#ifndef MANZOLO_COMMANDER_VFS_H
#define MANZOLO_COMMANDER_VFS_H

#include "mc-plugin.h"

typedef enum {
  MC_SORT_NAME,
  MC_SORT_SIZE,
  MC_SORT_DATE,
  MC_SORT_EXT
} McSortColumn;

/* Registers the built-in provider. Call once, before anything else. */
void mc_vfs_init (void);

/* Adds a provider. The last registered is asked first, so plugins come
 * before the built-in one, which accepts everything. */
void mc_vfs_register (const McVfs *vfs);

/* That a provider writes many changes at once: see McVfsBatch. */
void mc_vfs_register_batch (const McVfs *vfs, const McVfsBatch *batch);
/* NULL for one that does not. */
const McVfsBatch *mc_vfs_get_batch (const McVfs *vfs);

/* That a provider has places closed by a password: see McVfsLock. */
void mc_vfs_register_lock (const McVfs *vfs, const McVfsLock *lock);
/* The lock of a place that is locked, or NULL. */
const McVfsLock *mc_vfs_get_lock (const gchar *uri);

/* What closes the connections of a provider; NULL for one that has none. */
void mc_vfs_register_disconnect (const McVfs *vfs,
                                 void (*disconnect) (const gchar *uri));
void (*mc_vfs_get_disconnect (const gchar *uri)) (const gchar *uri);

/* For all of them, in the calling thread. The end tells whether every change
 * was written. */
void     mc_vfs_batch_begin   (void);
gboolean mc_vfs_batch_changed (void);
gboolean mc_vfs_batch_end     (gboolean commit, GCancellable *cancellable,
                               GError **error);

/* For taking back what a plugin registered before failing to start: how
 * many providers there are, and dropping those registered after that. */
guint mc_vfs_get_n_providers        (void);
void  mc_vfs_forget_providers_after (guint n_providers);

/* The provider of a location: never NULL after mc_vfs_init(). */
const McVfs *mc_vfs_for_uri (const gchar *uri);

/* The built-in provider, over GIO. */
const McVfs *mc_vfs_gio (void);

/* What the user typed in the path bar, as a location: a path ("/tmp",
 * "~/Documenti", "/tmp/a.zip/inside") or a URI ("sftp://host/"). Free with g_free(). */
gchar *mc_vfs_uri_from_input (const gchar *text);

/* If a provider can open this file like a folder, the location to browse;
 * NULL otherwise. */
gchar *mc_vfs_enter (const McEntry *entry);

void     mc_entry_free (McEntry *entry);
McEntry *mc_entry_copy (const McEntry *entry);

/* Folders before files, then by the column; names break the ties. */
gint mc_entry_compare (const McEntry *a, const McEntry *b,
                       McSortColumn column, gboolean descending);

/* The extension of a file name, without the dot: what follows the last
 * dot, unless the name starts with it (".profile" has none) or ends with
 * it. A pointer into `name`: to its end when there is no extension. */
const gchar *mc_name_extension (const gchar *name);

/* "drwxr-xr-x", or "" when the permissions are not known. */
gchar *mc_entry_format_mode (const McEntry *entry);

/* The kind of a file ("image/png"), as its provider said or guessed from
 * its name; "inode/directory" for a folder. To be freed with g_free(). */
gchar *mc_entry_get_content_type (const McEntry *entry);

/* The same as a MIME type on every system, which is what previewers are
 * asked with. It differs on Windows, where GIO calls a kind of file by its
 * extension (".pdf"): there text of any dialect is "text/plain" and what
 * the system does not tell apart is the unknown type ("*"). To be freed. */
gchar *mc_entry_get_mime_type (const McEntry *entry);

/* The MIME type of the kinds of file the program has a previewer for
 * (archives, PDF, pictures, plain text), told from the end of the name
 * alone and whatever the case; NULL for every other name. */
const gchar *mc_mime_type_from_name (const gchar *name);

/* The icon to show for an entry: its kind of file, or for folders the
 * place it is (home, Downloads...), with an arrow on links. */
GIcon *mc_entry_get_icon (const McEntry *entry);

/* Where files of the program's own are installed: `built_in` as it is
 * on Unix (the prefix chosen at build time); on Windows `beside`, a path
 * relative to the folder that holds bin/, wherever that folder was put.
 * To be freed. */
gchar *mc_installed_path (const gchar *built_in, const gchar *beside);

#endif
