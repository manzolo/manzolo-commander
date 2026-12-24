/* archive-extract.c - see archive-extract.h. */
#define _GNU_SOURCE             /* renameat2(), newlocale() */
#include "archive-extract.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifdef G_OS_UNIX
#include <stdlib.h>
#include <unistd.h>
#endif

#include "../plugin-i18n.h"
#include "../seven-zip.h"
#include "utf8-names.h"

#define BLOCK (64 * 1024)

static gboolean
fail_errno (GError **error, gint why, const gchar *what)
{
  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (why), "%s: %s", what,
               g_strerror (why));
  return FALSE;
}

static gboolean
fail_archive (GError **error, struct archive *a)
{
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s",
               archive_error_string (a) != NULL ? archive_error_string (a)
                                                : _("unknown error"));
  return FALSE;
}

/* ---- names ------------------------------------------------------------------ */

gchar *
archive_stem (const gchar *name)
{
  const gchar *dot = strrchr (name, '.');
  gchar       *stem, *lower;

  if (dot == NULL || dot == name)
    return g_strdup (name);
  stem = g_strndup (name, dot - name);
  lower = g_ascii_strdown (stem, -1);
  if (g_str_has_suffix (lower, ".tar") && strlen (stem) > 4)
    stem[strlen (stem) - 4] = '\0';
  g_free (lower);
  return stem;
}

/* From `from` to `to`, unless something is there: then FALSE, and EEXIST. */
static gboolean
move_to_free_name (const gchar *from, const gchar *to)
{
  GStatBuf s;

#if defined (__linux__) && defined (RENAME_NOREPLACE)
  if (renameat2 (AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0)
    return TRUE;
  if (errno != EINVAL && errno != ENOSYS && errno != EOPNOTSUPP)
    return FALSE;
#endif
  if (g_lstat (to, &s) == 0)
    {
      errno = EEXIST;
      return FALSE;
    }
  return g_rename (from, to) == 0;
}

/* `made` into `folder` as `name`, or "name (2)", "name (3)"... */
static gchar *
publish (const gchar *made, const gchar *folder, const gchar *name,
         GError **error)
{
  GStatBuf s;
  gboolean closed;
  gchar   *to = NULL;
  gint     n;

  /* A folder nobody may write in cannot be moved: for a moment it can. */
  closed = g_lstat (made, &s) == 0 && S_ISDIR (s.st_mode) &&
           (s.st_mode & 0200) == 0;
  if (closed)
    g_chmod (made, 0700);
  for (n = 1; n < 10000; n++)
    {
      const gchar *dot = strrchr (name, '.');
      gsize        stem = dot != NULL && dot != name && !S_ISDIR (s.st_mode)
          ? (gsize) (dot - name) : strlen (name);
      gchar       *numbered = n == 1
          ? g_strdup (name)
          : g_strdup_printf ("%.*s (%d)%s", (int) stem, name, n, name + stem);

      g_free (to);
      to = g_build_filename (folder, numbered, NULL);
      g_free (numbered);
      if (move_to_free_name (made, to))
        {
          if (closed)
            g_chmod (to, s.st_mode & 0777);
          return to;
        }
      if (errno != EEXIST && errno != ENOTEMPTY)
        break;
    }
  fail_errno (error, errno, to);
  g_free (to);
  return NULL;
}

/* A folder of ours, that nobody else can write in. */
static void
remove_tree (const gchar *path)
{
  GStatBuf     s;
  GDir        *dir;
  const gchar *name;

  if (g_lstat (path, &s) != 0)
    return;
  if (!S_ISDIR (s.st_mode))
    {
      g_unlink (path);
      return;
    }
  g_chmod (path, 0700);
  dir = g_dir_open (path, 0, NULL);
  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
      gchar *child = g_build_filename (path, name, NULL);

      remove_tree (child);
      g_free (child);
    }
  if (dir != NULL)
    g_dir_close (dir);
  g_rmdir (path);
}

