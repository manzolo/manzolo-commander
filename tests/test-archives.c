/* test-archives.c - the operations of the program on archives, through the
 * plugin: what goes in, what comes out, and that nothing is lost when it
 * cannot be done. */
#include <glib/gstdio.h>
#include <string.h>
#ifdef G_OS_UNIX
#include <unistd.h>
#endif

#include "multirename.h"
#include "operations.h"
#include "plugin.h"

static gchar *root;

static gchar *
path_of (const gchar *name)
{
  return g_build_filename (root, name, NULL);
}

static gchar *
uri_of (const gchar *name)
{
  gchar *path = path_of (name), *uri = g_filename_to_uri (path, NULL, NULL);

  g_free (path);
  return uri;
}

static void
write_file (const gchar *name, const gchar *content)
{
  gchar *path = path_of (name), *dir = g_path_get_dirname (path);

  g_mkdir_with_parents (dir, 0700);
  g_assert_true (g_file_set_contents (path, content, -1, NULL));
  g_free (dir);
  g_free (path);
}

static gboolean
is_there (const gchar *name)
{
  gchar   *path = path_of (name);
  gboolean there = g_file_test (path, G_FILE_TEST_EXISTS);

  g_free (path);
  return there;
}

static gchar *
bytes_of (const gchar *name, gsize *n)
{
  gchar *path = path_of (name), *bytes = NULL;

  g_assert_true (g_file_get_contents (path, &bytes, n, NULL));
  g_free (path);
  return bytes;
}

/* The top of an archive, or "inner" in there. */
static gchar *
in_archive (const gchar *name, const gchar *inner)
{
  gchar       *uri = uri_of (name), *base = g_path_get_basename (name), *top;
  McEntry      entry = { .name = base, .uri = uri };

  top = mc_vfs_enter (&entry);
  g_assert_nonnull (top);
  g_assert_true (g_str_has_prefix (top, "mcarchive://"));
  if (*inner != '\0')
    {
      gchar **parts = g_strsplit (inner, "/", -1);
      guint   i;

      for (i = 0; parts[i] != NULL; i++)
        {
          gchar *child = mc_vfs_for_uri (top)->get_child (top, parts[i]);

          g_free (top);
          top = child;
        }
      g_strfreev (parts);
    }
  g_free (base);
  g_free (uri);
  return top;
}

static gint
by_text (gconstpointer a, gconstpointer b)
{
  return strcmp (*(gchar *const *) a, *(gchar *const *) b);
}

static void
walk (const gchar *uri, const gchar *before, GPtrArray *all)
{
  const McVfs *vfs = mc_vfs_for_uri (uri);
  GError      *error = NULL;
  GPtrArray   *entries = vfs->list (uri, NULL, &error);
  guint        i;

  g_assert_no_error (error);
  for (i = 0; i < entries->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (entries, i);
      gchar         *path = g_strconcat (before, entry->name, NULL);

      if (entry->is_dir)
        {
          gchar *deeper = g_strconcat (path, "/", NULL);

          g_ptr_array_add (all, g_strdup (deeper));
          walk (entry->uri, deeper, all);
          g_free (deeper);
        }
      else
        {
          GInputStream *in = vfs->open_read (entry->uri, NULL, &error);
          gchar         content[64] = "";
          gsize         n;

          g_assert_no_error (error);
          g_input_stream_read_all (in, content, sizeof content - 1, &n, NULL,
                                   NULL);
          g_input_stream_close (in, NULL, NULL);
          g_object_unref (in);
          g_assert_cmpuint (n, ==, entry->size);
          g_ptr_array_add (all, g_strdup_printf ("%s=%s", path, content));
        }
      g_free (path);
    }
  g_ptr_array_unref (entries);
}

/* "a=content dir/ dir/b=content" */
static gchar *
contents (const gchar *uri)
{
  GPtrArray *all = g_ptr_array_new_with_free_func (g_free);
  gchar     *text;

  walk (uri, "", all);
  g_ptr_array_sort (all, by_text);
  g_ptr_array_add (all, NULL);
  text = g_strjoinv (" ", (gchar **) all->pdata);
  g_ptr_array_unref (all);
  return text;
}

