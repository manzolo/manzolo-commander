/* test-compress-windows.c - "Compress…" on Windows: what is put into an
 * archive is what comes out of it. */
#include <archive.h>
#include <archive_entry.h>
#include <glib/gstdio.h>
#include <string.h>
#include <windows.h>

#include "compress/compress-core.h"

#define DEEP "a-folder-with-a-name-long-enough-to-pass-the-old-limit-of-windows"

static gchar *dir;
static const gchar *const all[] = { "a.txt", "folder", "\xc3\xa8 \xe2\x82\xac.txt",
                                    NULL };
static const gchar EXPECTED[] =
    "a.txt|file|alpha\n"
    "folder/b.txt|file|beta beta\n"
    "folder/empty|dir|\n"
    "folder/no name.|file|dot\n"
    "folder|dir|\n"
    "\xc3\xa8 \xe2\x82\xac.txt|file|e grave\n";

static WCHAR *
wide (const gchar *relative)
{
  gchar *path = g_strconcat ("\\\\?\\", dir, "\\", relative, NULL), *c;
  WCHAR *text;

  for (c = path; *c != '\0'; c++)
    if (*c == '/')
      *c = '\\';
  text = (WCHAR *) g_utf8_to_utf16 (path, -1, NULL, NULL, NULL);
  g_free (path);
  return text;
}

