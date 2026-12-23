/* operations.c - copy, move and delete, on any pair of providers. */
#include "operations.h"
#include "i18n.h"

#include <errno.h>
#include <string.h>
#ifdef G_OS_UNIX
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

#define COPY_BUFFER_SIZE (64 * 1024)

static void (*block_hook) (void);     /* mc_op_set_block_hook() */

/* ---- helpers ------------------------------------------------------------ */

static gboolean
is_cancelled (McOpContext *ctx, GError **error)
{
  return g_cancellable_set_error_if_cancelled (ctx->cancellable, error);
}

static void
report (McOpContext *ctx, const gchar *name)
{
  if (ctx->progress != NULL)
    ctx->progress (name, ctx->user_data);
}

/* A folder to walk into. A link to a folder is not: it is handled as the
 * link it is, or what it points to would be copied or deleted with it. */
static gboolean
is_folder (const McEntry *entry)
{
  return entry->is_dir && !entry->is_symlink;
}

static gboolean
check_name (const gchar *name, GError **error)
{
  if (name == NULL || *name == '\0' || strchr (name, '/') != NULL ||
      g_str_equal (name, ".") || g_str_equal (name, ".."))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                   _("“%s” is not a valid name"), name != NULL ? name : "");
      return FALSE;
    }
  return TRUE;
}

static gboolean
check_writable (const McVfs *vfs, GError **error)
{
  if (vfs->open_write == NULL || vfs->make_directory == NULL ||
      vfs->remove == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("“%s” is read-only"), vfs->description);
      return FALSE;
    }
  return TRUE;
}

/* TRUE if `uri` is `folder_uri` or a location under it. */
static gboolean
uri_is_inside (const gchar *uri, const gchar *folder_uri)
{
  gsize length = strlen (folder_uri);

  if (!g_str_has_prefix (uri, folder_uri))
    return FALSE;
  return uri[length] == '\0' || uri[length] == '/' ||
         (length > 0 && folder_uri[length - 1] == '/');
}

/* The folder at `path` as the system knows it, without the links on the way;
 * NULL if it is not there. */
static gchar *
real_path (const gchar *path)
{
  gchar *result = NULL;
#ifdef G_OS_UNIX
  char  *real = realpath (path, NULL);

  result = g_strdup (real);
  free (real);
#else
  gunichar2 *wide = g_utf8_to_utf16 (path, -1, NULL, NULL, NULL);
  HANDLE     handle = wide == NULL ? INVALID_HANDLE_VALUE
      : CreateFileW ((const wchar_t *) wide, 0,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);

  if (handle != INVALID_HANDLE_VALUE)
    {
      DWORD    size = GetFinalPathNameByHandleW (handle, NULL, 0, 0);
      wchar_t *whole = g_new0 (wchar_t, size + 1);

      if (size > 0 && GetFinalPathNameByHandleW (handle, whole, size, 0) < size)
        result = g_utf16_to_utf8 ((const gunichar2 *) whole, -1, NULL, NULL,
                                  NULL);
      g_free (whole);
      CloseHandle (handle);
    }
  g_free (wide);
#endif
  return result;
}

/* The same for the folder an item is in, then its name: the item itself may
 * be a link. NULL if it is not a file of this computer, or cannot be told. */
static gchar *
real_place (const gchar *uri)
{
  gchar *path, *folder, *real, *name, *place = NULL;

  if (mc_vfs_for_uri (uri) != mc_vfs_gio ())
    return NULL;
  path = g_filename_from_uri (uri, NULL, NULL);
  if (path == NULL)
    return NULL;
  folder = g_path_get_dirname (path);
  name = g_path_get_basename (path);
  real = real_path (folder);
  if (real != NULL)
    place = g_build_filename (real, name, NULL);
  g_free (real);
  g_free (name);
  g_free (folder);
  g_free (path);
  return place;
}

static gboolean
path_is_inside (const gchar *path, const gchar *folder)
{
  gsize length = strlen (folder);

  return g_str_has_prefix (path, folder) &&
         (path[length] == '\0' || G_IS_DIR_SEPARATOR (path[length]) ||
          (length > 0 && G_IS_DIR_SEPARATOR (folder[length - 1])));
}

