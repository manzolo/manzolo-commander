/* operations.c - copy, move and delete, on any pair of providers. */
#include "operations.h"

#include <string.h>

#define COPY_BUFFER_SIZE (64 * 1024)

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
                   "«%s» non è un nome valido", name != NULL ? name : "");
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
                   "«%s» è di sola lettura", vfs->description);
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

static gboolean
check_destination (const McEntry *src, const gchar *dst_uri, GError **error)
{
  if (g_str_equal (src->uri, dst_uri))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   "«%s»: origine e destinazione coincidono", src->name);
      return FALSE;
    }
  if (is_folder (src) && uri_is_inside (dst_uri, src->uri))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   "La cartella «%s» non può finire dentro sé stessa",
                   src->name);
      return FALSE;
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

/* `overwrite`: a file is at `dst_uri` and the user agreed to replace it.
 * Without it the copy fails if a file is there, which can only be one that
 * appeared after the destination was looked at: never replaced unasked. */
static gboolean
copy_file (const McEntry *src, const gchar *dst_uri, gboolean overwrite,
           McOpContext *ctx, GError **error)
{
  const McVfs *src_vfs = mc_vfs_for_uri (src->uri);
  const McVfs *dst_vfs = mc_vfs_for_uri (dst_uri);

  if (src_vfs == dst_vfs && src_vfs->copy_file != NULL)
    {
      if (!src_vfs->copy_file (src->uri, dst_uri, overwrite, ctx->cancellable,
                               error))
        return FALSE;
      ctx->bytes_done += src->size;
      return TRUE;
    }
  return copy_stream (src_vfs, src->uri, dst_vfs, dst_uri, overwrite, ctx,
                      error);
}

/* ---- copy --------------------------------------------------------------- */

/* Makes sure `dst_uri` is a folder, given what is there now (`existing`,
 * may be NULL). Sets `*skip` when a file is in the way and must stay. */
static gboolean
prepare_folder (const McVfs *dst_vfs, const gchar *dst_uri,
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
      if (!dst_vfs->remove (dst_uri, ctx->cancellable, error))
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
      ok = prepare_folder (dst_vfs, dst_uri, existing, ctx, &skip, error);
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
                       "Nella destinazione «%s» è una cartella", src->name);
          return FALSE;
        }
      if (!ctx->overwrite)
        {
          ctx->files_skipped++;
          return TRUE;
        }
    }

  if (!copy_file (src, dst_uri, replaces, ctx, error))
    return FALSE;
  ctx->files_done++;
  return TRUE;
}

/* ---- delete ------------------------------------------------------------- */

static gboolean
delete_entry (const McEntry *entry, McOpContext *ctx, GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (entry->uri);

  if (is_cancelled (ctx, error))
    return FALSE;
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
      ok = prepare_folder (dst_vfs, dst_uri, existing, ctx, &skip, error);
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
      if (!src_vfs->remove (src->uri, ctx->cancellable, &local_error))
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
                       "Nella destinazione «%s» è una cartella", src->name);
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
  if (!copy_file (src, dst_uri, replaces, ctx, error) ||
      !src_vfs->remove (src->uri, ctx->cancellable, error))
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
                   "«%s» è di sola lettura", src_vfs->description);
      return FALSE;
    }
  if (new_name != NULL && !check_name (new_name, error))
    return FALSE;

  src = src_vfs->stat (src_uri, ctx->cancellable, error);
  if (src == NULL)
    return FALSE;

  dst_uri = dst_vfs->get_child (dst_dir_uri,
                                new_name != NULL ? new_name : src->name);
  ok = check_destination (src, dst_uri, error) &&
       func (src, dst_uri, ctx, error);

  g_free (dst_uri);
  mc_entry_free (src);
  return ok;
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

gboolean
mc_op_delete (const gchar *uri, McOpContext *ctx, GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (uri);
  McEntry     *entry;
  gboolean     ok;

  if (vfs->remove == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   "«%s» è di sola lettura", vfs->description);
      return FALSE;
    }
  entry = vfs->stat (uri, ctx->cancellable, error);
  if (entry == NULL)
    return FALSE;
  ok = delete_entry (entry, ctx, error);
  mc_entry_free (entry);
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
                   "«%s» è di sola lettura", vfs->description);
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
