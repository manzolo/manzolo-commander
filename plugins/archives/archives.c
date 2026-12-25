/* archives.c - archives as folders: what is in them can be read, and where
 * the kind of archive allows it, changed. The work on the archive itself is
 * in archive-store.c; here are its locations,
 *
 *   mcarchive://<location of the archive, escaped>/<path inside, escaped>
 *
 * the archives read lately, and the changes a thread is making. */
#include <mc-plugin.h>

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>

#include "archive-extract.h"
#include "archive-store.h"

#ifndef MC_ARCHIVES_VFS_ONLY
#include "../job-dialog.h"
#endif
#include "../plugin-i18n.h"

#define SCHEME "mcarchive://"

/* ---- locations ------------------------------------------------------------- */

/* The path of the archive and, in `inner`, the one inside ("" for the top). */
static gchar *
parse (const gchar *uri, gchar **inner, GError **error)
{
  const gchar *host = uri + strlen (SCHEME);
  const gchar *slash = strchr (host, '/');
  gchar       *escaped = slash != NULL ? g_strndup (host, slash - host)
                                       : g_strdup (host);
  gchar       *location = g_uri_unescape_string (escaped, NULL);
  gchar       *path = location != NULL
      ? g_filename_from_uri (location, NULL, NULL) : NULL;

  if (inner != NULL)
    {
      *inner = slash != NULL ? g_uri_unescape_string (slash + 1, NULL)
                             : g_strdup ("");
      if (*inner == NULL)
        g_clear_pointer (&path, g_free);
      else
        while (g_str_has_suffix (*inner, "/"))
          (*inner)[strlen (*inner) - 1] = '\0';
    }
  if (path == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                   _("Not the location of an archive"));
      if (inner != NULL)
        g_clear_pointer (inner, g_free);
    }
  g_free (location);
  g_free (escaped);
  return path;
}

/* What it shows of a location is what can be typed to go there: the "/" at
 * the end of an archive tells its inside from the file. */

/* "mcarchive://…/" */
static gchar *
top_of (const gchar *uri)
{
  const gchar *slash = strchr (uri + strlen (SCHEME), '/');

  return slash != NULL ? g_strndup (uri, slash + 1 - uri)
                       : g_strconcat (uri, "/", NULL);
}

static gchar *
location_in (const gchar *top, const gchar *path)
{
  gchar *escaped = g_uri_escape_string (path, "/", FALSE);
  gchar *uri = g_strconcat (top, escaped, NULL);

  g_free (escaped);
  return uri;
}

static gboolean
handles (const gchar *uri)
{
  return g_str_has_prefix (uri, SCHEME);
}

static gchar *
get_parent (const gchar *uri)
{
  gchar *inner, *path = parse (uri, &inner, NULL), *result, *slash;

  if (path == NULL)
    return NULL;
  if (*inner == '\0')
    {
      gchar *folder = g_path_get_dirname (path);

      result = g_filename_to_uri (folder, NULL, NULL);
      g_free (folder);
    }
  else
    {
      gchar *top = top_of (uri);

      slash = strrchr (inner, '/');
      *(slash != NULL ? slash : inner) = '\0';
      result = location_in (top, inner);
      g_free (top);
    }
  g_free (inner);
  g_free (path);
  return result;
}

static gchar *
get_child (const gchar *uri, const gchar *name)
{
  gchar *escaped = g_uri_escape_string (name, NULL, FALSE);
  gchar *child = g_strconcat (uri, g_str_has_suffix (uri, "/") ? "" : "/",
                              escaped, NULL);

  g_free (escaped);
  return child;
}

static gchar *
display_name (const gchar *uri)
{
  gchar *inner, *path = parse (uri, &inner, NULL), *shown, *result;

  if (path == NULL)
    return g_strdup (uri);
  shown = g_filename_display_name (path);
  result = *inner != '\0' ? g_strconcat (shown, "/", inner, NULL)
                          : g_strconcat (shown, "/", NULL);
  g_free (shown);
  g_free (inner);
  g_free (path);
  return result;
}

static gchar *
enter (const McEntry *entry)
{
  static const gchar *const suffixes[] = {
    ".zip", ".tar", ".tar.gz", ".tgz", ".tar.xz", ".txz", ".tar.bz2",
    ".tbz2", ".tar.zst", ".7z", ".rar", ".iso", ".cpio", ".jar",
  };
  gchar *lower, *escaped, *uri = NULL;
  gsize  i;

  if (entry->is_dir || !g_str_has_prefix (entry->uri, "file://"))
    return NULL;
  lower = g_ascii_strdown (entry->name, -1);
  for (i = 0; i < G_N_ELEMENTS (suffixes) && uri == NULL; i++)
    if (g_str_has_suffix (lower, suffixes[i]))
      {
        escaped = g_uri_escape_string (entry->uri, NULL, FALSE);
        uri = g_strconcat (SCHEME, escaped, "/", NULL);
        g_free (escaped);
      }
  g_free (lower);
  return uri;
}

