/* vfs-gio.c - the built-in provider: everything GIO can reach.
 *
 * That is the local file system and, where GVfs is installed, the network:
 * sftp://, ftp://, smb://, dav://... The program needs nothing more than GIO
 * for them; mounting a location that asks for it is done by the panel.
 */
#include "vfs.h"
#include "i18n.h"

#include <string.h>

#define ATTRIBUTES \
  "standard::name,standard::type,standard::is-symlink,standard::is-hidden," \
  "standard::size,standard::target-uri,time::modified,unix::mode," \
  "standard::fast-content-type"

static McEntry *
entry_from_info (GFile *file, GFileInfo *info)
{
  McEntry    *entry = g_new0 (McEntry, 1);
  GFileType   type = g_file_info_get_attribute_uint32 (info, "standard::type");
  const gchar *target;

  entry->name = g_strdup (g_file_info_get_name (info));
  entry->uri = g_file_get_uri (file);
  entry->is_symlink =
      g_file_info_get_attribute_boolean (info, "standard::is-symlink");
  entry->is_hidden =
      g_file_info_get_attribute_boolean (info, "standard::is-hidden") ||
      entry->name[0] == '.';
  entry->size = g_file_info_get_attribute_uint64 (info, "standard::size");
  entry->mtime = g_file_info_get_attribute_uint64 (info, "time::modified");
  entry->mode = g_file_info_get_attribute_uint32 (info, "unix::mode");
  entry->content_type = g_strdup (g_file_info_get_attribute_string (
      info, "standard::fast-content-type"));
  entry->is_dir = type == G_FILE_TYPE_DIRECTORY;

  /* The listing does not follow links: ask where this one leads. */
  if (entry->is_symlink)
    entry->is_dir = g_file_query_file_type (file, G_FILE_QUERY_INFO_NONE,
                                            NULL) == G_FILE_TYPE_DIRECTORY;

  /* Network neighbourhoods list their servers and shares as shortcuts. */
  target = g_file_info_get_attribute_string (info, "standard::target-uri");
  if ((type == G_FILE_TYPE_SHORTCUT || type == G_FILE_TYPE_MOUNTABLE) &&
      target != NULL)
    {
      g_free (entry->uri);
      entry->uri = g_strdup (target);
      entry->is_dir = TRUE;
    }
  return entry;
}

static gboolean
gio_handles (const gchar *uri)
{
  return TRUE;
}

static GPtrArray *
gio_list (const gchar *uri, GCancellable *cancellable, GError **error)
{
  GFile           *dir = g_file_new_for_uri (uri);
  GFileEnumerator *enumerator;
  GPtrArray       *entries;
  GFileInfo       *info;
  GError          *local_error = NULL;

  enumerator = g_file_enumerate_children (dir, ATTRIBUTES,
                                          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                          cancellable, error);
  if (enumerator == NULL)
    {
      g_object_unref (dir);
      return NULL;
    }

  entries = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  while ((info = g_file_enumerator_next_file (enumerator, cancellable,
                                              &local_error)) != NULL)
    {
      GFile *child = g_file_enumerator_get_child (enumerator, info);

      g_ptr_array_add (entries, entry_from_info (child, info));
      g_object_unref (child);
      g_object_unref (info);
    }
  g_object_unref (enumerator);
  g_object_unref (dir);

  if (local_error != NULL)
    {
      g_propagate_error (error, local_error);
      g_ptr_array_unref (entries);
      return NULL;
    }
  return entries;
}

static McEntry *
gio_stat (const gchar *uri, GCancellable *cancellable, GError **error)
{
  GFile     *file = g_file_new_for_uri (uri);
  GFileInfo *info = g_file_query_info (file, ATTRIBUTES,
                                       G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                       cancellable, error);
  McEntry   *entry = NULL;

  if (info != NULL)
    {
      entry = entry_from_info (file, info);
      g_object_unref (info);
    }
  g_object_unref (file);
  return entry;
}

/* ---- archives, through GVfs ----------------------------------------------
 *
 * GVfs can mount an archive and show what is inside, read-only, at
 * "archive://<the archive's own location, escaped twice>/". Where it is
 * installed, Enter on an archive goes in without any plugin.
 */

#define ARCHIVE_SCHEME "archive://"

static gboolean
gvfs_has_archives (void)
{
  const gchar *const *schemes =
      g_vfs_get_supported_uri_schemes (g_vfs_get_default ());

  return schemes != NULL && g_strv_contains (schemes, "archive");
}

static gboolean
looks_like_archive (const gchar *name)
{
  static const gchar *const suffixes[] = {
    ".zip", ".tar", ".tar.gz", ".tgz", ".tar.xz", ".txz", ".tar.bz2",
    ".tbz2", ".tar.zst", ".7z", ".rar", ".iso", ".cpio", ".jar",
  };
  gchar   *lower = g_ascii_strdown (name, -1);
  gboolean found = FALSE;
  gsize    i;

  for (i = 0; i < G_N_ELEMENTS (suffixes) && !found; i++)
    found = g_str_has_suffix (lower, suffixes[i]);
  g_free (lower);
  return found;
}

static gchar *
gio_enter (const McEntry *entry)
{
  gchar *once, *twice, *uri;

  if (entry->is_dir || !looks_like_archive (entry->name) ||
      !gvfs_has_archives ())
    return NULL;

  once = g_uri_escape_string (entry->uri, NULL, FALSE);
  twice = g_uri_escape_string (once, NULL, FALSE);
  uri = g_strconcat (ARCHIVE_SCHEME, twice, "/", NULL);
  g_free (once);
  g_free (twice);
  return uri;
}