static gboolean
check_destination (const McEntry *src, const gchar *dst_uri,
                   gboolean removes_source, GError **error)
{
  gchar   *inside, *from, *to;
  gboolean same, within;

  if (g_str_equal (src->uri, dst_uri))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("“%s”: source and destination are the same"), src->name);
      return FALSE;
    }
  if (is_folder (src) && uri_is_inside (dst_uri, src->uri))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("The folder “%s” cannot go inside itself"),
                   src->name);
      return FALSE;
    }
  /* The same two, when a link on the way hides them: the copy would be found
   * in what is still to be copied, without end. */
  from = real_place (src->uri);
  to = real_place (dst_uri);
  same = from != NULL && to != NULL && g_str_equal (from, to);
  within = from != NULL && to != NULL && is_folder (src) &&
           path_is_inside (to, from);
  g_free (from);
  g_free (to);
  if (same)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("“%s”: source and destination are the same"), src->name);
      return FALSE;
    }
  if (within)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("The folder “%s” cannot go inside itself"), src->name);
      return FALSE;
    }
  /* An archive into itself; or the folder that holds it, which would go
   * away with it. */
  inside = src->is_dir ? NULL : mc_vfs_enter (src);
  if (inside != NULL && uri_is_inside (dst_uri, inside))
    {
      g_free (inside);
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("“%s” cannot go inside itself"), src->name);
      return FALSE;
    }
  g_free (inside);
  if (removes_source && is_folder (src) &&
      mc_vfs_get_batch (mc_vfs_for_uri (dst_uri)) != NULL)
    {
      gchar *at = g_strdup (dst_uri);

      while (at != NULL && !g_str_equal (at, src->uri))
        {
          gchar *up = mc_vfs_for_uri (at)->get_parent (at);

          g_free (at);
          at = up;
        }
      if (at != NULL)
        {
          g_free (at);
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                       _("The archive is in the folder “%s”, which cannot be "
                       "moved into it"), src->name);
          return FALSE;
        }
    }
  return TRUE;
}

/* The errors with which a provider's move asks for copy-then-delete. */
static gboolean
wants_long_way (const GError *error)
{
  return g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED) ||
         g_error_matches (error, G_IO_ERROR, G_IO_ERROR_WOULD_RECURSE) ||
         g_error_matches (error, G_IO_ERROR, G_IO_ERROR_WOULD_MERGE);
}

/* ---- copying one file --------------------------------------------------- */

/* Reads `src_uri` into the new file `write_uri`. */
static gboolean
pour (const McVfs *src_vfs, const gchar *src_uri,
      const McVfs *dst_vfs, const gchar *write_uri, gboolean overwrite,
      McOpContext *ctx, GError **error)
{
  GInputStream  *in;
  GOutputStream *out;
  gchar         *buffer;
  gssize         n;
  gboolean       ok = TRUE;

  in = src_vfs->open_read (src_uri, ctx->cancellable, error);
  if (in == NULL)
    return FALSE;
  out = dst_vfs->open_write (write_uri, overwrite, ctx->cancellable, error);
  if (out == NULL)
    {
      g_object_unref (in);
      return FALSE;
    }

  buffer = g_malloc (COPY_BUFFER_SIZE);
  while ((n = g_input_stream_read (in, buffer, COPY_BUFFER_SIZE,
                                   ctx->cancellable, error)) > 0)
    {
      if (!g_output_stream_write_all (out, buffer, n, NULL, ctx->cancellable,
                                      error))
        {
          ok = FALSE;
          break;
        }
      ctx->bytes_done += n;
      if (block_hook != NULL)
        block_hook ();
    }
  if (n < 0)
    ok = FALSE;
  g_free (buffer);

  g_input_stream_close (in, NULL, NULL);
  if (!g_output_stream_close (out, NULL, ok ? error : NULL))
    ok = FALSE;
  g_object_unref (in);
  g_object_unref (out);

  /* Half a file is worse than no file. When a file was there before
   * (`overwrite`), it is gone by now: copy_stream() comes here that way
   * only for a provider that leaves no other choice. */
  if (!ok)
    dst_vfs->remove (write_uri, NULL, NULL);
  return ok;
}

/* The copy through the streams, for two providers or for one that has no
 * short cut. `overwrite` says that a file is at `dst_uri` and may go.
 *
 * That file is not touched until its replacement is complete: the copy is
 * written next to it under another name and takes its place at the end, so
 * a copy that fails half way leaves the old file as it was. A provider
 * that cannot move files is written to directly. */
static gboolean
copy_stream (const McVfs *src_vfs, const gchar *src_uri,
             const McVfs *dst_vfs, const gchar *dst_uri, gboolean overwrite,
             McOpContext *ctx, GError **error)
{
  gchar   *parent, *part_name, *part_uri;
  gboolean ok;

  if (!overwrite || dst_vfs->move == NULL)
    return pour (src_vfs, src_uri, dst_vfs, dst_uri, overwrite, ctx, error);

  parent = dst_vfs->get_parent (dst_uri);
  if (parent == NULL)
    return pour (src_vfs, src_uri, dst_vfs, dst_uri, overwrite, ctx, error);

  part_name = g_strdup_printf (".mc-part-%08x", g_random_int ());
  part_uri = dst_vfs->get_child (parent, part_name);

  if (!pour (src_vfs, src_uri, dst_vfs, part_uri, FALSE, ctx, error))
    ok = FALSE;         /* which has removed what it wrote */
  else
    {
      ok = dst_vfs->move (part_uri, dst_uri, TRUE, ctx->cancellable, error);
      if (!ok)
        dst_vfs->remove (part_uri, NULL, NULL);
    }

  g_free (part_uri);
  g_free (part_name);
  g_free (parent);
  return ok;
}

typedef struct {
  McOpContext *ctx;
  guint64      before;     /* bytes_done when this file started */
} CopyCount;

/* In the copying thread, after each block GIO writes. */
static void
on_copy_progress (goffset current, goffset total, gpointer user_data)
{
  CopyCount *count = user_data;

  count->ctx->bytes_done = count->before + (guint64) current;
  if (block_hook != NULL)
    block_hook ();
}

