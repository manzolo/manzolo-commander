/* archive-store.c - an archive as a tree of files that can be changed. See
 * archive-store.h. */
#define _GNU_SOURCE             /* newlocale() */
#include "archive-store.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../plugin-i18n.h"
#include "../seven-zip.h"
#include "utf8-names.h"
#ifdef G_OS_WIN32
#include <io.h>
#define fsync _commit
#else
#include <unistd.h>
#define O_BINARY 0
#endif

#define BLOCK (64 * 1024)

/* Which file it is: size, date and, where there is one, inode. */
typedef struct {
  guint64 size;
  gint64  mtime;
  gint64  nanoseconds;
  guint64 inode;
} Identity;

struct _Store {
  gint      refs;
  gchar    *path;
  Identity  identity;
  Node     *top;
  gchar    *read_only;
  gboolean  changed;
  int       format;             /* ARCHIVE_FORMAT_*, the family */
  int       filter;             /* ARCHIVE_FILTER_* */
  StoreLock lock;
  gchar    *password;
  GArray   *pieces;             /* Piece, one for each entry: what 7z writes
                                 * one after the other. NULL: libarchive
                                 * reads this one. Shared by the clones. */
};

typedef struct {
  guint64  size;
  guint32  crc;
  gboolean has_crc;
} Piece;

/* ---- nodes ----------------------------------------------------------------- */

static void
node_free (gpointer data)
{
  Node *node = data;

  if (node->file != NULL)
    g_unlink (node->file);
  g_clear_pointer (&node->children, g_hash_table_unref);
  g_free (node->file);
  g_free (node->target);
  g_free (node->name);
  g_free (node);
}

static Node *
node_new (const gchar *name, gboolean folder)
{
  Node *node = g_new0 (Node, 1);

  node->name = g_strdup (name);
  node->index = -1;
  if (folder)
    {
      node->children = g_hash_table_new_full (g_str_hash, g_str_equal, NULL,
                                              node_free);
      node->mode = 0755;
    }
  else
    node->mode = 0644;
  return node;
}

/* In place of the one with that name, if there is one. */
static void
node_adopt (Node *folder, Node *node)
{
  node->parent = folder;
  g_hash_table_replace (folder->children, node->name, node);
}

/* Takes it out without freeing it. A folder left empty must not vanish: it
 * gets an entry of its own. */
static void
node_detach (Node *node)
{
  Node *folder = node->parent;

  g_hash_table_steal (folder->children, node->name);
  node->parent = NULL;
  if (folder->implied && g_hash_table_size (folder->children) == 0)
    folder->implied = FALSE;
}

gchar *
store_node_path (const Node *node)
{
  GString *path = g_string_new (node->name);

  for (node = node->parent; node != NULL && node->parent != NULL;
       node = node->parent)
    {
      g_string_prepend_c (path, '/');
      g_string_prepend (path, node->name);
    }
  return g_string_free (path, FALSE);
}

gchar *
store_clean_path (const gchar *raw)
{
  gchar  **parts = g_strsplit (raw, "/", -1);
  GString *path = g_string_new (NULL);
  gboolean ok = TRUE;
  guint    i;

  for (i = 0; parts[i] != NULL && ok; i++)
    {
      if (*parts[i] == '\0' || g_str_equal (parts[i], "."))
        continue;
      ok = !g_str_equal (parts[i], "..");
#ifdef G_OS_WIN32
      /* There a name with one of these is a way to somewhere else. */
      ok = ok && strpbrk (parts[i], "\\:") == NULL;
#endif
      if (path->len > 0)
        g_string_append_c (path, '/');
      g_string_append (path, parts[i]);
    }
  g_strfreev (parts);
  return g_string_free (path, !ok);
}

Node *
store_find (Store *store, const gchar *path)
{
  gchar **parts = g_strsplit (path, "/", -1);
  Node   *node = store->top;
  guint   i;

  for (i = 0; parts[i] != NULL && node != NULL; i++)
    if (*parts[i] != '\0')
      node = node->children != NULL
          ? g_hash_table_lookup (node->children, parts[i]) : NULL;
  g_strfreev (parts);
  return node;
}

Node *
store_follow (Store *store, Node *node)
{
  guint hops;

  for (hops = 0; node != NULL && node->is_symlink; hops++)
    {
      gchar **parts;
      Node   *at = node->parent;
      guint   i;

      if (hops > 16 || node->target == NULL || node->target[0] == '/')
        return NULL;
      parts = g_strsplit (node->target, "/", -1);
      for (i = 0; parts[i] != NULL && at != NULL; i++)
        {
          if (*parts[i] == '\0' || g_str_equal (parts[i], "."))
            continue;
          if (g_str_equal (parts[i], ".."))
            at = at->parent;
          else
            at = at->children != NULL
                ? g_hash_table_lookup (at->children, parts[i]) : NULL;
        }
      g_strfreev (parts);
      node = at;
    }
  return node;
}

/* ---- opening ------------------------------------------------------------------ */

static gboolean
identify (const gchar *path, Identity *identity)
{
  GStatBuf s;

  if (g_stat (path, &s) != 0)
    return FALSE;
  identity->size = s.st_size;
  identity->mtime = s.st_mtime;
#ifdef __linux__
  identity->nanoseconds = s.st_mtim.tv_nsec;
#else
  {
    /* stat() counts in seconds there: two changes can fall in one. */
    GFile     *file = g_file_new_for_path (path);
    GFileInfo *info = g_file_query_info (file, "time::modified-usec",
                                         G_FILE_QUERY_INFO_NONE, NULL, NULL);

    identity->nanoseconds = info != NULL
        ? 1000 * (gint64) g_file_info_get_attribute_uint32 (
              info, "time::modified-usec") : 0;
    g_clear_object (&info);
    g_object_unref (file);
  }
#endif
  identity->inode = s.st_ino;
  return TRUE;
}

gboolean
store_is_fresh (const Store *store)
{
  Identity now;

  return identify (store->path, &now) && now.size == store->identity.size &&
         now.mtime == store->identity.mtime &&
         now.nanoseconds == store->identity.nanoseconds &&
         now.inode == store->identity.inode;
}

static void
set_archive_error (GError **error, struct archive *a, const gchar *otherwise)
{
  const gchar *why = archive_error_string (a);

  g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s",
               why != NULL ? why : otherwise);
}

