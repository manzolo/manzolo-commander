/* test-dirsize.c - the size of a known folder tree, links and loops
 * included, and the words that describe it. */
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "dirsize.h"
#include "vfs.h"

static gchar *root;         /* a temporary folder, made in main() */

static gchar *
uri_of (const gchar *relative)
{
  gchar *path = g_build_filename (root, relative, NULL);
  gchar *uri = g_filename_to_uri (path, NULL, NULL);

  g_free (path);
  return uri;
}

static void
write_file (const gchar *relative, gsize length)
{
  gchar *path = g_build_filename (root, relative, NULL);
  gchar *data = g_malloc0 (length + 1);

  memset (data, 'x', length);
  g_assert_true (g_file_set_contents (path, data, length, NULL));
  g_free (data);
  g_free (path);
}

static void
make_dir (const gchar *relative)
{
  gchar *path = g_build_filename (root, relative, NULL);

  g_assert_cmpint (g_mkdir (path, 0755), ==, 0);
  g_free (path);
}

static void
make_link (const gchar *target, const gchar *relative)
{
  gchar *path = g_build_filename (root, relative, NULL);

  g_assert_cmpint (symlink (target, path), ==, 0);
  g_free (path);
}

/* Root can read a folder whatever its mode: then "locked" is counted. */
static gboolean
locked_is_readable (void)
{
  return geteuid () == 0;
}

/* top/ holds:
 *   a.txt          5 bytes
 *   .hidden        2 bytes
 *   sub/b.bin      1000 bytes
 *   sub/deeper/c   0 bytes
 *   sub/deeper/back -> ../..   a link to top/ itself: a loop if followed
 *   sub/empty/
 *   link-to-sub -> sub         a link to a folder: counted as a link
 *   locked/x       10 bytes, in a folder nobody may list
 * Links count as the length of what they point to: "sub" 3, "../.." 5. */