/* The copy has the date of what it was made from: through streams nobody
 * sets it, and on Windows not even GIO's own copy does. A place that does
 * not take it (some servers) is no reason to fail. */
static void
keep_date (const McEntry *src, const gchar *dst_uri, McOpContext *ctx)
{
  const McVfsBatch *batch = mc_vfs_get_batch (mc_vfs_for_uri (dst_uri));
  GFile            *file;

  if (src->is_symlink)
    return;
  if (batch != NULL && batch->set_details != NULL)
    batch->set_details (dst_uri, src->mtime, src->mode);
  if (mc_vfs_for_uri (dst_uri) != mc_vfs_gio ())
    return;
  file = g_file_new_for_uri (dst_uri);
#ifdef G_OS_UNIX
  /* A program that comes out of an archive can still be run. */
  if (mc_vfs_get_batch (mc_vfs_for_uri (src->uri)) != NULL &&
      (src->mode & 0111) != 0)
    g_file_set_attribute_uint32 (file, G_FILE_ATTRIBUTE_UNIX_MODE,
                                 (src->mode & 0755) | 0600,
                                 G_FILE_QUERY_INFO_NONE, ctx->cancellable,
                                 NULL);
#endif
  if (src->mtime != 0)
  g_file_set_attribute_uint64 (file, G_FILE_ATTRIBUTE_TIME_MODIFIED,
                               src->mtime, G_FILE_QUERY_INFO_NONE,
                               ctx->cancellable, NULL);
  g_object_unref (file);
}

/* `overwrite`: a file is at `dst_uri` and the user agreed to replace it.
 * Without it the copy fails if a file is there, which can only be one that
 * appeared after the destination was looked at: never replaced unasked. */
static gboolean
copy_file (const McEntry *src, const gchar *dst_uri, gboolean overwrite,
           McOpContext *ctx, GError **error)
{
  const McVfs *src_vfs = mc_vfs_for_uri (src->uri);
  const McVfs *dst_vfs = mc_vfs_for_uri (dst_uri);

  /* Local files: GIO's own copy (fast, keeps the dates and the rights),
   * telling how far it is, block by block. */
  if (src_vfs == mc_vfs_gio () && dst_vfs == src_vfs)
    {
      GFile     *from = g_file_new_for_uri (src->uri);
      GFile     *to = g_file_new_for_uri (dst_uri);
      CopyCount  count = { ctx, ctx->bytes_done };
      gboolean   ok = g_file_copy (from, to,
                                   (overwrite ? G_FILE_COPY_OVERWRITE : 0) |
                                   G_FILE_COPY_NOFOLLOW_SYMLINKS |
                                   G_FILE_COPY_ALL_METADATA,
                                   ctx->cancellable, on_copy_progress, &count,
                                   error);

      g_object_unref (from);
      g_object_unref (to);
      if (ok)
        ctx->bytes_done = count.before + src->size;
#ifdef G_OS_WIN32
      if (ok)
        keep_date (src, dst_uri, ctx);
#endif
      return ok;
    }
  if (src_vfs == dst_vfs && src_vfs->copy_file != NULL)
    {
      if (!src_vfs->copy_file (src->uri, dst_uri, overwrite, ctx->cancellable,
                               error))
        return FALSE;
      ctx->bytes_done += src->size;
      return TRUE;
    }
  if (!copy_stream (src_vfs, src->uri, dst_vfs, dst_uri, overwrite, ctx,
                    error))
    return FALSE;
  keep_date (src, dst_uri, ctx);
  return TRUE;
}

/* A link that cannot be copied as what it leads to, which is a folder, or
 * nothing. Between local files links stay links, and are not asked. */
static gboolean
leads_to_no_file (const McEntry *src, const McVfs *src_vfs,
                  const McVfs *dst_vfs, McOpContext *ctx)
{
  GInputStream *in;
  GError       *error = NULL;
  gboolean      nothing;

  if (!src->is_symlink || (src_vfs == mc_vfs_gio () && dst_vfs == src_vfs))
    return FALSE;
  in = src_vfs->open_read (src->uri, ctx->cancellable, &error);
  if (in != NULL)
    {
      g_input_stream_close (in, NULL, NULL);
      g_object_unref (in);
    }
  nothing = g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ||
            g_error_matches (error, G_IO_ERROR, G_IO_ERROR_IS_DIRECTORY);
  g_clear_error (&error);
  return nothing;
}

/* ---- copy --------------------------------------------------------------- */

/* Makes sure `dst_uri` is a folder, given what is there now (`existing`,
 * may be NULL). Sets `*skip` when a file is in the way and must stay. To
 * replace a file with a whole folder is refused, as a folder with a file is:
 * the file would be gone long before the copy is known to be good. */
static gboolean
prepare_folder (const McVfs *dst_vfs, const gchar *dst_uri, const gchar *name,
                const McEntry *existing, McOpContext *ctx, gboolean *skip,
                GError **error)
{
  *skip = FALSE;
  if (existing != NULL && is_folder (existing))
    return TRUE;                /* merge into it */

  if (existing != NULL)
    {
      if (!ctx->overwrite)
        {
          ctx->files_skipped++;
          *skip = TRUE;
          return TRUE;
        }
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY,
                   _("In the destination “%s” is not a folder: rename it or "
                   "move it first"), name);
      return FALSE;
    }
  return dst_vfs->make_directory (dst_uri, ctx->cancellable, error);
}

