/* localcopy.c - a file of an archive copied to the disk for a while. See
 * localcopy.h. */
#include "localcopy.h"

#include <errno.h>
#include <glib/gstdio.h>

#include "i18n.h"
#include "operations.h"

gboolean
mc_local_copy_needed (const McEntry *entry)
{
  return entry != NULL && !entry->is_dir &&
         mc_vfs_for_uri (entry->uri) != mc_vfs_gio ();
}

static gchar *
copies_folder (void)
{
  return g_build_filename (g_get_user_cache_dir (), "manzolo-commander",
                           "copies", NULL);
}

/* A folder with one file in it at most. */
static void
remove_folder (const gchar *path)
{
  GDir        *dir = g_dir_open (path, 0, NULL);
  const gchar *name;

  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
      gchar *file = g_build_filename (path, name, NULL);

#ifdef G_OS_WIN32
      g_chmod (file, 0600);     /* there, what is read-only stays */
#endif
      g_unlink (file);
      g_free (file);
    }
  if (dir != NULL)
    g_dir_close (dir);
  g_rmdir (path);
}

McEntry *
mc_local_copy_make (const McEntry *entry, GCancellable *cancellable,
                    GError **error)
{
  gchar      *all = copies_folder ();
  gchar      *folder = g_build_filename (all, "XXXXXX", NULL);
  gchar      *folder_uri, *uri;
  McOpContext context = { .cancellable = cancellable };
  McEntry    *copy = NULL;

  g_mkdir_with_parents (all, 0700);
  g_free (all);
  if (g_mkdtemp (folder) == NULL)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "%s: %s",
                   folder, g_strerror (errno));
      g_free (folder);
      return NULL;
    }
  folder_uri = g_filename_to_uri (folder, NULL, NULL);
  uri = mc_vfs_gio ()->get_child (folder_uri, entry->name);
  if (mc_op_copy (entry->uri, folder_uri, NULL, &context, error))
    {
      copy = mc_vfs_gio ()->stat (uri, NULL, NULL);
      if (copy == NULL)
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                     _("“%s” leads to nothing in the archive"), entry->name);
      else
        {
          gchar *path = g_filename_from_uri (uri, NULL, NULL);

          g_chmod (path, 0400);
          g_free (path);
        }
    }
  if (copy == NULL)
    remove_folder (folder);
  g_free (uri);
  g_free (folder_uri);
  g_free (folder);
  return copy;
}

void
mc_local_copy_drop (McEntry *copy)
{
  gchar *path, *folder;

  if (copy == NULL)
    return;
  path = g_filename_from_uri (copy->uri, NULL, NULL);
  folder = g_path_get_dirname (path);
  remove_folder (folder);
  g_free (folder);
  g_free (path);
  mc_entry_free (copy);
}

void
mc_local_copy_sweep (void)
{
  gchar       *all = copies_folder ();
  GDir        *dir = g_dir_open (all, 0, NULL);
  const gchar *name;

  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
      gchar   *path = g_build_filename (all, name, NULL);
      GStatBuf s;

      if (g_lstat (path, &s) == 0 && S_ISDIR (s.st_mode) &&
          s.st_mtime < g_get_real_time () / G_USEC_PER_SEC - 24 * 3600)
        remove_folder (path);
      g_free (path);
    }
  if (dir != NULL)
    g_dir_close (dir);
  g_free (all);
}
