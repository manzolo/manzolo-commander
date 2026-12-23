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

#include "archive-store.h"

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
    store = store_open (path, cancellable, error);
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
  Node      *node = store != NULL ? find (store, inner, error) : NULL;
  GPtrArray *entries = NULL;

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

static const McVfsBatch batch = {
  .begin = batch_begin,
  .changed = batch_changed,
  .set_details = batch_set_details,
  .end = batch_end,
};

MC_PLUGIN_DEFINE ("archives", N_ ("Archives as folders, to be changed too"), "1.0")
{
  plugin_translate = host_api->translate;
  sweep ();
  host_api->register_vfs (&vfs);
  host_api->register_vfs_batch (&vfs, &batch);
  return TRUE;
}
