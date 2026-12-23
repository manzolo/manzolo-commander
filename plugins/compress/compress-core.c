/* compress-core.c - see compress-core.h. */
#define _GNU_SOURCE             /* renameat2() */
#include "compress-core.h"

#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../plugin-i18n.h"

#define CHUNK (256 * 1024)

const gchar *
compress_extension (CompressFormat format)
{
  return format == COMPRESS_ZIP ? ".zip" : ".tar.gz";
}

/* ---- the name ----------------------------------------------------------- */

static gchar *
base_name (const gchar *dir, const gchar *const *names)
{
  gchar       *full;
  const gchar *dot;

  if (names[0] == NULL || names[1] != NULL)
    {
      gchar *folder = g_path_get_basename (dir);

      if (g_strcmp0 (folder, "/") == 0 || g_strcmp0 (folder, ".") == 0)
        {
          g_free (folder);
          return g_strdup (_("Archive"));
        }
      return folder;
    }
  full = g_build_filename (dir, names[0], NULL);
  if (g_file_test (full, G_FILE_TEST_IS_DIR))
    {
      g_free (full);
      return g_strdup (names[0]);
    }
  g_free (full);
  /* "report.pdf" → "report"; ".bashrc" stays itself. */
  dot = strrchr (names[0], '.');
  if (dot != NULL && dot != names[0])
    return g_strndup (names[0], dot - names[0]);
  return g_strdup (names[0]);
}

gchar *
compress_suggest_name (const gchar *dir, const gchar *const *names,
                       CompressFormat format)
{
  gchar *base = base_name (dir, names);
  gchar *name = g_strconcat (base, compress_extension (format), NULL);
  gint   n;

  for (n = 2;; n++)
    {
      gchar   *path = g_build_filename (dir, name, NULL);
      gboolean taken = g_file_test (path, G_FILE_TEST_EXISTS) ||
                       g_file_test (path, G_FILE_TEST_IS_SYMLINK);

      g_free (path);
      if (!taken)
        break;
      g_free (name);
      name = g_strdup_printf ("%s (%d)%s", base, n,
                              compress_extension (format));
    }
  g_free (base);
  return name;
}

/* ---- the work ----------------------------------------------------------- */

/* Every file is reached from the descriptor of the folder that holds it,
 * never by its path again, and opened without following a link: a file
 * swapped for a link, or a folder for a link elsewhere, while the work is
 * going on, cannot bring into the archive what was not chosen. The archive
 * is made in its folder the same way: renaming that folder meanwhile
 * changes nothing. */

gint (*compress_link_at) (gint, const char *, gint, const char *, gint) =
    linkat;
void (*compress_before_open) (const gchar *path) = NULL;

typedef struct {
  struct archive   *out;
  struct archive   *disk;
  CompressProgress  progress;
  gpointer          user_data;
  GCancellable     *cancellable;
  guint64           done, total;
  guchar           *buffer;
} Job;

static gboolean
failed_errno (GError **error, gint saved, const gchar *what)
{
  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved), "%s: %s",
               what, g_strerror (saved));
  return FALSE;
}

static gboolean
changed (GError **error, const gchar *what)
{
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
               _("%s changed while it was being compressed: try again"), what);
  return FALSE;
}

static gboolean
archive_failed (struct archive *a, const gchar *what, GError **error)
{
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s: %s", what,
               archive_error_string (a) != NULL ? archive_error_string (a)
                                                : _("unknown error"));
  return FALSE;
}

/* The bytes of the regular files under `name`, links not followed. FALSE
 * only when cancelled: what cannot be read now fails later, with its
 * reason. */
