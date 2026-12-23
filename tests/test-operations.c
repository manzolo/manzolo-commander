/* test-operations.c - copy, move and delete on a small known tree, and the
 * requests that must be refused.
 *
 * The tree, made anew for every test under a temporary folder:
 *
 *   src/alpha.txt        "alpha\n"
 *   src/.hidden          "segreto\n"
 *   src/docs/inner.txt   "inner\n"
 *   src/docs/deep/leaf   "leaf\n"
 *   dst/                 empty
 */
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#include "operations.h"
#include "untrash.h"

/* Windows has no symbolic links a program can make without a privilege:
 * the tests that are about them are skipped there. */
#ifdef G_OS_WIN32
static int
symlink (const char *target, const char *path)
{
  return -1;
}
#define SKIP_WITHOUT_SYMLINKS() \
  G_STMT_START { g_test_skip ("no symbolic links on Windows"); return; } \
  G_STMT_END
#else
#define SKIP_WITHOUT_SYMLINKS() G_STMT_START { } G_STMT_END
#endif

typedef struct {
  gchar *root;
} Fixture;

/* ---- helpers ------------------------------------------------------------ */

static gchar *
path_of (Fixture *f, const gchar *relative)
{
  return g_build_filename (f->root, relative, NULL);
}

static gchar *
uri_of (Fixture *f, const gchar *relative)
{
  gchar *path = path_of (f, relative);
  gchar *uri = g_filename_to_uri (path, NULL, NULL);

  g_free (path);
  return uri;
}

static void
write_file (Fixture *f, const gchar *relative, const gchar *content)
{
  gchar *path = path_of (f, relative);
  gchar *dir = g_path_get_dirname (path);

  g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);
  g_assert_true (g_file_set_contents (path, content, -1, NULL));
  g_free (dir);
  g_free (path);
}

static void
assert_content (Fixture *f, const gchar *relative, const gchar *expected)
{
  gchar *path = path_of (f, relative);
  gchar *content = NULL;

  g_assert_true (g_file_get_contents (path, &content, NULL, NULL));
  g_assert_cmpstr (content, ==, expected);
  g_free (content);
  g_free (path);
}

static gboolean
exists (Fixture *f, const gchar *relative)
{
  gchar   *path = path_of (f, relative);
  gboolean result = g_file_test (path, G_FILE_TEST_EXISTS) ||
                    g_file_test (path, G_FILE_TEST_IS_SYMLINK);

  g_free (path);
  return result;
}

static gboolean
is_symlink (Fixture *f, const gchar *relative)
{
  gchar   *path = path_of (f, relative);
  gboolean result = g_file_test (path, G_FILE_TEST_IS_SYMLINK);

  g_free (path);
  return result;
}

static void
remove_tree (const gchar *path)
{
  if (g_file_test (path, G_FILE_TEST_IS_DIR) &&
      !g_file_test (path, G_FILE_TEST_IS_SYMLINK))
    {
      GDir        *dir = g_dir_open (path, 0, NULL);
      const gchar *name;

      while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
        {
          gchar *child = g_build_filename (path, name, NULL);

          remove_tree (child);
          g_free (child);
        }
      if (dir != NULL)
        g_dir_close (dir);
    }
  g_remove (path);
}

static void
setup (Fixture *f, gconstpointer data)
{
  gchar *dst;

  mc_vfs_init ();
  f->root = g_dir_make_tmp ("manzolo-commander-XXXXXX", NULL);
  g_assert_nonnull (f->root);

  write_file (f, "src/alpha.txt", "alpha\n");
  write_file (f, "src/.hidden", "segreto\n");
  write_file (f, "src/docs/inner.txt", "inner\n");
  write_file (f, "src/docs/deep/leaf", "leaf\n");
  dst = path_of (f, "dst");
  g_assert_cmpint (g_mkdir (dst, 0755), ==, 0);
  g_free (dst);
}

static void
teardown (Fixture *f, gconstpointer data)
{
  remove_tree (f->root);
  g_free (f->root);
}

/* Runs an operation on paths relative to the fixture. */
typedef gboolean (*Transfer) (const gchar *, const gchar *, const gchar *,
                              McOpContext *, GError **);

static gboolean
run (Fixture *f, Transfer func, const gchar *src, const gchar *dst_dir,
     const gchar *new_name, McOpContext *ctx, GError **error)
{
  gchar   *src_uri = uri_of (f, src);
  gchar   *dst_uri = uri_of (f, dst_dir);
  gboolean ok = func (src_uri, dst_uri, new_name, ctx, error);

  g_free (src_uri);
  g_free (dst_uri);
  return ok;
}

static gboolean
run_delete (Fixture *f, const gchar *relative, McOpContext *ctx,
            GError **error)
{
  gchar   *uri = uri_of (f, relative);
  gboolean ok = mc_op_delete (uri, ctx, error);

  g_free (uri);
  return ok;
}

/* ---- copy --------------------------------------------------------------- */

static void
test_copy_file (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  g_assert_true (run (f, mc_op_copy, "src/alpha.txt", "dst", NULL, &ctx,
                      &error));
  g_assert_no_error (error);
  assert_content (f, "dst/alpha.txt", "alpha\n");
  assert_content (f, "src/alpha.txt", "alpha\n");
  g_assert_cmpuint (ctx.files_done, ==, 1);
  g_assert_cmpuint (ctx.files_skipped, ==, 0);
  g_assert_cmpuint (ctx.bytes_done, ==, 6);
}

static void
test_copy_tree (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  g_assert_true (run (f, mc_op_copy, "src", "dst", NULL, &ctx, &error));
  g_assert_no_error (error);
  assert_content (f, "dst/src/alpha.txt", "alpha\n");
  assert_content (f, "dst/src/.hidden", "segreto\n");
  assert_content (f, "dst/src/docs/inner.txt", "inner\n");
  assert_content (f, "dst/src/docs/deep/leaf", "leaf\n");
  g_assert_cmpuint (ctx.files_done, ==, 4);
  g_assert_cmpuint (ctx.bytes_done, ==, 6 + 8 + 6 + 5);
}

static void
test_copy_under_another_name (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  g_assert_true (run (f, mc_op_copy, "src/docs", "dst", "carte", &ctx,
                      &error));
  g_assert_no_error (error);
  assert_content (f, "dst/carte/deep/leaf", "leaf\n");
  g_assert_false (exists (f, "dst/docs"));

  /* A copy next to the original, which only a new name allows. */
  g_assert_true (run (f, mc_op_copy, "src/alpha.txt", "src", "beta.txt",
                      &ctx, &error));
  assert_content (f, "src/beta.txt", "alpha\n");
}

static void
test_copy_existing_file (Fixture *f, gconstpointer data)
{
  McOpContext skip = { 0 };
  McOpContext overwrite = { .overwrite = TRUE };
  GError     *error = NULL;

  write_file (f, "dst/alpha.txt", "vecchio\n");

  g_assert_true (run (f, mc_op_copy, "src/alpha.txt", "dst", NULL, &skip,
                      &error));
  assert_content (f, "dst/alpha.txt", "vecchio\n");
  g_assert_cmpuint (skip.files_skipped, ==, 1);
  g_assert_cmpuint (skip.files_done, ==, 0);

  g_assert_true (run (f, mc_op_copy, "src/alpha.txt", "dst", NULL,
                      &overwrite, &error));
  assert_content (f, "dst/alpha.txt", "alpha\n");
  g_assert_cmpuint (overwrite.files_skipped, ==, 0);
  g_assert_cmpuint (overwrite.files_done, ==, 1);
}

