/* untrash.c - puts back what this program moved to the wastebasket. */
#include "untrash.h"
#include "i18n.h"

#include <glib/gstdio.h>
#include <errno.h>
#include <string.h>

#ifdef G_OS_WIN32
#include <windows.h>
#include <sddl.h>
#else
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

typedef struct {
  gchar *kept;          /* the item, in the wastebasket */
  gchar *info;          /* the file that says where it came from */
  gint64 when;
} Found;

struct _McTrashIndex {
  GHashTable *wanted;   /* comparable path, a set */
  GHashTable *keys;     /* location → comparable path: it is worked out once,
                         * a folder made again would change it */
  GHashTable *names;    /* comparable name, a set: a cheap first look */
  GHashTable *found;    /* comparable path → Found* */
  GHashTable *seen;     /* the wastebaskets already read, a set */
  gint64      since;
};

static void
found_free (gpointer data)
{
  Found *found = data;

  g_free (found->kept);
  g_free (found->info);
  g_free (found);
}

static gchar *test_top;         /* mc_trash_set_top() */

void
mc_trash_set_top (const gchar *folder)
{
  g_free (test_top);
  test_top = g_strdup (folder);
}

/* ---- paths that can be compared ----------------------------------------- */

/* Windows takes a name in any case. */
static gchar *
comparable_name (const gchar *name)
{
#ifdef G_OS_WIN32
  return g_utf8_casefold (name, -1);
#else
  return g_strdup (name);
#endif
}

/* The folder without links (Unix) or short names (Windows), as long as it
 * is there; the path as it is otherwise. */
static gchar *
real_folder (const gchar *folder)
{
#ifdef G_OS_WIN32
  gunichar2 *wide = g_utf8_to_utf16 (folder, -1, NULL, NULL, NULL);
  wchar_t    whole[32768];
  DWORD      length = wide != NULL
      ? GetLongPathNameW ((const wchar_t *) wide, whole, G_N_ELEMENTS (whole))
      : 0;

  g_free (wide);
  if (length > 0 && length < G_N_ELEMENTS (whole))
    return g_utf16_to_utf8 ((const gunichar2 *) whole, -1, NULL, NULL, NULL);
#else
  char *real = realpath (folder, NULL);

  if (real != NULL)
    {
      gchar *copy = g_strdup (real);

      free (real);
      return copy;
    }
#endif
  return g_strdup (folder);
}

/* The item itself may be a link: only its folder is resolved. */
static gchar *
comparable_path (const gchar *path)
{
  gchar *folder = g_path_get_dirname (path);
  gchar *name = g_path_get_basename (path);
  gchar *real = real_folder (folder);
  gchar *whole = g_build_filename (real, name, NULL);
  gchar *result = comparable_name (whole);

#ifdef G_OS_WIN32
  g_strdelimit (result, "/", '\\');
#endif
  g_free (whole);
  g_free (real);
  g_free (name);
  g_free (folder);
  return result;
}

/* An item of a wastebasket that says it came from `origin` at `when`: kept
 * if it is one of those wanted, the latest one for each place. */
static void
consider (McTrashIndex *index, const gchar *origin, gint64 when,
          const gchar *kept, const gchar *info)
{
  gchar *name = g_path_get_basename (origin);
  gchar *cmp_name = comparable_name (name);

  if (when >= index->since && g_hash_table_contains (index->names, cmp_name))
    {
      gchar *path = comparable_path (origin);
      Found *before = g_hash_table_lookup (index->found, path);

      if (g_hash_table_contains (index->wanted, path) &&
          (before == NULL || when > before->when))
        {
          Found *found = g_new0 (Found, 1);

          found->kept = g_strdup (kept);
          found->info = g_strdup (info);
          found->when = when;
          g_hash_table_replace (index->found, g_strdup (path), found);
        }
      g_free (path);
    }
  g_free (cmp_name);
  g_free (name);
}

/* ---- the wastebaskets of this system ------------------------------------ */

#ifdef G_OS_WIN32

/* DISK:\$Recycle.Bin\SID: for each item a file $I…, which says where it
 * was, and the item itself, $R… with the same ending. */

static gchar *
own_sid (void)
{
  HANDLE token;
  gchar *result = NULL;
  DWORD  size = 0;

  if (!OpenProcessToken (GetCurrentProcess (), TOKEN_QUERY, &token))
    return NULL;
  GetTokenInformation (token, TokenUser, NULL, 0, &size);
  if (size > 0)
    {
      TOKEN_USER *user = g_malloc (size);
      char       *text;

      if (GetTokenInformation (token, TokenUser, user, size, &size) &&
          ConvertSidToStringSidA (user->User.Sid, &text))
        {
          result = g_strdup (text);
          LocalFree (text);
        }
      g_free (user);
    }
  CloseHandle (token);
  return result;
}

static guint64
read_le (const gchar *bytes, guint n)
{
  guint64 value = 0;

  while (n-- > 0)
    value = value << 8 | (guchar) bytes[n];
  return value;
}

