/* test-foldersync.c - what differs between two folders, and the copies. */
#include <glib/gstdio.h>
#include <string.h>
#ifdef G_OS_UNIX
#include <unistd.h>
#endif

#include "foldersync.h"

static gchar *root;
static gchar *uris[2];

static gchar *
path_of (const gchar *relative)
{
  return g_build_filename (root, relative, NULL);
}

static void
write_bytes (const gchar *relative, const gchar *bytes, gsize length,
             gint64 age)
{
  gchar *path = path_of (relative);
  gchar *dir = g_path_get_dirname (path);
  GFile *file = g_file_new_for_path (path);

  g_mkdir_with_parents (dir, 0755);
  g_assert_true (g_file_set_contents (path, bytes, length, NULL));
  g_assert_true (g_file_set_attribute_uint64 (
      file, G_FILE_ATTRIBUTE_TIME_MODIFIED, 1700000000 - age,
      G_FILE_QUERY_INFO_NONE, NULL, NULL));
  g_object_unref (file);
  g_free (dir);
  g_free (path);
}

static void
write_text (const gchar *relative, const gchar *text, gint64 age)
{
  write_bytes (relative, text, strlen (text), age);
}

static void
remove_tree (const gchar *path)
{
  GDir        *dir = g_file_test (path, G_FILE_TEST_IS_SYMLINK)
      ? NULL : g_dir_open (path, 0, NULL);
  const gchar *name;

  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
      gchar *child = g_build_filename (path, name, NULL);

      remove_tree (child);
      g_free (child);
    }
  if (dir != NULL)
    g_dir_close (dir);
  g_remove (path);
}

static void
start (void)
{
  gint i;

  root = g_dir_make_tmp ("manzolo-commander-sync-XXXXXX", NULL);
  for (i = 0; i < 2; i++)
    {
      gchar *path = path_of (i == 0 ? "a" : "b");

      g_mkdir (path, 0755);
      uris[i] = g_filename_to_uri (path, NULL, NULL);
      g_free (path);
    }
}

static void
finish (void)
{
  remove_tree (root);
  g_clear_pointer (&root, g_free);
  g_clear_pointer (&uris[0], g_free);
  g_clear_pointer (&uris[1], g_free);
}

static GPtrArray *
compare (gboolean subfolders, gboolean content, gboolean hidden)
{
  McSyncOptions options = { subfolders, content, hidden };
  GError       *error = NULL;
  GPtrArray    *items = mc_sync_compare (uris[0], uris[1], &options, NULL,
                                         NULL, NULL, &error);

  g_assert_no_error (error);
  return items;
}

/* "a.txt=> b.txt<" ...: = same, > only left, < only right, ] left newer,
 * [ right newer, ? different, ! blocked. */
static gchar *
in_short (GPtrArray *items)
{
  GString *text = g_string_new (NULL);
  guint    i;

  for (i = 0; i < items->len; i++)
    {
      const McSyncItem *item = g_ptr_array_index (items, i);

      g_string_append_printf (text, "%s%s%c", i > 0 ? " " : "", item->path,
                              "=><][?!"[item->state]);
    }
  g_ptr_array_unref (items);
  return g_string_free (text, FALSE);
}

#define COMPARED(expected, ...) \
  G_STMT_START { \
    gchar *text_ = in_short (compare (__VA_ARGS__)); \
    g_assert_cmpstr (text_, ==, expected); \
    g_free (text_); \
  } G_STMT_END

static void
test_compare (void)
{
  start ();
  write_text ("a/1left", "x", 0);
  write_text ("b/2right", "x", 0);
  write_text ("a/3same", "x", 0);
  write_text ("b/3same", "x", 2);               /* as FAT rounds it */
  write_text ("a/4newer", "x", 0);
  write_text ("b/4newer", "x", 3);
  write_text ("a/5older", "x", 100);
  write_text ("b/5older", "xy", 0);
  write_text ("a/6size", "x", 0);
  write_text ("b/6size", "xy", 0);
  write_text ("a/7kind", "x", 0);
  write_text ("b/7kind/x", "x", 0);
  write_text ("a/8dir/in/left", "x", 0);
  write_text ("a/8dir/same", "x", 0);
  write_text ("b/8dir/same", "x", 0);
  write_text ("a/9only/deep/x", "x", 0);
  write_text ("a/.hidden", "x", 0);
#ifdef G_OS_WIN32
  {
    gchar *path = path_of ("a/.hidden");
    gchar *command = g_strdup_printf ("attrib +h \"%s\"", path);

    g_assert_true (g_spawn_command_line_sync (command, NULL, NULL, NULL, NULL));
    g_free (command);
    g_free (path);
  }
#endif
  COMPARED ("1left> 2right< 3same= 4newer] 5older[ 6size? 7kind! "
            "8dir/in> 8dir/same= 9only>", TRUE, FALSE, FALSE);
  /* a pair of a file and a folder is told even without the subfolders */
  COMPARED ("1left> 2right< 3same= 4newer] 5older[ 6size? 7kind!",
            FALSE, FALSE, FALSE);
  COMPARED (".hidden> 1left> 2right< 3same= 4newer] 5older[ 6size? 7kind!",
            FALSE, FALSE, TRUE);
  /* by content the dates do not matter, when the bytes are those */
  COMPARED ("1left> 2right< 3same= 4newer= 5older[ 6size? 7kind!",
            FALSE, TRUE, FALSE);
  finish ();
}