gchar *
store_stamp (const gchar *path)
{
  Identity now;

  return identify (path, &now)
      ? g_strdup_printf ("%" G_GUINT64_FORMAT " %" G_GINT64_FORMAT
                         " %" G_GINT64_FORMAT " %" G_GUINT64_FORMAT,
                         now.size, now.mtime, now.nanoseconds, now.inode)
      : NULL;
}

static struct archive *
open_for_reading (const gchar *path, const gchar *password, int *fd,
                  GError **error)
{
  struct archive *a;

  *fd = g_open (path, O_RDONLY | O_BINARY, 0);
  if (*fd < 0)
    {
      int why = errno;

      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (why), "%s",
                   g_strerror (why));
      return NULL;
    }
  a = archive_read_new ();
  archive_read_support_filter_all (a);
  archive_read_support_format_all (a);
  if (password != NULL)
    archive_read_add_passphrase (a, password);
  if (archive_read_open_fd (a, *fd, BLOCK) != ARCHIVE_OK)
    {
      set_archive_error (error, a, _("It is not an archive"));
      archive_read_free (a);
      close (*fd);
      return NULL;
    }
  return a;
}

static void
make_read_only (Store *store, const gchar *why)
{
  if (store->read_only == NULL)
    store->read_only = g_strdup (why);
}

/* Another one comes with the name of `node`. In most archives the last one
 * counts. 7z tells some names otherwise than they are ("_" for the end of a
 * line): there they are two files, and the first moves over. */
static void
same_name (Store *store, Node *node)
{
  Node  *folder = node->parent;
  gchar *name = NULL;
  guint  n = 1;

  make_read_only (store, _("it has the same name more than once"));
  if (store->pieces == NULL)
    return;
  do
    {
      g_free (name);
      name = g_strdup_printf ("%s (%u)", node->name, ++n);
    }
  while (g_hash_table_contains (folder->children, name));
  g_hash_table_steal (folder->children, node->name);
  g_free (node->name);
  node->name = name;
  node_adopt (folder, node);
}

/* The folder of `path`, made if nothing said it was there. */
static Node *
folder_for (Store *store, const gchar *path, const gchar **name)
{
  gchar **parts = g_strsplit (path, "/", -1);
  Node   *at = store->top;
  guint   i;

  for (i = 0; parts[i] != NULL && parts[i + 1] != NULL; i++)
    {
      Node *next = g_hash_table_lookup (at->children, parts[i]);

      if (next == NULL || next->children == NULL)
        {
          if (next != NULL)
            same_name (store, next);
          next = node_new (parts[i], TRUE);
          next->implied = TRUE;
          node_adopt (at, next);
        }
      at = next;
    }
  g_strfreev (parts);
  *name = strrchr (path, '/') != NULL ? strrchr (path, '/') + 1 : path;
  return at;
}

static void
add_entry (Store *store, struct archive_entry *entry, gint64 index)
{
  const gchar *raw = archive_entry_pathname_utf8 (entry);
  mode_t       type = archive_entry_filetype (entry);
  gchar       *path;
  const gchar *name;
  Node        *folder, *node, *old;

  if (raw == NULL)
    {
      /* Shown as it is written, but nobody knows how to write it again. */
      raw = archive_entry_pathname (entry);
      make_read_only (store, _("it has names in an unknown encoding"));
    }
  path = raw != NULL ? store_clean_path (raw) : NULL;
  if (path == NULL)
    {
      make_read_only (store, _("it has names that lead out of it"));
      return;
    }
  if (*path == '\0')            /* "./": the top itself */
    {
      store->top->index = index;
      g_free (path);
      return;
    }
  folder = folder_for (store, path, &name);
  old = g_hash_table_lookup (folder->children, name);
  /* A folder said twice, or named before by what is in it. */
  if (type == AE_IFDIR && old != NULL && old->children != NULL)
    {
      node = old;
      node->implied = FALSE;
    }
  else
    {
      /* Added again at the end of a tar: the last one counts, but those
       * before it are still in there, and writing it again would drop them. */
      if (old != NULL)
        same_name (store, old);
      node = node_new (name, type == AE_IFDIR);
      node_adopt (folder, node);
    }
  node->index = index;
  node->size = type == AE_IFREG && archive_entry_size (entry) > 0
      ? archive_entry_size (entry) : 0;
  node->mtime = archive_entry_mtime_is_set (entry) ? archive_entry_mtime (entry)
                                                   : 0;
  node->mode = archive_entry_perm (entry);
  if (type == AE_IFLNK)
    {
      const gchar *target = archive_entry_symlink_utf8 (entry);

      node->is_symlink = TRUE;
      node->target = g_strdup (target != NULL ? target
                                              : archive_entry_symlink (entry));
    }
  if (archive_entry_is_encrypted (entry))
    {
      node->encrypted = TRUE;
      make_read_only (store, _("it is protected by a password"));
      if (store->format == ARCHIVE_FORMAT_ZIP || store->pieces != NULL)
        store->lock = STORE_CONTENTS_LOCKED;
    }
  if (archive_entry_hardlink (entry) != NULL)
    make_read_only (store, _("it has files that share their contents"));
  g_free (path);
}

/* What libarchive can write again as it was. A ".zip" only by that name:
 * the documents and the programs that are zips inside want a form of their
 * own. */
static void
check_format (Store *store, struct archive *a)
{
  gchar *lower = g_ascii_strdown (store->path, -1);
  int    n = archive_filter_count (a);

  store->format = archive_format (a) & ARCHIVE_FORMAT_BASE_MASK;
  store->filter = archive_filter_code (a, 0);
  if (store->format == ARCHIVE_FORMAT_ZIP)
    {
      if (!g_str_has_suffix (lower, ".zip") || n > 1)
        make_read_only (store, _("only a plain .zip can be changed"));
    }
  else if (store->format == ARCHIVE_FORMAT_TAR)
    {
      if (n > 2 || (store->filter != ARCHIVE_FILTER_NONE &&
                    store->filter != ARCHIVE_FILTER_GZIP &&
                    store->filter != ARCHIVE_FILTER_BZIP2 &&
                    store->filter != ARCHIVE_FILTER_XZ &&
                    store->filter != ARCHIVE_FILTER_ZSTD))
        make_read_only (store, _("it is compressed in a way that is only read"));
    }
  else if (store->format != ARCHIVE_FORMAT_7ZIP)
    make_read_only (store, _("archives of this kind are only read"));
  g_free (lower);
}