/* Eight bytes each: the version (1 or 2), the size, when (100 ns from
 * 1601). Then the path in UTF-16: 260 characters in version 1, preceded by
 * its length in version 2. */
static gchar *
read_info (const gchar *info, gint64 *when)
{
  gchar *bytes = NULL, *path = NULL;
  gsize  length;

  if (!g_file_get_contents (info, &bytes, &length, NULL))
    return NULL;
  if (length > 28)
    {
      guint64 version = read_le (bytes, 8);
      gsize   start = version == 1 ? 24 : 28;
      glong   units = (length - start) / 2;

      *when = (gint64) (read_le (bytes + 16, 8) / 10000000) -
              G_GINT64_CONSTANT (11644473600);
      if (version == 1 || version == 2)
        path = g_utf16_to_utf8 ((const gunichar2 *) (bytes + start), units,
                                NULL, NULL, NULL);
    }
  g_free (bytes);
  return path;
}

static void
read_trashes_of (McTrashIndex *index, const gchar *path)
{
  gchar       *sid, *folder;
  GDir        *dir;
  const gchar *name;

  if (!g_ascii_isalpha (path[0]) || path[1] != ':')
    return;                     /* a network place has no Recycle Bin */
  sid = own_sid ();
  if (sid == NULL)
    return;
  folder = g_strdup_printf ("%c:\\$Recycle.Bin\\%s",
                            g_ascii_toupper (path[0]), sid);
  g_free (sid);
  if (!g_hash_table_add (index->seen, g_strdup (folder)) ||
      (dir = g_dir_open (folder, 0, NULL)) == NULL)
    {
      g_free (folder);
      return;
    }
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      gchar *info, *kept_name, *kept, *origin;
      gint64 when = 0;

      if (!g_str_has_prefix (name, "$I"))
        continue;
      info = g_build_filename (folder, name, NULL);
      kept_name = g_strdup (name);
      kept_name[1] = 'R';
      kept = g_build_filename (folder, kept_name, NULL);
      origin = read_info (info, &when);
      if (origin != NULL)
        consider (index, origin, when, kept, info);
      g_free (origin);
      g_free (kept);
      g_free (kept_name);
      g_free (info);
    }
  g_dir_close (dir);
  g_free (folder);
}

#else

/* TRASH/info/NAME.trashinfo says where TRASH/files/NAME was: a whole path
 * or, outside the home's wastebasket, one from the top of its disk. */
static void
read_trash (McTrashIndex *index, const gchar *trash, const gchar *top)
{
  gchar       *folder;
  GDir        *dir;
  const gchar *name;

  if (!g_hash_table_add (index->seen, g_strdup (trash)))
    return;
  folder = g_build_filename (trash, "info", NULL);
  dir = g_dir_open (folder, 0, NULL);
  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
      GKeyFile *file;
      gchar    *info, *escaped, *date, *path;

      if (!g_str_has_suffix (name, ".trashinfo"))
        continue;
      info = g_build_filename (folder, name, NULL);
      file = g_key_file_new ();
      g_key_file_load_from_file (file, info, G_KEY_FILE_NONE, NULL);
      escaped = g_key_file_get_string (file, "Trash Info", "Path", NULL);
      date = g_key_file_get_string (file, "Trash Info", "DeletionDate", NULL);
      path = escaped != NULL ? g_uri_unescape_string (escaped, NULL) : NULL;
      if (path != NULL && date != NULL)
        {
          GTimeZone *here = g_time_zone_new_local ();
          GDateTime *when = g_date_time_new_from_iso8601 (date, here);
          gchar     *own = g_strndup (name,
                                      strlen (name) - strlen (".trashinfo"));
          gchar     *kept = g_build_filename (trash, "files", own, NULL);
          gchar     *origin = g_path_is_absolute (path)
              ? g_strdup (path) : g_build_filename (top, path, NULL);

          if (when != NULL)
            {
              consider (index, origin, g_date_time_to_unix (when), kept, info);
              g_date_time_unref (when);
            }
          g_free (origin);
          g_free (kept);
          g_free (own);
          g_time_zone_unref (here);
        }
      g_free (path);
      g_free (date);
      g_free (escaped);
      g_key_file_free (file);
      g_free (info);
    }
  if (dir != NULL)
    g_dir_close (dir);
  g_free (folder);
}

/* A folder, not a link to one, of this person. */
static gboolean
is_our_folder (const gchar *path)
{
  struct stat s;

  return lstat (path, &s) == 0 && S_ISDIR (s.st_mode) && s.st_uid == getuid ();
}

/* The folder shared by all, which nobody can take from another. */
static gboolean
is_shared_trash (const gchar *path)
{
  struct stat s;

  return lstat (path, &s) == 0 && S_ISDIR (s.st_mode) &&
         (s.st_mode & S_ISVTX) != 0;
}