/* The name of the only thing in there, or NULL. */
static gchar *
only_child (const gchar *path)
{
  GDir  *dir = g_dir_open (path, 0, NULL);
  gchar *first;

  if (dir == NULL)
    return NULL;
  first = g_strdup (g_dir_read_name (dir));
  if (first != NULL && g_dir_read_name (dir) != NULL)
    g_clear_pointer (&first, g_free);
  g_dir_close (dir);
  return first;
}

/* ---- through libarchive ----------------------------------------------------------- */

static struct archive *
open_archive (const Store *store, guint64 *size, GError **error)
{
  struct archive *a = archive_read_new ();
  GStatBuf        s;
  gint            r;

  *size = g_stat (store_path (store), &s) == 0 ? (guint64) s.st_size : 0;
  archive_read_support_filter_all (a);
  archive_read_support_format_all (a);
  if (store_get_password (store) != NULL)
    archive_read_add_passphrase (a, store_get_password (store));
#ifdef G_OS_WIN32
  {
    gunichar2 *wide = g_utf8_to_utf16 (store_path (store), -1, NULL, NULL,
                                       NULL);

    r = archive_read_open_filename_w (a, (wchar_t *) wide, BLOCK);
    g_free (wide);
  }
#else
  r = archive_read_open_filename (a, store_path (store), BLOCK);
#endif
  if (r == ARCHIVE_OK)
    return a;
  fail_archive (error, a);
  archive_read_free (a);
  return NULL;
}

static void
tell_progress (struct archive *a, guint64 size, volatile gint *permille)
{
  if (permille != NULL && size > 0)
    g_atomic_int_set (permille, (gint) MIN (1000, archive_filter_bytes (a, -1)
                                                      * 1000.0 / size));
}

/* The contents of the entry `a` is at: to `out`, or nowhere if NULL. */
static gboolean
pass_contents (struct archive *a, struct archive *out, guint64 size,
               guint64 *bytes, volatile gint *permille,
               GCancellable *cancellable, GError **error)
{
  const void *block;
  size_t      length;
  la_int64_t  offset;
  gint        r;

  while ((r = archive_read_data_block (a, &block, &length, &offset))
             == ARCHIVE_OK || r == ARCHIVE_RETRY)
    {
      if (g_cancellable_set_error_if_cancelled (cancellable, error))
        return FALSE;
      if (r == ARCHIVE_RETRY)
        continue;
      if (out != NULL &&
          archive_write_data_block (out, block, length, offset) < ARCHIVE_WARN)
        return fail_archive (error, out);
      if (bytes != NULL)
        *bytes += length;
      tell_progress (a, size, permille);
    }
  return r == ARCHIVE_EOF || fail_archive (error, a);
}

/* `raw`, a name of the archive, as a path in `folder`; `raw` that leads out
 * is an error, one that says nothing ("./") an empty path. */
static gchar *
path_in (const gchar *folder, const gchar *raw, GError **error)
{
  gchar *clean = raw != NULL ? store_clean_path (raw) : NULL;
  gchar *path;

  if (clean == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                   _("it has names that lead out of it"));
      return NULL;
    }
  path = *clean != '\0' ? g_strconcat (folder, "/", clean, NULL)
                        : g_strdup ("");
  g_free (clean);
  return path;
}

static void
set_path (struct archive_entry *entry, const gchar *path)
{
#ifdef G_OS_WIN32
  archive_entry_update_pathname_utf8 (entry, path);
#else
  archive_entry_copy_pathname (entry, path);
#endif
}

/* "Report" and "report" are two in an archive, and one on some disks: the
 * second would take the place of the first. The same name again, as a tar
 * can have, is another matter: the last one counts. */
static gboolean
is_new_or_same (GHashTable *written, const gchar *path, GError **error)
{
  GStatBuf s;
  gchar   *name;

  if (g_hash_table_contains (written, path) || g_lstat (path, &s) != 0)
    {
      g_hash_table_add (written, g_strdup (path));
      return TRUE;
    }
  name = g_path_get_basename (path);
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
               _("“%s”: for this disk it is the same name as another one of "
                 "the archive"), name);
  g_free (name);
  return FALSE;
}