/* From the top of an archive, the way out: the folder the archive is in. */
static gchar *
archive_container (const gchar *uri)
{
  const gchar *host = uri + strlen (ARCHIVE_SCHEME);
  const gchar *end = strchr (host, '/');
  gchar       *escaped = end != NULL ? g_strndup (host, end - host)
                                     : g_strdup (host);
  gchar       *once = g_uri_unescape_string (escaped, NULL);
  gchar       *inner = once != NULL ? g_uri_unescape_string (once, NULL)
                                    : NULL;
  gchar       *result = NULL;

  if (inner != NULL)
    {
      GFile *archive = g_file_new_for_uri (inner);
      GFile *folder = g_file_get_parent (archive);

      if (folder != NULL)
        {
          result = g_file_get_uri (folder);
          g_object_unref (folder);
        }
      g_object_unref (archive);
    }
  g_free (inner);
  g_free (once);
  g_free (escaped);
  return result;
}

static gchar *
gio_get_parent (const gchar *uri)
{
  GFile *file = g_file_new_for_uri (uri);
  GFile *parent = g_file_get_parent (file);
  gchar *result = parent != NULL ? g_file_get_uri (parent) : NULL;

  g_clear_object (&parent);
  g_object_unref (file);

  if (result == NULL && g_str_has_prefix (uri, ARCHIVE_SCHEME))
    result = archive_container (uri);
  return result;
}

static gchar *
gio_get_child (const gchar *uri, const gchar *name)
{
  GFile *file = g_file_new_for_uri (uri);
  GFile *child = g_file_get_child (file, name);
  gchar *result = g_file_get_uri (child);

  g_object_unref (child);
  g_object_unref (file);
  return result;
}

static gchar *
gio_display_name (const gchar *uri)
{
  GFile *file = g_file_new_for_uri (uri);
  gchar *result = g_file_get_parse_name (file);

  g_object_unref (file);
  return result;
}

static GInputStream *
gio_open_read (const gchar *uri, GCancellable *cancellable, GError **error)
{
  GFile            *file = g_file_new_for_uri (uri);
  GFileInputStream *stream = g_file_read (file, cancellable, error);

  g_object_unref (file);
  return stream != NULL ? G_INPUT_STREAM (stream) : NULL;
}

static GOutputStream *
gio_open_write (const gchar *uri, gboolean overwrite,
                GCancellable *cancellable, GError **error)
{
  GFile             *file = g_file_new_for_uri (uri);
  GFileOutputStream *stream;

  stream = overwrite
      ? g_file_replace (file, NULL, FALSE, G_FILE_CREATE_NONE, cancellable,
                        error)
      : g_file_create (file, G_FILE_CREATE_NONE, cancellable, error);
  g_object_unref (file);
  return stream != NULL ? G_OUTPUT_STREAM (stream) : NULL;
}

static gboolean
gio_make_directory (const gchar *uri, GCancellable *cancellable,
                    GError **error)
{
  GFile   *file = g_file_new_for_uri (uri);
  gboolean ok = g_file_make_directory (file, cancellable, error);

  g_object_unref (file);
  return ok;
}

static gboolean
gio_remove (const gchar *uri, GCancellable *cancellable, GError **error)
{
  GFile   *file = g_file_new_for_uri (uri);
  gboolean ok = g_file_delete (file, cancellable, error);

  g_object_unref (file);
  return ok;
}

/* GIO refuses a name that is already taken (G_IO_ERROR_EXISTS). */
static gboolean
gio_rename (const gchar *uri, const gchar *new_name,
            GCancellable *cancellable, GError **error)
{
  GFile *file = g_file_new_for_uri (uri);
  GFile *renamed = g_file_set_display_name (file, new_name, cancellable,
                                            error);

  g_object_unref (file);
  if (renamed == NULL)
    return FALSE;
  g_object_unref (renamed);
  return TRUE;
}

/* GIO's own copy keeps what a stream copy loses: permissions, times, and
 * links as links. */
static gboolean
gio_copy_file (const gchar *src, const gchar *dst, gboolean overwrite,
               GCancellable *cancellable, GError **error)
{
  GFile   *from = g_file_new_for_uri (src);
  GFile   *to = g_file_new_for_uri (dst);
  gboolean ok = g_file_copy (from, to,
                             (overwrite ? G_FILE_COPY_OVERWRITE : 0) |
                             G_FILE_COPY_NOFOLLOW_SYMLINKS |
                             G_FILE_COPY_ALL_METADATA,
                             cancellable, NULL, NULL, error);

  g_object_unref (from);
  g_object_unref (to);
  return ok;
}

static gboolean
gio_move (const gchar *src, const gchar *dst, gboolean overwrite,
          GCancellable *cancellable, GError **error)
{
  GFile   *from = g_file_new_for_uri (src);
  GFile   *to = g_file_new_for_uri (dst);
  gboolean ok = g_file_move (from, to,
                             (overwrite ? G_FILE_COPY_OVERWRITE : 0) |
                             G_FILE_COPY_NOFOLLOW_SYMLINKS |
                             G_FILE_COPY_ALL_METADATA,
                             cancellable, NULL, NULL, error);

  g_object_unref (from);
  g_object_unref (to);
  return ok;
}

const McVfs *
mc_vfs_gio (void)
{
  static const McVfs vfs = {
    .id = "gio",
    .description = N_ ("Local files and network locations of GIO/GVfs"),
    .handles = gio_handles,
    .list = gio_list,
    .stat = gio_stat,
    .get_parent = gio_get_parent,
    .get_child = gio_get_child,
    .display_name = gio_display_name,
    .open_read = gio_open_read,
    .open_write = gio_open_write,
    .make_directory = gio_make_directory,
    .remove = gio_remove,
    .rename = gio_rename,
    .copy_file = gio_copy_file,
    .move = gio_move,
    .enter = gio_enter,
  };

  return &vfs;
}