static gboolean
is_top_of_disk (const gchar *folder, const gchar *above)
{
  struct stat s, up;

  return g_str_equal (folder, above) || g_strcmp0 (folder, test_top) == 0 ||
         (stat (folder, &s) == 0 && stat (above, &up) == 0 &&
          s.st_dev != up.st_dev);
}

/* The one of the home and, on another disk, the one at its top. Only there:
 * in any other folder one called so came with the folder, and what it says
 * was not written by this program or by its fellows. */
static void
read_trashes_of (McTrashIndex *index, const gchar *path)
{
  gchar *home = g_build_filename (g_get_user_data_dir (), "Trash", NULL);
  gchar *given = g_path_get_dirname (path);
  gchar *folder = real_folder (given);

  read_trash (index, home, "/");
  while (g_hash_table_add (index->seen, g_strconcat (folder, "/", NULL)))
    {
      gchar *all = g_strdup_printf ("%s/.Trash", folder);
      gchar *shared = g_strdup_printf ("%s/%lu", all, (gulong) getuid ());
      gchar *own = g_strdup_printf ("%s/.Trash-%lu", folder,
                                    (gulong) getuid ());
      gchar *above = g_path_get_dirname (folder);

      if (is_top_of_disk (folder, above))
        {
          if (is_shared_trash (all) && is_our_folder (shared))
            read_trash (index, shared, folder);
          if (is_our_folder (own))
            read_trash (index, own, folder);
        }
      g_free (all);
      g_free (own);
      g_free (shared);
      g_free (folder);
      folder = above;
    }
  g_free (folder);
  g_free (given);
  g_free (home);
}

#endif

/* ---- the public functions ----------------------------------------------- */

McTrashIndex *
mc_trash_index_new (GPtrArray *uris, gint64 since)
{
  McTrashIndex *index = g_new0 (McTrashIndex, 1);
  guint         i;

  index->wanted = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  index->keys = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  index->names = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  index->seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  index->found = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                        found_free);
  index->since = since;
  for (i = 0; i < uris->len; i++)
    {
      gchar *path = g_filename_from_uri (g_ptr_array_index (uris, i), NULL,
                                         NULL);
      gchar *name;

      if (path == NULL)
        continue;
      name = g_path_get_basename (path);
      g_hash_table_add (index->wanted, comparable_path (path));
      g_hash_table_insert (index->keys,
                           g_strdup (g_ptr_array_index (uris, i)),
                           comparable_path (path));
      g_hash_table_add (index->names, comparable_name (name));
      g_free (name);
      g_free (path);
    }
  for (i = 0; i < uris->len; i++)
    {
      gchar *path = g_filename_from_uri (g_ptr_array_index (uris, i), NULL,
                                         NULL);

      if (path != NULL)
        read_trashes_of (index, path);
      g_free (path);
    }
  return index;
}

void
mc_trash_index_free (McTrashIndex *index)
{
  if (index == NULL)
    return;
  g_hash_table_unref (index->wanted);
  g_hash_table_unref (index->keys);
  g_hash_table_unref (index->names);
  g_hash_table_unref (index->seen);
  g_hash_table_unref (index->found);
  g_free (index);
}

gboolean
mc_op_untrash (McTrashIndex *index, const gchar *uri, GError **error)
{
  gchar    *path = g_filename_from_uri (uri, NULL, error);
  const gchar *key = g_hash_table_lookup (index->keys, uri);
  gchar    *folder, *shown;
  Found    *found;
  GError   *problem = NULL;
  gboolean  ok = FALSE;

  if (path == NULL)
    return FALSE;
  folder = g_path_get_dirname (path);
  shown = g_filename_display_name (path);
  found = key != NULL ? g_hash_table_lookup (index->found, key) : NULL;

  if (found == NULL)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                 _("“%s” is not in the wastebasket any more"), shown);
  else if (g_mkdir_with_parents (folder, 0777) != 0)
    {
      int code = errno;

      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (code),
                   _("The folder of “%s” cannot be made again: %s"), shown,
                   g_strerror (code));
    }
  else
    {
      GFile *from = g_file_new_for_path (found->kept);
      GFile *to = g_file_new_for_path (path);

      ok = g_file_move (from, to,
                        G_FILE_COPY_NOFOLLOW_SYMLINKS |
                            G_FILE_COPY_ALL_METADATA,
                        NULL, NULL, NULL, &problem);
      g_object_unref (from);
      g_object_unref (to);
      if (ok)
        {
          g_unlink (found->info);
          g_hash_table_remove (index->found, key);
        }
      else if (g_error_matches (problem, G_IO_ERROR, G_IO_ERROR_EXISTS))
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                     _("“%s” is there again: rename or move it first"), shown);
      else
        {
          g_propagate_error (error, problem);
          problem = NULL;
        }
      g_clear_error (&problem);
    }
  g_free (shown);
  g_free (folder);
  g_free (path);
  return ok;
}
