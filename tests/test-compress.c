/* test-compress.c - the archive made by "Compress…", read back with
 * libarchive: every file, folder and link, nothing more; never written
 * over an existing file; nothing left behind when cancelled. */
#include <archive.h>
#include <archive_entry.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "compress/compress-core.h"

static gchar *dir;

static void
write_file (const gchar *relative, const gchar *text)
{
  gchar *path = g_build_filename (dir, relative, NULL);

  g_assert_true (g_file_set_contents (path, text, -1, NULL));
  g_free (path);
}

/* A small tree:  a.txt, è.txt, folder/b.txt, folder/empty/, link → a.txt */
static void
make_tree (void)
{
  gchar *path;

  dir = g_dir_make_tmp ("mc-compress-XXXXXX", NULL);
  g_assert_nonnull (dir);
  write_file ("a.txt", "alpha\n");
  write_file ("\xc3\xa8.txt", "e grave\n");
  path = g_build_filename (dir, "folder", "empty", NULL);
  g_assert_cmpint (g_mkdir_with_parents (path, 0755), ==, 0);
  g_free (path);
  write_file ("folder/b.txt", "beta beta\n");
  path = g_build_filename (dir, "link", NULL);
  g_assert_cmpint (symlink ("a.txt", path), ==, 0);
  g_free (path);
}

static void
remove_all (const gchar *path)
{
  GStatBuf st;

  if (g_lstat (path, &st) != 0)
    return;
  if (S_ISDIR (st.st_mode))
    {
      GDir        *d = g_dir_open (path, 0, NULL);
      const gchar *child;

      while ((child = g_dir_read_name (d)) != NULL)
        {
          gchar *inner = g_build_filename (path, child, NULL);

          remove_all (inner);
          g_free (inner);
        }
      g_dir_close (d);
      g_rmdir (path);
    }
  else
    g_unlink (path);
}

static void
drop_tree (void)
{
  remove_all (dir);
  g_clear_pointer (&dir, g_free);
}

/* "name|kind|contents or target" for every entry, in order. */
static gchar *
read_back (const gchar *path)
{
  struct archive       *in = archive_read_new ();
  struct archive_entry *entry;
  GString              *out = g_string_new (NULL);

  archive_read_support_format_all (in);
  archive_read_support_filter_all (in);
  g_assert_cmpint (archive_read_open_filename (in, path, 10240), ==,
                   ARCHIVE_OK);
  while (archive_read_next_header (in, &entry) == ARCHIVE_OK)
    {
      mode_t type = archive_entry_filetype (entry);
      gchar  data[256] = { 0 };

      gchar *name = g_strdup (archive_entry_pathname (entry));

      /* zip writes a folder as "folder/", tar as "folder". */
      if (g_str_has_suffix (name, "/"))
        name[strlen (name) - 1] = '\0';
      g_string_append_printf (out, "%s|", name);
      g_free (name);
      if (type == AE_IFDIR)
        g_string_append (out, "dir|");
      else if (type == AE_IFLNK)
        g_string_append_printf (out, "link|%s",
                                archive_entry_symlink (entry));
      else
        {
          la_ssize_t n = archive_read_data (in, data, sizeof data - 1);

          g_assert_cmpint (n, >=, 0);
          g_string_append_printf (out, "file|%s", g_strchomp (data));
        }
      g_string_append_c (out, '\n');
    }
  archive_read_free (in);
  return g_string_free (out, FALSE);
}

/* What is in the folder besides the tree: no temporary file left. */
static gchar *
others_in_dir (void)
{
  GDir        *d = g_dir_open (dir, 0, NULL);
  GPtrArray   *names = g_ptr_array_new_with_free_func (g_free);
  const gchar *name;
  gchar       *joined;

  while ((name = g_dir_read_name (d)) != NULL)
    if (!g_str_equal (name, "a.txt") && !g_str_equal (name, "\xc3\xa8.txt") &&
        !g_str_equal (name, "folder") && !g_str_equal (name, "link"))
      g_ptr_array_add (names, g_strdup (name));
  g_dir_close (d);
  g_ptr_array_add (names, NULL);
  joined = g_strjoinv (",", (gchar **) names->pdata);
  g_ptr_array_unref (names);
  return joined;
}

static guint64 last_done, last_total;

static void
record (guint64 done, guint64 total, gpointer user_data)
{
  g_assert_cmpuint (done, <=, total);
  last_done = done;
  last_total = total;
}

static const gchar *const all[] = { "a.txt", "folder", "link",
                                    "\xc3\xa8.txt", NULL };

static const gchar EXPECTED[] =
    "a.txt|file|alpha\n"
    "folder|dir|\n"
    "folder/b.txt|file|beta beta\n"
    "folder/empty|dir|\n"
    "link|link|a.txt\n"
    "\xc3\xa8.txt|file|e grave\n";

static void
check_format (CompressFormat format, const gchar *name)
{
  gchar   *path;
  gchar   *listed, *others;
  GError  *error = NULL;
  GStatBuf st;
  mode_t   mask = umask (022);

  make_tree ();
  path = g_build_filename (dir, name, NULL);
  last_done = last_total = 0;
  g_assert_true (compress_run (path, format, dir, all, record, NULL, NULL,
                               &error));
  g_assert_no_error (error);
  umask (mask);

  /* The kind of file it says it is: zip, or gzip. */
  {
    gchar *head = NULL;
    gsize  length;

    g_assert_true (g_file_get_contents (path, &head, &length, NULL));
    g_assert_cmpuint (length, >, 4);
    if (format == COMPRESS_ZIP)
      g_assert_cmpmem (head, 4, "PK\x03\x04", 4);
    else
      g_assert_cmpmem (head, 2, "\x1f\x8b", 2);
    g_free (head);
  }
  listed = read_back (path);
  g_assert_cmpstr (listed, ==, EXPECTED);
  g_free (listed);
  /* Every byte counted, the link's target not. */
  g_assert_cmpuint (last_total, ==, 6 + 8 + 10);
  g_assert_cmpuint (last_done, ==, last_total);
  /* As any new file: not mkstemp's 0600. */
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0644);
  others = others_in_dir ();
  g_assert_cmpstr (others, ==, name);
  g_free (others);

  g_free (path);
  drop_tree ();
}

