/* test-vfs.c - the built-in provider on a known folder, the registry of
 * providers, sorting and formatting. */
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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

static const McEntry *
find (GPtrArray *entries, const gchar *name)
{
  guint i;

  for (i = 0; i < entries->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (entries, i);

      if (g_str_equal (entry->name, name))
        return entry;
    }
  return NULL;
}

/* root/ has: a.txt (5 bytes, mode 0640), .nascosto, cartella/, a link to
 * the file and a link to the folder. */
static void
test_list (void)
{
  const McVfs   *vfs = mc_vfs_gio ();
  GError        *error = NULL;
  gchar         *uri = uri_of ("");
  gchar         *file_uri = uri_of ("a.txt");
  GPtrArray     *entries = vfs->list (uri, NULL, &error);
  const McEntry *entry;

  g_assert_no_error (error);
  g_assert_nonnull (entries);
  g_assert_cmpuint (entries->len, ==, 5);

  entry = find (entries, "a.txt");
  g_assert_nonnull (entry);
  g_assert_cmpstr (entry->uri, ==, file_uri);
  g_assert_false (entry->is_dir);
  g_assert_false (entry->is_symlink);
  g_assert_false (entry->is_hidden);
  g_assert_cmpuint (entry->size, ==, 5);
  g_assert_cmpuint (entry->mode & 0777, ==, 0640);
  g_assert_cmpint (entry->mtime, >, 0);

  entry = find (entries, ".nascosto");
  g_assert_nonnull (entry);
  g_assert_true (entry->is_hidden);

  entry = find (entries, "cartella");
  g_assert_nonnull (entry);
  g_assert_true (entry->is_dir);
  g_assert_false (entry->is_symlink);

  entry = find (entries, "link-file");
  g_assert_nonnull (entry);
  g_assert_true (entry->is_symlink);
  g_assert_false (entry->is_dir);

  /* A link to a folder can be entered, and is still known as a link. */
  entry = find (entries, "link-cartella");
  g_assert_nonnull (entry);
  g_assert_true (entry->is_symlink);
  g_assert_true (entry->is_dir);

  g_ptr_array_unref (entries);
  g_free (uri);
  g_free (file_uri);
}