/* ---- the archives read lately, and the changes of a thread --------------------- */

#define KEPT 4

typedef struct {
  gchar *path;
  Store *store;                 /* never changed: threads share it */
} Known;

static GMutex known_lock;
static Known  known[KEPT];      /* the latest first */

static void
know (const gchar *path, Store *store)
{
  guint i;

  g_mutex_lock (&known_lock);
  for (i = 0; i < KEPT - 1; i++)
    if (known[i].path == NULL || g_str_equal (known[i].path, path))
      break;
  g_free (known[i].path);
  store_free (known[i].store);
  memmove (known + 1, known, i * sizeof (Known));
  known[0].path = g_strdup (path);
  known[0].store = store_ref (store);
  g_mutex_unlock (&known_lock);
}

/* It was just written: whatever its date and size say, it is another one. */
static void
forget (const gchar *path)
{
  guint i;

  g_mutex_lock (&known_lock);
  for (i = 0; i < KEPT; i++)
    if (known[i].path != NULL && g_str_equal (known[i].path, path))
      {
        g_clear_pointer (&known[i].path, g_free);
        g_clear_pointer (&known[i].store, store_free);
      }
  g_mutex_unlock (&known_lock);
}

/* ---- the passwords ------------------------------------------------------------ */

/* What is known of an archive that asks for one; until the program ends. */
typedef struct {
  StoreLock lock;               /* what the last reading found */
  gchar    *password;           /* tried, and right */
  gboolean  names_only;         /* seen as it is, for now */
  gchar    *stamp;              /* of the file these are for */
} Secret;

static GMutex      secrets_lock;
static GHashTable *secrets;     /* path -> Secret* */

static void
secret_free (gpointer data)
{
  Secret *secret = data;

  if (secret->password != NULL)
    memset (secret->password, 0, strlen (secret->password));
  g_free (secret->password);
  g_free (secret->stamp);
  g_free (secret);
}

/* With `secrets_lock` held. The one of the file that is there now: another
 * file under the same name has nothing to do with it. */
static Secret *
secret_of (const gchar *path, gboolean make)
{
  gchar  *stamp = store_stamp (path);
  Secret *secret;

  if (secrets == NULL)
    secrets = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                     secret_free);
  secret = g_hash_table_lookup (secrets, path);
  if (secret != NULL && g_strcmp0 (secret->stamp, stamp) != 0)
    {
      g_hash_table_remove (secrets, path);
      secret = NULL;
    }
  if (secret == NULL && make)
    {
      secret = g_new0 (Secret, 1);
      secret->stamp = g_strdup (stamp);
      g_hash_table_insert (secrets, g_strdup (path), secret);
    }
  g_free (stamp);
  return secret;
}

static gchar *
password_of (const gchar *path)
{
  Secret *secret;
  gchar  *password;

  g_mutex_lock (&secrets_lock);
  secret = secret_of (path, FALSE);
  password = secret != NULL ? g_strdup (secret->password) : NULL;
  g_mutex_unlock (&secrets_lock);
  return password;
}

static void
note_lock (const gchar *path, StoreLock lock)
{
  Secret *secret;

  g_mutex_lock (&secrets_lock);
  secret = secret_of (path, lock != STORE_OPEN);
  if (secret != NULL)
    secret->lock = lock;
  g_mutex_unlock (&secrets_lock);
}

/* Does it ask for a password nobody gave? With `names`, having been told to
 * show only the names is enough. */
static gboolean
is_closed (const gchar *path, gboolean names, StoreLock *lock)
{
  Secret  *secret;
  gboolean closed;

  g_mutex_lock (&secrets_lock);
  secret = secret_of (path, FALSE);
  closed = secret != NULL && secret->lock != STORE_OPEN &&
           secret->password == NULL && !(names && secret->names_only);
  if (lock != NULL)
    *lock = closed ? secret->lock : STORE_OPEN;
  g_mutex_unlock (&secrets_lock);
  return closed;
}

/* The archive as it is on the disk, read again only if it changed. */
static Store *
read_store (const gchar *path, GCancellable *cancellable, GError **error)
{
  Store *store = NULL;
  guint  i;

  g_mutex_lock (&known_lock);
  for (i = 0; i < KEPT && store == NULL; i++)
    if (known[i].path != NULL && g_str_equal (known[i].path, path))
      store = store_ref (known[i].store);
  g_mutex_unlock (&known_lock);
  if (store != NULL && !store_is_fresh (store))
    g_clear_pointer (&store, store_free);
  if (store == NULL)
    {
      gchar    *password = password_of (path);
      StoreLock lock;

      store = store_open_with (path, password, &lock, cancellable, error);
      if (!g_cancellable_is_cancelled (cancellable))
        note_lock (path, lock);
      g_free (password);
    }
  if (store != NULL)
    know (path, store);
  return store;
}