/* Folders of the same name are merged: what was there stays. */
static void
test_copy_merges_folders (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  write_file (f, "dst/docs/altro.txt", "altro\n");
  write_file (f, "dst/docs/inner.txt", "vecchio\n");

  g_assert_true (run (f, mc_op_copy, "src/docs", "dst", NULL, &ctx, &error));
  g_assert_no_error (error);
  assert_content (f, "dst/docs/altro.txt", "altro\n");
  assert_content (f, "dst/docs/inner.txt", "vecchio\n");
  assert_content (f, "dst/docs/deep/leaf", "leaf\n");
  g_assert_cmpuint (ctx.files_skipped, ==, 1);
  g_assert_cmpuint (ctx.files_done, ==, 1);
}

static void
test_copy_refused (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { .overwrite = TRUE };
  GError     *error = NULL;

  /* Onto itself. */
  g_assert_false (run (f, mc_op_copy, "src/alpha.txt", "src", NULL, &ctx,
                       &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  assert_content (f, "src/alpha.txt", "alpha\n");

  /* A folder inside itself: it would never end. */
  g_assert_false (run (f, mc_op_copy, "src/docs", "src/docs/deep", NULL,
                       &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  g_assert_false (exists (f, "src/docs/deep/docs"));

  /* A name that only looks like the folder's is not inside it. */
  write_file (f, "src/docs2/x", "x\n");
  g_assert_true (run (f, mc_op_copy, "src/docs", "src/docs2", NULL, &ctx,
                      &error));
  g_assert_no_error (error);
  assert_content (f, "src/docs2/docs/inner.txt", "inner\n");

  /* Something that is not there. */
  g_assert_false (run (f, mc_op_copy, "src/manca", "dst", NULL, &ctx,
                       &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);

  /* A file where the destination has a folder of that name: even when
   * overwriting, a folder is not thrown away for a file. */
  write_file (f, "dst/alpha.txt/dentro", "dentro\n");
  g_assert_false (run (f, mc_op_copy, "src/alpha.txt", "dst", NULL, &ctx,
                       &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_IS_DIRECTORY);
  g_clear_error (&error);
  assert_content (f, "dst/alpha.txt/dentro", "dentro\n");

  /* A new name that is not a name. */
  g_assert_false (run (f, mc_op_copy, "src/alpha.txt", "dst", "a/b", &ctx,
                       &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME);
  g_clear_error (&error);
}

static void
test_copy_cancelled (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { .cancellable = g_cancellable_new () };
  GError     *error = NULL;

  g_cancellable_cancel (ctx.cancellable);
  g_assert_false (run (f, mc_op_copy, "src", "dst", NULL, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_assert_false (exists (f, "dst/src"));
  g_assert_cmpuint (ctx.files_done, ==, 0);
  g_object_unref (ctx.cancellable);
}

/* A link is copied as a link: what it points to is not walked into. */
static void
test_copy_symlinks (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;
  gchar      *link_to_file = path_of (f, "src/docs/link-file");
  gchar      *link_to_dir = path_of (f, "src/docs/link-dir");

  SKIP_WITHOUT_SYMLINKS ();

  g_assert_cmpint (symlink ("inner.txt", link_to_file), ==, 0);
  g_assert_cmpint (symlink ("deep", link_to_dir), ==, 0);

  g_assert_true (run (f, mc_op_copy, "src/docs", "dst", NULL, &ctx, &error));
  g_assert_no_error (error);
  g_assert_true (is_symlink (f, "dst/docs/link-file"));
  g_assert_true (is_symlink (f, "dst/docs/link-dir"));
  /* inner.txt, deep/leaf and the two links: the leaf was not copied twice. */
  g_assert_cmpuint (ctx.files_done, ==, 4);

  g_free (link_to_file);
  g_free (link_to_dir);
}

static void
count_progress (const gchar *name, gpointer user_data)
{
  g_ptr_array_add (user_data, g_strdup (name));
}

static void
test_progress_names_every_item (Fixture *f, gconstpointer data)
{
  GPtrArray  *names = g_ptr_array_new_with_free_func (g_free);
  McOpContext ctx = { .progress = count_progress, .user_data = names };
  GError     *error = NULL;

  g_assert_true (run (f, mc_op_copy, "src/docs", "dst", NULL, &ctx, &error));
  /* docs, inner.txt, deep, leaf: in whatever order the folder lists them. */
  g_assert_cmpuint (names->len, ==, 4);
  g_assert_cmpstr (g_ptr_array_index (names, 0), ==, "docs");
  g_ptr_array_unref (names);
}

/* ---- move --------------------------------------------------------------- */

static void
test_move_file_and_tree (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  g_assert_true (run (f, mc_op_move, "src/alpha.txt", "dst", NULL, &ctx,
                      &error));
  g_assert_no_error (error);
  assert_content (f, "dst/alpha.txt", "alpha\n");
  g_assert_false (exists (f, "src/alpha.txt"));

  g_assert_true (run (f, mc_op_move, "src/docs", "dst", "carte", &ctx,
                      &error));
  g_assert_no_error (error);
  assert_content (f, "dst/carte/deep/leaf", "leaf\n");
  g_assert_false (exists (f, "src/docs"));
}

/* Moving a folder onto one of the same name merges them. A file that is
 * skipped stays in the source, and so does the folder that holds it. */
static void
test_move_merge_skipping (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  write_file (f, "dst/docs/inner.txt", "vecchio\n");
  write_file (f, "dst/docs/altro.txt", "altro\n");

  g_assert_true (run (f, mc_op_move, "src/docs", "dst", NULL, &ctx, &error));
  g_assert_no_error (error);
  assert_content (f, "dst/docs/inner.txt", "vecchio\n");
  assert_content (f, "dst/docs/altro.txt", "altro\n");
  assert_content (f, "dst/docs/deep/leaf", "leaf\n");
  g_assert_cmpuint (ctx.files_skipped, ==, 1);
  /* What was not moved was not lost. */
  assert_content (f, "src/docs/inner.txt", "inner\n");
  g_assert_false (exists (f, "src/docs/deep"));
}

static void
test_move_merge_overwriting (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { .overwrite = TRUE };
  GError     *error = NULL;

  write_file (f, "dst/docs/inner.txt", "vecchio\n");
  write_file (f, "dst/docs/altro.txt", "altro\n");

  g_assert_true (run (f, mc_op_move, "src/docs", "dst", NULL, &ctx, &error));
  g_assert_no_error (error);
  assert_content (f, "dst/docs/inner.txt", "inner\n");
  assert_content (f, "dst/docs/altro.txt", "altro\n");
  assert_content (f, "dst/docs/deep/leaf", "leaf\n");
  g_assert_false (exists (f, "src/docs"));
}

static void
test_move_refused (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  g_assert_false (run (f, mc_op_move, "src/docs", "src/docs/deep", NULL,
                       &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  assert_content (f, "src/docs/deep/leaf", "leaf\n");

  g_assert_false (run (f, mc_op_move, "src/alpha.txt", "src", NULL, &ctx,
                       &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  assert_content (f, "src/alpha.txt", "alpha\n");
}

/* ---- delete ------------------------------------------------------------- */

static void
test_delete_tree (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;

  g_assert_true (run_delete (f, "src/docs", &ctx, &error));
  g_assert_no_error (error);
  g_assert_false (exists (f, "src/docs"));
  /* inner.txt, leaf, deep and docs itself. */
  g_assert_cmpuint (ctx.files_done, ==, 4);
  /* And nothing else. */
  assert_content (f, "src/alpha.txt", "alpha\n");

  g_assert_false (run_delete (f, "src/docs", &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
}

/* Deleting a link to a folder removes the link, not what is in the folder. */
static void
test_delete_symlink_spares_target (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;
  gchar      *link = path_of (f, "dst/link-docs");
  gchar      *target = path_of (f, "src/docs");

  SKIP_WITHOUT_SYMLINKS ();

  g_assert_cmpint (symlink (target, link), ==, 0);
  g_assert_true (run_delete (f, "dst/link-docs", &ctx, &error));
  g_assert_no_error (error);
  g_assert_false (exists (f, "dst/link-docs"));
  assert_content (f, "src/docs/inner.txt", "inner\n");
  assert_content (f, "src/docs/deep/leaf", "leaf\n");

  /* The same when the link is found inside a folder being deleted. */
  g_assert_cmpint (symlink (target, link), ==, 0);
  g_assert_true (run_delete (f, "dst", &ctx, &error));
  g_assert_false (exists (f, "dst"));
  assert_content (f, "src/docs/deep/leaf", "leaf\n");

  g_free (link);
  g_free (target);
}

/* ---- new folder, new file, rename --------------------------------------- */

#ifndef G_OS_WIN32
/* Another program puts a link in the place of a folder, just when its turn
 * comes. */
static void
swap_for_a_link (const gchar *name, gpointer data)
{
  Fixture *f = data;
  gchar   *deep = path_of (f, "src/docs/deep"), *aside = path_of (f, "aside");
  gchar   *outside = path_of (f, "outside");

  if (g_str_equal (name, "deep") && !exists (f, "aside"))
    {
      g_assert_cmpint (g_rename (deep, aside), ==, 0);
      g_assert_cmpint (symlink (outside, deep), ==, 0);
    }
  g_free (outside);
  g_free (aside);
  g_free (deep);
}
#endif

static void
test_delete_swapped (Fixture *f, gconstpointer data)
{
#ifdef G_OS_WIN32
  g_test_skip ("no symbolic links on Windows");
#else
  McOpContext ctx = { .progress = swap_for_a_link, .user_data = f };
  GError     *error = NULL;

  write_file (f, "outside/precious", "precious\n");
  g_assert_false (run_delete (f, "src/docs", &ctx, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_true (exists (f, "aside"));
  assert_content (f, "outside/precious", "precious\n");
#endif
}

static void
test_create_and_rename (Fixture *f, gconstpointer data)
{
  GError *error = NULL;
  gchar  *dst = uri_of (f, "dst");
  gchar  *nuova = uri_of (f, "dst/nuova");
  gchar  *alpha = uri_of (f, "src/alpha.txt");

  g_assert_true (mc_op_make_directory (dst, "nuova", &error));
  g_assert_no_error (error);
  g_assert_true (mc_op_exists (dst, "nuova"));
  g_assert_false (mc_op_exists (dst, "manca"));

  g_assert_true (mc_op_create_file (nuova, "vuoto.txt", &error));
  g_assert_no_error (error);
  assert_content (f, "dst/nuova/vuoto.txt", "");

  g_assert_true (mc_op_rename (alpha, "omega.txt", &error));
  g_assert_no_error (error);
  assert_content (f, "src/omega.txt", "alpha\n");
  g_assert_false (exists (f, "src/alpha.txt"));

  g_free (dst);
  g_free (nuova);
  g_free (alpha);
}

static void
test_create_and_rename_refused (Fixture *f, gconstpointer data)
{
  static const gchar *const bad_names[] = { "", "a/b", ".", ".." };
  GError *error = NULL;
  gchar  *src = uri_of (f, "src");
  gchar  *alpha = uri_of (f, "src/alpha.txt");
  gsize   i;

  for (i = 0; i < G_N_ELEMENTS (bad_names); i++)
    {
      g_assert_false (mc_op_make_directory (src, bad_names[i], &error));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME);
      g_clear_error (&error);
      g_assert_false (mc_op_create_file (src, bad_names[i], &error));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME);
      g_clear_error (&error);
      g_assert_false (mc_op_rename (alpha, bad_names[i], &error));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME);
      g_clear_error (&error);
    }

  /* A name already taken: the file that has it must survive. */
  g_assert_false (mc_op_make_directory (src, "docs", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_false (mc_op_create_file (src, "alpha.txt", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  assert_content (f, "src/alpha.txt", "alpha\n");

  g_assert_false (mc_op_rename (alpha, ".hidden", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  assert_content (f, "src/alpha.txt", "alpha\n");
  assert_content (f, "src/.hidden", "segreto\n");

  g_free (src);
  g_free (alpha);
}

/* ---- another provider --------------------------------------------------- */

/* "mirror://<path>" is the same file as "file://<path>", served by a
 * provider with none of the short cuts: what a plugin for a protocol
 * would look like. Copies to and from it go through the streams. It also
 * pays no attention to the cancellable it is given, as a careless plugin
 * might: stopping must not depend on the provider. */

/* When set, a file that mirror_stat() does not find is created with this
 * text as soon as it has answered. */
static const gchar *mirror_file_appears_after_stat;

static gchar *
mirror_to_file (const gchar *uri)
{
  return g_strconcat ("file://", uri + strlen ("mirror://"), NULL);
}

static void
entry_to_mirror (McEntry *entry)
{
  gchar *uri = g_strconcat ("mirror://", entry->uri + strlen ("file://"),
                            NULL);

  g_free (entry->uri);
  entry->uri = uri;
}

static gchar *
uri_to_mirror (gchar *file_uri)
{
  gchar *uri = file_uri != NULL
      ? g_strconcat ("mirror://", file_uri + strlen ("file://"), NULL) : NULL;

  g_free (file_uri);
  return uri;
}

static gboolean
mirror_handles (const gchar *uri)
{
  return g_str_has_prefix (uri, "mirror://");
}

static GPtrArray *
mirror_list (const gchar *uri, GCancellable *c, GError **error)
{
  gchar     *file = mirror_to_file (uri);
  GPtrArray *entries = mc_vfs_gio ()->list (file, NULL, error);
  guint      i;

  g_free (file);
  for (i = 0; entries != NULL && i < entries->len; i++)
    entry_to_mirror (g_ptr_array_index (entries, i));
  return entries;
}

static McEntry *
mirror_stat (const gchar *uri, GCancellable *c, GError **error)
{
  gchar   *file = mirror_to_file (uri);
  McEntry *entry = mc_vfs_gio ()->stat (file, NULL, error);

  /* Another program creates the file right after the program has looked
   * and found nothing. */
  if (entry == NULL && mirror_file_appears_after_stat != NULL)
    {
      gchar *path = g_filename_from_uri (file, NULL, NULL);

      g_assert_true (g_file_set_contents (path,
                                          mirror_file_appears_after_stat, -1,
                                          NULL));
      g_free (path);
    }
  g_free (file);
  if (entry != NULL)
    entry_to_mirror (entry);
  return entry;
}

static gchar *
mirror_get_parent (const gchar *uri)
{
  gchar *file = mirror_to_file (uri);
  gchar *parent = mc_vfs_gio ()->get_parent (file);

  g_free (file);
  return uri_to_mirror (parent);
}

static gchar *
mirror_get_child (const gchar *uri, const gchar *name)
{
  gchar *file = mirror_to_file (uri);
  gchar *child = mc_vfs_gio ()->get_child (file, name);

  g_free (file);
  return uri_to_mirror (child);
}

static gchar *
mirror_display_name (const gchar *uri)
{
  return g_strdup (uri);
}

/* When set, what is read from the mirror goes through a converter from
 * UTF-8: a file with a byte that is not UTF-8 reads fine up to there and
 * then fails, like a connection that drops half way. */
static gboolean mirror_reads_as_utf8;

static GInputStream *
mirror_open_read (const gchar *uri, GCancellable *c, GError **error)
{
  gchar        *file = mirror_to_file (uri);
  GInputStream *stream = mc_vfs_gio ()->open_read (file, NULL, error);

  g_free (file);
  if (stream != NULL && mirror_reads_as_utf8)
    {
      GConverter   *converter = G_CONVERTER (
          g_charset_converter_new ("UTF-16LE", "UTF-8", NULL));
      GInputStream *checked = g_converter_input_stream_new (stream,
                                                            converter);

      g_object_unref (converter);
      g_object_unref (stream);
      stream = checked;
    }
  return stream;
}

static GOutputStream *
mirror_open_write (const gchar *uri, gboolean overwrite, GCancellable *c,
                   GError **error)
{
  gchar         *file = mirror_to_file (uri);
  GOutputStream *stream = mc_vfs_gio ()->open_write (file, overwrite, NULL,
                                                     error);

  g_free (file);
  return stream;
}

static gboolean
mirror_make_directory (const gchar *uri, GCancellable *c, GError **error)
{
  gchar   *file = mirror_to_file (uri);
  gboolean ok = mc_vfs_gio ()->make_directory (file, NULL, error);

  g_free (file);
  return ok;
}

static gboolean
mirror_remove (const gchar *uri, GCancellable *c, GError **error)
{
  gchar   *file = mirror_to_file (uri);
  gboolean ok = mc_vfs_gio ()->remove (file, NULL, error);

  g_free (file);
  return ok;
}

static const McVfs mirror_vfs = {
  .id = "mirror",
  .description = "Specchio di prova",
  .handles = mirror_handles,
  .list = mirror_list,
  .stat = mirror_stat,
  .get_parent = mirror_get_parent,
  .get_child = mirror_get_child,
  .display_name = mirror_display_name,
  .open_read = mirror_open_read,
  .open_write = mirror_open_write,
  .make_directory = mirror_make_directory,
  .remove = mirror_remove,
};

/* The same again, but it can only be read: what an archive plugin that
 * cannot write would look like. */
static gboolean
readonly_handles (const gchar *uri)
{
  return g_str_has_prefix (uri, "readonly://");
}

static McEntry *
readonly_stat (const gchar *uri, GCancellable *c, GError **error)
{
  gchar   *file = g_strconcat ("file://", uri + strlen ("readonly://"), NULL);
  McEntry *entry = mc_vfs_gio ()->stat (file, c, error);

  g_free (file);
  return entry;
}

static const McVfs readonly_vfs = {
  .id = "readonly",
  .description = "Sola lettura di prova",
  .handles = readonly_handles,
  .list = mirror_list,
  .stat = readonly_stat,
  .get_parent = mirror_get_parent,
  .get_child = mirror_get_child,
  .display_name = mirror_display_name,
  .open_read = mirror_open_read,
};

static void
register_test_providers (void)
{
  static gboolean done = FALSE;

  if (!done)
    {
      mc_vfs_register (&mirror_vfs);
      mc_vfs_register (&readonly_vfs);
      done = TRUE;
    }
}

static gchar *
scheme_uri_of (Fixture *f, const gchar *scheme, const gchar *relative)
{
  /* The file's URI under another scheme: on Windows a path is not what
   * follows "file://" (C:\\tmp is file:///C:/tmp). */
  gchar *path = path_of (f, relative);
  gchar *file_uri = g_filename_to_uri (path, NULL, NULL);
  gchar *uri = g_strconcat (scheme, file_uri + strlen ("file"), NULL);

  g_free (path);
  g_free (file_uri);
  return uri;
}

/* How many entries the folder has, hidden ones included. */
static guint
count_entries (Fixture *f, const gchar *relative)
{
  gchar       *path = path_of (f, relative);
  GDir        *dir = g_dir_open (path, 0, NULL);
  guint        n = 0;

  g_assert_nonnull (dir);
  while (g_dir_read_name (dir) != NULL)
    n++;
  g_dir_close (dir);
  g_free (path);
  return n;
}

/* A copy that fails half way: the file it was replacing is still there,
 * whole, and nothing else is left behind. */
static void
test_failed_copy_keeps_the_old_file (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { .overwrite = TRUE };
  GError     *error = NULL;
  GString    *big = g_string_new (NULL);
  gchar      *src, *dst = uri_of (f, "dst");
  guint       i;

  register_test_providers ();

  /* Three buffers of good text, then the byte that breaks the reading. */
  for (i = 0; i < 200000; i++)
    g_string_append_c (big, 'a' + i % 26);
  g_string_append (big, "\xff" "il resto non arriva");
  write_file (f, "src/big.txt", big->str);
  g_string_free (big, TRUE);
  src = scheme_uri_of (f, "mirror", "src/big.txt");

  write_file (f, "dst/big.txt", "quello di prima\n");
  g_assert_cmpuint (count_entries (f, "dst"), ==, 1);

  mirror_reads_as_utf8 = TRUE;
  g_assert_false (mc_op_copy (src, dst, NULL, &ctx, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  /* Some of it was read: the failure came in the middle, not at once. */
  g_assert_cmpuint (ctx.bytes_done, >, 0);
  assert_content (f, "dst/big.txt", "quello di prima\n");
  g_assert_cmpuint (count_entries (f, "dst"), ==, 1);

  /* With nothing to replace, the half copy is removed. */
  g_assert_false (mc_op_copy (src, dst, "nuovo.txt", &ctx, &error));
  g_clear_error (&error);
  g_assert_false (exists (f, "dst/nuovo.txt"));
  g_assert_cmpuint (count_entries (f, "dst"), ==, 1);

  /* The same reader with a text it can read all of: the old file goes. */
  write_file (f, "src/small.txt", "quello nuovo\n");
  g_free (src);
  src = scheme_uri_of (f, "mirror", "src/small.txt");
  g_assert_true (mc_op_copy (src, dst, "big.txt", &ctx, &error));
  g_assert_no_error (error);
  mirror_reads_as_utf8 = FALSE;
  {
    /* What the converter made of it: UTF-16, two bytes a character. */
    gchar *path = path_of (f, "dst/big.txt");
    gchar *contents = NULL;
    gsize  length = 0;

    g_assert_true (g_file_get_contents (path, &contents, &length, NULL));
    g_assert_cmpmem (contents, length,
                     "q\0u\0e\0l\0l\0o\0 \0n\0u\0o\0v\0o\0\n\0", 26);
    g_free (contents);
    g_free (path);
  }
  g_assert_cmpuint (count_entries (f, "dst"), ==, 1);

  g_free (src);
  g_free (dst);
}

/* A file that appears at the destination after the program has looked is
 * not replaced: the provider is asked not to. */
static void
test_no_overwrite_unasked (Fixture *f, gconstpointer data)
{
  GError *error = NULL;
  gchar  *src = uri_of (f, "src/alpha.txt");
  gchar  *dst = uri_of (f, "dst/alpha.txt");
  GOutputStream *stream;

  write_file (f, "dst/alpha.txt", "arrivato nel frattempo\n");

  g_assert_false (mc_vfs_gio ()->copy_file (src, dst, FALSE, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);

  g_assert_false (mc_vfs_gio ()->move (src, dst, FALSE, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);

  stream = mc_vfs_gio ()->open_write (dst, FALSE, NULL, &error);
  g_assert_null (stream);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);

  assert_content (f, "dst/alpha.txt", "arrivato nel frattempo\n");
  assert_content (f, "src/alpha.txt", "alpha\n");

  /* Asked to, it does. */
  g_assert_true (mc_vfs_gio ()->copy_file (src, dst, TRUE, NULL, &error));
  g_assert_no_error (error);
  assert_content (f, "dst/alpha.txt", "alpha\n");

  g_free (src);
  g_free (dst);
}

/* The same through the whole operation, on a provider where the copy goes
 * through the streams: the file is not there when the program looks, and
 * is there a moment later. Nobody was asked about replacing it, so it is
 * not replaced, and a move leaves its source where it was. */
static void
test_file_appeared_meanwhile (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { .overwrite = TRUE };
  GError     *error = NULL;
  gchar      *src = uri_of (f, "src/alpha.txt");
  gchar      *dst = scheme_uri_of (f, "mirror", "dst");

  register_test_providers ();
  mirror_file_appears_after_stat = "arrivato nel frattempo\n";

  g_assert_false (mc_op_copy (src, dst, NULL, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  assert_content (f, "dst/alpha.txt", "arrivato nel frattempo\n");

  g_assert_false (mc_op_move (src, dst, "altro.txt", &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  assert_content (f, "dst/altro.txt", "arrivato nel frattempo\n");
  assert_content (f, "src/alpha.txt", "alpha\n");

  mirror_file_appears_after_stat = NULL;
  g_free (src);
  g_free (dst);
}

/* The destination is inside the source, but its path does not say so: it
 * goes through a link. The folder is copied once, not into itself for as
 * long as the names fit. */
static void
test_copy_into_itself_through_a_link (Fixture *f, gconstpointer data)
{
  static const struct { const gchar *target, *src; } kinds[] = {
    { "src/docs", "src/docs" },       /* straight into itself */
    { "src/docs/deep", "src/docs" },  /* further down: it had no end */
    { "src", "src/docs" },            /* over itself */
    { "src", "src/alpha.txt" },
  };
  McOpContext ctx = { .overwrite = TRUE };
  GError     *error = NULL;
  guint       i;

  SKIP_WITHOUT_SYMLINKS ();

  for (i = 0; i < 2 * G_N_ELEMENTS (kinds); i++)
    {
      gchar *target = path_of (f, kinds[i / 2].target);
      gchar *link = path_of (f, "dst/link");

      g_assert_cmpint (symlink (target, link), ==, 0);
      g_assert_false (run (f, i % 2 == 0 ? mc_op_copy : mc_op_move,
                           kinds[i / 2].src, "dst/link", NULL, &ctx, &error));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
      g_clear_error (&error);
      g_assert_cmpuint (ctx.files_done, ==, 0);
      assert_content (f, "src/alpha.txt", "alpha\n");
      assert_content (f, "src/docs/inner.txt", "inner\n");
      assert_content (f, "src/docs/deep/leaf", "leaf\n");
      g_assert_false (exists (f, "src/docs/docs"));
      g_assert_false (exists (f, "src/docs/deep/docs"));
      g_unlink (link);
      g_free (link);
      g_free (target);
    }

  /* A link to another folder is a way like any other; and so is one whose
   * name only begins like the source's. */
  {
    gchar *target = path_of (f, "src/docs-more");
    gchar *link = path_of (f, "dst/link");

    g_assert_cmpint (g_mkdir (target, 0755), ==, 0);
    g_assert_cmpint (symlink (target, link), ==, 0);
    g_assert_true (run (f, mc_op_copy, "src/docs", "dst/link", NULL, &ctx,
                        &error));
    g_assert_no_error (error);
    assert_content (f, "src/docs-more/docs/deep/leaf", "leaf\n");
    g_free (link);
    g_free (target);
  }
}

/* A folder never takes the place of a file: the file would be gone before
 * the copy is known to be good. */
static void
test_folder_over_a_file (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { .overwrite = TRUE };
  GError     *error = NULL;
  guint       i;

  write_file (f, "dst/docs", "precious\n");
  for (i = 0; i < 2; i++)
    {
      g_assert_false (run (f, i == 0 ? mc_op_copy : mc_op_move, "src/docs",
                           "dst", NULL, &ctx, &error));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY);
      g_clear_error (&error);
      assert_content (f, "dst/docs", "precious\n");
      assert_content (f, "src/docs/deep/leaf", "leaf\n");
    }
  ctx.overwrite = FALSE;
  g_assert_true (run (f, mc_op_copy, "src/docs", "dst", NULL, &ctx, &error));
  g_assert_cmpuint (ctx.files_skipped, ==, 1);
  assert_content (f, "dst/docs", "precious\n");
}

/* The stamp tells apart what the seconds do not. */
static void
test_stamp (Fixture *f, gconstpointer data)
{
  gchar *uri = uri_of (f, "src/alpha.txt"), *gone = uri_of (f, "src/none");
  gchar *before = mc_op_stamp (uri), *same = mc_op_stamp (uri), *after;

  g_assert_nonnull (before);
  g_assert_cmpstr (before, ==, same);
  g_usleep (20000);
  {
    /* in the same file, and in the same second as far as can be told */
    gchar *path = path_of (f, "src/alpha.txt");
    FILE  *file = g_fopen (path, "r+b");

    g_assert_nonnull (file);
    g_assert_cmpint (fputs ("ALPHA\n", file), >=, 0);
    fclose (file);
    g_free (path);
  }
  after = mc_op_stamp (uri);
  g_assert_cmpstr (before, !=, after);
  g_assert_null (mc_op_stamp (gone));
  g_free (after);
  g_free (same);
  g_free (before);
  g_free (gone);
  g_free (uri);
}

static void
test_between_providers (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;
  gchar      *src_file = uri_of (f, "src");
  gchar      *dst_mirror = scheme_uri_of (f, "mirror", "dst");
  gchar      *copy_mirror = scheme_uri_of (f, "mirror", "dst/src/docs");
  gchar      *dst_file = uri_of (f, "dst");

  register_test_providers ();
  g_assert_true (mc_vfs_for_uri (dst_mirror) == &mirror_vfs);
  g_assert_true (mc_vfs_for_uri (src_file) == mc_vfs_gio ());

  /* file:// -> mirror://, the whole tree through the streams. */
  g_assert_true (mc_op_copy (src_file, dst_mirror, NULL, &ctx, &error));
  g_assert_no_error (error);
  assert_content (f, "dst/src/alpha.txt", "alpha\n");
  assert_content (f, "dst/src/docs/deep/leaf", "leaf\n");
  g_assert_cmpuint (ctx.files_done, ==, 4);
  g_assert_cmpuint (ctx.bytes_done, ==, 6 + 8 + 6 + 5);

  /* mirror:// -> file://, moving: the source goes once the copy is there. */
  g_assert_true (mc_op_move (copy_mirror, dst_file, "tornati", &ctx, &error));
  g_assert_no_error (error);
  assert_content (f, "dst/tornati/inner.txt", "inner\n");
  assert_content (f, "dst/tornati/deep/leaf", "leaf\n");
  g_assert_false (exists (f, "dst/src/docs"));

  /* Stopped before starting, on a provider that would not notice. */
  {
    McOpContext stopped = { .cancellable = g_cancellable_new () };
    gchar      *src_mirror = scheme_uri_of (f, "mirror", "src");
    gchar      *again = scheme_uri_of (f, "mirror", "dst/tornati");

    g_cancellable_cancel (stopped.cancellable);
    g_assert_false (mc_op_copy (src_mirror, again, NULL, &stopped, &error));
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_clear_error (&error);
    g_assert_false (exists (f, "dst/tornati/src"));
    g_assert_false (mc_op_delete (again, &stopped, &error));
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_clear_error (&error);
    assert_content (f, "dst/tornati/inner.txt", "inner\n");

    g_object_unref (stopped.cancellable);
    g_free (src_mirror);
    g_free (again);
  }

  g_free (src_file);
  g_free (dst_mirror);
  g_free (copy_mirror);
  g_free (dst_file);
}

static void
test_readonly_provider (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { .overwrite = TRUE };
  GError     *error = NULL;
  gchar      *alpha_file = uri_of (f, "src/alpha.txt");
  gchar      *alpha_ro = scheme_uri_of (f, "readonly", "src/alpha.txt");
  gchar      *src_ro = scheme_uri_of (f, "readonly", "src");
  gchar      *dst_file = uri_of (f, "dst");

  register_test_providers ();

  /* Reading from it is fine. */
  g_assert_true (mc_op_copy (alpha_ro, dst_file, NULL, &ctx, &error));
  g_assert_no_error (error);
  assert_content (f, "dst/alpha.txt", "alpha\n");

  /* Writing to it, moving out of it, deleting in it: refused, and the
   * files are still there. */
  g_assert_false (mc_op_copy (alpha_file, src_ro, "copia.txt", &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_assert_false (mc_op_move (alpha_ro, dst_file, "spostato.txt", &ctx,
                              &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_assert_false (mc_op_delete (alpha_ro, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_assert_false (mc_op_trash (alpha_ro, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_assert_false (mc_op_make_directory (src_ro, "nuova", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_assert_false (mc_op_rename (alpha_ro, "altro.txt", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);

  assert_content (f, "src/alpha.txt", "alpha\n");
  g_assert_false (exists (f, "src/copia.txt"));
  g_assert_false (exists (f, "dst/spostato.txt"));
  g_assert_false (exists (f, "src/nuova"));

  g_free (alpha_file);
  g_free (alpha_ro);
  g_free (src_ro);
  g_free (dst_file);
}

/* ---- the wastebasket ---------------------------------------------------- */

/* main() points HOME and XDG_DATA_HOME into a folder of its own, on the
 * same disk as the test tree: the wastebasket used is that one, never the
 * real one. */
static gchar *test_home;

static gchar *
trash_path (const gchar *part, const gchar *name)
{
  return g_build_filename (g_get_user_data_dir (), "Trash", part, name, NULL);
}

static void
empty_test_trash (void)
{
  gchar *trash = g_build_filename (g_get_user_data_dir (), "Trash", NULL);

  g_assert_true (g_str_has_prefix (trash, test_home));
  remove_tree (trash);
  g_free (trash);
}

static void
test_trash_file_and_folder (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;
  gchar      *alpha = uri_of (f, "src/alpha.txt");
  gchar      *docs = uri_of (f, "src/docs");
  gchar      *in_trash, *info, *content = NULL;

  empty_test_trash ();
  g_assert_true (mc_op_trash (alpha, &ctx, &error));
  g_assert_no_error (error);
  g_assert_true (mc_op_trash (docs, &ctx, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (ctx.files_done, ==, 2);

  /* gone from where they were, whole in the wastebasket */
  g_assert_false (exists (f, "src/alpha.txt"));
  g_assert_false (exists (f, "src/docs"));
  g_assert_true (exists (f, "src/.hidden"));
#ifdef G_OS_WIN32
  /* On Windows they went to the Recycle Bin, which is not a folder to
   * look into: that they left is all that can be seen from here. */
  (void) in_trash;
  (void) info;
  (void) content;
#else
  in_trash = trash_path ("files", "alpha.txt");
  g_assert_true (g_file_get_contents (in_trash, &content, NULL, NULL));
  g_assert_cmpstr (content, ==, "alpha\n");
  g_free (content);
  g_free (in_trash);
  in_trash = trash_path ("files", "docs/deep/leaf");
  g_assert_true (g_file_get_contents (in_trash, &content, NULL, NULL));
  g_assert_cmpstr (content, ==, "leaf\n");
  g_free (content);
  g_free (in_trash);

  /* and the wastebasket knows where they came from */
  info = trash_path ("info", "alpha.txt.trashinfo");
  g_assert_true (g_file_get_contents (info, &content, NULL, NULL));
  g_assert_nonnull (strstr (content, "Path="));
  g_assert_nonnull (strstr (content, f->root + 1));
  g_assert_nonnull (strstr (content, "alpha.txt"));
  g_free (content);
  g_free (info);
#endif

  g_free (alpha);
  g_free (docs);
}

static void
test_trash_refused (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;
  gchar      *missing = uri_of (f, "src/nothing-here");
  gchar      *files = trash_path ("files", NULL);

  empty_test_trash ();
  g_assert_false (mc_op_trash (missing, &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  g_assert_false (mc_op_trash ("trash:///alpha.txt", &ctx, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_assert_cmpuint (ctx.files_done, ==, 0);
#ifdef G_OS_UNIX
  g_assert_false (g_file_test (files, G_FILE_TEST_EXISTS));  /* nothing went in */
#endif
  g_assert_true (mc_op_in_trash ("trash:///"));
  g_assert_false (mc_op_in_trash ("file:///tmp"));
  g_assert_false (mc_op_in_trash (NULL));
  g_free (files);
  g_free (missing);
}

static gboolean
untrash (gint64 since, GError **error, const gchar *uri)
{
  GPtrArray    *uris = g_ptr_array_new ();
  McTrashIndex *index;
  gboolean      ok;

  g_ptr_array_add (uris, (gpointer) uri);
  index = mc_trash_index_new (uris, since);
  ok = mc_op_untrash (index, uri, error);
  mc_trash_index_free (index);
  g_ptr_array_unref (uris);
  return ok;
}

/* What Ctrl+Z does, without GVfs: it runs on Windows too, on the Recycle
 * Bin itself. */
static void
test_untrash (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;
  gchar      *alpha = uri_of (f, "src/alpha.txt");
  gchar      *docs = uri_of (f, "src/docs");
  gchar      *odd = uri_of (f, "src/perché 100% [a].txt");
  gint64      now = g_get_real_time () / G_USEC_PER_SEC;

  empty_test_trash ();
  write_file (f, "src/perché 100% [a].txt", "odd\n");
  g_assert_true (mc_op_trash (alpha, &ctx, &error));
  g_assert_true (mc_op_trash (docs, &ctx, &error));
  g_assert_true (mc_op_trash (odd, &ctx, &error));
  g_assert_no_error (error);

  /* a file, a whole folder, a name that is written escaped */
  g_assert_true (untrash (now, &error, alpha));
  g_assert_true (untrash (now, &error, docs));
  g_assert_true (untrash (now, &error, odd));
  g_assert_no_error (error);
  assert_content (f, "src/alpha.txt", "alpha\n");
  assert_content (f, "src/docs/inner.txt", "inner\n");
  assert_content (f, "src/docs/deep/leaf", "leaf\n");
  assert_content (f, "src/perché 100% [a].txt", "odd\n");
#ifndef G_OS_WIN32
  {
    /* and nothing of them stays in the wastebasket */
    gchar *info = trash_path ("info", NULL);
    GDir  *dir = g_dir_open (info, 0, NULL);

    g_assert_nonnull (dir);
    g_assert_null (g_dir_read_name (dir));
    g_dir_close (dir);
    g_free (info);
  }
#endif

  /* it is not there any more */
  g_assert_false (untrash (now, &error, alpha));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);

  /* its place is taken: nothing is replaced, and it can be tried again */
  g_assert_true (mc_op_trash (alpha, &ctx, &error));
  write_file (f, "src/alpha.txt", "new\n");
  g_assert_false (untrash (now, &error, alpha));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  assert_content (f, "src/alpha.txt", "new\n");

  /* the last one of that name, not the one before */
  g_usleep (1100000);
  g_assert_true (mc_op_trash (alpha, &ctx, &error));
  g_assert_true (untrash (now, &error, alpha));
  assert_content (f, "src/alpha.txt", "new\n");

  /* one from before the time asked for is not the one meant */
  {
    gchar *path = path_of (f, "src/alpha.txt");

    g_unlink (path);
    g_free (path);
  }
  g_assert_false (untrash (now + 3600, &error, alpha));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  g_assert_true (untrash (now, &error, alpha));
  assert_content (f, "src/alpha.txt", "alpha\n");

  /* the folder it was in is gone too */
  {
    gchar *leaf = uri_of (f, "src/docs/deep/leaf");
    gchar *folder = path_of (f, "src/docs");

    g_assert_true (mc_op_trash (leaf, &ctx, &error));
    remove_tree (folder);
    g_assert_true (untrash (now, &error, leaf));
    g_assert_no_error (error);
    assert_content (f, "src/docs/deep/leaf", "leaf\n");
    g_free (folder);
    g_free (leaf);
  }
  g_free (alpha);
  g_free (docs);
  g_free (odd);
}

/* A disk of its own keeps its wastebasket at its top, with the paths from
 * there; and the folder may be reached through a link. */
static void
test_untrash_other_disk (Fixture *f, gconstpointer data)
{
#ifdef G_OS_WIN32
  g_test_skip ("the wastebaskets of freedesktop.org");
#else
  static const gchar *const kinds[] = { ".Trash-%lu", ".Trash/%lu" };
  guint                     i;

  for (i = 0; i < G_N_ELEMENTS (kinds); i++)
    {
      GError *error = NULL;
      gchar  *trash = g_strdup_printf (kinds[i], (gulong) getuid ());
      gchar  *kept = g_strconcat (trash, "/files/x.2", NULL);
      gchar  *info = g_strconcat (trash, "/info/x.2.trashinfo", NULL);
      gchar  *src = path_of (f, "src");
      gchar  *link = path_of (f, "link");
      gchar  *uri = uri_of (f, "link/sub dir/x");
      gchar  *info_path = path_of (f, info);

      mc_trash_set_top (f->root);
      if (i == 1)
        {
          /* shared by all: nobody may touch what is not theirs */
          gchar *shared = path_of (f, ".Trash");

          g_assert_cmpint (g_mkdir (shared, 0777), ==, 0);
          g_assert_cmpint (g_chmod (shared, 01777), ==, 0);
          g_free (shared);
        }
      write_file (f, kept, "x\n");
      write_file (f, info, "[Trash Info]\nPath=src/sub%20dir/x\n"
                           "DeletionDate=2026-01-02T03:04:05\n");
      write_file (f, "src/sub dir/other", "\n");
      g_unlink (link);
      g_assert_cmpint (symlink (src, link), ==, 0);
      g_assert_true (untrash (0, &error, uri));
      g_assert_no_error (error);
      assert_content (f, "src/sub dir/x", "x\n");
      g_assert_false (exists (f, kept));
      g_assert_false (g_file_test (info_path, G_FILE_TEST_EXISTS));
      {
        gchar *back = path_of (f, "src/sub dir/x");

        g_unlink (back);
        g_free (back);
      }
      g_free (info_path);
      g_free (uri);
      g_free (link);
      g_free (src);
      g_free (info);
      g_free (kept);
      g_free (trash);
    }
  mc_trash_set_top (NULL);
#endif
}

/* A wastebasket that came with a folder says what it likes: it is not looked
 * at. Nor, at the top of a disk, one that is a link, or that anybody could
 * have put in the shared one. */
static void
test_untrash_planted (Fixture *f, gconstpointer data)
{
#ifdef G_OS_WIN32
  g_test_skip ("the wastebaskets of freedesktop.org");
#else
  gchar  *name = g_strdup_printf (".Trash-%lu", (gulong) getuid ());
  gchar  *trash = path_of (f, name), *real = path_of (f, "planted");
  gchar  *kept = g_strconcat (name, "/files/x", NULL);
  gchar  *info = g_strconcat (name, "/info/x.trashinfo", NULL);
  gchar  *shared = g_strdup_printf (".Trash/%lu", (gulong) getuid ());
  gchar  *shared_path = path_of (f, shared), *uri = uri_of (f, "src/x");
  gchar  *all = path_of (f, ".Trash");
  GError *error = NULL;
  guint   i;

  write_file (f, kept, "evil\n");
  write_file (f, info, "[Trash Info]\nPath=src/x\n"
                       "DeletionDate=2026-01-02T03:04:05\n");
  for (i = 0; i < 3; i++)
    {
      if (i == 1)               /* at the top, but a link */
        {
          mc_trash_set_top (f->root);
          g_assert_cmpint (g_rename (trash, real), ==, 0);
          g_assert_cmpint (symlink (real, trash), ==, 0);
        }
      if (i == 2)               /* in a shared one that is not protected */
        {
          g_unlink (trash);
          g_assert_cmpint (g_mkdir (all, 0755), ==, 0);
          g_assert_cmpint (g_rename (real, shared_path), ==, 0);
        }
      g_assert_false (untrash (0, &error, uri));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
      g_clear_error (&error);
      g_assert_false (exists (f, "src/x"));
    }
  /* the same, where it belongs */
  g_assert_cmpint (g_chmod (all, 01755), ==, 0);
  g_assert_true (untrash (0, &error, uri));
  g_assert_no_error (error);
  mc_trash_set_top (NULL);
  g_free (all);
  g_free (uri);
  g_free (shared_path);
  g_free (shared);
  g_free (info);
  g_free (kept);
  g_free (real);
  g_free (trash);
  g_free (name);
#endif
}

/* Restore and empty need GVfs's "trash:", which talks to a daemon of the
 * session: only where MC_TEST_GVFS says the session is the test's own
 * (tests/gvfs-session.sh, in a container), never the real wastebasket. */
static gboolean
gvfs_session (void)
{
  if (g_getenv ("MC_TEST_GVFS") == NULL)
    {
      g_test_skip ("needs a GVfs session of its own (MC_TEST_GVFS)");
      return FALSE;
    }
  /* Asked for, it must be there: not a quiet skip. */
  g_assert_true (mc_op_trash_browsable ());
  g_print ("# the wastebasket through GVfs: tested\n");
  return TRUE;
}

/* GVfs learns of a new item in the wastebasket from a file monitor: a
 * moment later. */
static void
wait_in_trash (const gchar *name)
{
  gchar *uri = g_strconcat ("trash:///", name, NULL);
  GFile *file = g_file_new_for_uri (uri);
  int    i;

  for (i = 0; i < 100 && !g_file_query_exists (file, NULL); i++)
    {
      while (g_main_context_iteration (NULL, FALSE))
        ;
      g_usleep (50000);
    }
  g_assert_true (g_file_query_exists (file, NULL));
  g_object_unref (file);
  g_free (uri);
}

static void
test_restore_and_empty (Fixture *f, gconstpointer data)
{
  McOpContext ctx = { 0 };
  GError     *error = NULL;
  gchar      *alpha = uri_of (f, "src/alpha.txt");
  gchar      *leaf = uri_of (f, "src/docs/deep/leaf");
  gchar      *inner = uri_of (f, "src/docs/inner.txt");
  gchar      *restored = NULL;
  gchar      *deep = path_of (f, "src/docs");
  gchar      *files = trash_path ("files", NULL);
  GDir       *dir;

  if (!gvfs_session ())
    goto out;
  empty_test_trash ();
  g_assert_true (mc_op_trash (alpha, &ctx, &error));
  g_assert_true (mc_op_trash (leaf, &ctx, &error));
  g_assert_true (mc_op_trash (inner, &ctx, &error));
  g_assert_no_error (error);
  wait_in_trash ("alpha.txt");
  wait_in_trash ("leaf");
  wait_in_trash ("inner.txt");

  /* back where it was */
  g_assert_true (mc_op_restore ("trash:///alpha.txt", &restored, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (restored, ==, alpha);
  assert_content (f, "src/alpha.txt", "alpha\n");

  /* the folder it was in is gone: made again */
  remove_tree (deep);
  g_assert_true (mc_op_restore ("trash:///leaf", NULL, &error));
  g_assert_no_error (error);
  assert_content (f, "src/docs/deep/leaf", "leaf\n");

  /* something is there now: refused, and both kept */
  write_file (f, "src/docs/inner.txt", "new\n");
  g_assert_false (mc_op_restore ("trash:///inner.txt", NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  assert_content (f, "src/docs/inner.txt", "new\n");

  /* a folder in the wastebasket is deleted whole (its files cannot be
   * removed one at a time there) */
  write_file (f, "src/box/in/x", "x\n");
  {
    gchar *box = uri_of (f, "src/box");

    g_assert_true (mc_op_trash (box, &ctx, &error));
    g_assert_no_error (error);
    g_free (box);
  }
  wait_in_trash ("box");
  ctx.files_done = 0;
  g_assert_true (mc_op_delete ("trash:///box", &ctx, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (ctx.files_done, ==, 1);
  {
    gchar *gone = trash_path ("files", "box");

    g_assert_false (g_file_test (gone, G_FILE_TEST_EXISTS));
    g_free (gone);
  }

  /* emptied: the last one goes for good */
  ctx.files_done = 0;
  g_assert_true (mc_op_empty_trash (&ctx, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (ctx.files_done, ==, 1);
  dir = g_dir_open (files, 0, NULL);
  g_assert_true (dir == NULL || g_dir_read_name (dir) == NULL);
  if (dir != NULL)
    g_dir_close (dir);
  assert_content (f, "src/alpha.txt", "alpha\n");

out:
  g_free (files);
  g_free (deep);
  g_free (restored);
  g_free (alpha);
  g_free (leaf);
  g_free (inner);
}

#define ADD(name, func) \
  g_test_add ("/operations/" name, Fixture, NULL, setup, func, teardown)

static void
test_describe_progress (Fixture *f, gconstpointer data)
{
  gdouble fraction = -1;
  gchar  *text;
  gchar  *ten = g_format_size (10 * 1000 * 1000);
  gchar  *forty = g_format_size (40 * 1000 * 1000);
  gchar  *want = g_strdup_printf ("%s of %s", ten, forty);

  text = mc_op_describe_progress (10 * 1000 * 1000, 40 * 1000 * 1000, &fraction);
  g_assert_cmpstr (text, ==, want);
  g_assert_cmpfloat_with_epsilon (fraction, 0.25, 1e-9);
  g_free (text);

  /* nothing known: no text, nothing done */
  fraction = -1;
  g_assert_null (mc_op_describe_progress (5, 0, &fraction));
  g_assert_cmpfloat (fraction, ==, 0.0);

  /* a file that grew while it was copied: full, never past it */
  text = mc_op_describe_progress (50, 40, &fraction);
  g_assert_cmpfloat (fraction, ==, 1.0);
  g_assert_true (g_str_has_suffix (text, " of 40 bytes"));
  g_free (text);
  g_free (ten);
  g_free (forty);
  g_free (want);
}

int
main (int argc, char **argv)
{
  /* Before anything asks GLib where the home is. */
  /* tests/trash-session.sh gives the home its GVfs uses. */
  test_home = g_getenv ("MC_TEST_HOME") != NULL
      ? g_strdup (g_getenv ("MC_TEST_HOME"))
      : g_dir_make_tmp ("manzolo-commander-home-XXXXXX", NULL);
  g_assert_nonnull (test_home);
  {
    gchar *data_home = g_build_filename (test_home, "data", NULL);

    g_setenv ("HOME", test_home, TRUE);
    g_setenv ("XDG_DATA_HOME", data_home, TRUE);
    g_free (data_home);
  }
  g_test_init (&argc, &argv, NULL);
  g_assert_cmpstr (g_get_home_dir (), ==, test_home);

  ADD ("copy-file", test_copy_file);
  ADD ("copy-tree", test_copy_tree);
  ADD ("copy-under-another-name", test_copy_under_another_name);
  ADD ("copy-existing-file", test_copy_existing_file);
  ADD ("copy-merges-folders", test_copy_merges_folders);
  ADD ("copy-refused", test_copy_refused);
  ADD ("copy-cancelled", test_copy_cancelled);
  ADD ("copy-symlinks", test_copy_symlinks);
  ADD ("progress-names-every-item", test_progress_names_every_item);
  ADD ("move-file-and-tree", test_move_file_and_tree);
  ADD ("move-merge-skipping", test_move_merge_skipping);
  ADD ("move-merge-overwriting", test_move_merge_overwriting);
  ADD ("move-refused", test_move_refused);
  ADD ("delete-tree", test_delete_tree);
  ADD ("delete-symlink-spares-target", test_delete_symlink_spares_target);
  ADD ("delete-swapped", test_delete_swapped);
  ADD ("folder-over-a-file", test_folder_over_a_file);
  ADD ("stamp", test_stamp);
  ADD ("untrash-planted", test_untrash_planted);
  ADD ("create-and-rename", test_create_and_rename);
  ADD ("create-and-rename-refused", test_create_and_rename_refused);
  ADD ("between-providers", test_between_providers);
  ADD ("failed-copy-keeps-the-old-file", test_failed_copy_keeps_the_old_file);
  ADD ("no-overwrite-unasked", test_no_overwrite_unasked);
  ADD ("file-appeared-meanwhile", test_file_appeared_meanwhile);
  ADD ("copy-into-itself-through-a-link",
       test_copy_into_itself_through_a_link);
  ADD ("readonly-provider", test_readonly_provider);
  ADD ("trash-file-and-folder", test_trash_file_and_folder);
  ADD ("trash-refused", test_trash_refused);
  ADD ("untrash", test_untrash);
  ADD ("untrash-other-disk", test_untrash_other_disk);
  ADD ("restore-and-empty", test_restore_and_empty);
  ADD ("describe-progress", test_describe_progress);

  {
    int status = g_test_run ();

    remove_tree (test_home);
    return status;
  }
}