static void
test_known_tree (void)
{
  gchar    *uri = uri_of ("top");
  McDirSize size = { 0 };
  GError   *error = NULL;

  g_assert_true (mc_dir_size (uri, &size, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (size.dirs, ==, 4);
  if (locked_is_readable ())
    {
      g_assert_cmpuint (size.files, ==, 7);
      g_assert_cmpuint (size.bytes, ==, 5 + 2 + 1000 + 0 + 5 + 3 + 10);
      g_assert_cmpuint (size.unreadable, ==, 0);
    }
  else
    {
      g_assert_cmpuint (size.files, ==, 6);
      g_assert_cmpuint (size.bytes, ==, 5 + 2 + 1000 + 0 + 5 + 3);
      g_assert_cmpuint (size.unreadable, ==, 1);
    }
  g_free (uri);
}

/* A folder with nothing in it holds nothing. */
static void
test_empty (void)
{
  gchar    *uri = uri_of ("top/sub/empty");
  McDirSize size = { 1, 1, 1, 1 };

  g_assert_true (mc_dir_size (uri, &size, NULL, NULL));
  g_assert_cmpuint (size.bytes, ==, 0);
  g_assert_cmpuint (size.files, ==, 0);
  g_assert_cmpuint (size.dirs, ==, 0);
  g_assert_cmpuint (size.unreadable, ==, 0);
  g_free (uri);
}

/* The folder itself unreadable, missing or a file: an error, and the
 * result left alone. */
static void
test_errors (void)
{
  const gchar *bad[] = { "missing", "top/a.txt" };
  gsize        i;

  for (i = 0; i < G_N_ELEMENTS (bad); i++)
    {
      gchar    *uri = uri_of (bad[i]);
      McDirSize size = { 7, 7, 7, 7 };
      GError   *error = NULL;

      g_assert_false (mc_dir_size (uri, &size, NULL, &error));
      g_assert_nonnull (error);
      g_assert_cmpuint (size.bytes, ==, 7);
      g_assert_cmpuint (size.files, ==, 7);
      g_clear_error (&error);
      g_free (uri);
    }
}

static void
test_cancelled (void)
{
  gchar        *uri = uri_of ("top");
  GCancellable *cancellable = g_cancellable_new ();
  McDirSize     size = { 0 };
  GError       *error = NULL;

  g_cancellable_cancel (cancellable);
  g_assert_false (mc_dir_size (uri, &size, cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_object_unref (cancellable);
  g_free (uri);
}

typedef struct {
  GMainLoop *loop;
  McDirSize  size;
  gboolean   ok;
} AsyncResult;

static void
on_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AsyncResult *r = user_data;

  r->ok = mc_dir_size_finish (result, &r->size, NULL);
  g_main_loop_quit (r->loop);
}

/* The same count from a worker thread. */
static void
test_async (void)
{
  gchar      *uri = uri_of ("top/sub");
  AsyncResult r = { g_main_loop_new (NULL, FALSE) };

  mc_dir_size_async (uri, NULL, on_done, &r);
  g_main_loop_run (r.loop);
  g_assert_true (r.ok);
  g_assert_cmpuint (r.size.bytes, ==, 1000 + 0 + 5);
  g_assert_cmpuint (r.size.files, ==, 3);
  g_assert_cmpuint (r.size.dirs, ==, 2);
  g_main_loop_unref (r.loop);
  g_free (uri);
}

static void
test_describe (void)
{
  const struct {
    McDirSize    size;
    const gchar *expected;
  } cases[] = {
    { { 0, 0, 0, 0 }, "0 bytes — 0 files, 0 folders" },
    { { 1, 1, 1, 0 }, "1 byte — 1 file, 1 folder" },
    { { 1500000, 12, 3, 0 }, "1.5\u00a0MB — 12 files, 3 folders" },
    { { 2000, 4, 2, 1 },
      "2.0\u00a0kB — 4 files, 2 folders (1 folder could not be read)" },
    { { 2000, 4, 5, 3 },
      "2.0\u00a0kB — 4 files, 5 folders (3 folders could not be read)" },
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      gchar *text = mc_dir_size_describe (&cases[i].size);

      g_assert_cmpstr (text, ==, cases[i].expected);
      g_free (text);
    }
}

int
main (int argc, char **argv)
{
  gchar *locked;
  int    status;

  /* The words of g_format_size() are English in any language. */
  g_setenv ("LANGUAGE", "C", TRUE);
  g_setenv ("LC_ALL", "C.UTF-8", TRUE);
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();

  root = g_dir_make_tmp ("manzolo-commander-dirsize-XXXXXX", NULL);
  g_assert_nonnull (root);
  make_dir ("top");
  write_file ("top/a.txt", 5);
  write_file ("top/.hidden", 2);
  make_dir ("top/sub");
  write_file ("top/sub/b.bin", 1000);
  make_dir ("top/sub/deeper");
  write_file ("top/sub/deeper/c", 0);
  make_link ("../..", "top/sub/deeper/back");
  make_dir ("top/sub/empty");
  make_link ("sub", "top/link-to-sub");
  make_dir ("top/locked");
  write_file ("top/locked/x", 10);
  locked = g_build_filename (root, "top", "locked", NULL);
  g_assert_cmpint (g_chmod (locked, 0), ==, 0);

  g_test_add_func ("/dirsize/known-tree", test_known_tree);
  g_test_add_func ("/dirsize/empty", test_empty);
  g_test_add_func ("/dirsize/errors", test_errors);
  g_test_add_func ("/dirsize/cancelled", test_cancelled);
  g_test_add_func ("/dirsize/async", test_async);
  g_test_add_func ("/dirsize/describe", test_describe);
  status = g_test_run ();

  g_chmod (locked, 0755);
  g_free (locked);
  {
    gchar *argv_rm[] = { "rm", "-rf", root, NULL };

    g_spawn_sync (NULL, argv_rm, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                  NULL, NULL, NULL, NULL);
  }
  g_free (root);
  return status;
}
