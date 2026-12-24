/* compress-windows.c - the files on Windows. See compress-job.h.
 *
 * A folder is kept open while the work is in it, without letting others
 * rename or delete it: so the path of what it holds leads there until the
 * end, and nothing is reached through a folder put in its place. A link (a
 * symbolic one or a junction) is seen for what it is on the open file, and
 * stored, never followed. */
#include "compress-job.h"

#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <string.h>
#include <windows.h>

#include "../archives/utf8-names.h"
#include "../plugin-i18n.h"

static gboolean
failed_windows (GError **error, DWORD code, const gchar *what)
{
  gchar     *why = g_win32_error_message ((gint) code);
  GIOErrorEnum kind = G_IO_ERROR_FAILED;

  switch (code)
    {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
      kind = G_IO_ERROR_NOT_FOUND;
      break;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
      kind = G_IO_ERROR_EXISTS;
      break;
    case ERROR_ACCESS_DENIED:
      kind = G_IO_ERROR_PERMISSION_DENIED;
      break;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
      kind = G_IO_ERROR_BUSY;
      break;
    case ERROR_DISK_FULL:
      kind = G_IO_ERROR_NO_SPACE;
      break;
    default:
      break;
    }
  g_set_error (error, G_IO_ERROR, kind, "%s: %s", what, why);
  g_free (why);
  return FALSE;
}

/* A whole path as the system takes it at any length, and to the letter:
 * "\\?\C:\folder\name". NULL if it is not UTF-8. */
static WCHAR *
wide_path (const gchar *path)
{
  gchar *canonical = g_canonicalize_filename (path, NULL);
  gchar *full, *c;
  WCHAR *wide;

  for (c = canonical; *c != '\0'; c++)
    if (*c == '/')
      *c = '\\';
  if (g_str_has_prefix (canonical, "\\\\?\\"))
    full = g_strdup (canonical);
  else if (g_str_has_prefix (canonical, "\\\\"))
    full = g_strconcat ("\\\\?\\UNC", canonical + 1, NULL);
  else
    full = g_strconcat ("\\\\?\\", canonical, NULL);
  wide = (WCHAR *) g_utf8_to_utf16 (full, -1, NULL, NULL, NULL);
  g_free (full);
  g_free (canonical);
  return wide;
}

/* A name in a folder. Not through wide_path(): that would change "a." and
 * the like, which some programs do make. */
static WCHAR *
wide_child (const WCHAR *folder, const WCHAR *name)
{
  gsize  a = wcslen (folder), b = wcslen (name);
  WCHAR *path = g_new (WCHAR, a + b + 2);

  memcpy (path, folder, a * sizeof *path);
  if (a > 0 && folder[a - 1] != L'\\')
    path[a++] = L'\\';
  memcpy (path + a, name, (b + 1) * sizeof *path);
  return path;
}

