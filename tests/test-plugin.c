/* test-plugin.c - loading plugins: the example one is accepted and does
 * what it says, the broken ones are refused, each for its reason.
 *
 * The folders with the plugins come from the environment (see meson.build):
 *   MC_TEST_EXAMPLE_DIR   example.so
 *   MC_TEST_BROKEN_DIR    bad-version.so, failing-init.so, not-a-plugin.so
 */
#include <glib/gstdio.h>
#include <gmodule.h>

#include "plugin.h"
#include "preview.h"
#include "vfs.h"

static gchar *
plugin_path (const gchar *env, const gchar *name)
{
  gchar *file = g_strconcat (name, "." G_MODULE_SUFFIX, NULL);
  gchar *path = g_build_filename (g_getenv (env), file, NULL);

  g_free (file);
  return path;
}

static void
assert_refused (const gchar *name, gint code)
{
  gchar  *path = plugin_path ("MC_TEST_BROKEN_DIR", name);
  GError *error = NULL;
  guint   plugins_before = mc_plugins_get_all ()->len;
  guint   actions_before = mc_plugins_get_actions ()->len;

  g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));
  g_assert_false (mc_plugin_load (path, &error));
  g_assert_error (error, G_IO_ERROR, code);
  g_clear_error (&error);
  g_assert_cmpuint (mc_plugins_get_all ()->len, ==, plugins_before);
  g_assert_cmpuint (mc_plugins_get_actions ()->len, ==, actions_before);
  g_free (path);
}

static void
test_nothing_loaded (void)
{
  g_assert_cmpuint (mc_plugins_get_all ()->len, ==, 0);
  g_assert_cmpuint (mc_plugins_get_actions ()->len, ==, 0);
  g_assert_null (mc_plugins_find_action ("example.sha256"));
  /* A folder that is not there holds no plugins. */
  g_assert_cmpuint (mc_plugins_load_dir ("/nonexistent/plugins"), ==, 0);
}