static gboolean
count_at (Job *job, gint parent, const gchar *name, GError **error)
{
  struct stat st;

  if (g_cancellable_set_error_if_cancelled (job->cancellable, error))
    return FALSE;
  if (fstatat (parent, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
    return TRUE;
  if (S_ISREG (st.st_mode))
    job->total += (guint64) st.st_size;
  else if (S_ISDIR (st.st_mode))
    {
      gint           fd = openat (parent, name, O_RDONLY | O_DIRECTORY |
                                                    O_NOFOLLOW | O_CLOEXEC);
      DIR           *d = fd >= 0 ? fdopendir (fd) : NULL;
      struct dirent *child;
      gboolean       ok = TRUE;

      if (d == NULL)
        {
          if (fd >= 0)
            close (fd);
          return TRUE;
        }
      while (ok && (child = readdir (d)) != NULL)
        if (strcmp (child->d_name, ".") != 0 &&
            strcmp (child->d_name, "..") != 0)
          ok = count_at (job, dirfd (d), child->d_name, error);
      closedir (d);
      return ok;
    }
  return TRUE;
}

static gint
compare_names (gconstpointer a, gconstpointer b)
{
  return g_strcmp0 (*(const gchar *const *) a, *(const gchar *const *) b);
}

/* All of `data` into the archive: libarchive may take less at a time. */
static gboolean
write_all (Job *job, const guchar *data, gsize length, const gchar *inside,
           GError **error)
{
  while (length > 0)
    {
      la_ssize_t written = archive_write_data (job->out, data, length);

      if (written <= 0)
        return archive_failed (job->out, inside, error);
      data += written;
      length -= (gsize) written;
    }
  return TRUE;
}

/* Exactly the `size` bytes the header announced: a file that got shorter
 * or longer meanwhile would make a damaged archive. */
static gboolean
copy_data (Job *job, gint fd, guint64 size, const gchar *inside,
           GError **error)
{
  guint64 left = size;
  gssize  n;

  while (left > 0)
    {
      n = read (fd, job->buffer, (gsize) MIN (left, CHUNK));
      if (n < 0 && errno == EINTR)
        continue;
      if (n < 0)
        return failed_errno (error, errno, inside);
      if (n == 0)
        return changed (error, inside);
      if (!write_all (job, job->buffer, (gsize) n, inside, error))
        return FALSE;
      left -= (guint64) n;
      job->done += (guint64) n;
      if (job->progress != NULL)
        job->progress (job->done, job->total, job->user_data);
      if (g_cancellable_set_error_if_cancelled (job->cancellable, error))
        return FALSE;
    }
  do
    n = read (fd, job->buffer, 1);
  while (n < 0 && errno == EINTR);
  if (n != 0)
    return n < 0 ? failed_errno (error, errno, inside)
                 : changed (error, inside);
  return TRUE;
}

/* A link or a special file: its header, from what fstatat() saw. */
static gboolean
describe_other (Job *job, gint parent, const gchar *name,
                const struct stat *st, struct archive_entry *entry,
                const gchar *inside, GError **error)
{
  const gchar *owner;

  archive_entry_copy_stat (entry, st);
  if ((owner = archive_read_disk_uname (job->disk, st->st_uid)) != NULL)
    archive_entry_copy_uname (entry, owner);
  if ((owner = archive_read_disk_gname (job->disk, st->st_gid)) != NULL)
    archive_entry_copy_gname (entry, owner);
  if (S_ISLNK (st->st_mode))
    {
      gchar   target[PATH_MAX + 1];
      gssize  n = readlinkat (parent, name, target, PATH_MAX);

      if (n < 0)
        return errno == EINVAL ? changed (error, inside)
                               : failed_errno (error, errno, inside);
      target[n] = '\0';
      archive_entry_copy_symlink (entry, target);
    }
  return TRUE;
}

static gboolean
add_at (Job *job, gint parent, const gchar *name, const gchar *inside,
        const gchar *full, GError **error)
{
  struct archive_entry *entry;
  struct stat           st, now;
  gint                  fd = -1;
  gboolean              ok = TRUE;

  if (g_cancellable_set_error_if_cancelled (job->cancellable, error))
    return FALSE;
  if (fstatat (parent, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
    return failed_errno (error, errno, full);

  entry = archive_entry_new ();
  archive_entry_copy_pathname (entry, inside);
  archive_entry_copy_sourcepath (entry, full);
  if (S_ISREG (st.st_mode) || S_ISDIR (st.st_mode))
    {
      if (compress_before_open != NULL)
        compress_before_open (full);
      fd = openat (parent, name,
                   O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC |
                       (S_ISDIR (st.st_mode) ? O_DIRECTORY : 0));
      if (fd < 0)
        ok = errno == ELOOP || errno == ENOTDIR ? changed (error, full)
                                                : failed_errno (error, errno,
                                                                full);
      else if (fstat (fd, &now) != 0)
        ok = failed_errno (error, errno, full);
      else if (now.st_dev != st.st_dev || now.st_ino != st.st_ino ||
               (now.st_mode & S_IFMT) != (st.st_mode & S_IFMT))
        ok = changed (error, full);
      else if (archive_read_disk_entry_from_file (job->disk, entry, fd,
                                                  &now) != ARCHIVE_OK)
        ok = archive_failed (job->disk, full, error);
    }
  else
    ok = describe_other (job, parent, name, &st, entry, full, error);

  if (ok && archive_write_header (job->out, entry) < ARCHIVE_WARN)
    ok = archive_failed (job->out, inside, error);
  archive_entry_free (entry);

  if (ok && S_ISREG (st.st_mode))
    ok = copy_data (job, fd, (guint64) now.st_size, inside, error);
  else if (ok && S_ISDIR (st.st_mode))
    {
      DIR           *d = fdopendir (fd);
      GPtrArray     *children = g_ptr_array_new_with_free_func (g_free);
      struct dirent *child;
      guint          i;

      if (d == NULL)
        ok = failed_errno (error, errno, full);
      else
        {
          fd = -1;                    /* the folder's now */
          while ((child = readdir (d)) != NULL)
            if (strcmp (child->d_name, ".") != 0 &&
                strcmp (child->d_name, "..") != 0)
              g_ptr_array_add (children, g_strdup (child->d_name));
        }
      /* The same archive from the same files, whatever the disk's order. */
      g_ptr_array_sort (children, compare_names);
      for (i = 0; ok && i < children->len; i++)
        {
          const gchar *child_name = children->pdata[i];
          gchar *inner_inside = g_strconcat (inside, "/", child_name, NULL);
          gchar *inner_full = g_build_filename (full, child_name, NULL);

          ok = add_at (job, dirfd (d), child_name, inner_inside, inner_full,
                       error);
          g_free (inner_full);
          g_free (inner_inside);
        }
      g_ptr_array_unref (children);
      if (d != NULL)
        closedir (d);
    }
  if (fd >= 0)
    close (fd);
  return ok;
}

/* The archive under its own name, never over a file already there. */
static gboolean
publish (gint folder, const gchar *temp, const gchar *name,
         const gchar *archive_path, GError **error)
{
  struct stat st;

  if (compress_link_at (folder, temp, folder, name, 0) == 0)
    return TRUE;
  if (errno != EPERM && errno != EOPNOTSUPP && errno != ENOSYS &&
      errno != EMLINK)
    return failed_errno (error, errno, archive_path);
  /* No hard links on this disk (FAT, exFAT): a rename that does not
   * replace, where the disk knows it... */
  if (renameat2 (folder, temp, folder, name, RENAME_NOREPLACE) == 0)
    return TRUE;
  if (errno != EINVAL && errno != ENOSYS && errno != EOPNOTSUPP)
    return failed_errno (error, errno, archive_path);
  /* ...else looked at, then renamed. */
  if (fstatat (folder, name, &st, AT_SYMLINK_NOFOLLOW) == 0)
    return failed_errno (error, EEXIST, archive_path);
  if (renameat (folder, temp, folder, name) != 0)
    return failed_errno (error, errno, archive_path);
  return TRUE;
}

static gboolean
valid_name (const gchar *name)
{
  return *name != '\0' && strchr (name, '/') == NULL &&
         strcmp (name, ".") != 0 && strcmp (name, "..") != 0;
}

gboolean
compress_run (const gchar *archive_path, CompressFormat format,
              const gchar *dir, const gchar *const *names,
              CompressProgress progress, gpointer user_data,
              GCancellable *cancellable, GError **error)
{
  gchar   *folder_path = g_path_get_dirname (archive_path);
  gchar   *name = g_path_get_basename (archive_path);
  gchar   *temp = NULL;
  Job      job = { 0 };
  gint     folder = -1, source = -1, fd = -1;
  gboolean ok = TRUE;
  guint    i;

  for (i = 0; names[i] != NULL && ok; i++)
    if (!valid_name (names[i]))
      {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                     _("Not a name inside the folder: %s"), names[i]);
        ok = FALSE;
      }
  if (ok && !valid_name (name))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                   _("Not a file name: %s"), archive_path);
      ok = FALSE;
    }
  if (ok && (folder = open (folder_path, O_RDONLY | O_DIRECTORY |
                                             O_CLOEXEC)) < 0)
    ok = failed_errno (error, errno, folder_path);
  if (ok && (source = open (dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC)) < 0)
    ok = failed_errno (error, errno, dir);

  /* Made aside, with the permissions any new file gets (the umask is
   * applied by the system: nothing changes it). */
  while (ok && fd < 0)
    {
      g_free (temp);
      temp = g_strdup_printf (".%s.%06x", name, g_random_int () & 0xffffff);
      fd = openat (folder, temp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
                   0666);
      if (fd < 0 && errno != EEXIST)
        {
          ok = failed_errno (error, errno, archive_path);
          g_clear_pointer (&temp, g_free);
        }
    }

  job.progress = progress;
  job.user_data = user_data;
  job.cancellable = cancellable;
  for (i = 0; ok && names[i] != NULL; i++)
    ok = count_at (&job, source, names[i], error);

  if (ok)
    {
      job.buffer = g_malloc (CHUNK);
      job.disk = archive_read_disk_new ();
      archive_read_disk_set_standard_lookup (job.disk);
      archive_read_disk_set_symlink_physical (job.disk);
      job.out = archive_write_new ();
      if (format == COMPRESS_ZIP)
        archive_write_set_format_zip (job.out);
      else
        {
          archive_write_set_format_pax_restricted (job.out);
          archive_write_add_filter_gzip (job.out);
        }
      if (archive_write_open_fd (job.out, fd) != ARCHIVE_OK)
        ok = archive_failed (job.out, archive_path, error);
      for (i = 0; ok && names[i] != NULL; i++)
        {
          gchar *full = g_build_filename (dir, names[i], NULL);

          ok = add_at (&job, source, names[i], names[i], full, error);
          g_free (full);
        }
      if (ok && archive_write_close (job.out) != ARCHIVE_OK)
        ok = archive_failed (job.out, archive_path, error);
      archive_write_free (job.out);
      archive_read_free (job.disk);
      g_free (job.buffer);
    }
  if (fd >= 0 && close (fd) != 0 && ok)
    ok = failed_errno (error, errno, archive_path);

  /* Cancelled up to the last moment: then nothing appears. */
  if (ok && g_cancellable_set_error_if_cancelled (cancellable, error))
    ok = FALSE;
  if (ok)
    ok = publish (folder, temp, name, archive_path, error);
  if (temp != NULL)
    unlinkat (folder, temp, 0);

  if (source >= 0)
    close (source);
  if (folder >= 0)
    close (folder);
  g_free (temp);
  g_free (name);
  g_free (folder_path);
  return ok;
}