static void
test_zip (void)
{
  check_format (COMPRESS_ZIP, "all.zip");
}

static void
test_tar_gz (void)
{
  check_format (COMPRESS_TAR_GZ, "all.tar.gz");
}

/* A file of that name: left as it was, and the work refused. */
static void
test_never_overwrites (void)
{
  gchar  *path, *text = NULL, *others;
  GError *error = NULL;

  make_tree ();
  write_file ("taken.zip", "precious");
  path = g_build_filename (dir, "taken.zip", NULL);
  g_assert_false (compress_run (path, COMPRESS_ZIP, dir, all, NULL, NULL,
                                NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  g_assert_cmpstr (text, ==, "precious");
  others = others_in_dir ();
  g_assert_cmpstr (others, ==, "taken.zip");
  g_free (others);
  g_free (text);
  g_free (path);
  drop_tree ();
}

static void
cancel_now (guint64 done, guint64 total, gpointer user_data)
{
  g_cancellable_cancel (user_data);
}

/* Cancelled half way, or before it starts: nothing is left. */
static void
test_cancelled (void)
{
  GCancellable *cancellable = g_cancellable_new ();
  gchar        *path, *others;
  GError       *error = NULL;

  make_tree ();
  path = g_build_filename (dir, "half.zip", NULL);
  g_assert_false (compress_run (path, COMPRESS_ZIP, dir, all, cancel_now,
                                cancellable, cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  others = others_in_dir ();
  g_assert_cmpstr (others, ==, "");
  g_free (others);

  /* In the middle of the only file, with no other to come after it. */
  {
    const gchar *const one[] = { "big.bin", NULL };
    gchar             *big = g_build_filename (dir, "big.bin", NULL);
    gchar             *zeros = g_malloc0 (1024 * 1024);

    g_assert_true (g_file_set_contents (big, zeros, 1024 * 1024, NULL));
    g_cancellable_reset (cancellable);
    g_assert_false (compress_run (path, COMPRESS_ZIP, dir, one, cancel_now,
                                  cancellable, cancellable, &error));
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_clear_error (&error);
    g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
    g_unlink (big);
    g_free (big);
    g_free (zeros);
  }

  g_cancellable_cancel (cancellable);
  g_assert_false (compress_run (path, COMPRESS_TAR_GZ, dir, all, NULL, NULL,
                                cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  others = others_in_dir ();
  g_assert_cmpstr (others, ==, "");
  g_free (others);

  g_object_unref (cancellable);
  g_free (path);
  drop_tree ();
}

/* A file that cannot be read: an error, and nothing left. */
static void
test_unreadable (void)
{
  const gchar *const one[] = { "a.txt", "missing.txt", NULL };
  gchar             *path, *others;
  GError            *error = NULL;

  make_tree ();
  path = g_build_filename (dir, "broken.zip", NULL);
  g_assert_false (compress_run (path, COMPRESS_ZIP, dir, one, NULL, NULL,
                                NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  others = others_in_dir ();
  g_assert_cmpstr (others, ==, "");
  g_free (others);
  g_free (path);
  drop_tree ();
}

static void
test_suggested_names (void)
{
  const gchar *const file[] = { "a.txt", NULL };
  const gchar *const folder[] = { "folder", NULL };
  const gchar *const dotfile[] = { "link", NULL };
  gchar             *name, *base;

  make_tree ();
  name = compress_suggest_name (dir, file, COMPRESS_ZIP);
  g_assert_cmpstr (name, ==, "a.zip");
  g_free (name);
  name = compress_suggest_name (dir, folder, COMPRESS_TAR_GZ);
  g_assert_cmpstr (name, ==, "folder.tar.gz");
  g_free (name);
  name = compress_suggest_name (dir, dotfile, COMPRESS_ZIP);
  g_assert_cmpstr (name, ==, "link.zip");
  g_free (name);

  /* Several: the folder's name. Taken: the next free one. */
  base = g_path_get_basename (dir);
  name = compress_suggest_name (dir, all, COMPRESS_ZIP);
  g_assert_true (g_str_has_prefix (name, base) &&
                 g_str_equal (name + strlen (base), ".zip"));
  g_free (name);
  write_file ("a.zip", "");
  write_file ("a (2).zip", "");
  name = compress_suggest_name (dir, file, COMPRESS_ZIP);
  g_assert_cmpstr (name, ==, "a (3).zip");
  g_free (name);
  g_free (base);
  drop_tree ();
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/compress/zip", test_zip);
  g_test_add_func ("/compress/tar-gz", test_tar_gz);
  g_test_add_func ("/compress/never-overwrites", test_never_overwrites);
  g_test_add_func ("/compress/cancelled", test_cancelled);
  g_test_add_func ("/compress/unreadable", test_unreadable);
  g_test_add_func ("/compress/suggested-names", test_suggested_names);

  return g_test_run ();
}