static guint32 crc32_of (guint32 crc, const guchar *data, gsize length);

/* ---- through 7z -------------------------------------------------------------- */

/* One entry of its list, which is `Name = value` lines and an empty one. */
static void
add_listed (Store *store, GHashTable *fields)
{
  struct archive_entry *entry = archive_entry_new ();
  const gchar *path = g_hash_table_lookup (fields, "Path");
  const gchar *attributes = g_hash_table_lookup (fields, "Attributes");
  const gchar *size = g_hash_table_lookup (fields, "Size");
  const gchar *crc = g_hash_table_lookup (fields, "CRC");
  const gchar *modified = g_hash_table_lookup (fields, "Modified");
  const gchar *rights = attributes != NULL ? strchr (attributes, ' ') : NULL;
  gboolean     folder = attributes != NULL &&
                        strchr (attributes, 'D') != NULL &&
                        (rights == NULL ||
                         strchr (attributes, 'D') < rights);
  gboolean     link = rights != NULL && rights[1] == 'l';
  Piece        piece = { 0 };

  if (size != NULL)
    piece.size = g_ascii_strtoull (size, NULL, 10);
  if (crc != NULL && *crc != '\0')
    {
      piece.crc = (guint32) g_ascii_strtoull (crc, NULL, 16);
      piece.has_crc = TRUE;
    }
  archive_entry_set_pathname_utf8 (entry, path);
  archive_entry_set_filetype (entry, folder ? AE_IFDIR
                                            : link ? AE_IFLNK : AE_IFREG);
  archive_entry_set_perm (entry, folder ? 0755 : 0644);
  if (rights != NULL && strlen (rights + 1) == 10)
    {
      guint32 mode = 0;
      guint   i;

      for (i = 0; i < 9; i++)
        if (rights[2 + i] != '-')
          mode |= 0400 >> i;
      archive_entry_set_perm (entry, mode);
    }
  archive_entry_set_size (entry, (gint64) piece.size);
  if (modified != NULL && strlen (modified) >= 19)
    {
      gchar     *iso = g_strndup (modified, 19);
      GTimeZone *here = g_time_zone_new_local ();
      GDateTime *when;

      iso[10] = 'T';
      when = g_date_time_new_from_iso8601 (iso, here);
      if (when != NULL)
        {
          archive_entry_set_mtime (entry, g_date_time_to_unix (when), 0);
          g_date_time_unref (when);
        }
      g_time_zone_unref (here);
      g_free (iso);
    }
  if (g_strcmp0 (g_hash_table_lookup (fields, "Encrypted"), "+") == 0)
    archive_entry_set_is_data_encrypted (entry, 1);
  add_entry (store, entry, store->pieces->len);
  g_array_append_val (store->pieces, piece);
  archive_entry_free (entry);
}

/* A link, for 7z, is a file that holds where it leads. Many are read at
 * once: they come in the order of the list. As many as a command line takes,
 * and none that is no path at all. */
#define MOST_LINKS 1000
#define MOST_NAMES (256 * 1024)
#define LONGEST_LINK 4096

static void
collect_links (const Store *store, Node *folder, GPtrArray *links)
{
  GHashTableIter iter;
  gpointer       child;

  g_hash_table_iter_init (&iter, folder->children);
  while (g_hash_table_iter_next (&iter, NULL, &child))
    if (((Node *) child)->is_symlink)
      {
        if (g_array_index (store->pieces, Piece,
                           ((Node *) child)->index).size <= LONGEST_LINK)
          g_ptr_array_add (links, child);
      }
    else if (((Node *) child)->children != NULL)
      collect_links (store, child, links);
}

static gint
by_place (gconstpointer a, gconstpointer b)
{
  gint64 x = (*(Node *const *) a)->index, y = (*(Node *const *) b)->index;

  return x < y ? -1 : x > y;
}

/* `n` of them, from the `first`. */
static void
read_some_links (Store *store, GPtrArray *links, guint first, guint n,
                 GCancellable *cancellable)
{
  GPtrArray *args = g_ptr_array_new_with_free_func (g_free);
  GString   *all = g_string_new (NULL);
  Seven     *seven;
  gchar      buffer[4096];
  gssize     got;
  gsize      at = 0;
  guint      i;

  for (const gchar *const *a = (const gchar *const[]) {
           "x", "-so", "-bd", "-spd", "--", store->path, NULL }; *a != NULL; a++)
    g_ptr_array_add (args, g_strdup (*a));
  for (i = first; i < first + n; i++)
    g_ptr_array_add (args, store_node_path (g_ptr_array_index (links, i)));
  g_ptr_array_add (args, NULL);
  seven = seven_start ((const gchar *const *) args->pdata, NULL,
                       store->password, NULL);
  while (seven != NULL && all->len <= (gsize) n * LONGEST_LINK &&
         (got = seven_read (seven, buffer, sizeof buffer, cancellable,
                            NULL)) > 0)
    g_string_append_len (all, buffer, got);
  seven_free (seven);
  for (i = first; i < first + n; i++)
    {
      Node        *link = g_ptr_array_index (links, i);
      const Piece *piece = &g_array_index (store->pieces, Piece, link->index);

      /* One that did not come, its name being told otherwise, would give its
       * place to the next: what was read has to be its own. */
      if (piece->size > all->len - at)
        break;
      if (piece->has_crc &&
          crc32_of (0, (const guchar *) all->str + at, piece->size)
              != piece->crc)
        break;
      link->target = g_strndup (all->str + at, piece->size);
      at += piece->size;
    }
  g_ptr_array_unref (args);
  g_string_free (all, TRUE);
}

static void
read_links (Store *store, GCancellable *cancellable)
{
  GPtrArray *links;
  guint      first, n;

  if (store->lock != STORE_OPEN && store->password == NULL)
    return;
  links = g_ptr_array_new ();
  collect_links (store, store->top, links);
  g_ptr_array_sort (links, by_place);
  for (first = 0; first < links->len &&
                  !g_cancellable_is_cancelled (cancellable); first += n)
    {
      gsize names = 0;

      for (n = 0; first + n < links->len && n < MOST_LINKS &&
                  (n == 0 || names < MOST_NAMES); n++)
        {
          gchar *path = store_node_path (g_ptr_array_index (links, first + n));

          names += strlen (path) + 1;
          g_free (path);
        }
      read_some_links (store, links, first, n, cancellable);
    }
  g_ptr_array_unref (links);
}