typedef struct {
  guint       depth;
  GHashTable *stores;           /* path -> Store*, of this thread only */
  Reader     *reader;           /* where the last file read ended */
} Batch;

static void
batch_free (gpointer data)
{
  Batch *batch = data;

  g_hash_table_unref (batch->stores);
  reader_free (batch->reader);
  g_free (batch);
}

static GPrivate this_batch = G_PRIVATE_INIT (batch_free);

static void
batch_begin (void)
{
  Batch *batch = g_private_get (&this_batch);

  if (batch == NULL)
    {
      batch = g_new0 (Batch, 1);
      batch->stores = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                             (GDestroyNotify) store_free);
      g_private_set (&this_batch, batch);
    }
  batch->depth++;
}

static gboolean
batch_changed (void)
{
  Batch         *batch = g_private_get (&this_batch);
  GHashTableIter iter;
  gpointer       store;

  if (batch == NULL)
    return FALSE;
  g_hash_table_iter_init (&iter, batch->stores);
  while (g_hash_table_iter_next (&iter, NULL, &store))
    if (store_is_changed (store))
      return TRUE;
  return FALSE;
}

/* Only the outermost end counts. */
static gboolean
batch_end (gboolean commit, GCancellable *cancellable, GError **error)
{
  Batch         *batch = g_private_get (&this_batch);
  GHashTableIter iter;
  gpointer       path, store;
  gboolean       ok = TRUE;

  g_return_val_if_fail (batch != NULL && batch->depth > 0, FALSE);
  if (--batch->depth > 0)
    return TRUE;
  /* Closed before: Windows does not replace a file that is open. */
  g_clear_pointer (&batch->reader, reader_free);
  g_hash_table_iter_init (&iter, batch->stores);
  while (commit && ok && g_hash_table_iter_next (&iter, &path, &store))
    if (store_is_changed (store))
      {
        ok = store_commit (store, cancellable, error);
        /* Read now, in this thread, and not in the window's. */
        if (ok)
          {
            forget (path);
            store_free (read_store (path, NULL, NULL));
          }
      }
  g_private_replace (&this_batch, NULL);
  return ok;
}

static void
batch_set_details (const gchar *uri, gint64 mtime, guint32 mode)
{
  Batch *batch = g_private_get (&this_batch);
  gchar *inner, *path = parse (uri, &inner, NULL);
  Store *store = batch != NULL && path != NULL
      ? g_hash_table_lookup (batch->stores, path) : NULL;

  if (store != NULL)
    store_set_details (store, inner, mtime, mode);
  g_free (inner);
  g_free (path);
}

/* What this thread sees: its own changes, if it is making any. */
static Store *
get_store (const gchar *path, GCancellable *cancellable, GError **error)
{
  Batch *batch = g_private_get (&this_batch);
  Store *store = batch != NULL ? g_hash_table_lookup (batch->stores, path)
                               : NULL;

  return store != NULL ? store_ref (store)
                       : read_store (path, cancellable, error);
}

/* The one to change: there is a batch when this is called. */
static Store *
get_own_store (const gchar *path, GCancellable *cancellable, GError **error)
{
  Batch *batch = g_private_get (&this_batch);
  Store *store = g_hash_table_lookup (batch->stores, path);

  if (store == NULL)
    {
      Store *shared = read_store (path, cancellable, error);

      if (shared == NULL)
        return NULL;
      store = store_clone (shared);
      store_free (shared);
      g_hash_table_insert (batch->stores, g_strdup (path), store);
    }
  return store;
}

/* ---- reading ------------------------------------------------------------------------ */

static void
entry_free (gpointer data)
{
  McEntry *entry = data;

  g_free (entry->name);
  g_free (entry->uri);
  g_free (entry->content_type);
  g_free (entry);
}

static McEntry *
entry_of (Store *store, Node *node, const gchar *name, const gchar *uri)
{
  McEntry *entry = g_new0 (McEntry, 1);
  Node    *real = node->is_symlink ? store_follow (store, node) : node;

  entry->name = g_strdup (name);
  entry->uri = g_strdup (uri);
  entry->is_symlink = node->is_symlink;
  entry->is_hidden = *name == '.';
  entry->mtime = node->mtime;
  entry->mode = node->mode;
  if (real != NULL)
    {
      entry->is_dir = real->children != NULL;
      entry->size = real->size;
    }
  else
    entry->content_type = g_strdup ("inode/symlink");
  return entry;
}