static HANDLE
open_folder (const WCHAR *path)
{
  return CreateFileW (path, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                      FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

/* A link: something else that has a name here. Not every reparse point is
 * one: a file kept in the cloud is itself. */
static gboolean
is_link (HANDLE file, const BY_HANDLE_FILE_INFORMATION *info)
{
  FILE_ATTRIBUTE_TAG_INFO tag;

  return (info->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
         (!GetFileInformationByHandleEx (file, FileAttributeTagInfo, &tag,
                                         sizeof tag) ||
          IsReparseTagNameSurrogate (tag.ReparseTag));
}

/* Opens the thing itself, link or not, and says what it is. */
static HANDLE
open_item (const WCHAR *path, BY_HANDLE_FILE_INFORMATION *info,
           gboolean *link)
{
  HANDLE file;
  DWORD  attributes = GetFileAttributesW (path), access, share, code;

  if (attributes == INVALID_FILE_ATTRIBUTES)
    return INVALID_HANDLE_VALUE;
  access = attributes & FILE_ATTRIBUTE_DIRECTORY
               ? FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES : GENERIC_READ;
  share = FILE_SHARE_READ | FILE_SHARE_WRITE |
          (attributes & FILE_ATTRIBUTE_DIRECTORY ? 0 : FILE_SHARE_DELETE);
  file = CreateFileW (path, access, share, NULL, OPEN_EXISTING,
                      FILE_FLAG_BACKUP_SEMANTICS |
                          FILE_FLAG_OPEN_REPARSE_POINT, NULL);
  if (file == INVALID_HANDLE_VALUE)
    return file;
  if (!GetFileInformationByHandle (file, info))
    goto failed;
  *link = is_link (file, info);
  if (!*link && (info->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
      /* In the cloud: opened as any program does, or it would not come. */
      BY_HANDLE_FILE_INFORMATION now;
      HANDLE again = CreateFileW (path, access, share, NULL, OPEN_EXISTING,
                                  FILE_FLAG_BACKUP_SEMANTICS, NULL);

      if (again == INVALID_HANDLE_VALUE)
        goto failed;
      CloseHandle (file);
      file = again;
      if (!GetFileInformationByHandle (file, &now))
        goto failed;
      if (now.nFileIndexLow != info->nFileIndexLow ||
          now.nFileIndexHigh != info->nFileIndexHigh ||
          now.dwVolumeSerialNumber != info->dwVolumeSerialNumber)
        {
          SetLastError (ERROR_FILE_INVALID);
          goto failed;
        }
      *info = now;
    }
  return file;
failed:
  code = GetLastError ();
  CloseHandle (file);
  SetLastError (code);
  return INVALID_HANDLE_VALUE;
}

static guint64
size_of (const BY_HANDLE_FILE_INFORMATION *info)
{
  return ((guint64) info->nFileSizeHigh << 32) | info->nFileSizeLow;
}

static gint
compare_wide (gconstpointer a, gconstpointer b)
{
  return wcscmp (*(const WCHAR *const *) a, *(const WCHAR *const *) b);
}

/* The names in a folder, in the same order whatever the disk's. */
static GPtrArray *
names_in (const WCHAR *folder)
{
  GPtrArray       *names = g_ptr_array_new_with_free_func (g_free);
  WCHAR           *all = wide_child (folder, L"*");
  WIN32_FIND_DATAW found;
  HANDLE           search = FindFirstFileW (all, &found);
  DWORD            code = search == INVALID_HANDLE_VALUE ? GetLastError () : 0;

  g_free (all);
  if (search != INVALID_HANDLE_VALUE)
    {
      do
        if (wcscmp (found.cFileName, L".") != 0 &&
            wcscmp (found.cFileName, L"..") != 0)
          g_ptr_array_add (names, g_memdup2 (found.cFileName,
                                             (wcslen (found.cFileName) + 1) *
                                                 sizeof (WCHAR)));
      while (FindNextFileW (search, &found));
      code = GetLastError ();
      if (code == ERROR_NO_MORE_FILES)
        code = 0;
      FindClose (search);
    }
  else if (code == ERROR_FILE_NOT_FOUND)
    code = 0;                   /* the root of an empty disk */
  if (code != 0)
    {
      g_ptr_array_unref (names);
      SetLastError (code);
      return NULL;
    }
  g_ptr_array_sort (names, compare_wide);
  return names;
}

/* The bytes of the files under `path`, links not followed. FALSE only when
 * cancelled: what cannot be read now fails later, with its reason. */
static gboolean
count_at (Job *job, const WCHAR *path, GError **error)
{
  WIN32_FILE_ATTRIBUTE_DATA data;
  gboolean                  ok = TRUE;

  if (g_cancellable_set_error_if_cancelled (job->cancellable, error))
    return FALSE;
  if (!GetFileAttributesExW (path, GetFileExInfoStandard, &data))
    return TRUE;
  if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    job->total += ((guint64) data.nFileSizeHigh << 32) | data.nFileSizeLow;
  else
    {
      BY_HANDLE_FILE_INFORMATION info;
      gboolean   link = TRUE;
      HANDLE     folder = open_item (path, &info, &link);
      GPtrArray *names = folder != INVALID_HANDLE_VALUE && !link
                             ? names_in (path) : NULL;
      guint      i;

      for (i = 0; ok && names != NULL && i < names->len; i++)
        {
          WCHAR *child = wide_child (path, names->pdata[i]);

          ok = count_at (job, child, error);
          g_free (child);
        }
      if (names != NULL)
        g_ptr_array_unref (names);
      if (folder != INVALID_HANDLE_VALUE)
        CloseHandle (folder);
    }
  return ok;
}

/* Where a link leads, written with "/" as in every archive. */
static gchar *
link_target (const gchar *full, GError **error)
{
  gchar *target = g_file_read_link (full, NULL), *c;

  if (target == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("%s is a link that cannot be put into an archive"), full);
      return NULL;
    }
  for (c = target; *c != '\0'; c++)
    if (*c == '\\')
      *c = '/';
  return target;
}

static void
set_time (struct archive_entry *entry, const FILETIME *time)
{
  /* Hundreds of nanoseconds since 1601. */
  gint64 ticks = ((gint64) time->dwHighDateTime << 32) | time->dwLowDateTime;

  ticks -= G_GINT64_CONSTANT (116444736000000000);
  if (ticks > 0)
    archive_entry_set_mtime (entry, ticks / 10000000,
                             (long) (ticks % 10000000) * 100);
}

/* `path` into the archive as `inside`. `full` is for the messages. */
static gboolean
add_at (Job *job, const WCHAR *path, const gchar *inside, const gchar *full,
        GError **error)
{
  BY_HANDLE_FILE_INFORMATION info;
  struct archive_entry *entry;
  HANDLE                file;
  gboolean              link = FALSE, folder, ok = TRUE;

  if (g_cancellable_set_error_if_cancelled (job->cancellable, error))
    return FALSE;
  file = open_item (path, &info, &link);
  if (file == INVALID_HANDLE_VALUE)
    return failed_windows (error, GetLastError (), full);
  folder = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;

  entry = archive_entry_new ();
  set_entry_name (entry, inside);
  set_time (entry, &info.ftLastWriteTime);
  if (link)
    {
      gchar *target = link_target (full, error);

      ok = target != NULL;
      archive_entry_set_filetype (entry, AE_IFLNK);
      archive_entry_set_perm (entry, 0777);
      if (ok)
        set_entry_symlink (entry, target);
      g_free (target);
    }
  else if (folder)
    {
      archive_entry_set_filetype (entry, AE_IFDIR);
      archive_entry_set_perm (entry, 0755);
    }
  else
    {
      archive_entry_set_filetype (entry, AE_IFREG);
      archive_entry_set_perm (entry, 0644);
      archive_entry_set_size (entry, (la_int64_t) size_of (&info));
    }
  if (ok && archive_write_header (job->out, entry) < ARCHIVE_WARN)
    ok = compress_archive_failed (job->out, inside, error);
  archive_entry_free (entry);

  if (ok && !link && !folder)
    {
      gint fd = _open_osfhandle ((intptr_t) file, _O_RDONLY | _O_BINARY);

      if (fd < 0)
        ok = compress_failed_errno (error, errno, full);
      else
        {
          file = INVALID_HANDLE_VALUE;  /* the descriptor's now */
          ok = compress_copy_data (job, fd, size_of (&info), inside, error);
          _close (fd);
        }
    }
  else if (ok && !link)
    {
      GPtrArray *names = names_in (path);
      guint      i;

      if (names == NULL)
        ok = failed_windows (error, GetLastError (), full);
      for (i = 0; ok && i < names->len; i++)
        {
          gchar *name = g_utf16_to_utf8 (names->pdata[i], -1, NULL, NULL,
                                         NULL);

          if (name == NULL)
            {
              g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                           _("%s holds a name that is not valid text"), full);
              ok = FALSE;
            }
          else
            {
              WCHAR *child = wide_child (path, names->pdata[i]);
              gchar *inner_inside = g_strconcat (inside, "/", name, NULL);
              gchar *inner_full = g_build_filename (full, name, NULL);

              ok = add_at (job, child, inner_inside, inner_full, error);
              g_free (inner_full);
              g_free (inner_inside);
              g_free (child);
            }
          g_free (name);
        }
      if (names != NULL)
        g_ptr_array_unref (names);
    }
  if (file != INVALID_HANDLE_VALUE)
    CloseHandle (file);
  return ok;
}

/* One of these is a device, whatever comes after its dot. */
static gboolean
is_device (const gchar *name)
{
  static const gchar *const devices[] = { "CON", "PRN", "AUX", "NUL" };
  gsize n = strcspn (name, ". ");
  guint i;

  for (i = 0; i < G_N_ELEMENTS (devices); i++)
    if (n == 3 && g_ascii_strncasecmp (name, devices[i], 3) == 0)
      return TRUE;
  return n == 4 && name[3] >= '1' && name[3] <= '9' &&
         (g_ascii_strncasecmp (name, "COM", 3) == 0 ||
          g_ascii_strncasecmp (name, "LPT", 3) == 0);
}

/* A name that can be given: to the archive. */
static gboolean
good_new_name (const gchar *name)
{
  const gchar *c;

  if (*name == '\0' || is_device (name) || g_str_has_suffix (name, ".") ||
      g_str_has_suffix (name, " "))
    return FALSE;
  for (c = name; *c != '\0'; c++)
    if ((guchar) *c < 32 || strchr ("\\/:*?\"<>|", *c) != NULL)
      return FALSE;
  return TRUE;
}

/* A name that is only that: of what goes into it. */
static gboolean
is_name (const gchar *name)
{
  return *name != '\0' && strpbrk (name, "\\/:") == NULL &&
         strcmp (name, ".") != 0 && strcmp (name, "..") != 0;
}

gboolean
compress_run (const gchar *archive_path, const CompressOptions *options,
              const gchar *dir, const gchar *const *names,
              CompressProgress progress, gpointer user_data,
              GCancellable *cancellable, GError **error)
{
  gchar   *folder_path = g_path_get_dirname (archive_path);
  /* What is after the last separator, "a:b" whole. */
  const gchar *cut = MAX (strrchr (archive_path, '\\'),
                          strrchr (archive_path, '/'));
  const gchar *name = cut != NULL ? cut + 1 : archive_path;
  WCHAR   *into = wide_path (folder_path), *from = wide_path (dir);
  WCHAR   *temp = NULL, *final = NULL;
  HANDLE   folder = INVALID_HANDLE_VALUE, source = INVALID_HANDLE_VALUE;
  Job      job = { 0 };
  gint     fd = -1;
  gboolean ok = TRUE;
  guint    i;

  for (i = 0; names[i] != NULL && ok; i++)
    if (!is_name (names[i]))
      {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                     _("Not a name inside the folder: %s"), names[i]);
        ok = FALSE;
      }
  if (ok && !good_new_name (name))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                   _("Not a file name: %s"), name);
      ok = FALSE;
    }
  if (ok && (into == NULL ||
             (folder = open_folder (into)) == INVALID_HANDLE_VALUE))
    ok = failed_windows (error, GetLastError (), folder_path);
  if (ok && (from == NULL ||
             (source = open_folder (from)) == INVALID_HANDLE_VALUE))
    ok = failed_windows (error, GetLastError (), dir);

  /* Taken: said before the work, and checked again at the end. */
  if (ok)
    {
      WCHAR *wide = (WCHAR *) g_utf8_to_utf16 (name, -1, NULL, NULL, NULL);

      if (wide != NULL)
        final = wide_child (into, wide);
      g_free (wide);
      if (final == NULL)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                       _("Not a file name: %s"), name);
          ok = FALSE;
        }
      else if (GetFileAttributesW (final) != INVALID_FILE_ATTRIBUTES)
        ok = failed_windows (error, ERROR_ALREADY_EXISTS, archive_path);
    }

  /* Made aside, under a name that is nobody's. */
  while (ok && fd < 0)
    {
      gchar *aside = g_strdup_printf ("~mc-%08x.tmp", g_random_int ());
      WCHAR *wide = (WCHAR *) g_utf8_to_utf16 (aside, -1, NULL, NULL, NULL);
      HANDLE file;

      g_free (temp);
      temp = wide_child (into, wide);
      g_free (wide);
      g_free (aside);
      file = CreateFileW (temp, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                          CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
      if (file == INVALID_HANDLE_VALUE)
        {
          DWORD code = GetLastError ();

          g_clear_pointer (&temp, g_free);
          if (code != ERROR_FILE_EXISTS)
            ok = failed_windows (error, code, archive_path);
        }
      else if ((fd = _open_osfhandle ((intptr_t) file,
                                      _O_WRONLY | _O_BINARY)) < 0)
        {
          ok = compress_failed_errno (error, errno, archive_path);
          CloseHandle (file);
        }
    }

  job.progress = progress;
  job.user_data = user_data;
  job.cancellable = cancellable;
  for (i = 0; ok && names[i] != NULL; i++)
    {
      WCHAR *wide = (WCHAR *) g_utf8_to_utf16 (names[i], -1, NULL, NULL, NULL);
      WCHAR *path = wide != NULL ? wide_child (from, wide) : NULL;

      ok = path == NULL || count_at (&job, path, error);
      g_free (path);
      g_free (wide);
    }

  if (ok && (job.out = compress_new_writer (options, error)) == NULL)
    ok = FALSE;
  if (ok)
    {
      job.buffer = g_malloc (CHUNK);
      if (options->format == COMPRESS_ZIP)
        archive_write_set_options (job.out, "zip:hdrcharset=UTF-8");
      if (archive_write_open_fd (job.out, fd) != ARCHIVE_OK)
        ok = compress_archive_failed (job.out, archive_path, error);
      for (i = 0; ok && names[i] != NULL; i++)
        {
          gchar *full = g_build_filename (dir, names[i], NULL);
          WCHAR *wide = (WCHAR *) g_utf8_to_utf16 (names[i], -1, NULL, NULL,
                                                   NULL);

          if (wide == NULL)
            {
              g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                           _("Not a name inside the folder: %s"), names[i]);
              ok = FALSE;
            }
          else
            {
              WCHAR *path = wide_child (from, wide);

              ok = add_at (&job, path, names[i], full, error);
              g_free (path);
            }
          g_free (wide);
          g_free (full);
        }
      if (ok && archive_write_close (job.out) != ARCHIVE_OK)
        ok = compress_archive_failed (job.out, archive_path, error);
      archive_write_free (job.out);
      g_free (job.buffer);
    }
  if (fd >= 0 && _close (fd) != 0 && ok)
    ok = compress_failed_errno (error, errno, archive_path);

  /* Cancelled up to the last moment: then nothing appears. */
  if (ok && g_cancellable_set_error_if_cancelled (cancellable, error))
    ok = FALSE;
  /* Without MOVEFILE_REPLACE_EXISTING: never over a file already there. */
  if (ok && !MoveFileExW (temp, final, MOVEFILE_WRITE_THROUGH))
    ok = failed_windows (error, GetLastError (), archive_path);
  if (!ok && temp != NULL)
    DeleteFileW (temp);

  if (source != INVALID_HANDLE_VALUE)
    CloseHandle (source);
  if (folder != INVALID_HANDLE_VALUE)
    CloseHandle (folder);
  g_free (final);
  g_free (temp);
  g_free (from);
  g_free (into);
  g_free (folder_path);
  return ok;
}
