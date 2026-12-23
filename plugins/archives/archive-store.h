/* archive-store.h - an archive as a tree of files that can be changed: the
 * changes are kept aside, and written all together into a new archive that
 * takes the place of the old one. No GTK in use here. */
#ifndef ARCHIVE_STORE_H
#define ARCHIVE_STORE_H

#include <gio/gio.h>

typedef struct _Store Store;
typedef struct _Node  Node;

struct _Node {
  gchar      *name;
  Node       *parent;
  GHashTable *children;         /* name -> Node*, owned; NULL: not a folder */
  gboolean    is_symlink;
  gchar      *target;           /* of a link */
  guint64     size;
  gint64      mtime;
  guint32     mode;             /* permission bits */
  gint64      index;            /* which entry of the archive; -1: none */
  gchar      *file;             /* what was put there: the file that holds it */
  gboolean    implied;          /* a folder only named by what is in it */
  gboolean    encrypted;
  gboolean    renamed;          /* it, or a folder above */
};

/* What a password keeps closed, and can open: only what this program knows
 * how to open counts. */
typedef enum {
  STORE_OPEN,
  STORE_CONTENTS_LOCKED,        /* the names can be read */
  STORE_ALL_LOCKED
} StoreLock;

/* Reads what is in it, not the contents. The path of a local file. */
Store *store_open (const gchar *path, GCancellable *cancellable,
                   GError **error);

/* The same with the password, NULL for none. `lock` says what it takes one
 * for, whether it was given or not, and also when NULL comes back. The
 * password is tried only on the names, if they need it: see
 * store_try_password(). */
Store *store_open_with (const gchar *path, const gchar *password,
                        StoreLock *lock, GCancellable *cancellable,
                        GError **error);

/* Is it the right one? Reads a file of the archive to know. */
gboolean store_try_password (const gchar *path, const gchar *password,
                             GCancellable *cancellable, GError **error);

StoreLock    store_get_lock     (const Store *store);
const gchar *store_get_password (const Store *store);
/* Only the program 7z reads it. */
gboolean     store_needs_seven  (const Store *store);

/* "a/b" for "./a//b/", "" for the top; NULL for a name that leads out. To be
 * freed. */
gchar *store_clean_path (const gchar *raw);

/* Which file is at `path` now: it changes with the file. NULL if there is
 * none. To be freed. */
gchar *store_stamp (const gchar *path);
Store *store_ref  (Store *store);
void   store_free (Store *store);       /* gives one back */

/* One that can be changed while others read this. */
Store *store_clone (const Store *store);

const gchar *store_path (const Store *store);

/* Is the file still the one that was read? */
gboolean store_is_fresh (const Store *store);

/* Why it cannot be changed, or NULL. */
const gchar *store_read_only (const Store *store);
gboolean     store_is_changed (const Store *store);

/* "" is the top; "a/b" what is in there; NULL if nothing is. */
Node *store_find (Store *store, const gchar *path);
/* The way to it from the top, "" for the top. To be freed. */
gchar *store_node_path (const Node *node);
/* What a link leads to, inside the archive; NULL if to nothing. */
Node *store_follow (Store *store, Node *node);

/* The changes. Each fails, changing nothing, if the archive cannot be
 * changed, or a name is taken or missing. */
gboolean store_make_folder (Store *store, const gchar *path, GError **error);
/* `file` is taken: it is deleted when it is not needed any more. */
gboolean store_put_file    (Store *store, const gchar *path,
                            const gchar *file, gboolean overwrite,
                            GError **error);
gboolean store_remove      (Store *store, const gchar *path, GError **error);
gboolean store_move        (Store *store, const gchar *from, const gchar *to,
                            gboolean overwrite, GError **error);

/* The date and the rights of something put there; 0: not known. */
void     store_set_details (Store *store, const gchar *path, gint64 mtime,
                            guint32 mode);

/* Writes them. If it fails, or is stopped, the archive is as it was. */
gboolean store_commit (Store *store, GCancellable *cancellable,
                       GError **error);

/* ---- reading a file --------------------------------------------------------- */

/* A place in the archive: a compressed one can only be read forwards, so
 * the next file is looked for from where the last one ended. */
typedef struct _Reader Reader;

void reader_free (Reader *reader);

/* The contents of `node`, which must be in the archive. If `*kept` can be
 * used it is, and when the stream is closed the reader is put back there;
 * `kept` may be NULL. */
GInputStream *store_read (Store *store, const Node *node, Reader **kept,
                          GCancellable *cancellable, GError **error);

#endif