static Node *
find (Store *store, const gchar *inner, GError **error)
{
  Node *node = store_find (store, inner);

  if (node == NULL)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                 _("It is not in the archive"));
  return node;
}

/* In the order they are in the archive: a compressed one is read forwards. */
static gint
by_place (gconstpointer a, gconstpointer b)
{
  gint64 x = (*(Node *const *) a)->index, y = (*(Node *const *) b)->index;

  return x < y ? -1 : x > y;
}

static GPtrArray *
list (const gchar *uri, GCancellable *cancellable, GError **error)
{
  gchar     *inner, *path = parse (uri, &inner, error);
  Store     *store = path != NULL ? get_store (path, cancellable, error) : NULL;
  Node      *node;
  GPtrArray *entries = NULL;

  if (store != NULL && is_closed (path, TRUE, NULL))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                   _("It is protected by a password"));
      store_free (store);
      g_free (inner);
      g_free (path);
      return NULL;
    }
  node = store != NULL ? find (store, inner, error) : NULL;
  if (node != NULL)
    node = store_follow (store, node);
  if (node != NULL && node->children != NULL)
    {
      GPtrArray     *nodes = g_ptr_array_new ();
      gchar         *top = top_of (uri), *at = store_node_path (node);
      gchar         *folder = location_in (top, at);
      GHashTableIter iter;
      gpointer       child;
      guint          i;

      entries = g_ptr_array_new_with_free_func (entry_free);
      g_hash_table_iter_init (&iter, node->children);
      while (g_hash_table_iter_next (&iter, NULL, &child))
        g_ptr_array_add (nodes, child);
      g_ptr_array_sort (nodes, by_place);
      for (i = 0; i < nodes->len; i++)
        {
          Node  *item = g_ptr_array_index (nodes, i);
          gchar *where = get_child (folder, item->name);

          g_ptr_array_add (entries, entry_of (store, item, item->name, where));
          g_free (where);
        }
      g_free (folder);
      g_free (at);
      g_free (top);
      g_ptr_array_unref (nodes);
    }
  else if (store != NULL && error != NULL && *error == NULL)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY,
                 _("It is not a folder"));
  store_free (store);
  g_free (inner);
  g_free (path);
  return entries;
}

static McEntry *
stat_entry (const gchar *uri, GCancellable *cancellable, GError **error)
{
  gchar   *inner, *path = parse (uri, &inner, error);
  Store   *store = path != NULL ? get_store (path, cancellable, error) : NULL;
  Node    *node = store != NULL ? find (store, inner, error) : NULL;
  McEntry *entry = NULL;

  if (node != NULL)
    {
      gchar *name = node->parent == NULL ? g_path_get_basename (path)
                                         : g_strdup (node->name);

      entry = entry_of (store, node, name, uri);
      g_free (name);
    }
  store_free (store);
  g_free (inner);
  g_free (path);
  return entry;
}

static GInputStream *
open_read (const gchar *uri, GCancellable *cancellable, GError **error)
{
  Batch        *batch = g_private_get (&this_batch);
  gchar        *inner, *path = parse (uri, &inner, error);
  Store        *store = path != NULL ? get_store (path, cancellable, error)
                                     : NULL;
  Node         *node = store != NULL ? find (store, inner, error) : NULL;
  GInputStream *stream = NULL;

  if (node != NULL)
    {
      node = store_follow (store, node);
      if (node == NULL)
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                     _("The link leads to nothing in the archive"));
      else if (node->children != NULL)
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_IS_DIRECTORY,
                     _("It is a folder"));
      else
        stream = store_read (store, node, batch != NULL ? &batch->reader : NULL,
                             cancellable, error);
    }
  store_free (store);
  g_free (inner);
  g_free (path);
  return stream;
}

/* ---- writing --------------------------------------------------------------------------- */

typedef gboolean (*Change) (Store *store, const gchar *inner, gconstpointer data,
                            GError **error);

/* One change: with the others of the batch, or by itself. */
static gboolean
change (const gchar *uri, Change how, gconstpointer data,
        GCancellable *cancellable, GError **error)
{
  gchar   *inner, *path = parse (uri, &inner, error);
  Store   *store;
  gboolean ok;

  if (path == NULL)
    return FALSE;
  batch_begin ();
  store = get_own_store (path, cancellable, error);
  ok = store != NULL && how (store, inner, data, error);
  ok = batch_end (ok, cancellable, ok ? error : NULL) && ok;
  g_free (inner);
  g_free (path);
  return ok;
}