static void
test_broken_plugins_are_refused (void)
{
  GError *error = NULL;

  /* Built for another version of the interface: its init, which would
   * abort, must not run. */
  assert_refused ("bad-version", G_IO_ERROR_NOT_SUPPORTED);
  assert_refused ("failing-init", G_IO_ERROR_FAILED);
  assert_refused ("not-a-plugin", G_IO_ERROR_INVALID_DATA);

  /* failing-init registered an action and a kind of location before it
   * gave up: a plugin that did not start leaves nothing behind. */
  g_assert_null (mc_plugins_find_action ("failing.action"));
  g_assert_true (mc_vfs_for_uri ("failing://somewhere") == mc_vfs_gio ());
  g_assert_cmpuint (mc_plugins_get_previewers ()->len, ==, 0);
  g_assert_cmpuint (mc_plugins_get_menu_actions ()->len, ==, 0);
  g_assert_cmpuint (mc_plugins_get_tool_actions ()->len, ==, 0);

  g_assert_false (mc_plugin_load ("/nonexistent/plugin.so", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_clear_error (&error);

  /* A file that is not a library at all. */
  g_assert_false (mc_plugin_load ("/etc/hostname", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_clear_error (&error);
}

static void
test_example_plugin (void)
{
  gchar          *path = plugin_path ("MC_TEST_EXAMPLE_DIR", "example");
  GError         *error = NULL;
  const McPlugin *plugin;
  const McAction *action;
  McEntry         file = { (gchar *) "a.txt", (gchar *) "file:///a.txt" };
  McEntry         folder = { (gchar *) "dir", (gchar *) "file:///dir", TRUE };
  const McEntry  *files[] = { &file, &file };
  const McEntry  *mixed[] = { &file, &folder };
  McSelection     selection = { "file:///", files, 2, NULL };

  g_assert_true (mc_plugin_load (path, &error));
  g_assert_no_error (error);

  g_assert_cmpuint (mc_plugins_get_all ()->len, ==, 1);
  plugin = g_ptr_array_index (mc_plugins_get_all (), 0);
  g_assert_cmpstr (plugin->name, ==, "example");
  g_assert_cmpstr (plugin->version, ==, "1.0");
  g_assert_cmpstr (plugin->path, ==, path);

  /* What it registered. */
  g_assert_cmpuint (mc_plugins_get_actions ()->len, ==, 1);
  action = mc_plugins_find_action ("example.sha256");
  g_assert_nonnull (action);
  g_assert_cmpstr (action->label, ==, "Compute SHA-256");
  g_assert_null (mc_plugins_find_action ("example.altro"));

  /* The action is for files only, and for at least one. */
  g_assert_true (action->applies (&selection, action->user_data));
  selection.entries = mixed;
  g_assert_false (action->applies (&selection, action->user_data));
  selection.n_entries = 0;
  g_assert_false (action->applies (&selection, action->user_data));

  /* The same plugin twice: refused, and its action is not doubled. */
  g_assert_false (mc_plugin_load (path, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_cmpuint (mc_plugins_get_all ()->len, ==, 1);
  g_assert_cmpuint (mc_plugins_get_actions ()->len, ==, 1);

  g_free (path);
}

/* The plugins built only where their library is installed. */
static gboolean
has_plugin (const gchar *name)
{
  gchar   *file = g_strconcat (name, ".", G_MODULE_SUFFIX, NULL);
  gchar   *path = g_build_filename (g_getenv ("MC_TEST_EXAMPLE_DIR"), file,
                                    NULL);
  gboolean found = g_file_test (path, G_FILE_TEST_EXISTS);

  g_free (path);
  g_free (file);
  return found;
}

static gboolean
has_pdf_preview (void)
{
  return has_plugin ("pdf-preview");
}

static guint
optional_plugins (void)
{
  return (has_pdf_preview () ? 1 : 0) + (has_plugin ("compress") ? 1 : 0) +
         (has_plugin ("archive-preview") ? 1 : 0) +
         (has_plugin ("media-preview") ? 1 : 0) +
         (has_plugin ("thumbnail-preview") ? 1 : 0) +
         (has_plugin ("ssh-places") ? 1 : 0) +
         (has_plugin ("links") ? 1 : 0) +
         (has_plugin ("git-status") ? 1 : 0) +
         (has_plugin ("archives") ? 1 : 0) +
         1;                     /* disk-usage: built everywhere */
}

/* A whole folder: the good ones are loaded, the others are reported and
 * skipped. */
static void
test_load_dir (void)
{
  g_test_expect_message (G_LOG_DOMAIN, G_LOG_LEVEL_WARNING, "*bad-version*");
  g_test_expect_message (G_LOG_DOMAIN, G_LOG_LEVEL_WARNING, "*failing-init*");
  g_test_expect_message (G_LOG_DOMAIN, G_LOG_LEVEL_WARNING, "*not-a-plugin*");
  g_assert_cmpuint (mc_plugins_load_dir (g_getenv ("MC_TEST_BROKEN_DIR")),
                    ==, 0);
  g_test_assert_expected_messages ();

  /* The example, already loaded by the test before: refused again, with a
   * warning. The PDF preview (where Poppler is installed) and Compress
   * (where libarchive is) are new. */
  g_test_expect_message (G_LOG_DOMAIN, G_LOG_LEVEL_WARNING, "*example*");
  g_assert_cmpuint (mc_plugins_load_dir (g_getenv ("MC_TEST_EXAMPLE_DIR")),
                    ==, optional_plugins ());
  g_test_assert_expected_messages ();
  g_assert_cmpuint (mc_plugins_get_all ()->len, ==, 1 + optional_plugins ());
}

static const McPreviewer *
previewer_named (const gchar *id)
{
  const GPtrArray *all = mc_plugins_get_previewers ();
  guint            i;

  for (i = 0; i < all->len; i++)
    if (g_str_equal (((const McPreviewer *) all->pdata[i])->id, id))
      return all->pdata[i];
  return NULL;
}

/* Archives: the archive kinds only, local ones; an office document is a
 * zip too, but not one to list. */
static void
test_archive_preview (void)
{
  const McPreviewer *p;
  McEntry            entry = { 0 };

  if (!has_plugin ("archive-preview"))
    {
      g_test_skip ("built without libarchive");
      return;
    }
  p = previewer_named ("archive-preview.archives");
  g_assert_nonnull (p);
  entry.name = (gchar *) "a.zip";
  entry.uri = (gchar *) "file:///tmp/a.zip";
  g_assert_true (p->applies (&entry, "application/zip", p->user_data));
  g_assert_true (p->applies (&entry, "application/x-compressed-tar",
                             p->user_data));
  g_assert_false (p->applies (
      &entry, "application/vnd.openxmlformats-officedocument."
              "wordprocessingml.document", p->user_data));
  g_assert_false (p->applies (&entry, "text/plain", p->user_data));
  entry.uri = (gchar *) "sftp://host/a.zip";
  g_assert_false (p->applies (&entry, "application/zip", p->user_data));
}

/* Thumbnails: never for what the program shows better itself. */
static void
test_thumbnail_preview (void)
{
  const McPreviewer *p = previewer_named ("thumbnail-preview.thumbnailers");
  McEntry            entry = { 0 };

  if (!has_plugin ("thumbnail-preview"))
    {
      g_test_skip ("no thumbnail-preview plugin here (Unix only)");
      return;
    }
  g_assert_nonnull (p);
  entry.name = (gchar *) "x";
  entry.uri = (gchar *) "file:///tmp/x";
  g_assert_false (p->applies (&entry, "text/plain", p->user_data));
  g_assert_false (p->applies (&entry, "image/png", p->user_data));
  entry.is_dir = TRUE;
  g_assert_false (p->applies (&entry, "inode/directory", p->user_data));
}

/* The PDF preview offers itself for local PDFs only. */
static void
test_pdf_preview (void)
{
  const GPtrArray   *all = mc_plugins_get_previewers ();
  const McPreviewer *pdf = NULL;
  McEntry            entry = { 0 };
  guint              i;

  if (!has_pdf_preview ())
    {
      g_test_skip ("built without Poppler");
      return;
    }
  for (i = 0; i < all->len; i++)
    if (g_str_equal (((const McPreviewer *) all->pdata[i])->id,
                     "pdf-preview.pdf"))
      pdf = all->pdata[i];
  g_assert_nonnull (pdf);

  entry.name = (gchar *) "doc.pdf";
  entry.uri = (gchar *) "file:///tmp/doc.pdf";
  g_assert_true (pdf->applies (&entry, "application/pdf", pdf->user_data));
  g_assert_false (pdf->applies (&entry, "text/plain", pdf->user_data));
  entry.uri = (gchar *) "sftp://host/doc.pdf";
  g_assert_false (pdf->applies (&entry, "application/pdf", pdf->user_data));
}

/* Compress… is offered for local files and folders, not for "..", not in
 * a network location, not for nothing. */
static void
test_compress_offered (void)
{
  const McAction *compress = mc_plugins_find_action ("compress.compress");
  McEntry         file = { 0 }, up = { 0 };
  const McEntry  *one[] = { &file }, *with_up[] = { &file, &up };
  McSelection     selection = { 0 };

  if (!has_plugin ("compress"))
    {
      g_test_skip ("built without libarchive");
      return;
    }
  g_assert_nonnull (compress);
  g_assert_cmpstr (compress->label, ==, "Compress…");

  file.name = (gchar *) "notes.txt";
  file.uri = (gchar *) "file:///tmp/notes.txt";
  up.name = (gchar *) "..";
  up.uri = (gchar *) "file:///";
  up.is_dir = TRUE;
  selection.directory_uri = "file:///tmp";
  selection.entries = one;
  selection.n_entries = 1;
  g_assert_true (compress->applies (&selection, compress->user_data));

  selection.entries = with_up;
  selection.n_entries = 2;
  g_assert_false (compress->applies (&selection, compress->user_data));

  selection.entries = one;
  selection.n_entries = 0;
  g_assert_false (compress->applies (&selection, compress->user_data));

  selection.n_entries = 1;
  selection.directory_uri = "sftp://host/home";
  g_assert_false (compress->applies (&selection, compress->user_data));
}

static void
test_legacy_plugin (void)
{
  GError *error = NULL;
  const McAction *action;
  McSelection selection = { 0 };

  g_assert_true (mc_plugin_load (g_getenv ("MC_TEST_LEGACY_PLUGIN"), &error));
  g_assert_no_error (error);
  action = mc_plugins_find_action ("legacy.action");
  g_assert_nonnull (action);
  action->activate (&selection, action->user_data);
  g_assert_cmpuint (*(guint *) action->user_data, ==, 1);
}

/* The decorator of git: a folder that is in no repository has no signs. */
static void
test_decorators (void)
{
  const GPtrArray   *all = mc_plugins_get_decorators ();
  const McDecorator *git;

  g_assert_cmpuint (all->len, ==, has_plugin ("git-status") ? 1 : 0);
  if (all->len == 0)
    return;
  git = g_ptr_array_index (all, 0);
  g_assert_null (git->read ("file:///", NULL, git->user_data));
  g_assert_null (git->read ("sftp://host/home", NULL, git->user_data));
}

/* What a plugin adds to Tools (API 8) is there, found by its name, and in
 * no other menu. */
static void
test_tools_menu (void)
{
  const GPtrArray *tools = mc_plugins_get_tool_actions ();
  const McAction  *action = mc_plugins_find_action ("disk-usage.here");
  guint            i;

  g_assert_true (has_plugin ("disk-usage"));
  g_assert_cmpuint (tools->len, ==, 1);
  g_assert_true (tools->pdata[0] == action);
  g_assert_cmpstr (action->label, ==, "_Disk Usage of This Folder…");
  for (i = 0; i < mc_plugins_get_actions ()->len; i++)
    g_assert_true (mc_plugins_get_actions ()->pdata[i] != action);
  for (i = 0; i < mc_plugins_get_menu_actions ()->len; i++)
    g_assert_true (mc_plugins_get_menu_actions ()->pdata[i] != action);
  /* the one for the folder under the cursor is in the context menu */
  action = mc_plugins_find_action ("disk-usage.folder");
  g_assert_nonnull (action);
  g_assert_cmpstr (action->label, ==, "Disk Usage…");
}

static void
test_ssh_menu (void)
{
  const GPtrArray *menu = mc_plugins_get_menu_actions ();
  const McAction *action = mc_plugins_find_action ("ssh-places.connect");

  if (!has_plugin ("ssh-places"))
    {
      g_test_skip ("no ssh-places plugin here (Unix only)");
      g_assert_cmpuint (menu->len, ==, 0);
      return;
    }
  g_assert_cmpuint (menu->len, ==, 1);
  g_assert_true (menu->pdata[0] == action);
  g_assert_cmpstr (action->label, ==, "SSH Places…");
  for (guint i = 0; i < mc_plugins_get_actions ()->len; i++)
    g_assert_true (mc_plugins_get_actions ()->pdata[i] != action);
}

/* The whole way, as when the cursor rests on a file: real files in a real
 * folder, listed by the program, each given to the previewer chosen for
 * it. The tests above ask a previewer with a type written by hand, and
 * passed on Windows while nothing was ever previewed there: GIO calls a
 * PDF ".pdf" on that system, and no previewer knew that name. */
static void
write_file (const gchar *dir, const gchar *name, const gchar *bytes,
            gssize length)
{
  gchar *path = g_build_filename (dir, name, NULL);

  g_assert_true (g_file_set_contents (path, bytes, length, NULL));
  g_free (path);
}

static const gchar *
chosen_for (const GPtrArray *listed, const gchar *name)
{
  const McPreviewer *chosen;
  guint              i;

  for (i = 0; i < listed->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (listed, i);

      if (g_str_equal (entry->name, name))
        {
          chosen = mc_preview_choose (entry);
          return chosen != NULL ? chosen->id : "(none)";
        }
    }
  return "(not listed)";
}

static void
test_chosen_for_listed_files (void)
{
  GError    *error = NULL;
  gchar     *dir = g_dir_make_tmp ("mc-chosen-XXXXXX", &error);
  gchar     *uri, *inside;
  GPtrArray *listed;

  g_assert_no_error (error);
  write_file (dir, "notes.txt", "plain words\n", -1);
  write_file (dir, "photo.png", "\x89PNG\r\n\x1a\n", 8);
  write_file (dir, "doc.pdf", "%PDF-1.4\n", -1);
  write_file (dir, "pack.zip", "PK\x03\x04", 4);
  write_file (dir, "pack.tar.gz", "\x1f\x8b\x08", 3);
  /* An ending no system knows: only the first bytes can tell. */
  write_file (dir, "readme.zzq9", "words in a file of no known kind\n", -1);
  write_file (dir, "blob.zzq9", "\x00\x01\x02\x03\x00\x00\xff\xfe", 8);
  inside = g_build_filename (dir, "folder.zip", NULL);
  g_assert_cmpint (g_mkdir (inside, 0700), ==, 0);

  uri = g_filename_to_uri (dir, NULL, &error);
  g_assert_no_error (error);
  listed = mc_vfs_for_uri (uri)->list (uri, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (listed);
  g_assert_cmpuint (listed->len, ==, 8);

  /* As the program does: the previewers of the plugins, then its own. */
  mc_preview_register_builtin ();

  g_assert_cmpstr (chosen_for (listed, "notes.txt"), ==, "builtin.text");
  g_assert_cmpstr (chosen_for (listed, "photo.png"), ==, "builtin.image");
  g_assert_cmpstr (chosen_for (listed, "readme.zzq9"), ==, "builtin.text");
  g_assert_cmpstr (chosen_for (listed, "blob.zzq9"), ==, "(none)");
  g_assert_cmpstr (chosen_for (listed, "folder.zip"), ==, "(none)");
  if (has_pdf_preview ())
    g_assert_cmpstr (chosen_for (listed, "doc.pdf"), ==, "pdf-preview.pdf");
  if (has_plugin ("archive-preview"))
    {
      g_assert_cmpstr (chosen_for (listed, "pack.zip"), ==,
                       "archive-preview.archives");
      g_assert_cmpstr (chosen_for (listed, "pack.tar.gz"), ==,
                       "archive-preview.archives");
    }

  g_ptr_array_unref (listed);
  {
    static const gchar *const names[] = {
      "notes.txt", "photo.png", "doc.pdf", "pack.zip", "pack.tar.gz",
      "readme.zzq9", "blob.zzq9",
    };
    gsize i;

    for (i = 0; i < G_N_ELEMENTS (names); i++)
      {
        gchar *path = g_build_filename (dir, names[i], NULL);

        g_assert_cmpint (g_remove (path), ==, 0);
        g_free (path);
      }
  }
  g_assert_cmpint (g_rmdir (inside), ==, 0);
  g_assert_cmpint (g_rmdir (dir), ==, 0);
  g_free (inside);
  g_free (uri);
  g_free (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();

  g_assert_nonnull (g_getenv ("MC_TEST_EXAMPLE_DIR"));
  g_assert_nonnull (g_getenv ("MC_TEST_BROKEN_DIR"));

  /* In this order: each test starts from what the one before left. */
  g_test_add_func ("/plugin/nothing-loaded", test_nothing_loaded);
  g_test_add_func ("/plugin/broken-plugins-are-refused",
                   test_broken_plugins_are_refused);
  g_test_add_func ("/plugin/example-plugin", test_example_plugin);
  g_test_add_func ("/plugin/load-dir", test_load_dir);
  g_test_add_func ("/plugin/pdf-preview", test_pdf_preview);
  g_test_add_func ("/plugin/archive-preview", test_archive_preview);
  g_test_add_func ("/plugin/thumbnail-preview", test_thumbnail_preview);
  g_test_add_func ("/plugin/compress-offered", test_compress_offered);

  g_test_add_func ("/plugin/ssh-menu", test_ssh_menu);
  g_test_add_func ("/plugin/tools-menu", test_tools_menu);
  g_test_add_func ("/plugin/legacy-v3", test_legacy_plugin);
  g_test_add_func ("/plugin/decorators", test_decorators);
  g_test_add_func ("/plugin/chosen-for-listed-files",
                   test_chosen_for_listed_files);

  return g_test_run ();
}