static gboolean
copy_entry (const McEntry *src, const gchar *dst_uri, McOpContext *ctx,
            GError **error)
{
  const McVfs *src_vfs = mc_vfs_for_uri (src->uri);
  const McVfs *dst_vfs = mc_vfs_for_uri (dst_uri);
  McEntry     *existing;
  gboolean     replaces;
  gboolean     ok = TRUE;

  if (is_cancelled (ctx, error))
    return FALSE;
  report (ctx, src->name);
  existing = dst_vfs->stat (dst_uri, ctx->cancellable, NULL);

  if (is_folder (src))
    {
      gboolean   skip;
      GPtrArray *children;
      guint      i;

      /* What is in the folder is read before its copy is created. The
       * destination may be inside the source without looking so (through
       * a link): read after, the copy would be found among its own
       * contents and copied into itself without end. */
      children = src_vfs->list (src->uri, ctx->cancellable, error);
      if (children == NULL)
        {
          mc_entry_free (existing);
          return FALSE;
        }
      ok = prepare_folder (dst_vfs, dst_uri, src->name, existing, ctx, &skip,
                           error);
      mc_entry_free (existing);
      if (!ok || skip)
        {
          g_ptr_array_unref (children);
          return ok;
        }
      for (i = 0; i < children->len && ok; i++)
        {
          const McEntry *child = g_ptr_array_index (children, i);
          gchar         *child_dst;

          if (ctx->leave_hidden && child->is_hidden)
            continue;
          child_dst = dst_vfs->get_child (dst_uri, child->name);
          ok = copy_entry (child, child_dst, ctx, error);
          g_free (child_dst);
        }
      g_ptr_array_unref (children);
      return ok;
    }

  replaces = existing != NULL;
  if (existing != NULL)
    {
      gboolean folder = is_folder (existing);

      mc_entry_free (existing);
      if (folder)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_IS_DIRECTORY,
                       _("In the destination “%s” is a folder"), src->name);
          return FALSE;
        }
      if (!ctx->overwrite)
        {
          ctx->files_skipped++;
          return TRUE;
        }
    }

  if (leads_to_no_file (src, src_vfs, dst_vfs, ctx))
    {
      ctx->files_skipped++;
      return TRUE;
    }
  if (!copy_file (src, dst_uri, replaces, ctx, error))
    return FALSE;
  ctx->files_done++;
  return TRUE;
}

/* ---- delete ------------------------------------------------------------- */

#ifdef G_OS_UNIX
/* The item `name` of the open folder `at`, with what is in it. Each folder
 * is opened from the one above, and never through a link: a program that puts
 * a link in the place of a folder meanwhile does not lead anywhere else. */
static gboolean
delete_at (int at, const gchar *name, gboolean folder, McOpContext *ctx,
           GError **error)
{
  int why = 0;

  if (is_cancelled (ctx, error))
    return FALSE;
  report (ctx, name);
  if (folder)
    {
      int  fd = openat (at, name,
                        O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      DIR *dir = fd >= 0 ? fdopendir (fd) : NULL;

      if (dir == NULL)
        {
          why = errno;
          if (fd >= 0)
            close (fd);
        }
      else
        {
          GPtrArray     *names = g_ptr_array_new_with_free_func (g_free);
          struct dirent *item;
          gboolean       ok = TRUE;
          guint          i;

          while ((errno = 0, item = readdir (dir)) != NULL)
            if (!g_str_equal (item->d_name, ".") &&
                !g_str_equal (item->d_name, ".."))
              g_ptr_array_add (names, g_strdup (item->d_name));
          why = errno;
          for (i = 0; why == 0 && ok && i < names->len; i++)
            {
              const gchar *child = g_ptr_array_index (names, i);
              struct stat  s;

              if (fstatat (dirfd (dir), child, &s, AT_SYMLINK_NOFOLLOW) != 0)
                why = errno;
              else
                ok = delete_at (dirfd (dir), child, S_ISDIR (s.st_mode), ctx,
                                error);
            }
          g_ptr_array_unref (names);
          closedir (dir);
          if (!ok)
            return FALSE;
        }
    }
  if (why == 0 && unlinkat (at, name, folder ? AT_REMOVEDIR : 0) != 0)
    why = errno;
  if (why != 0)
    {
      gchar *shown = g_filename_display_name (name);

      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (why),
                   _("“%s” cannot be deleted: %s"), shown, g_strerror (why));
      g_free (shown);
      return FALSE;
    }
  ctx->files_done++;
  return TRUE;
}

