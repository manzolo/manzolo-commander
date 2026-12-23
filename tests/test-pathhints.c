/* test-pathhints.c - the recent folders, in a known order, saved and read
 * back; what a half-typed path means among known folders. */
#include <gio/gio.h>
#include <glib/gstdio.h>

#include "pathhints.h"

static gchar *root;

static void
assert_recent (const gchar *expected)
{
  const GPtrArray *list = mc_recent_list ();
  GString         *all = g_string_new (NULL);
  guint            i;

  for (i = 0; i < list->len; i++)
    g_string_append_printf (all, "%s%s", i > 0 ? " " : "",
                            (const gchar *) g_ptr_array_index (list, i));
  g_assert_cmpstr (all->str, ==, expected);
  g_string_free (all, TRUE);
}

static void
test_recent (void)
{
  gchar   *path = mc_recent_path ();
  GStatBuf info;
  guint    i;

  assert_recent ("");
  mc_recent_add ("file:///a");
  mc_recent_add ("file:///b");
  mc_recent_add ("sftp://me@nas/c");
  mc_recent_add ("file:///a");                  /* seen again: first, once */
  mc_recent_add ("file:///a");
  mc_recent_add ("sftp://me:secret@nas/c");     /* never kept */
  mc_recent_add ("trash:///");
  mc_recent_add ("sftp://nas:22/d@e");          /* a port, not a password */
  assert_recent ("sftp://nas:22/d@e file:///a sftp://me@nas/c file:///b");

  mc_recent_flush ();
  g_assert_cmpint (g_stat (path, &info), ==, 0);
#ifdef G_OS_UNIX
  g_assert_cmpint (info.st_mode & 0777, ==, 0600);
#endif
  mc_recent_reload ();
  assert_recent ("sftp://nas:22/d@e file:///a sftp://me@nas/c file:///b");

  for (i = 0; i < MC_RECENT_MAX + 5; i++)
    {
      gchar *uri = g_strdup_printf ("file:///many/%u", i);

      mc_recent_add (uri);
      g_free (uri);
    }
  g_assert_cmpuint (mc_recent_list ()->len, ==, MC_RECENT_MAX);
  g_assert_cmpstr (g_ptr_array_index (mc_recent_list (), 0), ==,
                   "file:///many/44");

  mc_recent_flush ();
  mc_recent_clear ();
  assert_recent ("");
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  mc_recent_reload ();
  assert_recent ("");
  g_free (path);
}

static void
assert_split (const gchar *text, const gchar *folder, const gchar *beginning)
{
  gchar *a = NULL, *b = NULL;

  g_assert_true (mc_hint_split (text, &a, &b));
  g_assert_cmpstr (a, ==, folder);
  g_assert_cmpstr (b, ==, beginning);
  g_free (a);
  g_free (b);
}

static void
test_split (void)
{
  gchar *a, *b, *home = g_strconcat (g_get_home_dir (), "/", NULL);

  assert_split ("/", "/", "");
  assert_split ("/ho", "/", "ho");
  assert_split ("/home/me/Do", "/home/me/", "Do");
  assert_split ("/home/me/", "/home/me/", "");
  assert_split ("~/Do", home, "Do");
  g_assert_false (mc_hint_split ("moricci", &a, &b));
  g_assert_false (mc_hint_split ("", &a, &b));
  g_assert_false (mc_hint_split ("sftp://nas/x", &a, &b));
  g_free (home);
}

static void
assert_match (GPtrArray *names, const gchar *beginning, gboolean hidden,
              const gchar *expected, const gchar *common)
{
  GPtrArray *found = mc_hint_match (names, beginning, hidden);
  gchar     *all, *shared = mc_hint_common (found);

  g_ptr_array_add (found, NULL);
  all = g_strjoinv (" ", (gchar **) found->pdata);
  g_assert_cmpstr (all, ==, expected);
  g_assert_cmpstr (shared, ==, common);
  g_free (all);
  g_free (shared);
  g_ptr_array_unref (found);
}

static void
test_folders (void)
{
  static const gchar *const folders[] = { "Scrivania", "Scaricati", "Musica",
                                          ".cache", "perché", "perciò" };
  GPtrArray *names;
  gchar     *path;
  gsize      i;

  for (i = 0; i < G_N_ELEMENTS (folders); i++)
    {
      path = g_build_filename (root, folders[i], NULL);
      g_assert_cmpint (g_mkdir (path, 0700), ==, 0);
      g_free (path);
    }
  path = g_build_filename (root, "Scontrino.txt", NULL);    /* a file */
  g_assert_true (g_file_set_contents (path, "x", -1, NULL));
  g_free (path);

  names = mc_hint_folders (root);
  g_assert_cmpuint (names->len, ==, 7);         /* and .config */
  assert_match (names, "Sc", FALSE, "Scaricati Scrivania", "Sc");
  assert_match (names, "sca", FALSE, "Scaricati", "Scaricati");
  assert_match (names, "per", FALSE, "perché perciò", "perc");
  assert_match (names, ".ca", FALSE, ".cache", ".cache");
  assert_match (names, "zz", FALSE, "", NULL);
  g_ptr_array_unref (names);

  path = g_build_filename (root, "nowhere", NULL);
  names = mc_hint_folders (path);
  g_assert_cmpuint (names->len, ==, 0);
  g_ptr_array_unref (names);
  g_free (path);

  g_assert_true (mc_hint_contains ("/lavori/Moricci", "moric"));
  g_assert_false (mc_hint_contains ("/lavori/Moricci", "poggi"));
}

static void
test_hidden (void)
{
  GPtrArray *names = g_ptr_array_new ();

  g_ptr_array_add (names, ".git");
  g_ptr_array_add (names, "src");
  assert_match (names, "", FALSE, "src", "src");
  assert_match (names, "", TRUE, ".git src", "");
  assert_match (names, ".", FALSE, ".git", ".git");
  g_ptr_array_unref (names);
}

int
main (int argc, char **argv)
{
  gchar *config;

  root = g_dir_make_tmp ("manzolo-commander-hints-XXXXXX", NULL);
  config = g_build_filename (root, ".config", NULL);
  g_setenv ("HOME", root, TRUE);
  g_setenv ("XDG_CONFIG_HOME", config, TRUE);
  g_free (config);

  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/pathhints/recent", test_recent);
  g_test_add_func ("/pathhints/split", test_split);
  g_test_add_func ("/pathhints/folders", test_folders);
  g_test_add_func ("/pathhints/hidden", test_hidden);
  return g_test_run ();
}