#define HOLDS(uri, expected) \
  G_STMT_START { \
    gchar *text_ = contents (uri); \
    g_assert_cmpstr (text_, ==, expected); \
    g_free (text_); \
  } G_STMT_END

/* An empty zip is 22 bytes. */
static void
new_zip (const gchar *name)
{
  static const guchar empty[22] = { 'P', 'K', 5, 6 };
  gchar              *path = path_of (name);

  g_assert_true (g_file_set_contents (path, (const gchar *) empty,
                                      sizeof empty, NULL));
  g_free (path);
}

/* What waits to go into an archive does not stay behind. */
static void
nothing_waits (void)
{
  gchar *path = g_build_filename (g_get_user_cache_dir (), "manzolo-commander",
                                  "archives", NULL);
  GDir  *dir = g_dir_open (path, 0, NULL);

  if (dir != NULL)
    {
      g_assert_cmpstr (g_dir_read_name (dir), ==, NULL);
      g_dir_close (dir);
    }
  g_free (path);
}

/* ---- the tests ------------------------------------------------------------- */

static void
test_locations (void)
{
  gchar       *top, *deep, *up, *text;
  const McVfs *vfs;

  new_zip ("100% a+b.zip");
  top = in_archive ("100% a+b.zip", "");
  vfs = mc_vfs_for_uri (top);
  deep = in_archive ("100% a+b.zip", "due file/perché?#");
  up = vfs->get_parent (deep);
  text = in_archive ("100% a+b.zip", "due file");
  g_assert_cmpstr (up, ==, text);
  g_free (text);
  text = vfs->get_parent (up);
  g_assert_cmpstr (text, ==, top);
  g_free (text);
  g_free (up);
  up = vfs->get_parent (top);
  text = g_filename_to_uri (root, NULL, NULL);
  g_assert_cmpstr (up, ==, text);
  g_free (text);
  text = vfs->display_name (deep);
  g_assert_true (g_str_has_suffix (text, "100% a+b.zip/due file/perché?#"));
  g_free (text);
  /* what is shown can be typed */
  text = vfs->display_name (deep);
  g_free (up);
  up = mc_vfs_uri_from_input (text);
  g_assert_cmpstr (up, ==, deep);
  g_free (text);
  text = vfs->display_name (top);
  g_assert_true (g_str_has_suffix (text, "100% a+b.zip/"));
  g_free (up);
  up = mc_vfs_uri_from_input (text);
  g_assert_cmpstr (up, ==, top);
  /* without the "/" it is the file */
  text[strlen (text) - 1] = '\0';
  g_free (up);
  up = mc_vfs_uri_from_input (text);
  g_assert_true (g_str_has_prefix (up, "file://"));
  g_free (text);
  HOLDS (top, "");
  g_free (up);
  g_free (deep);
  g_free (top);
}