static void
make_file (const gchar *relative, const gchar *text)
{
  WCHAR *path = wide (relative);
  HANDLE f = CreateFileW (path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
  DWORD  n;

  g_assert_true (f != INVALID_HANDLE_VALUE);
  g_assert_true (WriteFile (f, text, (DWORD) strlen (text), &n, NULL));
  CloseHandle (f);
  g_free (path);
}

static void
make_folder (const gchar *relative)
{
  WCHAR *path = wide (relative);

  g_assert_true (CreateDirectoryW (path, NULL));
  g_free (path);
}

static void
remove_all (const WCHAR *path)
{
  gchar *text = g_utf16_to_utf8 ((const gunichar2 *) path, -1, NULL, NULL, NULL);
  gchar *all_of_it = g_strconcat (text, "\\*", NULL);
  WCHAR *pattern = (WCHAR *) g_utf8_to_utf16 (all_of_it, -1, NULL, NULL, NULL);
  WIN32_FIND_DATAW found;
  HANDLE search = FindFirstFileW (pattern, &found);

  if (search != INVALID_HANDLE_VALUE)
    {
      do
        if (wcscmp (found.cFileName, L".") != 0 &&
            wcscmp (found.cFileName, L"..") != 0)
          {
            gchar *name = g_utf16_to_utf8 ((const gunichar2 *) found.cFileName, -1, NULL,
                                           NULL, NULL);
            gchar *child = g_strconcat (text, "\\", name, NULL);
            WCHAR *inner = (WCHAR *) g_utf8_to_utf16 (child, -1, NULL, NULL,
                                                      NULL);

            if (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
              RemoveDirectoryW (inner);
            else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
              remove_all (inner);
            else
              DeleteFileW (inner);
            g_free (inner);
            g_free (child);
            g_free (name);
          }
      while (FindNextFileW (search, &found));
      FindClose (search);
    }
  RemoveDirectoryW (path);
  g_free (pattern);
  g_free (all_of_it);
  g_free (text);
}

static void
begin (void)
{
  gchar *c;

  dir = g_dir_make_tmp ("mc-compress-XXXXXX", NULL);
  g_assert_nonnull (dir);
  for (c = dir; *c != '\0'; c++)
    if (*c == '/')
      *c = '\\';
  make_file ("a.txt", "alpha\n");
  make_file ("\xc3\xa8 \xe2\x82\xac.txt", "e grave\n");
  make_folder ("folder");
  make_folder ("folder/empty");
  make_file ("folder/b.txt", "beta beta\n");
  make_file ("folder/no name.", "dot\n");
}

static void
end (void)
{
  gchar *path = g_strconcat ("\\\\?\\", dir, NULL);
  WCHAR *text = (WCHAR *) g_utf8_to_utf16 (path, -1, NULL, NULL, NULL);

  remove_all (text);
  g_assert_false (g_file_test (dir, G_FILE_TEST_EXISTS));
  g_free (text);
  g_free (path);
  g_clear_pointer (&dir, g_free);
}

static gint
by_name (gconstpointer a, gconstpointer b)
{
  return strcmp (*(const gchar *const *) a, *(const gchar *const *) b);
}

/* "name|kind|contents" of each entry, sorted; NULL if it cannot be read. */
static gchar *
read_back (const gchar *name, const gchar *password)
{
  struct archive       *in = archive_read_new ();
  struct archive_entry *entry;
  GPtrArray            *lines = g_ptr_array_new_with_free_func (g_free);
  gchar                *path = g_build_filename (dir, name, NULL), *joined;
  gint                  r;
  gboolean              ok = TRUE;

  archive_read_support_format_all (in);
  archive_read_support_filter_all (in);
  if (password != NULL)
    archive_read_add_passphrase (in, password);
  g_assert_cmpint (archive_read_open_filename (in, path, 10240), ==,
                   ARCHIVE_OK);
  while (ok && (r = archive_read_next_header (in, &entry)) == ARCHIVE_OK)
    {
      gchar       data[256] = { 0 };
      gchar      *inside = g_strdup (archive_entry_pathname_utf8 (entry));
      const gchar *kind = "file";

      g_assert_nonnull (inside);
      if (g_str_has_suffix (inside, "/"))
        inside[strlen (inside) - 1] = '\0';
      if (archive_entry_filetype (entry) == AE_IFDIR)
        kind = "dir";
      else if (archive_entry_filetype (entry) == AE_IFLNK)
        kind = "link";
      else
        ok = archive_read_data (in, data, sizeof data - 1) >= 0;
      g_assert_cmpint (archive_entry_mtime (entry), >, 1700000000);
      g_ptr_array_add (lines, g_strdup_printf ("%s|%s|%s\n", inside, kind,
                                               g_strchomp (data)));
      g_free (inside);
    }
  if (ok)
    g_assert_cmpint (r, ==, ARCHIVE_EOF);
  archive_read_free (in);
  g_ptr_array_sort (lines, by_name);
  g_ptr_array_add (lines, NULL);
  joined = ok ? g_strjoinv ("", (gchar **) lines->pdata) : NULL;
  g_ptr_array_unref (lines);
  g_free (path);
  return joined;
}

static gboolean
run (const gchar *name, CompressFormat format, const gchar *password,
     const gchar *const *names, GCancellable *cancellable, GError **error)
{
  CompressOptions options = { format, COMPRESS_NORMAL, password };
  gchar          *path = g_strconcat (dir, "\\", name, NULL);
  gboolean        ok = compress_run (path, &options, dir, names, NULL, NULL,
                                     cancellable, error);

  g_free (path);
  return ok;
}

/* How many things are in the folder: 3 when there is nothing more. */
static guint
count (void)
{
  GDir *d = g_dir_open (dir, 0, NULL);
  guint n = 0;

  while (g_dir_read_name (d) != NULL)
    n++;
  g_dir_close (d);
  return n;
}

static void
test_formats (void)
{
  gint format;

  for (format = 0; format < COMPRESS_N_FORMATS; format++)
    {
      gchar  *name = g_strconcat ("made", compress_extension (format), NULL);
      gchar  *found;
      GError *error = NULL;

      g_test_message ("%s", name);
      begin ();
      g_assert_true (run (name, format, NULL, all, NULL, &error));
      g_assert_no_error (error);
      found = read_back (name, NULL);
      g_assert_cmpstr (found, ==, EXPECTED);
      g_assert_cmpuint (count (), ==, 4);
      g_free (found);
      g_free (name);
      end ();
    }
}

static void
test_password (void)
{
  gchar  *found;
  GError *error = NULL;

  begin ();
  g_assert_true (compress_can_lock (COMPRESS_ZIP));
  g_assert_true (run ("l.zip", COMPRESS_ZIP, "s\xc3\xac", all, NULL, &error));
  g_assert_no_error (error);
  found = read_back ("l.zip", "s\xc3\xac");
  g_assert_cmpstr (found, ==, EXPECTED);
  g_free (found);
  found = read_back ("l.zip", "no");
  g_assert_null (found);
  g_assert_false (run ("l.7z", COMPRESS_7Z, "x", all, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_assert_cmpuint (count (), ==, 4);
  end ();
}

/* Refused, and nothing left or changed. */
static void
test_refused (void)
{
  static const gchar *const bad[] = { "aux.zip", "a:b.zip", "x?.zip", "end.",
                                      "COM1.tar.gz", NULL };
  static const gchar *const out[] = { "..\\a.txt", NULL };
  static const gchar *const missing[] = { "a.txt", "missing", NULL };
  GCancellable *cancellable = g_cancellable_new ();
  gchar        *path, *text;
  WCHAR        *held;
  HANDLE        lock;
  GError       *error = NULL;
  guint         i;

  begin ();
  for (i = 0; bad[i] != NULL; i++)
    {
      g_assert_false (run (bad[i], COMPRESS_ZIP, NULL, all, NULL, &error));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME);
      g_clear_error (&error);
    }
  g_assert_false (run ("x.zip", COMPRESS_ZIP, NULL, out, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  g_assert_false (run ("x.zip", COMPRESS_ZIP, NULL, missing, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  g_cancellable_cancel (cancellable);
  g_assert_false (run ("x.zip", COMPRESS_ZIP, NULL, all, cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  /* Another program has it for itself. */
  held = wide ("a.txt");
  lock = CreateFileW (held, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
  g_assert_false (run ("x.zip", COMPRESS_ZIP, NULL, all, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_BUSY);
  g_clear_error (&error);
  CloseHandle (lock);
  g_free (held);
  g_assert_cmpuint (count (), ==, 3);

  make_file ("Taken.zip", "precious");
  g_assert_false (run ("taken.ZIP", COMPRESS_ZIP, NULL, all, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  path = g_build_filename (dir, "Taken.zip", NULL);
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  g_assert_cmpstr (text, ==, "precious");
  g_assert_cmpuint (count (), ==, 4);
  g_free (text);
  g_free (path);
  g_object_unref (cancellable);
  end ();
}

/* While the work is going on: another file takes the archive's name. */
static void
take_the_name (guint64 done, guint64 total, gpointer user_data)
{
  make_file ("late.zip", "precious");
}

static void
test_taken_meanwhile (void)
{
  CompressOptions options = { COMPRESS_ZIP, COMPRESS_FAST, NULL };
  gchar          *path, *text;
  GError         *error = NULL;

  begin ();
  path = g_build_filename (dir, "late.zip", NULL);
  g_assert_false (compress_run (path, &options, dir, all, take_the_name, NULL,
                                NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  g_assert_cmpstr (text, ==, "precious");
  g_assert_cmpuint (count (), ==, 4);
  g_free (text);
  g_free (path);
  end ();
}

/* Deeper than the 260 letters of old. */
static void
test_deep (void)
{
  static const gchar *const one[] = { DEEP, NULL };
  GString *path = g_string_new (DEEP);
  gchar   *found;
  GError  *error = NULL;
  gint     i;

  begin ();
  make_folder (path->str);
  for (i = 0; i < 5; i++)
    {
      g_string_append (path, "/" DEEP);
      make_folder (path->str);
    }
  g_string_append (path, "/end.txt");
  make_file (path->str, "deep");
  g_assert_true (run ("deep.zip", COMPRESS_ZIP, NULL, one, NULL, &error));
  g_assert_no_error (error);
  found = read_back ("deep.zip", NULL);
  g_string_append (path, "|file|deep\n");
  g_assert_nonnull (strstr (found, path->str));
  g_free (found);
  g_string_free (path, TRUE);
  end ();
}

/* A junction to a folder that was not chosen: what is there stays out. */
static void
test_junction (void)
{
  static const gchar *const one[] = { "folder", NULL };
  gchar  *command, *found;
  gint    status = 1;
  GError *error = NULL;

  begin ();
  make_folder ("secret");
  make_file ("secret/private.txt", "private");
  command = g_strdup_printf ("cmd /c mklink /J \"%s\\folder\\way\" "
                             "\"%s\\secret\"", dir, dir);
  g_spawn_command_line_sync (command, NULL, NULL, &status, NULL);
  if (status != 0)
    g_test_skip ("no junctions here");
  else
    {
      g_assert_true (run ("j.zip", COMPRESS_ZIP, NULL, one, NULL, &error));
      g_assert_no_error (error);
      found = read_back ("j.zip", NULL);
      g_assert_nonnull (strstr (found, "folder/way|link|"));
      g_assert_null (strstr (found, "private"));
      g_free (found);
    }
  g_free (command);
  end ();
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/compress/formats", test_formats);
  g_test_add_func ("/compress/password", test_password);
  g_test_add_func ("/compress/refused", test_refused);
  g_test_add_func ("/compress/taken-meanwhile", test_taken_meanwhile);
  g_test_add_func ("/compress/deep", test_deep);
  g_test_add_func ("/compress/junction", test_junction);
  return g_test_run ();
}