static gboolean
do_make_folder (Store *store, const gchar *inner, gconstpointer data,
                GError **error)
{
  return store_make_folder (store, inner, error);
}

static gboolean
make_directory (const gchar *uri, GCancellable *cancellable, GError **error)
{
  return change (uri, do_make_folder, NULL, cancellable, error);
}

static gboolean
do_remove (Store *store, const gchar *inner, gconstpointer data,
           GError **error)
{
  return store_remove (store, inner, error);
}

static gboolean
remove_item (const gchar *uri, GCancellable *cancellable, GError **error)
{
  return change (uri, do_remove, NULL, cancellable, error);
}

static gboolean
do_rename (Store *store, const gchar *inner, gconstpointer new_name,
           GError **error)
{
  const gchar *slash = strrchr (inner, '/');
  gchar       *folder = slash != NULL ? g_strndup (inner, slash + 1 - inner)
                                      : g_strdup ("");
  gchar       *to = g_strconcat (folder, new_name, NULL);
  gboolean     ok = store_move (store, inner, to, FALSE, error);

  g_free (to);
  g_free (folder);
  return ok;
}

static gboolean
rename_item (const gchar *uri, const gchar *new_name,
             GCancellable *cancellable, GError **error)
{
  return change (uri, do_rename, new_name, cancellable, error);
}

typedef struct {
  const gchar *to;
  gboolean     overwrite;
} Move;

static gboolean
do_move (Store *store, const gchar *inner, gconstpointer data, GError **error)
{
  const Move *move = data;

  return store_move (store, inner, move->to, move->overwrite, error);
}

static gboolean
move_item (const gchar *src, const gchar *dst, gboolean overwrite,
           GCancellable *cancellable, GError **error)
{
  gchar   *to, *from_archive = parse (src, NULL, error);
  gchar   *to_archive = from_archive != NULL ? parse (dst, &to, error) : NULL;
  gboolean ok = FALSE;

  if (to_archive != NULL)
    {
      Move move = { to, overwrite };

      if (g_str_equal (from_archive, to_archive))
        ok = change (src, do_move, &move, cancellable, error);
      else
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                     _("From one archive to another it is a copy"));
      g_free (to);
    }
  g_free (to_archive);
  g_free (from_archive);
  return ok;
}

/* What is written goes to a file of ours, and from there into the archive. */

typedef struct {
  GOutputStream  parent;
  GOutputStream *out;
  gchar         *file;
  gchar         *uri;
  gboolean       overwrite;
} PutStream;

typedef struct {
  GOutputStreamClass parent_class;
} PutStreamClass;

G_DEFINE_TYPE (PutStream, put_stream, G_TYPE_OUTPUT_STREAM)

static gssize
put_stream_write (GOutputStream *stream, const void *buffer, gsize count,
                  GCancellable *cancellable, GError **error)
{
  return g_output_stream_write (((PutStream *) stream)->out, buffer, count,
                                cancellable, error);
}

static gboolean
do_put (Store *store, const gchar *inner, gconstpointer data, GError **error)
{
  PutStream *put = (PutStream *) data;

  if (!store_put_file (store, inner, put->file, put->overwrite, error))
    return FALSE;
  g_clear_pointer (&put->file, g_free);         /* the store's now */
  return TRUE;
}

static gboolean
put_stream_close (GOutputStream *stream, GCancellable *cancellable,
                  GError **error)
{
  PutStream *put = (PutStream *) stream;

  return g_output_stream_close (put->out, cancellable, error) &&
         change (put->uri, do_put, put, cancellable, error);
}

static void
put_stream_finalize (GObject *object)
{
  PutStream *put = (PutStream *) object;

  g_clear_object (&put->out);
  if (put->file != NULL)
    g_unlink (put->file);
  g_free (put->file);
  g_free (put->uri);
  G_OBJECT_CLASS (put_stream_parent_class)->finalize (object);
}

static void
put_stream_class_init (PutStreamClass *class)
{
  G_OBJECT_CLASS (class)->finalize = put_stream_finalize;
  G_OUTPUT_STREAM_CLASS (class)->write_fn = put_stream_write;
  G_OUTPUT_STREAM_CLASS (class)->close_fn = put_stream_close;
}

static void
put_stream_init (PutStream *stream)
{
}

/* On a disk, not in /tmp: that is often the memory, and it can be much. */
static gchar *
waiting_folder (void)
{
  return g_build_filename (g_get_user_cache_dir (), "manzolo-commander",
                           "archives", NULL);
}