/* `store` has nothing in it yet. */
static gboolean
list_with_seven (Store *store, GCancellable *cancellable, GError **error)
{
  const gchar *const args[] = { "l", "-slt", "-ba", "-spd", "--", store->path,
                                NULL };
  Seven      *seven = seven_start (args, NULL, store->password, error);
  GString    *text = g_string_new (NULL);
  GHashTable *fields;
  gchar       buffer[16 * 1024], **lines;
  gssize      n;
  gboolean    ok;
  guint       i;

  if (seven == NULL)
    {
      g_string_free (text, TRUE);
      return FALSE;
    }
  while ((n = seven_read (seven, buffer, sizeof buffer, cancellable,
                          error)) > 0)
    g_string_append_len (text, buffer, n);
  if (n == 0)
    {
      ok = seven_finish (seven, NULL);
      if (!ok)
        {
          store->lock = STORE_ALL_LOCKED;
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "%s",
                       store->password != NULL
                           ? _("The password is not right")
                           : _("It is protected by a password"));
        }
    }
  else
    ok = FALSE;
  seven_free (seven);

  store->pieces = g_array_new (FALSE, FALSE, sizeof (Piece));
  store->format = ARCHIVE_FORMAT_7ZIP;
  make_read_only (store, _("it is protected by a password"));
  fields = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  lines = g_strsplit (ok ? text->str : "", "\n", -1);
  for (i = 0; lines[i] != NULL; i++)
    {
      gchar *equals = strstr (lines[i], " =");

      /* A new one starts with its path; what comes before the first is not
       * about the files. */
      if (g_str_has_prefix (lines[i], "Path = "))
        {
          if (g_hash_table_size (fields) > 0)
            add_listed (store, fields);
          g_hash_table_remove_all (fields);
        }
      else if (g_hash_table_size (fields) == 0)
        continue;
      if (equals != NULL)
        g_hash_table_replace (fields,
                              g_strndup (lines[i], equals - lines[i]),
                              g_strdup (equals[2] == ' ' ? equals + 3 : ""));
    }
  if (g_hash_table_size (fields) > 0)
    add_listed (store, fields);
  g_strfreev (lines);
  g_hash_table_unref (fields);
  g_string_free (text, TRUE);
  if (ok)
    read_links (store, cancellable);
  return ok;
}

/* ---- opening, and closing ------------------------------------------------------ */

static Store *
open_utf8 (const gchar *path, const gchar *password, StoreLock *lock,
           GCancellable *cancellable, GError **error)
{
  Store                *store;
  struct archive       *a;
  struct archive_entry *entry;
  gint64                index = 0;
  int                   fd, r;

  store = g_new0 (Store, 1);
  store->refs = 1;
#ifdef G_OS_UNIX
  {
    /* Not the link: that would be replaced by a file. */
    char *real = realpath (path, NULL);

    store->path = g_strdup (real != NULL ? real : path);
    free (real);
  }
#else
  store->path = g_strdup (path);
#endif
  store->password = g_strdup (password);
  store->top = node_new ("", TRUE);
  identify (store->path, &store->identity);
  a = open_for_reading (store->path, password, &fd, error);
  if (a == NULL)
    {
      store_free (store);
      return NULL;
    }
  while ((r = archive_read_next_header (a, &entry)) == ARCHIVE_OK ||
         r == ARCHIVE_WARN)
    {
      if (g_cancellable_set_error_if_cancelled (cancellable, error))
        break;
      if (index == 0)
        check_format (store, a);
      add_entry (store, entry, index++);
      if (archive_read_data_skip (a) == ARCHIVE_FATAL)
        {
          r = ARCHIVE_FATAL;
          break;
        }
    }
  if (r == ARCHIVE_EOF && index == 0)
    check_format (store, a);
  /* A 7z with a password: libarchive stops at the first thing that takes it. */
  if (r != ARCHIVE_EOF && !g_cancellable_is_cancelled (cancellable) &&
      (archive_format (a) & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_7ZIP &&
      archive_read_has_encrypted_entries (a) == 1)
    {
      archive_read_free (a);
      close (fd);
      node_free (store->top);
      store->top = node_new ("", TRUE);
      g_clear_pointer (&store->read_only, g_free);
      if (!seven_available ())
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                       _("It is protected by a password, and opening it "
                         "takes the program 7zip, which is not installed"));
          g_clear_pointer (&store, store_free);
        }
      else if (!list_with_seven (store, cancellable, error))
        {
          *lock = store->lock;
          g_clear_pointer (&store, store_free);
        }
      else
        {
          /* The names too, if they could not be read without. */
          *lock = store->lock;
        }
      return store;
    }
  /* A damaged end still leaves what was read worth showing. */
  if (r != ARCHIVE_EOF)
    make_read_only (store, _("it is damaged, or cut short"));
  if (g_cancellable_is_cancelled (cancellable) ||
      (r == ARCHIVE_FATAL && index == 0))
    {
      if (error != NULL && *error == NULL)
        set_archive_error (error, a, _("The archive cannot be read"));
      g_clear_pointer (&store, store_free);
    }
  archive_read_free (a);
  close (fd);
  if (store != NULL && store->read_only == NULL)
    {
      gchar *dir = g_path_get_dirname (store->path);

      if (g_access (store->path, W_OK) != 0 || g_access (dir, W_OK) != 0)
        make_read_only (store, _("you may not write there"));
      g_free (dir);
    }
  if (store != NULL)
    *lock = store->lock;
  return store;
}

Store *
store_open_with (const gchar *path, const gchar *password, StoreLock *lock,
                 GCancellable *cancellable, GError **error)
{
  Store    *store;
  StoreLock found = STORE_OPEN;

  WITH_UTF8 (store, open_utf8 (path, password, &found, cancellable, error));
  if (lock != NULL)
    *lock = found;
  return store;
}

Store *
store_open (const gchar *path, GCancellable *cancellable, GError **error)
{
  return store_open_with (path, NULL, NULL, cancellable, error);
}

void
store_free (Store *store)
{
  if (store == NULL || !g_atomic_int_dec_and_test (&store->refs))
    return;
  node_free (store->top);
  g_clear_pointer (&store->pieces, g_array_unref);
  g_free (store->password);
  g_free (store->read_only);
  g_free (store->path);
  g_free (store);
}