static gboolean
extract_entry (struct archive *a, struct archive_entry *entry,
               struct archive *out, const gchar *folder,
               GHashTable *written, guint64 size,
               volatile gint *permille, GCancellable *cancellable,
               GError **error)
{
  const gchar *raw = archive_entry_pathname_utf8 (entry);
  const gchar *other = archive_entry_hardlink (entry);
  gchar       *path;
  gboolean     ok = TRUE;

  path = path_in (folder, raw != NULL ? raw : archive_entry_pathname (entry),
                  error);
  if (path == NULL)
    return FALSE;
  if (*path == '\0')
    {
      g_free (path);
      return TRUE;
    }
  set_path (entry, path);
  if (other != NULL)
    {
      gchar *first = path_in (folder, other, error);

      ok = first != NULL;
      if (ok)
        archive_entry_copy_hardlink (entry, first);
      g_free (first);
    }
  if (ok && archive_entry_filetype (entry) != AE_IFDIR)
    ok = is_new_or_same (written, path, error);
  if (ok && archive_write_header (out, entry) < ARCHIVE_WARN)
    ok = fail_archive (error, out);
  if (ok && (!archive_entry_size_is_set (entry) ||
             archive_entry_size (entry) > 0))
    ok = pass_contents (a, out, size, NULL, permille, cancellable, error);
  if (ok && archive_write_finish_entry (out) < ARCHIVE_WARN)
    ok = fail_archive (error, out);
  g_free (path);
  return ok;
}

static gboolean
extract_with_libarchive (const Store *store, const gchar *folder,
                         volatile gint *permille, GCancellable *cancellable,
                         GError **error)
{
  guint64               size;
  struct archive       *a = open_archive (store, &size, error), *out;
  struct archive_entry *entry;
  gboolean              ok = TRUE;
  gint                  r = ARCHIVE_EOF;
  GHashTable           *written;

  if (a == NULL)
    return FALSE;
  written = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  out = archive_write_disk_new ();
  /* The dates; not the owners, nor rights beyond those a new file gets. */
  archive_write_disk_set_options (out, ARCHIVE_EXTRACT_TIME |
                                           ARCHIVE_EXTRACT_SECURE_SYMLINKS |
                                           ARCHIVE_EXTRACT_SECURE_NODOTDOT);
  while (ok && ((r = archive_read_next_header (a, &entry)) == ARCHIVE_OK ||
                r == ARCHIVE_WARN))
    ok = !g_cancellable_set_error_if_cancelled (cancellable, error) &&
         extract_entry (a, entry, out, folder, written, size, permille,
                        cancellable, error);
  if (ok && r != ARCHIVE_EOF)
    ok = fail_archive (error, a);
  if (archive_write_close (out) < ARCHIVE_WARN && ok)
    ok = fail_archive (error, out);
  archive_write_free (out);
  archive_read_free (a);
  g_hash_table_unref (written);
  return ok;
}

/* ---- through 7z ----------------------------------------------------------------- */

static gboolean
run_seven (const Store *store, const gchar *const *args,
           volatile gint *permille, GCancellable *cancellable, GError **error)
{
  Seven   *seven = seven_start (args, NULL, store_get_password (store), error);
  gboolean ok;

  if (seven == NULL)
    return FALSE;
  ok = seven_follow (seven, permille, cancellable, error) &&
       seven_finish (seven, error);
  seven_free (seven);
  return ok;
}

/* ---- all of it --------------------------------------------------------------------- */