/* Before writing all of it: can it go there? */
static gboolean
can_put (const gchar *uri, gboolean overwrite, GCancellable *cancellable,
         GError **error)
{
  gchar   *inner, *path = parse (uri, &inner, error);
  Store   *store = path != NULL ? get_store (path, cancellable, error) : NULL;
  gboolean ok = FALSE;

  if (store == NULL)
    ;
  else if (store_read_only (store) != NULL)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_READ_ONLY,
                 _("This archive cannot be changed: %s"), store_read_only (store));
  else if (!overwrite && store_find (store, inner) != NULL)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                 _("“%s” is already in the archive"), inner);
  else
    ok = TRUE;
  store_free (store);
  g_free (inner);
  g_free (path);
  return ok;
}

static GOutputStream *
open_write (const gchar *uri, gboolean overwrite, GCancellable *cancellable,
            GError **error)
{
  gchar     *folder, *name;
  int        fd;
  GFile     *file;
  PutStream *put;

  if (!can_put (uri, overwrite, cancellable, error))
    return NULL;
  folder = waiting_folder ();
  g_mkdir_with_parents (folder, 0700);
  name = g_build_filename (folder, "put-XXXXXX", NULL);
  g_free (folder);
  fd = g_mkstemp (name);
  if (fd < 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   "%s: %s", name, g_strerror (errno));
      g_free (name);
      return NULL;
    }
  g_close (fd, NULL);
  put = g_object_new (put_stream_get_type (), NULL);
  put->file = name;
  put->uri = g_strdup (uri);
  put->overwrite = overwrite;
  file = g_file_new_for_path (name);
  put->out = G_OUTPUT_STREAM (g_file_append_to (file, G_FILE_CREATE_PRIVATE,
                                                cancellable, error));
  g_object_unref (file);
  if (put->out == NULL)
    g_clear_object (&put);
  return put != NULL ? G_OUTPUT_STREAM (put) : NULL;
}

/* What a program that ended badly left there, after a day. */
static void
sweep (void)
{
  gchar       *folder = waiting_folder ();
  GDir        *dir = g_dir_open (folder, 0, NULL);
  const gchar *name;

  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
      gchar   *path = g_build_filename (folder, name, NULL);
      GStatBuf s;

      if (g_str_has_prefix (name, "put-") && g_lstat (path, &s) == 0 &&
          s.st_mtime < g_get_real_time () / G_USEC_PER_SEC - 24 * 3600)
        g_unlink (path);
      g_free (path);
    }
  if (dir != NULL)
    g_dir_close (dir);
  g_free (folder);
}

static const McVfs vfs = {
  .id = "archives",
  .description = N_ ("Archives"),
  .handles = handles,
  .list = list,
  .stat = stat_entry,
  .get_parent = get_parent,
  .get_child = get_child,
  .display_name = display_name,
  .open_read = open_read,
  .open_write = open_write,
  .make_directory = make_directory,
  .remove = remove_item,
  .rename = rename_item,
  .move = move_item,
  .enter = enter,
};

/* ---- opening the closed ones ---------------------------------------------------------- */

static McLockState
lock_state (const gchar *uri)
{
  gchar    *path = parse (uri, NULL, NULL);
  StoreLock lock = STORE_OPEN;

  if (path != NULL)
    is_closed (path, FALSE, &lock);
  g_free (path);
  return lock == STORE_OPEN ? MC_LOCK_NONE
       : lock == STORE_ALL_LOCKED ? MC_LOCK_ALL : MC_LOCK_CONTENTS;
}

static gboolean
unlock (const gchar *uri, const gchar *password, GCancellable *cancellable,
        GError **error)
{
  gchar   *path = parse (uri, NULL, error), *stamp;
  Secret  *secret;
  gboolean same;

  if (path == NULL)
    return FALSE;
  stamp = store_stamp (path);
  if (password != NULL &&
      !store_try_password (path, password, cancellable, error))
    {
      g_free (stamp);
      g_free (path);
      return FALSE;
    }
  g_mutex_lock (&secrets_lock);
  secret = secret_of (path, TRUE);
  /* The one that was tried, not one that took its place meanwhile. */
  same = stamp != NULL && g_strcmp0 (secret->stamp, stamp) == 0;
  if (!same)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                 _("The archive changed meanwhile: try again"));
  else if (password != NULL)
    {
      g_free (secret->password);
      secret->password = g_strdup (password);
    }
  else
    secret->names_only = TRUE;
  g_mutex_unlock (&secrets_lock);
  forget (path);                /* read without it */
  g_free (stamp);
  g_free (path);
  return same;
}

static const McVfsLock vfs_lock = { lock_state, unlock };

/* What follows asks and tells in the window: the terminal program, built
 * with MC_ARCHIVES_VFS_ONLY, takes the locations alone. */
#ifndef MC_ARCHIVES_VFS_ONLY

/* ---- all out, and checked ------------------------------------------------------------- */

static const McHostApi *host;

