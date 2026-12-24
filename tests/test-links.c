/* test-links.c - the links made by the plugin "links": where they lead. */
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "links-core.h"

static gchar *root;

static gchar *
at (const gchar *path)
{
  return g_build_filename (root, path, NULL);
}

static void
check_link (const gchar *path, const gchar *target, const gchar *contents)
{
  gchar *full = at (path), *there = g_file_read_link (full, NULL);
  gchar *text = NULL;

  g_assert_cmpstr (there, ==, target);
  if (contents != NULL)
    {
      g_assert_true (g_file_get_contents (full, &text, NULL, NULL));
      g_assert_cmpstr (text, ==, contents);
    }
  g_free (text);
  g_free (there);
  g_free (full);
}

static void
write_file (const gchar *path, const gchar *text)
{
  gchar *full = at (path);

  g_assert_true (g_file_set_contents (full, text, -1, NULL));
  g_free (full);
}

static void
test_make (void)
{
  const gchar *both[] = { "a.txt", "folder", NULL }, *one[] = { "a.txt", NULL };
  gchar  *from = at ("x/from"), *to = at ("x/to/deep"), *by = at ("by");
  gchar  *whole = at ("x/from/a.txt"), *there = at ("x/to/deep/a.txt");
  gchar  *name;
  GError *error = NULL;

  g_mkdir_with_parents (from, 0755);
  g_mkdir_with_parents (to, 0755);
  write_file ("x/from/a.txt", "alpha");
  name = at ("x/from/folder");
  g_mkdir (name, 0755);
  g_free (name);

  g_assert_true (links_make (from, both, to, NULL, FALSE, &error));
  g_assert_no_error (error);
  check_link ("x/to/deep/a.txt", whole, "alpha");

  /* One is there already: the other is not made either. */
  g_assert_cmpint (g_unlink (there), ==, 0);
  g_assert_false (links_make (from, both, to, NULL, FALSE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_false (g_file_test (there, G_FILE_TEST_IS_SYMLINK));

  g_assert_true (links_make (from, one, to, "b", TRUE, &error));
  g_assert_no_error (error);
  check_link ("x/to/deep/b", "../../from/a.txt", "alpha");

  /* Through a link to the folder: ".." starts from where that really is. */
  g_assert_cmpint (symlink (to, by), ==, 0);
  g_assert_true (links_make (from, one, by, "c", TRUE, &error));
  g_assert_no_error (error);
  check_link ("x/to/deep/c", "../../from/a.txt", "alpha");

  /* Beside it, in the folder above, and below. */
  g_assert_true (links_make (from, one, from, "d", TRUE, &error));
  check_link ("x/from/d", "a.txt", "alpha");
  name = at ("x");
  g_assert_true (links_make (from, one, name, "e", TRUE, &error));
  check_link ("x/e", "from/a.txt", "alpha");
  g_free (name);

  g_assert_false (links_make (from, one, to, "../z", FALSE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME);
  g_clear_error (&error);

  name = links_suggest_name (from, "new");
  g_assert_cmpstr (name, ==, "new");
  g_free (name);
  name = links_suggest_name (from, "a.txt");
  g_assert_cmpstr (name, ==, "Link to a.txt");
  g_assert_true (links_make (from, one, from, name, TRUE, &error));
  g_free (name);
  name = links_suggest_name (from, "a.txt");
  g_assert_cmpstr (name, ==, "Link to a.txt (2)");
  g_free (name);

  g_free (whole);
  g_free (there);
  g_free (from);
  g_free (to);
  g_free (by);
}

int
main (int argc, char **argv)
{
  gint         status;
  const gchar *clean[] = { "rm", "-rf", "--", NULL, NULL };

  g_test_init (&argc, &argv, NULL);
  root = g_dir_make_tmp ("mc-links-XXXXXX", NULL);
  g_test_add_func ("/links/make", test_make);
  status = g_test_run ();
  clean[3] = root;
  g_spawn_sync (NULL, (gchar **) clean, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                NULL, NULL, NULL, NULL);
  g_free (root);
  return status;
}
