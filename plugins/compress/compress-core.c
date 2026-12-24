/* compress-core.c - see compress-core.h. */
#include "compress-job.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "../plugin-i18n.h"
#include "../seven-zip.h"

const gchar *
compress_extension (CompressFormat format)
{
  static const gchar *const extensions[COMPRESS_N_FORMATS] = {
    ".zip", ".7z", ".tar.zst", ".tar.xz", ".tar.gz", ".tar.bz2"
  };

  return extensions[format];
}

gboolean
compress_can_lock (CompressFormat format)
{
  return format == COMPRESS_ZIP ||
         (format == COMPRESS_7Z && seven_available ());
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

      if (g_strcmp0 (folder, G_DIR_SEPARATOR_S) == 0 || g_strcmp0 (folder, ".") == 0)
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

gboolean
compress_failed_errno (GError **error, gint saved, const gchar *what)
{
  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved), "%s: %s",
               what, g_strerror (saved));
  return FALSE;
}

gboolean
compress_changed (GError **error, const gchar *what)
{
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
               _("%s changed while it was being compressed: try again"), what);
  return FALSE;
}

gboolean
compress_archive_failed (struct archive *a, const gchar *what, GError **error)
{
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s: %s", what,
               archive_error_string (a) != NULL ? archive_error_string (a)
                                                : _("unknown error"));
  return FALSE;
}

gint
compress_compare_names (gconstpointer a, gconstpointer b)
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
        return compress_archive_failed (job->out, inside, error);
      data += written;
      length -= (gsize) written;
    }
  return TRUE;
}

/* Exactly the `size` bytes the header announced: a file that got shorter
 * or longer meanwhile would make a damaged archive. */
gboolean
compress_copy_data (Job *job, gint fd, guint64 size, const gchar *inside,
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
        return compress_failed_errno (error, errno, inside);
      if (n == 0)
        return compress_changed (error, inside);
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
    return n < 0 ? compress_failed_errno (error, errno, inside)
                 : compress_changed (error, inside);
  return TRUE;
}

/* What makes the archive, set as the options say. */
struct archive *
compress_new_writer (const CompressOptions *options, GError **error)
{
  /* fast, normal, best */
  static const gchar *const levels[COMPRESS_N_FORMATS][3] = {
    { "1", "6", "9" }, { "1", "6", "9" }, { "1", "6", "19" },
    { "1", "6", "9" }, { "1", "6", "9" }, { "1", "6", "9" },
  };
  struct archive *out = archive_write_new ();
  const gchar    *level = levels[options->format][options->level];
  gchar          *threads;
  gboolean        ok = TRUE;

  /* The best of xz takes much memory for each thread: one, there. */
  threads = g_strdup_printf ("%u", options->level == COMPRESS_BEST
                                       ? 1 : MIN (4, g_get_num_processors ()));
  switch (options->format)
    {
    case COMPRESS_ZIP:
      archive_write_set_format_zip (out);
      archive_write_set_format_option (out, "zip", "compression-level", level);
      if (options->password != NULL)
        ok = archive_write_set_format_option (out, "zip", "encryption",
                                              "aes256") == ARCHIVE_OK &&
             archive_write_set_passphrase (out, options->password)
                 == ARCHIVE_OK;
      break;
    case COMPRESS_7Z:
      archive_write_set_format_7zip (out);
      archive_write_set_format_option (out, "7zip", "compression-level", level);
      break;
    default:
      archive_write_set_format_pax_restricted (out);
      /* A library built without one would leave a plain tar. */
      if ((options->format == COMPRESS_TAR_ZST
               ? archive_write_add_filter_zstd (out)
           : options->format == COMPRESS_TAR_XZ
               ? archive_write_add_filter_xz (out)
           : options->format == COMPRESS_TAR_BZ2
               ? archive_write_add_filter_bzip2 (out)
               : archive_write_add_filter_gzip (out)) < ARCHIVE_WARN)
        {
          g_free (threads);
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                       _("Archives of this kind cannot be made here"));
          archive_write_free (out);
          return NULL;
        }
      archive_write_set_filter_option (out, NULL, "compression-level", level);
      /* Not every filter, nor every version of the library, has it. */
      if (options->format == COMPRESS_TAR_ZST ||
          options->format == COMPRESS_TAR_XZ)
        archive_write_set_filter_option (out, NULL, "threads", threads);
      archive_clear_error (out);
      break;
    }
  g_free (threads);
  /* Never one without the password that was asked for. */
  if (options->password != NULL &&
      (!ok || options->format != COMPRESS_ZIP))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("This archive cannot have a password here"));
      archive_write_free (out);
      return NULL;
    }
  return out;
}