Store *
store_ref (Store *store)
{
  g_atomic_int_inc (&store->refs);
  return store;
}

static Node *
node_clone (const Node *node)
{
  Node *copy = g_new0 (Node, 1);

  *copy = *node;
  copy->name = g_strdup (node->name);
  copy->target = g_strdup (node->target);
  copy->file = NULL;
  copy->parent = NULL;
  if (node->children != NULL)
    {
      GHashTableIter iter;
      gpointer       child;

      copy->children = g_hash_table_new_full (g_str_hash, g_str_equal, NULL,
                                              node_free);
      g_hash_table_iter_init (&iter, node->children);
      while (g_hash_table_iter_next (&iter, NULL, &child))
        node_adopt (copy, node_clone (child));
    }
  return copy;
}

Store *
store_clone (const Store *store)
{
  Store *copy = g_new0 (Store, 1);

  g_assert (!store->changed);   /* what was put there has one owner */
  *copy = *store;
  copy->refs = 1;
  copy->path = g_strdup (store->path);
  copy->read_only = g_strdup (store->read_only);
  copy->password = g_strdup (store->password);
  if (store->pieces != NULL)
    g_array_ref (store->pieces);
  copy->top = node_clone (store->top);
  return copy;
}

const gchar *
store_path (const Store *store)
{
  return store->path;
}

StoreLock
store_get_lock (const Store *store)
{
  return store->lock;
}

const gchar *
store_get_password (const Store *store)
{
  return store->password;
}

gboolean
store_needs_seven (const Store *store)
{
  return store->pieces != NULL;
}

const gchar *
store_read_only (const Store *store)
{
  return store->read_only;
}

gboolean
store_is_changed (const Store *store)
{
  return store->changed;
}

/* ---- the changes ---------------------------------------------------------------- */

static gboolean
check_writable (Store *store, GError **error)
{
  if (store->read_only == NULL)
    return TRUE;
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_READ_ONLY,
               _("This archive cannot be changed: %s"), store->read_only);
  return FALSE;
}

/* The folder where `path` is to be, which must be there, and the name. */
static Node *
place_for (Store *store, const gchar *path, const gchar **name, GError **error)
{
  const gchar *slash = strrchr (path, '/');
  gchar       *above = slash != NULL ? g_strndup (path, slash - path)
                                     : g_strdup ("");
  Node        *folder = store_find (store, above);

  g_free (above);
  *name = slash != NULL ? slash + 1 : path;
  if (folder == NULL || folder->children == NULL || **name == '\0')
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                   _("There is no such folder in the archive"));
      return NULL;
    }
  return folder;
}

static void
set_exists_error (GError **error, const gchar *name)
{
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
               _("“%s” is already in the archive"), name);
}

gboolean
store_make_folder (Store *store, const gchar *path, GError **error)
{
  const gchar *name;
  Node        *folder, *node;

  if (!check_writable (store, error) ||
      (folder = place_for (store, path, &name, error)) == NULL)
    return FALSE;
  if (g_hash_table_contains (folder->children, name))
    {
      set_exists_error (error, name);
      return FALSE;
    }
  node = node_new (name, TRUE);
  node->mtime = g_get_real_time () / G_USEC_PER_SEC;
  node_adopt (folder, node);
  store->changed = TRUE;
  return TRUE;
}

gboolean
store_put_file (Store *store, const gchar *path, const gchar *file,
                gboolean overwrite, GError **error)
{
  const gchar *name;
  Node        *folder, *node, *old;
  GStatBuf     s;

  if (!check_writable (store, error) ||
      (folder = place_for (store, path, &name, error)) == NULL)
    return FALSE;
  old = g_hash_table_lookup (folder->children, name);
  if (old != NULL && (!overwrite || old->children != NULL))
    {
      set_exists_error (error, name);
      return FALSE;
    }
  if (g_stat (file, &s) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "%s",
                   g_strerror (errno));
      return FALSE;
    }
  node = node_new (name, FALSE);
  node->file = g_strdup (file);
  node->size = s.st_size;
  node->mtime = g_get_real_time () / G_USEC_PER_SEC;
  node_adopt (folder, node);
  store->changed = TRUE;
  return TRUE;
}

gboolean
store_remove (Store *store, const gchar *path, GError **error)
{
  Node *node;

  if (!check_writable (store, error))
    return FALSE;
  node = store_find (store, path);
  if (node == NULL || node == store->top)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                   _("It is not in the archive"));
      return FALSE;
    }
  if (node->children != NULL && g_hash_table_size (node->children) > 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY,
                   _("“%s” is not empty"), node->name);
      return FALSE;
    }
  node_detach (node);
  node_free (node);
  store->changed = TRUE;
  return TRUE;
}

static void
set_renamed (Node *node)
{
  GHashTableIter iter;
  gpointer       child;

  node->renamed = TRUE;
  if (node->children == NULL)
    return;
  g_hash_table_iter_init (&iter, node->children);
  while (g_hash_table_iter_next (&iter, NULL, &child))
    set_renamed (child);
}

gboolean
store_move (Store *store, const gchar *from, const gchar *to,
            gboolean overwrite, GError **error)
{
  Node        *node, *folder, *old, *at;
  const gchar *name;

  if (!check_writable (store, error))
    return FALSE;
  node = store_find (store, from);
  if (node == NULL || node == store->top)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                   _("It is not in the archive"));
      return FALSE;
    }
  folder = place_for (store, to, &name, error);
  if (folder == NULL)
    return FALSE;
  for (at = folder; at != NULL; at = at->parent)
    if (at == node)
      {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                     _("“%s” cannot go inside itself"), node->name);
        return FALSE;
      }
  old = g_hash_table_lookup (folder->children, name);
  if (old == node)
    return TRUE;
  if (old != NULL && (!overwrite || old->children != NULL))
    {
      set_exists_error (error, name);
      return FALSE;
    }
  node_detach (node);
  g_free (node->name);
  node->name = g_strdup (name);
  node_adopt (folder, node);
  set_renamed (node);
  store->changed = TRUE;
  return TRUE;
}

void
store_set_details (Store *store, const gchar *path, gint64 mtime,
                   guint32 mode)
{
  Node *node = store_find (store, path);

  if (node == NULL || node->index >= 0)
    return;
  if (mtime != 0)
    node->mtime = mtime;
  if (mode != 0)
    node->mode = mode & 0777;
}