/* A folder of this computer. FALSE if it is not one, and nothing was done. */
static gboolean
delete_local_folder (const McEntry *entry, McOpContext *ctx, gboolean *ok,
                     GError **error)
{
  GFile *file;
  gchar *path = NULL, *folder, *name;
  int    at;

  if (mc_vfs_for_uri (entry->uri) != mc_vfs_gio ())
    return FALSE;
  file = g_file_new_for_uri (entry->uri);
  if (g_file_is_native (file))
    path = g_file_get_path (file);
  g_object_unref (file);
  if (path == NULL)
    return FALSE;
  folder = g_path_get_dirname (path);
  name = g_path_get_basename (path);
  at = open (folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (at >= 0)
    {
      *ok = delete_at (at, name, TRUE, ctx, error);
      close (at);
    }
  g_free (name);
  g_free (folder);
  g_free (path);
  return at >= 0;
}
#endif

static gboolean
delete_entry (const McEntry *entry, McOpContext *ctx, GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (entry->uri);

  if (is_cancelled (ctx, error))
    return FALSE;
#ifdef G_OS_UNIX
  {
    gboolean ok = FALSE;

    if (is_folder (entry) && delete_local_folder (entry, ctx, &ok, error))
      return ok;
  }
#endif
  report (ctx, entry->name);

  if (is_folder (entry))
    {
      GPtrArray *children = vfs->list (entry->uri, ctx->cancellable, error);
      gboolean   ok = TRUE;
      guint      i;

      if (children == NULL)
        return FALSE;
      for (i = 0; i < children->len && ok; i++)
        ok = delete_entry (g_ptr_array_index (children, i), ctx, error);
      g_ptr_array_unref (children);
      if (!ok)
        return FALSE;
    }

  if (!vfs->remove (entry->uri, ctx->cancellable, error))
    return FALSE;
  ctx->files_done++;
  return TRUE;
}

/* ---- all together -------------------------------------------------------- */

gchar *
mc_op_stamp (const gchar *uri)
{
  GFile     *file;
  GFileInfo *info;
  gchar     *stamp = NULL;

  if (mc_vfs_for_uri (uri) != mc_vfs_gio ())
    return NULL;
  file = g_file_new_for_uri (uri);
  info = g_file_is_native (file)
      ? g_file_query_info (file, G_FILE_ATTRIBUTE_ID_FILE ","
                           G_FILE_ATTRIBUTE_STANDARD_SIZE ","
                           G_FILE_ATTRIBUTE_TIME_MODIFIED ","
                           G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
                           G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL)
      : NULL;
  if (info != NULL)
    {
      const gchar *id = g_file_info_get_attribute_string (
          info, G_FILE_ATTRIBUTE_ID_FILE);

      stamp = g_strdup_printf (
          "%s %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT ".%06u",
          id != NULL ? id : "",
          g_file_info_get_attribute_uint64 (info,
                                            G_FILE_ATTRIBUTE_STANDARD_SIZE),
          g_file_info_get_attribute_uint64 (info,
                                            G_FILE_ATTRIBUTE_TIME_MODIFIED),
          g_file_info_get_attribute_uint32 (
              info, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC));
      g_object_unref (info);
    }
  g_object_unref (file);
  return stamp;
}

/* What waits to leave its place, and what it was when its copy began. */
typedef struct {
  McEntry *src;
  gchar   *stamp;               /* or NULL */
} Leaving;

static void
leaving_free (gpointer data)
{
  Leaving *l = data;

  mc_entry_free (l->src);
  g_free (l->stamp);
  g_free (l);
}

void
mc_op_begin (McOpContext *ctx)
{
  if (ctx->depth++ > 0)
    return;
  ctx->leaving = g_ptr_array_new_with_free_func (leaving_free);
  mc_vfs_batch_begin ();
}

/* `src` was copied where nothing is written before the end. Takes `stamp`. */
static void
leave_later (McOpContext *ctx, const McEntry *src, gchar *stamp)
{
  Leaving *l = g_new0 (Leaving, 1);

  l->src = mc_entry_copy (src);
  l->stamp = stamp;
  g_ptr_array_add (ctx->leaving, l);
}

/* The files that are now safe elsewhere, and the folders they were in, which
 * come after them. One that was written meanwhile is not what was copied. */
static gboolean
leave_now (McOpContext *ctx, GPtrArray *leaving, GError **error)
{
  gboolean ok = TRUE;
  guint    i;

  for (i = 0; i < leaving->len && ok; i++)
    {
      const Leaving *l = g_ptr_array_index (leaving, i);
      const McEntry *src = l->src;
      const McVfs   *vfs = mc_vfs_for_uri (src->uri);
      McEntry       *now = is_folder (src) ? NULL
                                           : vfs->stat (src->uri, NULL, NULL);
      gchar         *stamp = now != NULL ? mc_op_stamp (src->uri) : NULL;
      GError        *local_error = NULL;

      if (now != NULL && (now->size != src->size || now->mtime != src->mtime ||
                          g_strcmp0 (stamp, l->stamp) != 0))
        g_set_error (&local_error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG,
                     _("“%s” changed while it was being moved: it was copied, "
                     "and left where it is"), src->name);
      else
        vfs->remove (src->uri, NULL, &local_error);
      g_free (stamp);
      mc_entry_free (now);
      if (is_folder (src) && ctx->files_skipped > 0 &&
          g_error_matches (local_error, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY))
        g_clear_error (&local_error);
      if (local_error != NULL)
        {
          g_propagate_error (error, local_error);
          ok = FALSE;
        }
    }
  return ok;
}

gboolean
mc_op_end (McOpContext *ctx, gboolean ok, GError **error)
{
  GPtrArray *leaving;
  gboolean   dropped;

  g_return_val_if_fail (ctx->depth > 0, FALSE);
  if (--ctx->depth > 0)
    return ok;
  leaving = g_steal_pointer (&ctx->leaving);
  dropped = mc_vfs_batch_changed ();
  if (ok && dropped)
    report (ctx, _("Writing the archive…"));
  if (ok)
    ok = mc_vfs_batch_end (TRUE, ctx->cancellable, error);
  else
    mc_vfs_batch_end (FALSE, NULL, NULL);
  if (!ok && dropped)
    ctx->files_done = 0;        /* none of it was, after all */
  if (ok && leaving->len > 0)
    {
      /* They may be in an archive themselves. */
      mc_vfs_batch_begin ();
      ok = leave_now (ctx, leaving, error);
      if (ok)
        ok = mc_vfs_batch_end (TRUE, NULL, error);
      else
        mc_vfs_batch_end (TRUE, NULL, NULL);
    }
  g_ptr_array_unref (leaving);
  return ok;
}

/* ---- move --------------------------------------------------------------- */

static gboolean
move_entry (const McEntry *src, const gchar *dst_uri, McOpContext *ctx,
            GError **error)
{
  const McVfs *src_vfs = mc_vfs_for_uri (src->uri);
  const McVfs *dst_vfs = mc_vfs_for_uri (dst_uri);
  gboolean     can_move = src_vfs == dst_vfs && src_vfs->move != NULL;
  McEntry     *existing;
  gboolean     replaces;
  GError      *local_error = NULL;

  if (is_cancelled (ctx, error))
    return FALSE;
  report (ctx, src->name);
  existing = dst_vfs->stat (dst_uri, ctx->cancellable, NULL);

  if (is_folder (src))
    {
      GPtrArray *children;
      gboolean   skip, ok;
      guint      i;

      /* Nothing in the way: the whole folder can go in one step, which on
       * the same disk is a rename. */
      if (existing == NULL && can_move)
        {
          if (src_vfs->move (src->uri, dst_uri, FALSE, ctx->cancellable,
                             &local_error))
            {
              ctx->files_done++;
              return TRUE;
            }
          if (!wants_long_way (local_error))
            {
              g_propagate_error (error, local_error);
              return FALSE;
            }
          g_clear_error (&local_error);
        }

      /* Read before the destination is created: see copy_entry(). */
      children = src_vfs->list (src->uri, ctx->cancellable, error);
      if (children == NULL)
        {
          mc_entry_free (existing);
          return FALSE;
        }
      ok = prepare_folder (dst_vfs, dst_uri, src->name, existing, ctx, &skip,
                           error);
      mc_entry_free (existing);
      if (!ok || skip)
        {
          g_ptr_array_unref (children);
          return ok;
        }
      for (i = 0; i < children->len && ok; i++)
        {
          const McEntry *child = g_ptr_array_index (children, i);
          gchar         *child_dst = dst_vfs->get_child (dst_uri, child->name);

          ok = move_entry (child, child_dst, ctx, error);
          g_free (child_dst);
        }
      g_ptr_array_unref (children);
      if (!ok)
        return FALSE;

      /* The source folder is empty by now, unless something was skipped
       * and stayed behind: then the folder stays with it. */
      if (mc_vfs_get_batch (dst_vfs) != NULL)
        leave_later (ctx, src, NULL);
      else if (!src_vfs->remove (src->uri, ctx->cancellable, &local_error))
        {
          if (ctx->files_skipped > 0 &&
              g_error_matches (local_error, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY))
            g_clear_error (&local_error);
          else
            {
              g_propagate_error (error, local_error);
              return FALSE;
            }
        }
      return TRUE;
    }

  replaces = existing != NULL;
  if (existing != NULL)
    {
      gboolean folder = is_folder (existing);

      mc_entry_free (existing);
      if (folder)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_IS_DIRECTORY,
                       _("In the destination “%s” is a folder"), src->name);
          return FALSE;
        }
      if (!ctx->overwrite)
        {
          ctx->files_skipped++;
          return TRUE;
        }
    }

  if (can_move)
    {
      if (src_vfs->move (src->uri, dst_uri, replaces, ctx->cancellable,
                         &local_error))
        {
          ctx->files_done++;
          return TRUE;
        }
      if (!wants_long_way (local_error))
        {
          g_propagate_error (error, local_error);
          return FALSE;
        }
      g_clear_error (&local_error);
    }

  /* The long way: the source goes only once the copy is complete. */
  if (leads_to_no_file (src, src_vfs, dst_vfs, ctx))
    {
      ctx->files_skipped++;
      return TRUE;
    }
  if (mc_vfs_get_batch (dst_vfs) != NULL)
    {
      gchar *stamp = mc_op_stamp (src->uri);

      if (!copy_file (src, dst_uri, replaces, ctx, error))
        {
          g_free (stamp);
          return FALSE;
        }
      leave_later (ctx, src, stamp);
    }
  else if (!copy_file (src, dst_uri, replaces, ctx, error))
    return FALSE;
  else if (!src_vfs->remove (src->uri, ctx->cancellable, error))
    return FALSE;
  ctx->files_done++;
  return TRUE;
}