typedef struct {
  gboolean   check;             /* or extract */
  GPtrArray *uris;              /* of the archives, as places */
  guint      next;
  gchar     *folder;            /* where they go */
  gchar     *last;              /* what appeared last */
  guint64    files, bytes;
  gboolean   closed;            /* the next one asks for a password */
} Bulk;

static void
bulk_free (gpointer data)
{
  Bulk *bulk = data;

  g_ptr_array_unref (bulk->uris);
  g_free (bulk->folder);
  g_free (bulk->last);
  g_free (bulk);
}

static gchar *
name_of (const Bulk *bulk, guint i)
{
  gchar *path = parse (g_ptr_array_index (bulk->uris, i), NULL, NULL);
  gchar *name = g_filename_display_basename (path);

  g_free (path);
  return name;
}

static gboolean
bulk_one (Bulk *bulk, const gchar *path, volatile gint *permille,
          GCancellable *cancellable, GError **error)
{
  Store   *store = read_store (path, cancellable, error);
  gboolean ok;

  bulk->closed = !g_cancellable_is_cancelled (cancellable) &&
                 is_closed (path, FALSE, NULL);
  if (bulk->closed)
    {
      store_free (store);
      if (error != NULL && *error == NULL)
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                     _("It is protected by a password"));
      return FALSE;
    }
  if (store == NULL)
    return FALSE;
  if (bulk->check)
    {
      guint64 files, bytes;

      ok = verify_archive (store, &files, &bytes, permille, cancellable,
                           error);
      if (ok)
        {
          bulk->files += files;
          bulk->bytes += bytes;
        }
    }
  else
    {
      gchar *made = extract_archive (store, bulk->folder, permille,
                                     cancellable, error);

      ok = made != NULL;
      if (ok)
        {
          g_free (bulk->last);
          bulk->last = made;
        }
    }
  store_free (store);
  return ok;
}

static gboolean
bulk_work (gpointer data, volatile gint *permille, GCancellable *cancellable,
           GError **error)
{
  Bulk *bulk = data;

  for (; bulk->next < bulk->uris->len; bulk->next++)
    {
      gchar   *path = parse (g_ptr_array_index (bulk->uris, bulk->next), NULL,
                             error);
      gboolean ok;

      g_atomic_int_set (permille, 0);
      ok = path != NULL &&
           bulk_one (bulk, path, permille, cancellable, error);
      g_free (path);
      if (!ok)
        return FALSE;
    }
  return TRUE;
}

static void bulk_start (GtkWindow *window, Bulk *bulk);

static void
bulk_done (GtkWindow *window, gpointer data, const GError *error)
{
  Bulk  *bulk = data;
  gchar *text, *name;

  if (error == NULL)
    {
      if (bulk->check)
        {
          gchar *size = g_format_size (bulk->bytes);

          text = g_strdup_printf (
              _("Read to the end without errors: %" G_GUINT64_FORMAT
                " files, %s"), bulk->files, size);
          host->show_message (window, _("The archive is good"), text);
          g_free (size);
        }
      else
        {
          gchar *shown = g_filename_display_name (bulk->last);

          text = bulk->uris->len == 1
              ? g_strdup_printf (_("Extracted to %s"), shown)
              : g_strdup_printf (_("Extracted %u archives, the last to %s"),
                                 bulk->uris->len, shown);
          g_free (shown);
        }
      host->log_activity (window, text);
      g_free (text);
      return;
    }
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      host->log_activity (window, bulk->check ? _("Check of an archive cancelled")
                                              : _("Extraction cancelled"));
      return;
    }
  if (bulk->closed)
    {
      /* From this one on, with the password: the others are done. */
      const gchar *uri = g_ptr_array_index (bulk->uris, bulk->next);
      GtkWindow   *held = g_object_ref (window);
      Bulk        *again = g_new0 (Bulk, 1);

      *again = *bulk;
      again->uris = g_ptr_array_ref (bulk->uris);
      again->folder = g_strdup (bulk->folder);
      again->last = g_strdup (bulk->last);
      if (host->unlock (window, uri) &&
          !gtk_widget_in_destruction (GTK_WIDGET (held)) &&
          gtk_widget_get_visible (GTK_WIDGET (held)))
        bulk_start (held, again);
      else
        bulk_free (again);
      g_object_unref (held);
      return;
    }
  name = name_of (bulk, bulk->next);
  text = g_strdup_printf ("%s: %s", name, error->message);
  host->log_activity (window, text);
  host->show_message (window, bulk->check ? _("The archive is not good")
                                          : _("Could not extract"), text);
  g_free (text);
  g_free (name);
}