/* ---- writing -------------------------------------------------------------------------- */

typedef struct {
  struct archive *out;
  gchar          *buffer;
  GCancellable   *cancellable;
  GError        **error;
} Writing;

static gboolean
write_header (Writing *w, struct archive_entry *entry)
{
  /* A warning is something that would not be as it was. */
  if (archive_write_header (w->out, entry) == ARCHIVE_OK)
    return TRUE;
  set_archive_error (w->error, w->out, _("An entry could not be written"));
  return FALSE;
}

static gboolean
write_block (Writing *w, gsize n)
{
  if (g_cancellable_set_error_if_cancelled (w->cancellable, w->error))
    return FALSE;
  if (archive_write_data (w->out, w->buffer, n) == (la_ssize_t) n)
    return TRUE;
  set_archive_error (w->error, w->out, _("The contents could not be written"));
  return FALSE;
}

static void
collect_kept (Node *node, GHashTable *kept)
{
  GHashTableIter iter;
  gpointer       child;

  if (node->index >= 0)
    g_hash_table_insert (kept, &node->index, node);
  if (node->children == NULL)
    return;
  g_hash_table_iter_init (&iter, node->children);
  while (g_hash_table_iter_next (&iter, NULL, &child))
    collect_kept (child, kept);
}

/* The entries that stay, in the order they were, as they were. */
static gboolean
copy_kept (Store *store, Writing *w)
{
  GHashTable           *kept = g_hash_table_new (g_int64_hash, g_int64_equal);
  struct archive       *in;
  struct archive_entry *entry;
  gint64                index = 0;
  gboolean              ok = TRUE;
  int                   fd, r = ARCHIVE_OK;

  collect_kept (store->top, kept);
  in = open_for_reading (store->path, store->password, &fd, w->error);
  if (in == NULL)
    {
      g_hash_table_unref (kept);
      return FALSE;
    }
  while (ok && ((r = archive_read_next_header (in, &entry)) == ARCHIVE_OK ||
                r == ARCHIVE_WARN))
    {
      const Node *node = g_hash_table_lookup (kept, &index);
      gint64      left;

      index++;
      if (node == NULL)
        continue;
      if (node->renamed)
        {
          gchar *path = store_node_path (node);
          gchar *named = node->children != NULL
              ? g_strconcat (path, "/", NULL) : g_strdup (path);

          archive_entry_set_pathname_utf8 (entry, named);
          g_free (named);
          g_free (path);
        }
      archive_entry_sparse_clear (entry);
      ok = write_header (w, entry);
      left = archive_entry_filetype (entry) == AE_IFREG
          ? archive_entry_size (entry) : 0;
      while (ok && left > 0)
        {
          la_ssize_t n = archive_read_data (in, w->buffer, BLOCK);

          if (n <= 0)
            {
              set_archive_error (w->error, in, _("The archive is cut short"));
              ok = FALSE;
              break;
            }
          ok = write_block (w, n);
          left -= n;
        }
    }
  if (ok && r != ARCHIVE_EOF)
    {
      set_archive_error (w->error, in, _("The archive could not be read again"));
      ok = FALSE;
    }
  archive_read_free (in);
  close (fd);
  g_hash_table_unref (kept);
  return ok;
}

static gint
by_name (gconstpointer a, gconstpointer b)
{
  return strcmp ((*(Node *const *) a)->name, (*(Node *const *) b)->name);
}

static gboolean
write_contents (const Node *node, Writing *w)
{
  gint64   left = node->size;
  gboolean ok = TRUE;
  int      fd = g_open (node->file, O_RDONLY | O_BINARY, 0);

  while (ok && fd >= 0 && left > 0)
    {
      gssize n = read (fd, w->buffer, MIN (left, BLOCK));

      if (n <= 0)
        break;
      ok = write_block (w, n);
      left -= n;
    }
  if (fd >= 0)
    close (fd);
  if (ok && (fd < 0 || left > 0))
    {
      g_set_error (w->error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("“%s” could not be read"), node->name);
      ok = FALSE;
    }
  return ok;
}

/* Then the new ones, in the order of their names. */
static gboolean
write_new (Node *folder, Writing *w)
{
  GPtrArray     *nodes = g_ptr_array_new ();
  GHashTableIter iter;
  gpointer       child;
  gboolean       ok = TRUE;
  guint          i;

  g_hash_table_iter_init (&iter, folder->children);
  while (g_hash_table_iter_next (&iter, NULL, &child))
    g_ptr_array_add (nodes, child);
  g_ptr_array_sort (nodes, by_name);
  for (i = 0; i < nodes->len && ok; i++)
    {
      Node *node = g_ptr_array_index (nodes, i);

      if (node->index < 0 && !node->implied)
        {
          struct archive_entry *entry = archive_entry_new ();
          gchar                *path = store_node_path (node);
          gchar                *named = node->children != NULL
              ? g_strconcat (path, "/", NULL) : g_strdup (path);

          archive_entry_set_pathname_utf8 (entry, named);
          archive_entry_set_filetype (entry, node->children != NULL ? AE_IFDIR
                                                                    : AE_IFREG);
          archive_entry_set_perm (entry, node->mode);
          archive_entry_set_size (entry, node->size);
          archive_entry_set_mtime (entry, node->mtime, 0);
          ok = write_header (w, entry) &&
               (node->file == NULL || write_contents (node, w));
          archive_entry_free (entry);
          g_free (named);
          g_free (path);
        }
      if (ok && node->children != NULL)
        ok = write_new (node, w);
    }
  g_ptr_array_unref (nodes);
  return ok;
}

/* The same kind of archive as the one that was read. */
static struct archive *
writer_like (const Store *store)
{
  struct archive *out = archive_write_new ();

  if (store->format == ARCHIVE_FORMAT_ZIP)
    {
      archive_write_set_format_zip (out);
      archive_write_set_options (out, "zip:hdrcharset=UTF-8");
    }
  else if (store->format == ARCHIVE_FORMAT_7ZIP)
    archive_write_set_format_7zip (out);
  else
    {
      archive_write_set_format_pax_restricted (out);
      switch (store->filter)
        {
        case ARCHIVE_FILTER_GZIP:
          archive_write_add_filter_gzip (out);
          break;
        case ARCHIVE_FILTER_BZIP2:
          archive_write_add_filter_bzip2 (out);
          break;
        case ARCHIVE_FILTER_XZ:
          archive_write_add_filter_xz (out);
          break;
        case ARCHIVE_FILTER_ZSTD:
          archive_write_add_filter_zstd (out);
          break;
        default:
          break;
        }
    }
  return out;
}

