/* test-git-status.c - what git says of a folder: the text it writes, and
 * the real thing in a repository made here. */
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#include "git-status-core.h"

/* "name:M name:?" sorted, then " | " and the summary. */
static gchar *
in_short (McDecoration *d)
{
  GString *text = g_string_new (NULL);
  GList   *names, *l;

  if (d == NULL)
    {
      g_string_free (text, TRUE);
      return g_strdup ("nothing");
    }
  names = g_list_sort (g_hash_table_get_keys (d->marks), (GCompareFunc) strcmp);
  for (l = names; l != NULL; l = l->next)
    {
      const McMark *mark = g_hash_table_lookup (d->marks, l->data);

      g_string_append_printf (text, "%s:%s%s ", (gchar *) l->data, mark->text,
                              mark->kind == MC_MARK_READY ? "+" : "");
    }
  g_string_append_printf (text, "| %s", d->summary);
  g_list_free (names);
  git_decoration_free (d);
  return g_string_free (text, FALSE);
}

#define SAYS(expected, decoration) \
  G_STMT_START { \
    gchar *says_ = in_short (decoration); \
    g_assert_cmpstr (says_, ==, expected); \
    g_free (says_); \
  } G_STMT_END

#define CHANGED(xy) "1 " xy " N... 100644 100644 100644 a a "

static const gchar sample[] =
    "# branch.oid 1234567890abcdef\0"
    "# branch.head main\0"
    "# branch.upstream origin/main\0"
    "# branch.ab +2 -1\0"
    CHANGED (".M") "changed here.txt\0"
    CHANGED ("M.") "src/ready.c\0"
    CHANGED ("MM") "src/both.c\0"
    CHANGED (".D") "src/deep/gone.c\0"
    "2 R. N... 100644 100644 100644 a a R100 new name\0? old name\0"
    "u UU N... 100644 100644 100644 100644 a a a src/deep/fight.c\0"
    "? src/untracked\0"
    "? build/\0";

static void
test_parse (void)
{
  gsize n = sizeof sample - 1;

  SAYS ("build:? changed here.txt:M new name:R+ src:! "
        "| main ↑2 ↓1 · 1 in conflict · 3 changed · 2 ready · 2 new",
        git_parse_status (sample, n, ""));
  SAYS ("both.c:M deep:! ready.c:M+ untracked:? "
        "| main ↑2 ↓1 · 1 in conflict · 3 changed · 2 ready · 2 new",
        git_parse_status (sample, n, "src/"));
  SAYS ("fight.c:! gone.c:D "
        "| main ↑2 ↓1 · 1 in conflict · 3 changed · 2 ready · 2 new",
        git_parse_status (sample, n, "src/deep/"));
}

/* Output that stops anywhere is read as far as it goes. */
static void
test_parse_cut (void)
{
  gsize n;

  for (n = 0; n < sizeof sample; n++)
    {
      gchar *exact = g_malloc (n + 1);

      memcpy (exact, sample, n);
      exact[n] = 'x';           /* no kind zero after it */
      git_decoration_free (git_parse_status (exact, n, "src/"));
      g_free (exact);
    }
  SAYS ("| ?", git_parse_status ("1\0" "2 x\0" "u\0" "?\0" "1 M", 13, ""));
}

/* ---- a real one ------------------------------------------------------------------- */

static gchar *root;

static void
git (const gchar *command)
{
  gchar  *line = g_strdup_printf (
      "git -C \"%s\" -c user.name=x -c user.email=x@example.org "
      "-c init.defaultBranch=main %s", root, command);
  gchar  *out = NULL, *err = NULL;
  gint    status;
  GError *error = NULL;

  g_assert_true (g_spawn_command_line_sync (line, &out, &err, &status, &error));
  if (status != 0)
    g_error ("%s: %s%s", line, out, err);
  g_free (out);
  g_free (err);
  g_free (line);
}

static void
write_file (const gchar *relative, const gchar *content)
{
  gchar *path = g_build_filename (root, relative, NULL);
  gchar *dir = g_path_get_dirname (path);

  g_mkdir_with_parents (dir, 0755);
  g_assert_true (g_file_set_contents (path, content, -1, NULL));
  g_free (dir);
  g_free (path);
}

static McDecoration *
status_of (const gchar *relative)
{
  gchar        *path = g_build_filename (root, relative, NULL);
  McDecoration *d = git_read_status (path, NULL);

  g_free (path);
  return d;
}

static gboolean
have_git (void)
{
  gchar *program = g_find_program_in_path ("git");

  if (program == NULL)
    {
      g_test_skip ("git is not installed");
      return FALSE;
    }
  g_free (program);
  return TRUE;
}

static void
remove_root (void)
{
  gchar *command = g_strdup_printf ("rm -rf -- \"%s\"", root);

  g_assert_true (g_str_has_prefix (root, g_get_tmp_dir ()));
  g_spawn_command_line_sync (command, NULL, NULL, NULL, NULL);
  g_free (command);
  g_clear_pointer (&root, g_free);
}