/* ---- the public functions ----------------------------------------------- */

typedef gboolean (*TransferFunc) (const McEntry *src, const gchar *dst_uri,
                                  McOpContext *ctx, GError **error);

static gboolean
transfer (const gchar *src_uri, const gchar *dst_dir_uri,
          const gchar *new_name, gboolean removes_source, TransferFunc func,
          McOpContext *ctx, GError **error)
{
  const McVfs *src_vfs = mc_vfs_for_uri (src_uri);
  const McVfs *dst_vfs = mc_vfs_for_uri (dst_dir_uri);
  McEntry     *src;
  gchar       *dst_uri;
  gboolean     ok;

  if (!check_writable (dst_vfs, error))
    return FALSE;
  if (removes_source && src_vfs->remove == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("“%s” is read-only"), src_vfs->description);
      return FALSE;
    }
  if (new_name != NULL && !check_name (new_name, error))
    return FALSE;

  src = src_vfs->stat (src_uri, ctx->cancellable, error);
  if (src == NULL)
    return FALSE;

  dst_uri = dst_vfs->get_child (dst_dir_uri,
                                new_name != NULL ? new_name : src->name);
  ok = check_destination (src, dst_uri, removes_source, error);
  if (ok)
    {
      mc_op_begin (ctx);
      ok = func (src, dst_uri, ctx, error);
      ok = mc_op_end (ctx, ok, error);
    }

  g_free (dst_uri);
  mc_entry_free (src);
  return ok;
}