static gboolean
commit_utf8 (Store *store, GCancellable *cancellable, GError **error)
{
  gchar   *dir, *part;
  int      fd;
  gboolean ok;
  GStatBuf old;
  Writing  w = { NULL, NULL, cancellable, error };

  if (!store->changed)
    return TRUE;
  if (!check_writable (store, error))
    return FALSE;
  if (!store_is_fresh (store) || g_stat (store->path, &old) != 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG,
                   _("The archive was changed by another program meanwhile"));
      return FALSE;
    }

  dir = g_path_get_dirname (store->path);
  part = g_build_filename (dir, ".mc-part-XXXXXX", NULL);
  fd = g_mkstemp_full (part, O_RDWR | O_BINARY, 0600);
  if (fd < 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "%s",
                   g_strerror (errno));
      g_free (part);
      g_free (dir);
      return FALSE;
    }
  w.out = writer_like (store);
  w.buffer = g_malloc (BLOCK);
  ok = archive_write_open_fd (w.out, fd) == ARCHIVE_OK;
  if (!ok)
    set_archive_error (error, w.out, _("The new archive could not be started"));
  ok = ok && copy_kept (store, &w) && write_new (store->top, &w);
  if (ok && archive_write_close (w.out) != ARCHIVE_OK)
    {
      set_archive_error (error, w.out, _("The new archive could not be finished"));
      ok = FALSE;
    }
  if (!ok)
    archive_write_fail (w.out);
  archive_write_free (w.out);
  g_free (w.buffer);
  if (ok && fsync (fd) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "%s",
                   g_strerror (errno));
      ok = FALSE;
    }
  close (fd);
  if (ok && (g_cancellable_set_error_if_cancelled (cancellable, error)))
    ok = FALSE;
  if (ok && !store_is_fresh (store))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG,
                   _("The archive was changed by another program meanwhile"));
      ok = FALSE;
    }
  if (ok)
    {
      g_chmod (part, old.st_mode & 07777);
      if (g_rename (part, store->path) != 0)
        {
          g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "%s",
                       g_strerror (errno));
          ok = FALSE;
        }
    }
  if (!ok)
    g_unlink (part);
  else
    store->changed = FALSE;
  g_free (part);
  g_free (dir);
  return ok;
}

gboolean
store_commit (Store *store, GCancellable *cancellable, GError **error)
{
  gboolean ok;

  WITH_UTF8 (ok, commit_utf8 (store, cancellable, error));
  return ok;
}

/* ---- reading a file ----------------------------------------------------------------- */

struct _Reader {
  struct archive *a;            /* or, if NULL: */
  Seven          *seven;
  guint64         left;         /* of the entry it is in */
  guint32         crc;          /* of what came out of it */
  int             fd;
  gchar          *path;
  Identity        identity;
  gint64          next;         /* the entry that comes next */
};

void
reader_free (Reader *reader)
{
  if (reader == NULL)
    return;
  if (reader->a != NULL)
    {
      archive_read_free (reader->a);
      close (reader->fd);
    }
  seven_free (reader->seven);
  g_free (reader->path);
  g_free (reader);
}

static guint32
crc32_of (guint32 crc, const guchar *data, gsize length)
{
  static gsize   once;
  static guint32 table[256];

  if (g_once_init_enter (&once))
    {
      guint32 i, bit, value;

      for (i = 0; i < 256; i++)
        {
          for (value = i, bit = 0; bit < 8; bit++)
            value = (value >> 1) ^ ((value & 1) != 0 ? 0xedb88320u : 0);
          table[i] = value;
        }
      g_once_init_leave (&once, 1);
    }
  for (crc = ~crc; length > 0; length--)
    crc = table[(crc ^ *data++) & 0xff] ^ (crc >> 8);
  return ~crc;
}

typedef struct {
  GInputStream parent;
  Reader      *reader;
  Reader     **kept;
  Piece        piece;           /* what it reads, if 7z does */
} EntryStream;

typedef struct {
  GInputStreamClass parent_class;
} EntryStreamClass;

G_DEFINE_TYPE (EntryStream, entry_stream, G_TYPE_INPUT_STREAM)

/* Some of the entry 7z is writing. */
static gssize
read_seven (EntryStream *s, void *buffer, gsize count,
            GCancellable *cancellable, GError **error)
{
  Reader *reader = s->reader;
  gssize  n;

  if (reader->left == 0 || count == 0)
    return 0;
  n = seven_read (reader->seven, buffer, MIN (count, reader->left),
                  cancellable, error);
  if (n > 0)
    {
      reader->left -= n;
      reader->crc = crc32_of (reader->crc, buffer, n);
    }
  if (n == 0 || (n > 0 && reader->left == 0 && s->piece.has_crc &&
                 reader->crc != s->piece.crc))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                   _("The password is not right, or the archive is damaged"));
      return -1;
    }
  return n;
}

static gssize
entry_stream_read (GInputStream *stream, void *buffer, gsize count,
                   GCancellable *cancellable, GError **error)
{
  EntryStream *s = (EntryStream *) stream;
  la_ssize_t   n;

  if (g_cancellable_set_error_if_cancelled (cancellable, error))
    return -1;
  if (s->reader->seven != NULL)
    return read_seven (s, buffer, count, cancellable, error);
  do
    n = archive_read_data (s->reader->a, buffer, count);
  while (n == ARCHIVE_RETRY);
  if (n < 0)
    {
      set_archive_error (error, s->reader->a, _("The contents cannot be read"));
      return -1;
    }
  return n;
}

static gboolean
entry_stream_close (GInputStream *stream, GCancellable *cancellable,
                    GError **error)
{
  EntryStream *s = (EntryStream *) stream;

  if (s->kept != NULL && s->reader != NULL)
    {
      reader_free (*s->kept);
      *s->kept = g_steal_pointer (&s->reader);
    }
  g_clear_pointer (&s->reader, reader_free);
  return TRUE;
}

static void
entry_stream_class_init (EntryStreamClass *class)
{
  GInputStreamClass *stream_class = G_INPUT_STREAM_CLASS (class);

  stream_class->read_fn = entry_stream_read;
  stream_class->close_fn = entry_stream_close;
}