static void
test_repository (void)
{
  if (!have_git ())
    return;
  root = g_dir_make_tmp ("manzolo-commander-git-XXXXXX", NULL);
  write_file ("a.txt", "a");
  SAYS ("nothing", status_of (""));
  git ("init -q");
  write_file ("src/one two.c", "a");
  write_file ("src/deep/x.c", "a");
  git ("add .");
  git ("commit -q -m first");
  SAYS ("| main", status_of (""));
  write_file ("src/deep/x.c", "changed");
  write_file ("src/one two.c", "changed too");
  git ("add \"src/one two.c\"");
  write_file ("perché/new", "a");
  write_file ("perché/in/new", "a");
  SAYS ("perché:? src:M | main · 1 changed · 1 ready · 1 new", status_of (""));
  SAYS ("deep:M one two.c:M+ | main · 1 changed · 1 ready · 1 new",
        status_of ("src"));
  SAYS ("x.c:M | main · 1 changed · 1 ready · 1 new", status_of ("src/deep"));
  SAYS ("in:? new:? | main · 1 changed · 1 ready · 1 new",
        status_of ("perché"));
  SAYS ("new:? | main · 1 changed · 1 ready · 1 new", status_of ("perché/in"));
  SAYS ("nothing", status_of (".git"));

  /* Through a link the names are still those. */
  {
    gchar *link = g_strconcat (root, "-link", NULL);

    g_assert_cmpint (symlink (root, link), ==, 0);
    SAYS ("deep:M one two.c:M+ | main · 1 changed · 1 ready · 1 new",
          git_read_status (g_build_filename (link, "src", NULL), NULL));
    g_unlink (link);
    g_free (link);
  }
  remove_root ();
}

/* Programs named by the repository are not run by looking at it. */
static void
test_nothing_is_run (void)
{
  gchar *trap, *command;

  if (!have_git ())
    return;
  root = g_dir_make_tmp ("manzolo-commander-git-XXXXXX", NULL);
  trap = g_build_filename (root, "trap", NULL);
  git ("init -q");
  write_file ("a.txt", "a");
  git ("add .");
  git ("commit -q -m first");
  write_file (".gitattributes", "*.txt filter=evil");
  write_file ("a.txt", "b");
  command = g_strdup_printf ("config filter.evil.clean \"touch %s\"", trap);
  git (command);
  g_free (command);
  command = g_strdup_printf ("config core.fsmonitor \"touch %s\"", trap);
  git (command);
  g_free (command);
  SAYS ("| main · not looked into: it has filters of its own", status_of (""));
  g_assert_false (g_file_test (trap, G_FILE_TEST_EXISTS));
  git ("config --unset filter.evil.clean");
  write_file (".gitattributes", "");
  SAYS (".gitattributes:? a.txt:M | main · 1 changed · 1 new", status_of (""));
  g_assert_false (g_file_test (trap, G_FILE_TEST_EXISTS));
  g_free (trap);
  remove_root ();
}

/* Nor by what is missing from it: git would fetch it, with the program that
 * the repository names. */
static void
test_nothing_is_fetched (void)
{
  gchar *trap, *command, *id = NULL, *object;

  if (!have_git ())
    return;
  root = g_dir_make_tmp ("manzolo-commander-git-XXXXXX", NULL);
  trap = g_build_filename (root, "trap", NULL);
  git ("init -q");
  write_file ("old", "one\ntwo\nthree\nfour\nfive\nsix\nseven\n");
  git ("add .");
  git ("commit -q -m first");
  command = g_strdup_printf ("git -C \"%s\" rev-parse HEAD:old", root);
  g_assert_true (g_spawn_command_line_sync (command, &id, NULL, NULL, NULL));
  g_free (command);
  g_assert_cmpuint (strlen (g_strstrip (id)), >=, 40);
  /* renamed and changed: to say so git reads the one of before */
  git ("rm -q --cached old");
  write_file ("new", "one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\n");
  git ("add new");
  git ("config core.repositoryformatversion 1");
  git ("config extensions.partialClone o");
  git ("config remote.o.url ssh://nowhere/x");
  git ("config remote.o.promisor true");
  git ("config remote.o.partialclonefilter blob:none");
  command = g_strdup_printf ("config core.sshCommand \"touch %s;\"", trap);
  git (command);
  g_free (command);
  object = g_strdup_printf ("%s/.git/objects/%.2s/%s", root, id, id + 2);
  g_assert_cmpint (g_unlink (object), ==, 0);
  g_free (status_of (""));
  g_assert_false (g_file_test (trap, G_FILE_TEST_EXISTS));
  g_free (object);
  g_free (id);
  g_free (trap);
  remove_root ();
}

static void
test_stopped (void)
{
  GCancellable *cancellable = g_cancellable_new ();

  if (!have_git ())
    return;
  root = g_dir_make_tmp ("manzolo-commander-git-XXXXXX", NULL);
  git ("init -q");
  g_cancellable_cancel (cancellable);
  SAYS ("nothing", git_read_status (root, cancellable));
  g_object_unref (cancellable);
  remove_root ();
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_setenv ("GIT_CONFIG_GLOBAL", "/dev/null", TRUE);
  g_setenv ("GIT_CONFIG_NOSYSTEM", "1", TRUE);
  g_test_add_func ("/git-status/parse", test_parse);
  g_test_add_func ("/git-status/parse-cut", test_parse_cut);
  g_test_add_func ("/git-status/repository", test_repository);
  g_test_add_func ("/git-status/nothing-is-run", test_nothing_is_run);
  g_test_add_func ("/git-status/nothing-is-fetched", test_nothing_is_fetched);
  g_test_add_func ("/git-status/stopped", test_stopped);
  return g_test_run ();
}