static void
test_list_and_stat_errors (void)
{
  const McVfs *vfs = mc_vfs_gio ();
  GError      *error = NULL;
  gchar       *missing = uri_of ("manca");
  gchar       *file = uri_of ("a.txt");

  g_assert_null (vfs->list (missing, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);

  /* A file is not a folder. */
  g_assert_null (vfs->list (file, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY);
  g_clear_error (&error);

  g_assert_null (vfs->stat (missing, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);

  g_free (missing);
  g_free (file);
}

static void
test_parent_and_child (void)
{
  const McVfs *vfs = mc_vfs_gio ();
  gchar       *parent, *child, *shown;

  parent = vfs->get_parent ("file:///usr/share/doc");
  g_assert_cmpstr (parent, ==, "file:///usr/share");
  g_free (parent);

  g_assert_null (vfs->get_parent ("file:///"));

  child = vfs->get_child ("file:///usr", "share");
  g_assert_cmpstr (child, ==, "file:///usr/share");
  g_free (child);

  /* Names are escaped in the location and plain in the path bar. */
  child = vfs->get_child ("file:///tmp", "due parole.txt");
  g_assert_cmpstr (child, ==, "file:///tmp/due%20parole.txt");
  shown = vfs->display_name (child);
  g_assert_cmpstr (shown, ==, "/tmp/due parole.txt");
  g_free (shown);
  g_free (child);

  shown = vfs->display_name ("sftp://utente@host/home");
  g_assert_cmpstr (shown, ==, "sftp://utente@host/home");
  g_free (shown);
}

static void
test_uri_from_input (void)
{
  gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  gchar *in_home = g_strconcat (home, "/Documenti", NULL);
  gchar *uri;

  uri = mc_vfs_uri_from_input ("/usr/share");
  g_assert_cmpstr (uri, ==, "file:///usr/share");
  g_free (uri);

  uri = mc_vfs_uri_from_input ("   /usr/share/  ");
  g_assert_cmpstr (uri, ==, "file:///usr/share");
  g_free (uri);

  uri = mc_vfs_uri_from_input ("~");
  g_assert_cmpstr (uri, ==, home);
  g_free (uri);

  uri = mc_vfs_uri_from_input ("~/Documenti");
  g_assert_cmpstr (uri, ==, in_home);
  g_free (uri);

  uri = mc_vfs_uri_from_input ("sftp://utente@host/home");
  g_assert_cmpstr (uri, ==, "sftp://utente@host/home");
  g_free (uri);

  g_assert_null (mc_vfs_uri_from_input (""));
  g_assert_null (mc_vfs_uri_from_input ("   "));

  g_free (home);
  g_free (in_home);
}

/* ---- sorting ------------------------------------------------------------ */

static McEntry
entry (const gchar *name, gboolean is_dir, guint64 size, gint64 mtime)
{
  McEntry e = { (gchar *) name, NULL, is_dir, FALSE, FALSE, size, mtime, 0 };

  return e;
}

static void
test_compare (void)
{
  McEntry dir_b = entry ("b", TRUE, 0, 50);
  McEntry dir_a = entry ("a", TRUE, 0, 60);
  McEntry file9 = entry ("file9.txt", FALSE, 300, 10);
  McEntry file10 = entry ("file10.txt", FALSE, 100, 30);
  McEntry upper = entry ("Zeta", FALSE, 200, 20);

  /* By name: numbers in their order, not "file10" before "file9". */
  g_assert_cmpint (mc_entry_compare (&file9, &file10, MC_SORT_NAME, FALSE),
                   <, 0);
  g_assert_cmpint (mc_entry_compare (&file10, &file9, MC_SORT_NAME, FALSE),
                   >, 0);
  g_assert_cmpint (mc_entry_compare (&file9, &file9, MC_SORT_NAME, FALSE),
                   ==, 0);
  /* Case does not put capitals before everything else. */
  g_assert_cmpint (mc_entry_compare (&file9, &upper, MC_SORT_NAME, FALSE),
                   <, 0);
  g_assert_cmpint (mc_entry_compare (&file9, &file10, MC_SORT_NAME, TRUE),
                   >, 0);

  g_assert_cmpint (mc_entry_compare (&file10, &file9, MC_SORT_SIZE, FALSE),
                   <, 0);
  g_assert_cmpint (mc_entry_compare (&file10, &file9, MC_SORT_SIZE, TRUE),
                   >, 0);
  g_assert_cmpint (mc_entry_compare (&file9, &file10, MC_SORT_DATE, FALSE),
                   <, 0);

  /* Folders first, whatever the column and the direction. */
  g_assert_cmpint (mc_entry_compare (&dir_b, &file9, MC_SORT_NAME, FALSE),
                   <, 0);
  g_assert_cmpint (mc_entry_compare (&dir_b, &file9, MC_SORT_NAME, TRUE),
                   <, 0);
  g_assert_cmpint (mc_entry_compare (&file10, &dir_b, MC_SORT_SIZE, TRUE),
                   >, 0);
  /* Folders have no size to speak of: among them the name decides. */
  g_assert_cmpint (mc_entry_compare (&dir_a, &dir_b, MC_SORT_SIZE, FALSE),
                   <, 0);

  /* By extension: none before "PDF" before "txt", whatever the case; the
   * name decides among files of one kind, and always among folders. */
  {
    McEntry pdf = entry ("zeta.PDF", FALSE, 1, 1);
    McEntry none = entry ("zzz", FALSE, 1, 1);
    McEntry dir_x = entry ("b.zip", TRUE, 0, 1);
    McEntry dir_y = entry ("c.aaa", TRUE, 0, 1);

    g_assert_cmpint (mc_entry_compare (&pdf, &file9, MC_SORT_EXT, FALSE), <, 0);
    g_assert_cmpint (mc_entry_compare (&pdf, &file9, MC_SORT_NAME, FALSE), >, 0);
    g_assert_cmpint (mc_entry_compare (&none, &pdf, MC_SORT_EXT, FALSE), <, 0);
    g_assert_cmpint (mc_entry_compare (&pdf, &file9, MC_SORT_EXT, TRUE), >, 0);
    g_assert_cmpint (mc_entry_compare (&file9, &file10, MC_SORT_EXT, FALSE),
                     <, 0);
    g_assert_cmpint (mc_entry_compare (&dir_x, &dir_y, MC_SORT_EXT, FALSE),
                     <, 0);
  }
}

static void
test_name_extension (void)
{
  g_assert_cmpstr (mc_name_extension ("report.pdf"), ==, "pdf");
  g_assert_cmpstr (mc_name_extension ("archive.tar.gz"), ==, "gz");
  g_assert_cmpstr (mc_name_extension ("README"), ==, "");
  /* A hidden file is not all extension, and a dot at the end is none. */
  g_assert_cmpstr (mc_name_extension (".profile"), ==, "");
  g_assert_cmpstr (mc_name_extension (".config.bak"), ==, "bak");
  g_assert_cmpstr (mc_name_extension ("odd."), ==, "");
}

static void
test_format_mode (void)
{
  McEntry e = entry ("x", FALSE, 0, 0);
  gchar  *text;

  e.mode = S_IFREG | 0644;
  text = mc_entry_format_mode (&e);
  g_assert_cmpstr (text, ==, "-rw-r--r--");
  g_free (text);

  e.mode = S_IFDIR | 0750;
  text = mc_entry_format_mode (&e);
  g_assert_cmpstr (text, ==, "drwxr-x---");
  g_free (text);

  /* Of a folder in an archive only the rights are known. */
  e.mode = 0755;
  e.is_dir = TRUE;
  text = mc_entry_format_mode (&e);
  g_assert_cmpstr (text, ==, "drwxr-xr-x");
  g_free (text);
  e.is_dir = FALSE;

  e.mode = S_IFLNK | 0777;
  e.is_symlink = TRUE;
  text = mc_entry_format_mode (&e);
  g_assert_cmpstr (text, ==, "lrwxrwxrwx");
  g_free (text);

  /* A provider that knows nothing about permissions. */
  e.mode = 0;
  text = mc_entry_format_mode (&e);
  g_assert_cmpstr (text, ==, "");
  g_free (text);
}

static void
test_entry_copy (void)
{
  McEntry  original = entry ("nome", TRUE, 42, 7);
  McEntry *copy;

  original.uri = (gchar *) "file:///nome";
  copy = mc_entry_copy (&original);
  g_assert_cmpstr (copy->name, ==, "nome");
  g_assert_cmpstr (copy->uri, ==, "file:///nome");
  g_assert_true (copy->name != original.name);
  g_assert_true (copy->is_dir);
  g_assert_cmpuint (copy->size, ==, 42);
  g_assert_cmpint (copy->mtime, ==, 7);
  g_assert_null (copy->content_type);
  mc_entry_free (copy);

  original.content_type = (gchar *) "image/png";
  copy = mc_entry_copy (&original);
  g_assert_cmpstr (copy->content_type, ==, "image/png");
  g_assert_true (copy->content_type != original.content_type);
  mc_entry_free (copy);
}

/* ---- kinds of file and icons -------------------------------------------- */

static gboolean
icon_has_name (GIcon *icon, const gchar *name)
{
  if (G_IS_EMBLEMED_ICON (icon))
    icon = g_emblemed_icon_get_icon (G_EMBLEMED_ICON (icon));
  return G_IS_THEMED_ICON (icon) &&
         g_strv_contains (g_themed_icon_get_names (G_THEMED_ICON (icon)),
                          name);
}

static void
assert_icon (McEntry *e, const gchar *name, gboolean emblem)
{
  GIcon *icon = mc_entry_get_icon (e);

  if (!icon_has_name (icon, name))
    g_error ("%s: no icon \"%s\" in %s", e->name, name,
             g_icon_to_string (icon));
  g_assert_cmpint (G_IS_EMBLEMED_ICON (icon), ==, emblem);
  g_object_unref (icon);
}

static void
test_content_types_and_icons (void)
{
  McEntry e = entry ("photo.JPG", FALSE, 1, 1);
  gchar  *type, *downloads;

  e.uri = (gchar *) "file:///tmp/photo.JPG";
  type = mc_entry_get_content_type (&e);
  g_assert_cmpstr (type, ==, "image/jpeg");      /* guessed from the name */
  g_free (type);
  assert_icon (&e, "image-jpeg", FALSE);

  /* What the provider says wins over the name. */
  e.content_type = (gchar *) "application/pdf";
  type = mc_entry_get_content_type (&e);
  g_assert_cmpstr (type, ==, "application/pdf");
  g_free (type);
  assert_icon (&e, "application-pdf", FALSE);
  e.content_type = NULL;

  e.name = (gchar *) "setup.sh";
  e.is_symlink = TRUE;
  /* application/x-shellscript, or text/x-shellscript where the list of the
   * kinds of files is newer. */
  {
    gchar *icon, *kind = g_content_type_guess ("setup.sh", NULL, 0, NULL);

    g_assert_true (g_str_has_suffix (kind, "/x-shellscript"));
    icon = g_strdelimit (g_strdup (kind), "/", '-');
    assert_icon (&e, icon, TRUE);
    g_free (icon);
    g_free (kind);
  }
  e.is_symlink = FALSE;

  /* Folders: the plain one, home, and Downloads as the user named it. */
  e.is_dir = TRUE;
  e.name = (gchar *) "src";
  e.uri = (gchar *) "file:///tmp/src";
  type = mc_entry_get_content_type (&e);
  g_assert_cmpstr (type, ==, "inode/directory");
  g_free (type);
  assert_icon (&e, "folder", FALSE);

  e.uri = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  assert_icon (&e, "user-home", FALSE);
  g_free (e.uri);

  downloads = g_build_filename (g_get_home_dir (), "Scaricati", NULL);
  e.uri = g_filename_to_uri (downloads, NULL, NULL);
  assert_icon (&e, "folder-download", FALSE);
  g_free (e.uri);
  g_free (downloads);
}

/* ---- the registry ------------------------------------------------------- */

static gboolean
zip_handles (const gchar *uri)
{
  return g_str_has_prefix (uri, "zip://");
}

static GPtrArray *
zip_list (const gchar *uri, GCancellable *c, GError **error)
{
  return g_ptr_array_new ();
}

static gchar *
zip_enter (const McEntry *e)
{
  return g_str_has_suffix (e->name, ".zip")
      ? g_strconcat ("zip://", e->uri, NULL) : NULL;
}

static const McVfs zip_vfs = {
  .id = "zip",
  .description = "Archivi di prova",
  .handles = zip_handles,
  .list = zip_list,
  .enter = zip_enter,
};

static void
test_registry (void)
{
  McEntry archive = entry ("dati.zip", FALSE, 0, 0);
  McEntry text = entry ("dati.txt", FALSE, 0, 0);
  gchar  *inside, *uri;

  archive.uri = (gchar *) "file:///tmp/dati.zip";
  text.uri = (gchar *) "file:///tmp/dati.txt";

  /* Before any plugin: the built-in provider takes everything, and a
   * plain file cannot be entered. */
  g_assert_true (mc_vfs_for_uri ("file:///tmp") == mc_vfs_gio ());
  g_assert_true (mc_vfs_for_uri ("zip://x") == mc_vfs_gio ());
  g_assert_null (mc_vfs_enter (&text));

  mc_vfs_register (&zip_vfs);

  /* A registered provider is asked before the built-in one, and only for
   * its own locations. */
  g_assert_true (mc_vfs_for_uri ("zip://x") == &zip_vfs);
  g_assert_true (mc_vfs_for_uri ("file:///tmp") == mc_vfs_gio ());
  g_assert_true (mc_vfs_for_uri ("sftp://host/") == mc_vfs_gio ());

  inside = mc_vfs_enter (&archive);
  g_assert_cmpstr (inside, ==, "zip://file:///tmp/dati.zip");
  g_free (inside);
  g_assert_null (mc_vfs_enter (&text));

  /* Its locations are not mangled when typed in the path bar. */
  uri = mc_vfs_uri_from_input ("zip://file:///tmp/dati.zip");
  g_assert_cmpstr (uri, ==, "zip://file:///tmp/dati.zip");
  g_free (uri);
}

/* Archives through GVfs: the location to browse is the archive's own,
 * escaped twice, and from its top the way out is the archive's folder. */
static void
test_gvfs_archives (void)
{
  const McVfs        *vfs = mc_vfs_gio ();
  const gchar *const *schemes =
      g_vfs_get_supported_uri_schemes (g_vfs_get_default ());
  McEntry             archive = entry ("Dati 1.TAR.GZ", FALSE, 0, 0);
  McEntry             folder = entry ("cartella.zip", TRUE, 0, 0);
  McEntry             text = entry ("zip.txt", FALSE, 0, 0);
  gchar              *inside, *parent;

  archive.uri = (gchar *) "file:///tmp/Dati%201.TAR.GZ";
  folder.uri = (gchar *) "file:///tmp/cartella.zip";
  text.uri = (gchar *) "file:///tmp/zip.txt";

  /* The way out does not depend on GVfs being there. */
  parent = vfs->get_parent (
      "archive://file%253A%252F%252F%252Ftmp%252FDati%2525201.TAR.GZ/");
  g_assert_cmpstr (parent, ==, "file:///tmp");
  g_free (parent);
  parent = vfs->get_parent (
      "archive://file%253A%252F%252F%252Ftmp%252FDati%2525201.TAR.GZ/sub");
  g_assert_cmpstr (
      parent, ==,
      "archive://file%253A%252F%252F%252Ftmp%252FDati%2525201.TAR.GZ/");
  g_free (parent);

  /* A folder or a text file is never an archive. */
  g_assert_null (vfs->enter (&folder));
  g_assert_null (vfs->enter (&text));

  inside = vfs->enter (&archive);
  if (schemes == NULL || !g_strv_contains (schemes, "archive"))
    {
      g_assert_null (inside);
      g_test_skip ("GVfs has no archive backend here");
      return;
    }
  g_assert_cmpstr (
      inside, ==,
      "archive://file%253A%252F%252F%252Ftmp%252FDati%2525201.TAR.GZ/");
  g_free (inside);
}

int
main (int argc, char **argv)
{
  gchar *path, *link;
  int    status;
  gchar *home, *config;

  /* A home of its own, with Downloads named as an Italian desktop names
   * it: set before GLib reads either. */
  home = g_dir_make_tmp ("manzolo-commander-home-XXXXXX", NULL);
  config = g_build_filename (home, ".config", NULL);
  g_mkdir (config, 0700);
  path = g_build_filename (config, "user-dirs.dirs", NULL);
  g_assert_true (g_file_set_contents (
      path, "XDG_DOWNLOAD_DIR=\"$HOME/Scaricati\"\n", -1, NULL));
  g_free (path);
  g_setenv ("HOME", home, TRUE);
  g_setenv ("XDG_CONFIG_HOME", config, TRUE);

  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();

  root = g_dir_make_tmp ("manzolo-commander-XXXXXX", NULL);
  g_assert_nonnull (root);
  path = g_build_filename (root, "a.txt", NULL);
  g_assert_true (g_file_set_contents (path, "ciao\n", -1, NULL));
  g_assert_cmpint (g_chmod (path, 0640), ==, 0);
  link = g_build_filename (root, "link-file", NULL);
  g_assert_cmpint (symlink ("a.txt", link), ==, 0);
  g_free (link);
  g_free (path);

  path = g_build_filename (root, ".nascosto", NULL);
  g_assert_true (g_file_set_contents (path, "", -1, NULL));
  g_free (path);

  path = g_build_filename (root, "cartella", NULL);
  g_assert_cmpint (g_mkdir (path, 0755), ==, 0);
  link = g_build_filename (root, "link-cartella", NULL);
  g_assert_cmpint (symlink ("cartella", link), ==, 0);
  g_free (link);
  g_free (path);

  g_test_add_func ("/vfs/list", test_list);
  g_test_add_func ("/vfs/list-and-stat-errors", test_list_and_stat_errors);
  g_test_add_func ("/vfs/parent-and-child", test_parent_and_child);
  g_test_add_func ("/vfs/uri-from-input", test_uri_from_input);
  g_test_add_func ("/vfs/compare", test_compare);
  g_test_add_func ("/vfs/name-extension", test_name_extension);
  g_test_add_func ("/vfs/format-mode", test_format_mode);
  g_test_add_func ("/vfs/entry-copy", test_entry_copy);
  g_test_add_func ("/vfs/content-types-and-icons",
                   test_content_types_and_icons);
  g_test_add_func ("/vfs/gvfs-archives", test_gvfs_archives);
  g_test_add_func ("/vfs/registry", test_registry);
  status = g_test_run ();

  {
    static const gchar *const names[] = {
      "a.txt", "link-file", ".nascosto", "link-cartella", "cartella"
    };
    gsize i;

    for (i = 0; i < G_N_ELEMENTS (names); i++)
      {
        path = g_build_filename (root, names[i], NULL);
        g_remove (path);
        g_free (path);
      }
    g_rmdir (root);
    g_free (root);
  }
  return status;
}