void
mc_op_set_block_hook (void (*hook) (void))
{
  block_hook = hook;
}

gchar *
mc_op_describe_progress (guint64 done, guint64 total, gdouble *fraction)
{
  gchar *d, *t, *text;

  *fraction = 0.0;
  if (total == 0)
    return NULL;
  if (done > total)
    done = total;        /* a file that grew while it was copied */
  *fraction = (gdouble) done / (gdouble) total;
  d = g_format_size (done);
  t = g_format_size (total);
  text = g_strdup_printf (_("%s of %s"), d, t);
  g_free (d);
  g_free (t);
  return text;
}

gboolean
mc_op_copy (const gchar *src_uri, const gchar *dst_dir_uri,
            const gchar *new_name, McOpContext *ctx, GError **error)
{
  return transfer (src_uri, dst_dir_uri, new_name, FALSE, copy_entry, ctx,
                   error);
}

gboolean
mc_op_move (const gchar *src_uri, const gchar *dst_dir_uri,
            const gchar *new_name, McOpContext *ctx, GError **error)
{
  return transfer (src_uri, dst_dir_uri, new_name, TRUE, move_entry, ctx,
                   error);
}

/* An item of the wastebasket is deleted whole, by the wastebasket: what is
 * inside it cannot be touched one file at a time. */
static gboolean
delete_from_trash (const gchar *uri, McOpContext *ctx, GError **error)
{
  GFile   *file = g_file_new_for_uri (uri);
  gchar   *name = g_file_get_basename (file);
  gboolean ok;

  report (ctx, name);
  ok = !is_cancelled (ctx, error) &&
       g_file_delete (file, ctx->cancellable, error);
  if (ok)
    ctx->files_done++;
  g_free (name);
  g_object_unref (file);
  return ok;
}

gboolean
mc_op_delete (const gchar *uri, McOpContext *ctx, GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (uri);
  McEntry     *entry;
  gboolean     ok;

  if (mc_op_in_trash (uri))
    return delete_from_trash (uri, ctx, error);

  if (vfs->remove == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("“%s” is read-only"), vfs->description);
      return FALSE;
    }
  entry = vfs->stat (uri, ctx->cancellable, error);
  if (entry == NULL)
    return FALSE;
  mc_op_begin (ctx);
  ok = delete_entry (entry, ctx, error);
  ok = mc_op_end (ctx, ok, error);
  mc_entry_free (entry);
  return ok;
}

/* ---- the wastebasket ---------------------------------------------------- */

gboolean
mc_op_in_trash (const gchar *uri)
{
  return uri != NULL && g_str_has_prefix (uri, "trash:");
}

gboolean
mc_op_trash_browsable (void)
{
  const gchar *const *schemes =
      g_vfs_get_supported_uri_schemes (g_vfs_get_default ());

  return schemes != NULL && g_strv_contains (schemes, "trash");
}

gboolean
mc_op_trash (const gchar *uri, McOpContext *ctx, GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (uri);
  GFile       *file;
  gchar       *name;
  gboolean     ok;

  if (is_cancelled (ctx, error))
    return FALSE;
  if (mc_op_in_trash (uri))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("It is already in the wastebasket"));
      return FALSE;
    }
  /* Only the built-in provider's files are GIO's: a plugin's location has
   * no wastebasket. */
  if (vfs != mc_vfs_gio ())
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("“%s” has no wastebasket"), vfs->description);
      return FALSE;
    }
  file = g_file_new_for_uri (uri);
  name = g_file_get_basename (file);
  report (ctx, name);
  {
    GError *problem = NULL;

    ok = g_file_trash (file, ctx->cancellable, &problem);
    /* Windows says only that it could not: a file that is not there is
     * told the same way on both systems. */
    if (!ok && g_error_matches (problem, G_IO_ERROR, G_IO_ERROR_FAILED) &&
        !g_file_query_exists (file, NULL))
      {
        g_clear_error (&problem);
        g_set_error (&problem, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                     _("“%s” is no longer there"), name);
      }
    if (problem != NULL)
      g_propagate_error (error, problem);
  }
  if (ok)
    ctx->files_done++;
  g_free (name);
  g_object_unref (file);
  return ok;
}