static void
entry_stream_init (EntryStream *stream)
{
}

/* Past what comes before `index`, to where it starts. */
static gboolean
skip_seven (Store *store, Reader *reader, gint64 index,
            GCancellable *cancellable, GError **error)
{
  guchar *buffer = g_malloc (BLOCK);
  gssize  n = 1;

  while (n > 0 && (reader->left > 0 || reader->next < index))
    if (reader->left == 0)
      reader->left = g_array_index (store->pieces, Piece,
                                    reader->next++).size;
    else if ((n = seven_read (reader->seven, buffer,
                              MIN (reader->left, BLOCK), cancellable,
                              error)) > 0)
      reader->left -= n;
  g_free (buffer);
  if (n == 0)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                 _("The password is not right, or the archive is damaged"));
  return n > 0;
}

static GInputStream *
read_utf8 (Store *store, const Node *node, Reader **kept,
           GCancellable *cancellable, GError **error)
{
  Reader               *reader = NULL;
  struct archive_entry *entry;
  EntryStream          *stream;

  if (node->file != NULL)
    {
      GFile            *file = g_file_new_for_path (node->file);
      GFileInputStream *in = g_file_read (file, cancellable, error);

      g_object_unref (file);
      return in != NULL ? G_INPUT_STREAM (in) : NULL;
    }
  if (node->encrypted && store->password == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                   _("“%s” is protected by a password"), node->name);
      return NULL;
    }
  if (kept != NULL && *kept != NULL && (*kept)->next <= node->index &&
      g_str_equal ((*kept)->path, store->path) &&
      memcmp (&(*kept)->identity, &store->identity, sizeof (Identity)) == 0)
    reader = g_steal_pointer (kept);
  if (reader == NULL && store->pieces != NULL)
    {
      const gchar *const args[] = { "x", "-so", "-bd", "-spd", "--",
                                    store->path, NULL };
      Seven *seven = seven_start (args, NULL, store->password, error);

      if (seven == NULL)
        return NULL;
      reader = g_new0 (Reader, 1);
      reader->seven = seven;
      reader->path = g_strdup (store->path);
      reader->identity = store->identity;
    }
  if (reader == NULL)
    {
      int             fd;
      struct archive *a = open_for_reading (store->path, store->password, &fd,
                                            error);

      if (a == NULL)
        return NULL;
      reader = g_new0 (Reader, 1);
      reader->a = a;
      reader->fd = fd;
      reader->path = g_strdup (store->path);
      reader->identity = store->identity;
    }
  if (reader->seven != NULL)
    {
      if (!skip_seven (store, reader, node->index, cancellable, error))
        {
          reader_free (reader);
          return NULL;
        }
      stream = g_object_new (entry_stream_get_type (), NULL);
      stream->piece = g_array_index (store->pieces, Piece, reader->next++);
      reader->left = stream->piece.size;
      reader->crc = 0;
      stream->reader = reader;
      stream->kept = kept;
      return G_INPUT_STREAM (stream);
    }
  while (reader->next <= node->index)
    {
      int r = archive_read_next_header (reader->a, &entry);

      if (g_cancellable_set_error_if_cancelled (cancellable, error))
        {
          reader_free (reader);
          return NULL;
        }
      if (r != ARCHIVE_OK && r != ARCHIVE_WARN)
        {
          set_archive_error (error, reader->a, _("The archive cannot be read"));
          reader_free (reader);
          return NULL;
        }
      /* The contents of a file that shares them are with the first. */
      if (reader->next++ == node->index &&
          archive_entry_hardlink (entry) != NULL)
        {
          gchar *path = store_clean_path (archive_entry_hardlink (entry));
          Node  *first = path != NULL ? store_find (store, path) : NULL;

          g_free (path);
          reader_free (reader);
          if (first == NULL || first == node || first->index >= node->index)
            {
              g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                           _("The contents of “%s” are not in the archive"),
                           node->name);
              return NULL;
            }
          return read_utf8 (store, first, kept, cancellable, error);
        }
    }
  stream = g_object_new (entry_stream_get_type (), NULL);
  stream->reader = reader;
  stream->kept = kept;
  return G_INPUT_STREAM (stream);
}

GInputStream *
store_read (Store *store, const Node *node, Reader **kept,
            GCancellable *cancellable, GError **error)
{
  GInputStream *stream;

  WITH_UTF8 (stream, read_utf8 (store, node, kept, cancellable, error));
  return stream;
}

/* ---- is it the right password? ------------------------------------------------------ */

/* The one that is read soonest: in a zip the smallest, each being on its
 * own; in a 7z the first. An empty one only if there is nothing else: it
 * says less. */
static gboolean
better_witness (const Store *store, const Node *a, const Node *b)
{
  if ((a->size > 0) != (b->size > 0))
    return a->size > 0;
  return store->pieces != NULL ? a->index < b->index : a->size < b->size;
}

static void
find_witness (Store *store, Node *folder, Node **best)
{
  GHashTableIter iter;
  gpointer       data;

  g_hash_table_iter_init (&iter, folder->children);
  while (g_hash_table_iter_next (&iter, NULL, &data))
    {
      Node *node = data;

      if (node->children != NULL)
        find_witness (store, node, best);
      else if (node->encrypted && !node->is_symlink &&
               (*best == NULL || better_witness (store, node, *best)))
        *best = node;
    }
}

gboolean
store_try_password (const gchar *path, const gchar *password,
                    GCancellable *cancellable, GError **error)
{
  Store        *store = store_open_with (path, password, NULL, cancellable,
                                         error);
  Node         *witness = NULL;
  GInputStream *stream;
  guchar       *buffer;
  gssize        n = 0;

  if (store == NULL)
    return FALSE;
  find_witness (store, store->top, &witness);
  if (witness != NULL)
    {
      buffer = g_malloc (BLOCK);
      stream = store_read (store, witness, NULL, cancellable, NULL);
      n = stream != NULL ? 1 : -1;
      while (n > 0)
        n = g_input_stream_read (stream, buffer, BLOCK, cancellable, NULL);
      g_clear_object (&stream);
      g_free (buffer);
    }
  store_free (store);
  if (n < 0 && !g_cancellable_set_error_if_cancelled (cancellable, error))
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "%s",
                 _("The password is not right"));
  return n == 0;
}