/* A folder goes in, comes out again, and is the same. */
static void
test_copy (void)
{
  gchar      *top, *from = uri_of ("copy/tree"), *out = uri_of ("copy/out");
  gchar      *tool = path_of ("copy/tree/tool"), *back;
  McOpContext ctx = { 0 };
  GError     *error = NULL;
  McEntry    *a, *b;
  gchar      *deep;

  write_file ("copy/tree/one è.txt", "alpha");
  write_file ("copy/tree/sub/two", "beta");
  write_file ("copy/tree/tool", "run");
  write_file ("copy/out/x", "x");
  g_chmod (tool, 0755);
#ifdef G_OS_UNIX
  {
    /* What cannot go in is left out, and said. */
    gchar *link = path_of ("copy/tree/broken");

    g_assert_cmpint (symlink ("nowhere", link), ==, 0);
    g_free (link);
    link = path_of ("copy/tree/folder");
    g_assert_cmpint (symlink ("sub", link), ==, 0);
    g_free (link);
  }
#endif
  new_zip ("copy/a.zip");
  top = in_archive ("copy/a.zip", "");
  g_assert_true (mc_op_copy (from, top, NULL, &ctx, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (ctx.files_done, ==, 3);
#ifdef G_OS_UNIX
  g_assert_cmpuint (ctx.files_skipped, ==, 2);
#endif
  HOLDS (top, "tree/ tree/one è.txt=alpha tree/sub/ tree/sub/two=beta "
              "tree/tool=run");
  deep = in_archive ("copy/a.zip", "tree/tool");
  back = uri_of ("copy/tree/tool");
  a = mc_vfs_for_uri (deep)->stat (deep, NULL, NULL);
  b = mc_vfs_for_uri (back)->stat (back, NULL, NULL);
  g_assert_cmpint (a->mtime, ==, b->mtime);
#ifdef G_OS_UNIX
  g_assert_cmpuint (a->mode & 0777, ==, 0755);
#endif
  mc_entry_free (b);
  g_free (deep);

  deep = in_archive ("copy/a.zip", "tree");
  g_assert_true (mc_op_copy (deep, out, NULL, &ctx, &error));
  g_assert_no_error (error);
  HOLDS (out, "tree/ tree/one è.txt=alpha tree/sub/ tree/sub/two=beta "
              "tree/tool=run x=x");
  g_free (back);
  back = uri_of ("copy/out/tree/tool");
  b = mc_vfs_for_uri (back)->stat (back, NULL, NULL);
  g_assert_cmpint (a->mtime, ==, b->mtime);
#ifdef G_OS_UNIX
  g_assert_cmpuint (b->mode & 0100, !=, 0);
#endif
  mc_entry_free (a);
  mc_entry_free (b);
  nothing_waits ();
  g_free (back);
  g_free (deep);
  g_free (tool);
  g_free (out);
  g_free (from);
  g_free (top);
}

/* Files in the way: left, or replaced. */
static void
test_overwrite (void)
{
  gchar      *top, *from = uri_of ("over/f");
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  new_zip ("o.zip");
  write_file ("over/f", "first");
  top = in_archive ("o.zip", "");
  g_assert_true (mc_op_copy (from, top, NULL, &ctx, &error));
  write_file ("over/f", "second");
  g_assert_true (mc_op_copy (from, top, NULL, &ctx, &error));
  g_assert_cmpuint (ctx.files_skipped, ==, 1);
  HOLDS (top, "f=first");
  ctx.overwrite = TRUE;
  g_assert_true (mc_op_copy (from, top, NULL, &ctx, &error));
  g_assert_no_error (error);
  HOLDS (top, "f=second");
  nothing_waits ();
  g_free (from);
  g_free (top);
}

/* The sources go when the archive is written, and not before. */
static gboolean seen_both;

static void
on_progress (const gchar *name, gpointer data)
{
  if (g_str_has_prefix (name, "Writing"))
    seen_both = is_there ("move/tree/a") && is_there ("move/tree/sub/b");
}

static void
test_move (void)
{
  gchar      *top, *second, *from = uri_of ("move/tree"), *deep;
  McOpContext ctx = { .progress = on_progress };
  GError     *error = NULL;

  write_file ("move/tree/a", "alpha");
  write_file ("move/tree/sub/b", "beta");
  new_zip ("m1.zip");
  new_zip ("m2.zip");
  top = in_archive ("m1.zip", "");
  second = in_archive ("m2.zip", "");
  g_assert_true (mc_op_move (from, top, NULL, &ctx, &error));
  g_assert_no_error (error);
  g_assert_true (seen_both);
  g_assert_false (is_there ("move/tree"));
  HOLDS (top, "tree/ tree/a=alpha tree/sub/ tree/sub/b=beta");
  /* inside one */
  deep = in_archive ("m1.zip", "tree/sub");
  g_assert_true (mc_op_move (deep, top, "moved", &ctx, &error));
  HOLDS (top, "moved/ moved/b=beta tree/ tree/a=alpha");
  g_free (deep);
  /* from one to another */
  deep = in_archive ("m1.zip", "tree");
  g_assert_true (mc_op_move (deep, second, NULL, &ctx, &error));
  g_assert_no_error (error);
  HOLDS (top, "moved/ moved/b=beta");
  HOLDS (second, "tree/ tree/a=alpha");
  g_free (deep);
  /* and out */
  g_free (from);
  from = uri_of ("move");
  deep = in_archive ("m1.zip", "moved");
  g_assert_true (mc_op_move (deep, from, NULL, &ctx, &error));
  HOLDS (top, "");
  g_assert_true (is_there ("move/moved/b"));
  nothing_waits ();
  g_free (deep);
  g_free (from);
  g_free (second);
  g_free (top);
}

/* The archive cannot be written at the end: it is as it was, and so is what
 * was to go in. */
static void
spoil (const gchar *name, gpointer data)
{
  if (g_str_has_prefix (name, "Writing"))
    write_file ("f.zip", "somebody else's");
}

/* While the archive is written the file is changed, in the same second and
 * to the same size: what is in the archive is not that one. */
static void
change_quickly (const gchar *name, gpointer data)
{
  if (g_str_has_prefix (name, "Writing"))
    {
      gchar *path = path_of ("quick.txt");
      GFile *file = g_file_new_for_path (path);
      guint64 when;
      GFileInfo *info = g_file_query_info (file, "time::modified", 0, NULL,
                                           NULL);

      when = g_file_info_get_attribute_uint64 (info, "time::modified");
      g_usleep (20000);
      write_file ("quick.txt", "second");
      g_file_set_attribute_uint64 (file, "time::modified", when, 0, NULL, NULL);
      g_object_unref (info);
      g_object_unref (file);
      g_free (path);
    }
}

static void
test_move_changed (void)
{
  McOpContext ctx = { .progress = change_quickly };
  gchar      *from = uri_of ("quick.txt"), *top, *text = NULL, *path;
  GError     *error = NULL;

  write_file ("quick.txt", "first!");
  new_zip ("quick.zip");
  top = in_archive ("quick.zip", "");
  g_assert_false (mc_op_move (from, top, NULL, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG);
  g_clear_error (&error);
  HOLDS (top, "quick.txt=first!");
  path = path_of ("quick.txt");
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  g_assert_cmpstr (text, ==, "second");
  g_unlink (path);
  g_free (text);
  g_free (path);
  g_free (top);
  g_free (from);
}

static void
test_move_fails (void)
{
  gchar      *top, *from = uri_of ("fail/tree"), *before, *after;
  McOpContext ctx = { .progress = spoil };
  GError     *error = NULL;
  gsize       n, m;

  write_file ("fail/tree/a", "alpha");
  write_file ("fail/tree/b", "beta");
  new_zip ("f.zip");
  top = in_archive ("f.zip", "");
  g_assert_false (mc_op_move (from, top, NULL, &ctx, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_cmpuint (ctx.files_done, ==, 0);
  g_assert_true (is_there ("fail/tree/a") && is_there ("fail/tree/b"));
  after = bytes_of ("f.zip", &n);
  g_assert_cmpstr (after, ==, "somebody else's");
  g_free (after);

  /* Two that go together, the second not there: neither goes. */
  new_zip ("f.zip");
  before = bytes_of ("f.zip", &n);
  ctx.progress = NULL;
  mc_op_begin (&ctx);
  g_assert_true (mc_op_move (from, top, NULL, &ctx, &error));
  g_assert_false (mc_op_move ("file:///nowhere/x", top, NULL, &ctx, &error));
  g_clear_error (&error);
  g_assert_false (mc_op_end (&ctx, FALSE, &error));
  after = bytes_of ("f.zip", &m);
  g_assert_cmpmem (before, n, after, m);
  g_assert_true (is_there ("fail/tree/a") && is_there ("fail/tree/b"));
  nothing_waits ();
  g_free (after);
  g_free (before);
  g_free (from);
  g_free (top);
}

/* Never an archive into itself, nor the folder it is in, moved. */
static void
test_into_itself (void)
{
  gchar      *top, *folder = uri_of ("self"), *zip = uri_of ("self/s.zip");
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  write_file ("self/a", "alpha");
  new_zip ("self/s.zip");
  top = in_archive ("self/s.zip", "");
  g_assert_false (mc_op_move (folder, top, NULL, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  g_assert_false (mc_op_move (zip, top, NULL, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  g_assert_true (is_there ("self/a") && is_there ("self/s.zip"));
  HOLDS (top, "");
  g_free (zip);
  g_free (folder);
  g_free (top);
}

static void
step_free (gpointer data)
{
  McRenameStep *step = data;

  g_free (step->from);
  g_free (step->to);
  g_free (step);
}

static void
test_small_changes (void)
{
  gchar      *top, *item;
  McOpContext ctx = { 0 };
  GError     *error = NULL;
  GPtrArray  *steps;
  guint       i;

  new_zip ("s.zip");
  top = in_archive ("s.zip", "");
  g_assert_true (mc_op_make_directory (top, "dir", &error));
  g_assert_true (mc_op_create_file (top, "a", &error));
  g_assert_false (mc_op_create_file (top, "a", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_true (mc_op_create_file (top, "b", &error));
  item = in_archive ("s.zip", "a");
  g_assert_true (mc_op_rename (item, "c", &error));
  g_assert_false (mc_op_rename (item, "d", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  HOLDS (top, "b= c= dir/");
  /* many names at once, two of them exchanged */
  steps = g_ptr_array_new_with_free_func (step_free);
  for (i = 0; i < 2; i++)
    {
      McRenameStep *step = g_new0 (McRenameStep, 1);

      step->from = g_strdup (i == 0 ? "b" : "dir");
      step->to = g_strdup (i == 0 ? "dir" : "b");
      g_ptr_array_add (steps, step);
    }
  g_assert_true (mc_rename_apply (top, steps, &error));
  HOLDS (top, "b/ c= dir=");
  g_ptr_array_unref (steps);
  /* no wastebasket in there */
  g_free (item);
  item = in_archive ("s.zip", "b");
  g_assert_false (mc_op_trash (item, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_assert_true (mc_op_delete (item, &ctx, &error));
  HOLDS (top, "c= dir=");
  nothing_waits ();
  g_free (item);
  g_free (top);
}

/* One that is only read says why, before anything is written. */
static void
test_read_only (void)
{
  gchar      *top, *from = uri_of ("ro/f");
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  new_zip ("ro.jar");
  write_file ("ro/f", "x");
  top = in_archive ("ro.jar", "");
  g_assert_false (mc_op_move (from, top, NULL, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_READ_ONLY);
  g_test_message ("%s", error->message);
  g_clear_error (&error);
  g_assert_true (is_there ("ro/f"));
  nothing_waits ();
  g_free (from);
  g_free (top);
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

int
main (int argc, char **argv)
{
  GError *error = NULL;
  gchar  *cache;
  int     status;

  root = g_dir_make_tmp ("manzolo-commander-XXXXXX", NULL);
  cache = g_build_filename (root, "cache", NULL);
  g_setenv ("XDG_CACHE_HOME", cache, TRUE);
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();
  mc_plugin_load (g_getenv ("MC_TEST_ARCHIVES_PLUGIN"), &error);
  g_assert_no_error (error);
  g_test_add_func ("/archives/locations", test_locations);
  g_test_add_func ("/archives/copy", test_copy);
  g_test_add_func ("/archives/overwrite", test_overwrite);
  g_test_add_func ("/archives/move", test_move);
  g_test_add_func ("/archives/move-changed", test_move_changed);
  g_test_add_func ("/archives/move-fails", test_move_fails);
  g_test_add_func ("/archives/into-itself", test_into_itself);
  g_test_add_func ("/archives/small-changes", test_small_changes);
  g_test_add_func ("/archives/read-only", test_read_only);
  status = g_test_run ();
  remove_tree (root);
  g_free (cache);
  g_free (root);
  return status;
}