gboolean
mc_op_restore (const gchar *uri, gchar **restored_uri, GError **error)
{
  GFile     *file = g_file_new_for_uri (uri);
  GFile     *target = NULL, *parent = NULL;
  GFileInfo *info;
  gboolean   ok = FALSE;
  GError    *local_error = NULL;

  info = g_file_query_info (file, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH,
                            G_FILE_QUERY_INFO_NONE, NULL, error);
  if (info == NULL)
    goto out;
  if (!g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("Where it came from is not known: only what is in the "
                   "wastebasket can be put back"));
      goto out;
    }
  target = g_file_new_for_path (g_file_info_get_attribute_byte_string (
      info, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH));
  if (g_file_query_exists (target, NULL))
    {
      gchar *shown = g_file_get_parse_name (target);

      g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                   _("“%s” is there again: rename or move it first"), shown);
      g_free (shown);
      goto out;
    }
  parent = g_file_get_parent (target);
  if (parent != NULL &&
      !g_file_make_directory_with_parents (parent, NULL, &local_error) &&
      !g_error_matches (local_error, G_IO_ERROR, G_IO_ERROR_EXISTS))
    {
      g_propagate_error (error, local_error);
      goto out;
    }
  g_clear_error (&local_error);
  ok = g_file_move (file, target,
                    G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_ALL_METADATA,
                    NULL, NULL, NULL, error);
  if (ok && restored_uri != NULL)
    *restored_uri = g_file_get_uri (target);

out:
  g_clear_object (&info);
  g_clear_object (&parent);
  g_clear_object (&target);
  g_object_unref (file);
  return ok;
}

gboolean
mc_op_empty_trash (McOpContext *ctx, GError **error)
{
  GFile           *trash = g_file_new_for_uri ("trash:///");
  GFileEnumerator *children;
  GFileInfo       *info;
  gboolean         ok = TRUE;

  children = g_file_enumerate_children (trash, G_FILE_ATTRIBUTE_STANDARD_NAME,
                                        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                        ctx->cancellable, error);
  if (children == NULL)
    {
      g_object_unref (trash);
      return FALSE;
    }
  GError *list_error = NULL;

  while (ok && (info = g_file_enumerator_next_file (children, ctx->cancellable,
                                                    &list_error)) != NULL)
    {
      GFile *child = g_file_get_child (trash, g_file_info_get_name (info));
      gchar *uri = g_file_get_uri (child);

      ok = delete_from_trash (uri, ctx, error);
      g_free (uri);
      g_object_unref (child);
      g_object_unref (info);
    }
  if (list_error != NULL)
    {
      ok = FALSE;        /* the list itself failed */
      g_propagate_error (error, list_error);
    }
  g_object_unref (children);
  g_object_unref (trash);
  return ok;
}

gboolean
mc_op_make_directory (const gchar *dir_uri, const gchar *name, GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (dir_uri);
  gchar       *uri;
  gboolean     ok;

  if (!check_name (name, error) || !check_writable (vfs, error))
    return FALSE;
  uri = vfs->get_child (dir_uri, name);
  ok = vfs->make_directory (uri, NULL, error);
  g_free (uri);
  return ok;
}

gboolean
mc_op_create_file (const gchar *dir_uri, const gchar *name, GError **error)
{
  const McVfs   *vfs = mc_vfs_for_uri (dir_uri);
  GOutputStream *stream;
  gchar         *uri;
  gboolean       ok;

  if (!check_name (name, error) || !check_writable (vfs, error))
    return FALSE;
  uri = vfs->get_child (dir_uri, name);
  /* Not overwriting: a file of that name is an error, not a casualty. */
  stream = vfs->open_write (uri, FALSE, NULL, error);
  g_free (uri);
  if (stream == NULL)
    return FALSE;
  ok = g_output_stream_close (stream, NULL, error);
  g_object_unref (stream);
  return ok;
}

gboolean
mc_op_rename (const gchar *uri, const gchar *new_name, GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (uri);

  if (!check_name (new_name, error))
    return FALSE;
  if (vfs->rename == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("“%s” is read-only"), vfs->description);
      return FALSE;
    }
  return vfs->rename (uri, new_name, NULL, error);
}

gboolean
mc_op_exists (const gchar *dir_uri, const gchar *name)
{
  const McVfs *vfs = mc_vfs_for_uri (dir_uri);
  gchar       *uri = vfs->get_child (dir_uri, name);
  McEntry     *entry = vfs->stat (uri, NULL, NULL);
  gboolean     exists = entry != NULL;

  mc_entry_free (entry);
  g_free (uri);
  return exists;
}