gchar *
extract_archive (const Store *store, const gchar *folder,
                 volatile gint *permille, GCancellable *cancellable,
                 GError **error)
{
  gchar   *real, *name, *stem, *aside, *only, *result = NULL;
  gboolean ok;

#ifdef G_OS_UNIX
  {
    /* A link on the way to the folder is not one of the archive's. */
    char *resolved = realpath (folder, NULL);

    real = g_strdup (resolved != NULL ? resolved : folder);
    free (resolved);
  }
#else
  real = g_strdup (folder);
#endif
  name = g_path_get_basename (store_path (store));
  stem = archive_stem (name);
  aside = g_build_filename (real, ".mc-extract-XXXXXX", NULL);
  if (g_mkdtemp (aside) == NULL)
    {
      fail_errno (error, errno, folder);
      g_clear_pointer (&aside, g_free);
      ok = FALSE;
    }
  else if (store_needs_seven (store))
    {
      gchar             *to = g_strconcat ("-o", aside, NULL);
      const gchar *const args[] = { "x", "-y", "-aou", "-bsp1", "-spd", to,
                                    "--", store_path (store), NULL };

      ok = run_seven (store, args, permille, cancellable, error);
      g_free (to);
    }
  else
    WITH_UTF8 (ok, extract_with_libarchive (store, aside, permille,
                                            cancellable, error));

  if (ok && !g_cancellable_set_error_if_cancelled (cancellable, error))
    {
      only = only_child (aside);
      if (only != NULL)
        {
          gchar *made = g_build_filename (aside, only, NULL);

          result = publish (made, real, only, error);
          g_free (made);
        }
      else
        {
#ifdef G_OS_UNIX
          GStatBuf like;

          /* As any new folder: as open as the one it is in lets it be,
           * never more than the usual. */
          g_chmod (aside, g_stat (real, &like) == 0
                              ? 0700 | (like.st_mode & 0055) : 0700);
#endif
          result = publish (aside, real, stem, error);
        }
      g_free (only);
    }
  if (aside != NULL)
    remove_tree (aside);
  g_free (aside);
  g_free (stem);
  g_free (name);
  g_free (real);
  return result;
}

static void
count (Node *folder, guint64 *files, guint64 *bytes)
{
  GHashTableIter iter;
  gpointer       data;

  g_hash_table_iter_init (&iter, folder->children);
  while (g_hash_table_iter_next (&iter, NULL, &data))
    if (((Node *) data)->children != NULL)
      count (data, files, bytes);
    else
      {
        (*files)++;
        *bytes += ((Node *) data)->size;
      }
}

static gboolean
verify_with_libarchive (const Store *store, guint64 *files, guint64 *bytes,
                        volatile gint *permille, GCancellable *cancellable,
                        GError **error)
{
  guint64               size;
  struct archive       *a = open_archive (store, &size, error);
  struct archive_entry *entry;
  gboolean              ok = TRUE;
  gint                  r = ARCHIVE_EOF;

  if (a == NULL)
    return FALSE;
  while (ok && ((r = archive_read_next_header (a, &entry)) == ARCHIVE_OK ||
                r == ARCHIVE_WARN))
    {
      const gchar *raw = archive_entry_pathname_utf8 (entry);
      gchar       *name = g_strdup (raw != NULL ? raw : "?");

      if (archive_entry_filetype (entry) != AE_IFDIR)
        (*files)++;
      ok = pass_contents (a, NULL, size, bytes, permille, cancellable, error);
      if (!ok && !g_cancellable_is_cancelled (cancellable))
        g_prefix_error (error, "%s: ", name);
      g_free (name);
    }
  if (ok && r != ARCHIVE_EOF)
    ok = fail_archive (error, a);
  archive_read_free (a);
  return ok;
}

gboolean
verify_archive (const Store *store, guint64 *files, guint64 *bytes,
                volatile gint *permille, GCancellable *cancellable,
                GError **error)
{
  gboolean ok;

  *files = *bytes = 0;
  if (store_needs_seven (store))
    {
      const gchar *const args[] = { "t", "-bsp1", "-spd", "--",
                                    store_path (store), NULL };

      count (store_find ((Store *) store, ""), files, bytes);
      return run_seven (store, args, permille, cancellable, error);
    }
  WITH_UTF8 (ok, verify_with_libarchive (store, files, bytes, permille,
                                         cancellable, error));
  return ok;
}
