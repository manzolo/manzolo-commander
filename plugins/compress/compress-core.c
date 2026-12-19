/* compress-core.c - see compress-core.h. */
#include "compress-core.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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
          return g_strdup ("Archive");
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

typedef struct {
  struct archive   *out;
  struct archive   *disk;
  CompressProgress  progress;
  gpointer          user_data;
  GCancellable     *cancellable;
  guint64           done, total;
  guchar           *buffer;
} Job;

/* The bytes of the regular files under `path`, links not followed. */
static guint64
size_under (const gchar *path)
{
  GStatBuf st;
  guint64  size = 0;

  if (g_lstat (path, &st) != 0)
    return 0;
  if (S_ISREG (st.st_mode))
    return (guint64) st.st_size;
  if (S_ISDIR (st.st_mode))
    {
      GDir        *d = g_dir_open (path, 0, NULL);
      const gchar *child;

      while (d != NULL && (child = g_dir_read_name (d)) != NULL)
        {
          gchar *inner = g_build_filename (path, child, NULL);

          size += size_under (inner);
          g_free (inner);
        }
      if (d != NULL)
        g_dir_close (d);
    }
  return size;
}

static gboolean
archive_failed (struct archive *a, const gchar *what, GError **error)
{
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s: %s", what,
               archive_error_string (a) != NULL ? archive_error_string (a)
                                                : "unknown error");
  return FALSE;
}

static gint
compare_names (gconstpointer a, gconstpointer b)
{
  return g_strcmp0 (*(const gchar *const *) a, *(const gchar *const *) b);
}

static gboolean
add_path (Job *job, const gchar *path, const gchar *inside, GError **error)
{
  struct archive_entry *entry;
  GStatBuf              st;
  gboolean              ok = TRUE;

  if (g_cancellable_set_error_if_cancelled (job->cancellable, error))
    return FALSE;
  if (g_lstat (path, &st) != 0)
    {
      gint saved = errno;

      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved),
                   "%s: %s", path, g_strerror (saved));
      return FALSE;
    }

  entry = archive_entry_new ();
  archive_entry_copy_pathname (entry, inside);
  archive_entry_copy_sourcepath (entry, path);
  if (archive_read_disk_entry_from_file (job->disk, entry, -1, NULL) !=
      ARCHIVE_OK)
    {
      archive_entry_free (entry);
      return archive_failed (job->disk, path, error);
    }
  if (archive_write_header (job->out, entry) < ARCHIVE_WARN)
    {
      archive_entry_free (entry);
      return archive_failed (job->out, inside, error);
    }
  archive_entry_free (entry);

  if (S_ISREG (st.st_mode))
    {
      gint fd = g_open (path, O_RDONLY, 0);
      gssize n;

      if (fd < 0)
        {
          gint saved = errno;

          g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved),
                       "%s: %s", path, g_strerror (saved));
          return FALSE;
        }
      while (ok && (n = read (fd, job->buffer, CHUNK)) > 0)
        {
          if (archive_write_data (job->out, job->buffer, (size_t) n) < 0)
            ok = archive_failed (job->out, inside, error);
          else if (g_cancellable_set_error_if_cancelled (job->cancellable,
                                                         error))
            ok = FALSE;
          job->done += (guint64) n;
          if (ok && job->progress != NULL)
            job->progress (job->done, job->total, job->user_data);
        }
      if (ok && n < 0)
        {
          gint saved = errno;

          g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved),
                       "%s: %s", path, g_strerror (saved));
          ok = FALSE;
        }
      close (fd);
    }
  else if (S_ISDIR (st.st_mode))
    {
      GDir        *d = g_dir_open (path, 0, error);
      GPtrArray   *children;
      const gchar *child;
      guint        i;

      if (d == NULL)
        return FALSE;
      children = g_ptr_array_new_with_free_func (g_free);
      while ((child = g_dir_read_name (d)) != NULL)
        g_ptr_array_add (children, g_strdup (child));
      g_dir_close (d);
      /* The same archive from the same files, whatever the disk's order. */
      g_ptr_array_sort (children, compare_names);
      for (i = 0; ok && i < children->len; i++)
        {
          gchar *inner = g_build_filename (path, children->pdata[i], NULL);
          gchar *inner_inside = g_strconcat (inside, "/", children->pdata[i],
                                             NULL);

          ok = add_path (job, inner, inner_inside, error);
          g_free (inner_inside);
          g_free (inner);
        }
      g_ptr_array_unref (children);
    }
  return ok;
}

gboolean
compress_run (const gchar *archive_path, CompressFormat format,
              const gchar *dir, const gchar *const *names,
              CompressProgress progress, gpointer user_data,
              GCancellable *cancellable, GError **error)
{
  gchar  *folder = g_path_get_dirname (archive_path);
  gchar  *name = g_path_get_basename (archive_path);
  gchar  *pattern = g_strdup_printf (".%s.XXXXXX", name);
  gchar  *temp = g_build_filename (folder, pattern, NULL);
  Job     job = { 0 };
  gint    fd;
  gboolean ok = TRUE;
  mode_t  mask;
  guint   i;

  g_free (pattern);
  g_free (name);
  g_free (folder);

  fd = g_mkstemp (temp);
  if (fd < 0)
    {
      gint saved = errno;

      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved),
                   "%s: %s", archive_path, g_strerror (saved));
      g_free (temp);
      return FALSE;
    }
  /* The permissions a new file would have, not mkstemp's 0600. */
  mask = umask (0);
  umask (mask);
  fchmod (fd, 0666 & ~mask);

  job.progress = progress;
  job.user_data = user_data;
  job.cancellable = cancellable;
  job.buffer = g_malloc (CHUNK);
  for (i = 0; names[i] != NULL; i++)
    {
      gchar *path = g_build_filename (dir, names[i], NULL);

      job.total += size_under (path);
      g_free (path);
    }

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
      gchar *path = g_build_filename (dir, names[i], NULL);

      ok = add_path (&job, path, names[i], error);
      g_free (path);
    }
  if (ok && archive_write_close (job.out) != ARCHIVE_OK)
    ok = archive_failed (job.out, archive_path, error);
  archive_write_free (job.out);
  archive_read_free (job.disk);
  g_free (job.buffer);
  if (close (fd) != 0 && ok)
    {
      gint saved = errno;

      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved),
                   "%s: %s", archive_path, g_strerror (saved));
      ok = FALSE;
    }

  /* A hard link does not replace what is there: the archive appears only
   * under a name that was free. */
  if (ok && link (temp, archive_path) != 0)
    {
      gint saved = errno;

      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved),
                   "%s: %s", archive_path, g_strerror (saved));
      ok = FALSE;
    }
  g_unlink (temp);
  g_free (temp);
  return ok;
}