static void
test_content (void)
{
  const gsize length = 600 * 1024;
  gchar      *bytes = g_malloc (length);

  start ();
  memset (bytes, 'x', length);
  write_bytes ("a/big", bytes, length, 0);
  write_bytes ("a/exact", bytes, 512 * 1024, 0);
  write_bytes ("b/exact", bytes, 512 * 1024, 50);
  bytes[length - 1] = 'y';
  write_bytes ("b/big", bytes, length, 0);
  COMPARED ("big= exact]", TRUE, FALSE, FALSE); /* same size, same date */
  COMPARED ("big? exact=", TRUE, TRUE, FALSE);
  g_free (bytes);
  finish ();
}

/* ---- the copies ------------------------------------------------------------------ */

static void
copy_all (GPtrArray *items, McOpContext *context)
{
  guint i;

  for (i = 0; i < items->len; i++)
    {
      const McSyncItem *item = g_ptr_array_index (items, i);
      McSyncWay         way = mc_sync_propose (item, TRUE, TRUE);
      GError           *error = NULL;

      g_assert_true (mc_sync_can_go (item, way));
      if (way != MC_SYNC_SKIP)
        {
          McSyncCopy *copy = mc_sync_copy_new (item, way, uris[0], uris[1]);

          g_assert_true (mc_sync_copy_run (copy, context, &error));
          g_assert_no_error (error);
          mc_sync_copy_free (copy);
        }
    }
}

static void
assert_holds (const gchar *relative, const gchar *expected)
{
  gchar *path = path_of (relative);
  gchar *content = NULL;

  g_file_get_contents (path, &content, NULL, NULL);
  g_assert_cmpstr (content, ==, expected);
  g_free (content);
  g_free (path);
}

static void
test_copy (void)
{
  McOpContext context = { 0 };
  GPtrArray  *items;

  start ();
  write_text ("a/left", "left", 0);
  write_text ("a/deep/er/left", "left", 0);
  write_text ("b/deep/er/right", "right", 0);
  write_text ("b/tree/in/right", "right", 0);
  write_text ("a/newer", "good", 0);
  write_text ("b/newer", "old one", 100);
  write_text ("a/size", "x", 0);
  write_text ("b/size", "xy", 0);
  items = compare (TRUE, FALSE, FALSE);
  copy_all (items, &context);
  g_ptr_array_unref (items);
  g_assert_cmpuint (context.files_done, ==, 5);
  g_assert_cmpuint (context.files_skipped, ==, 0);
  assert_holds ("b/newer", "good");
  assert_holds ("a/tree/in/right", "right");
  assert_holds ("a/size", "x");
  assert_holds ("b/size", "xy");
  COMPARED ("deep/er/left= deep/er/right= left= newer= size? tree/in/right=",
            TRUE, FALSE, FALSE);
  finish ();
}

/* A folder on one side only: what is hidden in it goes only if asked for. */
static void
test_copy_hidden (void)
{
  gint hidden;

  for (hidden = 0; hidden < 2; hidden++)
    {
      McOpContext context = { 0 };
      GPtrArray  *items;

      start ();
      write_text ("a/new/seen", "seen", 0);
      write_text ("a/new/in/.secret", "secret", 0);
      write_text ("a/new/.git/config", "secret", 0);
      items = compare (TRUE, FALSE, hidden);
      copy_all (items, &context);
      g_ptr_array_unref (items);
      assert_holds ("b/new/seen", "seen");
#ifdef G_OS_UNIX        /* on Windows a dot hides nothing */
      assert_holds ("b/new/in/.secret", hidden ? "secret" : NULL);
      assert_holds ("b/new/.git/config", hidden ? "secret" : NULL);
#endif
      g_assert_false (context.leave_hidden);
      finish ();
    }
}

