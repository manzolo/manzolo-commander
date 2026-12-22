/* test-bookmarks.c - the shortcuts: a known set saved, read back, moved;
 * the defaults of a known home. */
#include <glib/gstdio.h>

#include "bookmarks.h"

static gchar *root;

static void
assert_bookmark (GPtrArray *list, guint i, const gchar *name,
                 const gchar *uri, const gchar *icon)
{
  McBookmark *b = g_ptr_array_index (list, i);

  g_assert_cmpstr (b->name, ==, name);
  g_assert_cmpstr (b->uri, ==, uri);
  g_assert_cmpstr (b->icon, ==, icon);
}

static void
test_save_and_load (void)
{
  GPtrArray *list = mc_bookmarks_new ();
  GPtrArray *read;
  gchar     *path = g_build_filename (root, "conf", "bookmarks.ini", NULL);

  g_ptr_array_add (list, mc_bookmark_new ("Progetti", "file:///home/a/p",
                                          "folder-code"));
  g_ptr_array_add (list, mc_bookmark_new ("NAS [casa]; =x",
                                          "smb://nas/share", "network-server"));
  /* No icon: a folder. */
  g_ptr_array_add (list, mc_bookmark_new ("Root", "file:///", NULL));

  g_assert_null (mc_bookmarks_load (path));        /* not there yet */
  g_assert_true (mc_bookmarks_save (list, path, NULL));
  read = mc_bookmarks_load (path);
  g_assert_nonnull (read);
  g_assert_cmpuint (read->len, ==, 3);
  assert_bookmark (read, 0, "Progetti", "file:///home/a/p", "folder-code");
  assert_bookmark (read, 1, "NAS [casa]; =x", "smb://nas/share",
                   "network-server");
  assert_bookmark (read, 2, "Root", "file:///", "folder");

  /* Saved again after a move, read back in the new order. */
  mc_bookmarks_move (read, 2, 0);
  g_assert_true (mc_bookmarks_save (read, path, NULL));
  g_ptr_array_unref (read);
  read = mc_bookmarks_load (path);
  assert_bookmark (read, 0, "Root", "file:///", "folder");
  assert_bookmark (read, 1, "Progetti", "file:///home/a/p", "folder-code");

  /* An empty list is a list, not the defaults. */
  g_ptr_array_set_size (read, 0);
  g_assert_true (mc_bookmarks_save (read, path, NULL));
  g_ptr_array_unref (read);
  read = mc_bookmarks_load (path);
  g_assert_nonnull (read);
  g_assert_cmpuint (read->len, ==, 0);

  g_ptr_array_unref (read);
  g_ptr_array_unref (list);
  g_free (path);
}

static void
test_damaged_entries_are_skipped (void)
{
  gchar     *path = g_build_filename (root, "damaged.ini", NULL);
  GPtrArray *read;

  g_assert_true (g_file_set_contents (path,
      "[bookmark 1]\nname=Good\nuri=file:///tmp\n"
      "[bookmark 2]\nname=\nuri=file:///nowhere\n"
      "[bookmark 3]\nname=No location\n"
      "[something else]\nname=x\nuri=file:///x\n", -1, NULL));
  read = mc_bookmarks_load (path);
  g_assert_cmpuint (read->len, ==, 1);
  assert_bookmark (read, 0, "Good", "file:///tmp", "folder");
  g_ptr_array_unref (read);
  g_free (path);
}

static void
test_move (void)
{
  GPtrArray *list = mc_bookmarks_new ();

  g_ptr_array_add (list, mc_bookmark_new ("a", "file:///a", NULL));
  g_ptr_array_add (list, mc_bookmark_new ("b", "file:///b", NULL));
  g_ptr_array_add (list, mc_bookmark_new ("c", "file:///c", NULL));
  mc_bookmarks_move (list, 0, 2);
  g_assert_cmpstr (((McBookmark *) list->pdata[0])->name, ==, "b");
  g_assert_cmpstr (((McBookmark *) list->pdata[2])->name, ==, "a");
  mc_bookmarks_move (list, 2, 1);
  g_assert_cmpstr (((McBookmark *) list->pdata[1])->name, ==, "a");
  /* Out of range: nothing. */
  mc_bookmarks_move (list, 0, 3);
  mc_bookmarks_move (list, 7, 0);
  g_assert_cmpstr (((McBookmark *) list->pdata[0])->name, ==, "b");
  g_assert_cmpstr (((McBookmark *) list->pdata[2])->name, ==, "c");
  g_ptr_array_unref (list);
}

/* The home made in main(): Desktop and Scaricati exist, Documents is set
 * but missing, the others are unset. */
static void
test_defaults (void)
{
  GPtrArray *list = mc_bookmarks_defaults ();
  gchar     *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  gchar     *path = g_build_filename (g_get_home_dir (), "Scaricati", NULL);
  gchar     *downloads = g_filename_to_uri (path, NULL, NULL);

  assert_bookmark (list, 0, "Home", home, "user-home");
#ifdef G_OS_UNIX
  g_assert_cmpuint (list->len, ==, 3);
  g_assert_cmpstr (((McBookmark *) list->pdata[1])->icon, ==, "user-desktop");
  assert_bookmark (list, 2, "Scaricati", downloads, "folder-download");
#else
  /* Windows knows its folders by itself, not from the files made in
   * main(): the Desktop and the others are those of the account. */
  g_assert_cmpuint (list->len, >, 1);
  g_assert_cmpstr (((McBookmark *) list->pdata[1])->icon, ==, "user-desktop");
#endif
  g_ptr_array_unref (list);
  g_free (home);
  g_free (path);
  g_free (downloads);
}

int
main (int argc, char **argv)
{
  gchar *config, *path, *dir;
  int    status;

  root = g_dir_make_tmp ("manzolo-commander-bookmarks-XXXXXX", NULL);
  config = g_build_filename (root, ".config", NULL);
  g_mkdir (config, 0700);
  path = g_build_filename (config, "user-dirs.dirs", NULL);
  g_assert_true (g_file_set_contents (path,
      "XDG_DESKTOP_DIR=\"$HOME/Scrivania\"\n"
      "XDG_DOWNLOAD_DIR=\"$HOME/Scaricati\"\n"
      "XDG_DOCUMENTS_DIR=\"$HOME/Documenti\"\n", -1, NULL));
  g_free (path);
  dir = g_build_filename (root, "Scrivania", NULL);
  g_mkdir (dir, 0700);
  g_free (dir);
  dir = g_build_filename (root, "Scaricati", NULL);
  g_mkdir (dir, 0700);
  g_free (dir);
  g_setenv ("HOME", root, TRUE);
  /* GIO without GVfs: no wastebasket to add, whatever this PC has. */
  g_setenv ("GIO_USE_VFS", "local", TRUE);
  g_setenv ("XDG_CONFIG_HOME", config, TRUE);
  g_free (config);

  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/bookmarks/save-and-load", test_save_and_load);
  g_test_add_func ("/bookmarks/damaged-entries-are-skipped",
                   test_damaged_entries_are_skipped);
  g_test_add_func ("/bookmarks/move", test_move);
  g_test_add_func ("/bookmarks/defaults", test_defaults);
  status = g_test_run ();
  return status;
}