static void
bulk_start (GtkWindow *window, Bulk *bulk)
{
  gchar *name = name_of (bulk, bulk->next), *text;

  if (bulk->uris->len - bulk->next > 1)
    text = g_strdup_printf (_("%u archives"), bulk->uris->len - bulk->next);
  else
    text = g_strdup_printf ("“%s”", name);
  job_start (host, window, bulk->check ? _("Checking") : _("Extracting"), text,
             bulk_work, bulk_done, bulk, bulk_free);
  g_free (text);
  g_free (name);
}

/* The path of a folder of a disk, or NULL. */
static gchar *
local_folder (const gchar *uri)
{
  return uri != NULL && g_str_has_prefix (uri, "file://")
      ? g_filename_from_uri (uri, NULL, NULL) : NULL;
}

static gboolean
check_applies (const McSelection *selection, gpointer user_data)
{
  guint i;

  for (i = 0; i < selection->n_entries; i++)
    {
      gchar *uri = enter (selection->entries[i]);

      if (uri == NULL)
        return FALSE;
      g_free (uri);
    }
  return selection->n_entries > 0;
}

static gboolean
extract_applies (const McSelection *selection, gpointer user_data)
{
  gchar *folder = local_folder (selection->directory_uri);

  g_free (folder);
  return folder != NULL && check_applies (selection, user_data);
}

/* Not when both panels are in the same folder: it is the entry above. */
static gboolean
extract_over_applies (const McSelection *selection, gpointer user_data)
{
  gchar   *uri, *folder;
  gboolean ok;

  if (selection->window == NULL || !check_applies (selection, user_data))
    return FALSE;
  uri = host->other_location (selection->window);
  folder = local_folder (uri);
  ok = folder != NULL && g_strcmp0 (uri, selection->directory_uri) != 0;
  g_free (folder);
  g_free (uri);
  return ok;
}

static void
bulk_begin (const McSelection *selection, gboolean check, gchar *folder)
{
  Bulk *bulk = g_new0 (Bulk, 1);
  guint i;

  bulk->check = check;
  bulk->folder = folder;
  bulk->uris = g_ptr_array_new_with_free_func (g_free);
  for (i = 0; i < selection->n_entries; i++)
    {
      gchar *uri = enter (selection->entries[i]);

      if (uri != NULL)
        g_ptr_array_add (bulk->uris, uri);
    }
  if (bulk->uris->len > 0 && (check || folder != NULL))
    bulk_start (selection->window, bulk);
  else
    bulk_free (bulk);
}

static void
extract_here (const McSelection *selection, gpointer user_data)
{
  bulk_begin (selection, FALSE, local_folder (selection->directory_uri));
}

static void
extract_over (const McSelection *selection, gpointer user_data)
{
  gchar *uri = host->other_location (selection->window);

  bulk_begin (selection, FALSE, local_folder (uri));
  g_free (uri);
}

static void
check_archive (const McSelection *selection, gpointer user_data)
{
  bulk_begin (selection, TRUE, NULL);
}

static const McAction actions[] = {
  { .id = "archives.extract-here", .label = N_ ("Extract Here"),
    .applies = extract_applies, .activate = extract_here },
  { .id = "archives.extract-other", .label = N_ ("Extract to the Other Panel"),
    .applies = extract_over_applies, .activate = extract_over },
  { .id = "archives.check", .label = N_ ("Check Archive"),
    .applies = check_applies, .activate = check_archive },
};

#endif

static const McVfsBatch batch = {
  .begin = batch_begin,
  .changed = batch_changed,
  .set_details = batch_set_details,
  .end = batch_end,
};

#ifdef MC_ARCHIVES_VFS_ONLY
/* For a program that has the provider built in: `register_...` are those of
 * vfs.h, `translate` its own. */
void
mc_archives_register (const gchar *(*translate) (const gchar *text),
                      void (*register_vfs) (const McVfs *vfs),
                      void (*register_batch) (const McVfs *vfs,
                                              const McVfsBatch *batch),
                      void (*register_lock) (const McVfs *vfs,
                                             const McVfsLock *lock))
{
  plugin_translate = translate;
  sweep ();
  register_vfs (&vfs);
  register_batch (&vfs, &batch);
  register_lock (&vfs, &vfs_lock);
}
#else
MC_PLUGIN_DEFINE ("archives", N_ ("Archives as folders, to be changed too"), "1.0")
{
  gsize i;

  host = host_api;
  plugin_translate = host_api->translate;
  sweep ();
  host_api->register_vfs (&vfs);
  host_api->register_vfs_batch (&vfs, &batch);
  host_api->register_vfs_lock (&vfs, &vfs_lock);
  for (i = 0; i < G_N_ELEMENTS (actions); i++)
    host_api->register_action (&actions[i]);
  return TRUE;
}
#endif