/* What changed after the comparison is left alone. */
static void
test_copy_changed (void)
{
  McOpContext context = { 0 };
  GPtrArray  *items;
  gchar      *path;

  start ();
  write_text ("a/came", "from a", 0);
  write_text ("a/changed", "from a", 0);
  write_text ("b/changed", "old", 100);
  write_text ("a/gone", "from a", 0);
  write_text ("b/gone", "old", 100);
  write_text ("a/touched", "from a", 0);
  write_text ("b/touched", "old", 100);
  write_text ("a/twin", "from a", 0);
  write_text ("b/twin", "old", 100);
  items = compare (TRUE, FALSE, FALSE);
  write_text ("b/twin", "new", 100);            /* same size, same second */
  write_text ("b/came", "meanwhile", 0);
  write_text ("b/changed", "meanwhile", 100);
  write_text ("b/touched", "new", 50);
  path = path_of ("b/gone");
  g_unlink (path);
  g_free (path);
  copy_all (items, &context);
  g_ptr_array_unref (items);
  g_assert_cmpuint (context.files_done, ==, 0);
  g_assert_cmpuint (context.files_skipped, ==, 5);
  assert_holds ("b/twin", "new");
  assert_holds ("b/came", "meanwhile");
  assert_holds ("b/changed", "meanwhile");
  assert_holds ("b/touched", "new");
  assert_holds ("b/gone", NULL);
  finish ();
}

static void
test_ways (void)
{
  McSyncItem item = { 0 };
  McEntry    entry = { 0 };

  item.left = &entry;
  item.state = MC_SYNC_LEFT_ONLY;
  g_assert_cmpint (mc_sync_propose (&item, TRUE, TRUE), ==, MC_SYNC_TO_RIGHT);
  g_assert_cmpint (mc_sync_propose (&item, FALSE, TRUE), ==, MC_SYNC_SKIP);
  g_assert_false (mc_sync_can_go (&item, MC_SYNC_TO_LEFT));
  item.right = &entry;
  item.state = MC_SYNC_DIFFERENT;
  g_assert_cmpint (mc_sync_propose (&item, TRUE, TRUE), ==, MC_SYNC_SKIP);
  g_assert_true (mc_sync_can_go (&item, MC_SYNC_TO_LEFT));
  item.state = MC_SYNC_RIGHT_NEWER;
  g_assert_cmpint (mc_sync_propose (&item, TRUE, FALSE), ==, MC_SYNC_SKIP);
  g_assert_cmpint (mc_sync_propose (&item, FALSE, TRUE), ==, MC_SYNC_TO_LEFT);
  g_assert_true (mc_sync_can_go (&item, MC_SYNC_TO_RIGHT));
  item.state = MC_SYNC_BLOCKED;
  g_assert_false (mc_sync_can_go (&item, MC_SYNC_TO_LEFT));
  g_assert_true (mc_sync_can_go (&item, MC_SYNC_SKIP));
}

static void
test_errors (void)
{
  McSyncOptions options = { TRUE, FALSE, FALSE };
  GCancellable *cancellable = g_cancellable_new ();
  GError       *error = NULL;
  gchar        *path;

  start ();
  g_cancellable_cancel (cancellable);
  g_assert_null (mc_sync_compare (uris[0], uris[1], &options, NULL, NULL,
                                  cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  path = path_of ("b");
  g_rmdir (path);
  g_free (path);
  g_assert_null (mc_sync_compare (uris[0], uris[1], &options, NULL, NULL, NULL,
                                  &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  g_object_unref (cancellable);
  finish ();
}

#ifdef G_OS_UNIX
/* Links are what they point to; from a folder that cannot be read nothing
 * is missing. */
static void
test_links_and_closed (void)
{
  gchar *paths[5];
  guint  i;

  start ();
  paths[0] = path_of ("a/same");
  paths[1] = path_of ("b/same");
  paths[2] = path_of ("a/other");
  paths[3] = path_of ("b/other");
  paths[4] = path_of ("b/closed");
  g_assert_cmpint (symlink ("nowhere", paths[0]), ==, 0);
  g_assert_cmpint (symlink ("nowhere", paths[1]), ==, 0);
  g_assert_cmpint (symlink ("here", paths[2]), ==, 0);
  g_assert_cmpint (symlink ("away", paths[3]), ==, 0);
  write_text ("a/closed/x", "x", 0);
  g_assert_cmpint (g_mkdir (paths[4], 0), ==, 0);
  if (getuid () != 0)
    COMPARED ("closed! other? same=", TRUE, FALSE, FALSE);
  g_rmdir (paths[4]);
  for (i = 0; i < G_N_ELEMENTS (paths); i++)
    g_free (paths[i]);
  finish ();
}
#endif

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();
  g_test_add_func ("/foldersync/compare", test_compare);
  g_test_add_func ("/foldersync/content", test_content);
  g_test_add_func ("/foldersync/copy", test_copy);
  g_test_add_func ("/foldersync/copy-changed", test_copy_changed);
  g_test_add_func ("/foldersync/copy-hidden", test_copy_hidden);
  g_test_add_func ("/foldersync/ways", test_ways);
  g_test_add_func ("/foldersync/errors", test_errors);
#ifdef G_OS_UNIX
  g_test_add_func ("/foldersync/links-and-closed", test_links_and_closed);
#endif
  return g_test_run ();
}
