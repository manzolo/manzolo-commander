/* test-multirename.c - the names the rules make, what stops them, and the
 * renaming on disk, round trips and failures included. */
#include <glib/gstdio.h>
#include <string.h>
#ifdef G_OS_UNIX
#include <unistd.h>
#endif

#include "multirename.h"
#include "operations.h"

static McRenameRules
rules_new (const gchar *name, const gchar *extension)
{
  McRenameRules rules = { name, extension, NULL, NULL, FALSE, FALSE,
                          MC_CASE_KEEP, 1, 1, 2 };

  return rules;
}

/* "a.txt b/" -> entries; a name ending in "/" is a folder. */
static GPtrArray *
entries_new (const gchar *names)
{
  GPtrArray *entries = g_ptr_array_new_with_free_func (
      (GDestroyNotify) mc_entry_free);
  gchar    **list = g_strsplit (names, " ", -1);
  GDateTime *when = g_date_time_new_local (2026, 12, 3, 8, 5, 9);
  guint      i;

  for (i = 0; list[i] != NULL && *list[i] != '\0'; i++)
    {
      McEntry *entry = g_new0 (McEntry, 1);

      entry->is_dir = g_str_has_suffix (list[i], "/");
      if (entry->is_dir)
        list[i][strlen (list[i]) - 1] = '\0';
      entry->name = g_strdup (list[i]);
      entry->mtime = g_date_time_to_unix (when);
      g_ptr_array_add (entries, entry);
    }
  g_date_time_unref (when);
  g_strfreev (list);
  return entries;
}

/* What `names` become, "a b c"; one with a problem has a "!" before it.
 * `others` are the rest of the folder. */
static gchar *
plan (const gchar *names, const gchar *others, const McRenameRules *rules)
{
  GPtrArray *entries = entries_new (names);
  gchar     *all = g_strconcat (names, " ", others, NULL);
  GPtrArray *folder = entries_new (g_strstrip (all));
  GError    *error = NULL;
  GPtrArray *steps = mc_rename_plan (entries, folder, rules, &error);
  GString   *text = g_string_new (NULL);
  guint      i;

  g_assert_no_error (error);
  for (i = 0; i < steps->len; i++)
    {
      const McRenameStep *step = g_ptr_array_index (steps, i);

      g_string_append_printf (text, "%s%s%s", i > 0 ? " " : "",
                              step->problem != NULL ? "!" : "", step->to);
    }
  g_ptr_array_unref (steps);
  g_ptr_array_unref (entries);
  g_ptr_array_unref (folder);
  g_free (all);
  return g_string_free (text, FALSE);
}

#define PLAN(expected, names, others, rules) \
  G_STMT_START { \
    gchar *plan_ = plan (names, others, rules); \
    g_assert_cmpstr (plan_, ==, expected); \
    g_free (plan_); \
  } G_STMT_END

static void
test_masks (void)
{
  McRenameRules r = rules_new ("[N]", "[E]");

  PLAN ("a.txt b.tar.gz .hidden dir.d noext", "a.txt b.tar.gz .hidden dir.d/ noext",
        "", &r);
  r = rules_new ("trip-[C]", "[E]");
  PLAN ("trip-01.jpg trip-02.png trip-03", "a.jpg b.png c/", "", &r);
  r.start = 9;
  r.step = 5;
  r.digits = 3;
  PLAN ("trip-009.jpg trip-014.jpg", "a.jpg b.jpg", "", &r);
  r.start = 1;
  r.step = -2;
  r.digits = 2;
  PLAN ("trip-01 trip--01", "a b", "", &r);
  r = rules_new ("[D]_[T]_[N]", "bak");
  PLAN ("2026-12-03_08-05-09_a.bak", "a.txt", "", &r);
  /* some of the letters, accents counted as one */
  r = rules_new ("[N2-3]", "[E]");
  PLAN ("èb.txt", "aèbc.txt", "", &r);
  r = rules_new ("[N3-]x[N1]", "");
  PLAN ("cdxa", "abcd.txt", "", &r);
  r = rules_new ("[N9-]", "[E]");
  PLAN ("!.txt", "ab.txt", ".txt", &r);
  /* anything else in brackets is only text */
  r = rules_new ("[N0][Nx][Z][N", "[E]");
  PLAN ("[N0][Nx][Z][N.txt", "a.txt", "", &r);
}

static void
test_replace (void)
{
  McRenameRules r = rules_new ("[N]", "[E]");

  r.find = "IMG_";
  r.replace = "sea ";
  PLAN ("sea 1.jpg", "img_1.jpg", "", &r);
  r.match_case = TRUE;
  PLAN ("img_1.jpg", "img_1.jpg", "", &r);
  r.match_case = FALSE;
  /* as it is written, not a pattern, on either side */
  r.find = ".";
  r.replace = "\\1";
#ifdef G_OS_WIN32
  PLAN ("!a\\1b\\1c", "a.b.c", "", &r);           /* not a name there */
#else
  PLAN ("a\\1b\\1c", "a.b.c", "", &r);
#endif
  r.regex = TRUE;
  r.find = "(\\w+)-(\\w+)";
  r.replace = "\\2-\\1";
  PLAN ("two-one.txt", "one-two.txt", "", &r);
  r = rules_new ("[N]", "[E]");
  r.letters = MC_CASE_UPPER;
  PLAN ("PERCHÉ.TXT", "perché.txt", "", &r);
  r.letters = MC_CASE_LOWER;
  PLAN ("perché.txt", "PERCHÉ.TXT", "", &r);
}

static void
test_wrong_rules (void)
{
  McRenameRules r = rules_new ("[N]", "[E]");
  GPtrArray    *entries = entries_new ("a");
  GError       *error = NULL;

  r.regex = TRUE;
  r.find = "(";
  g_assert_null (mc_rename_plan (entries, entries, &r, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  r.find = "a";
  r.replace = "\\";
  g_assert_null (mc_rename_plan (entries, entries, &r, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_ptr_array_unref (entries);
}

static void
test_problems (void)
{
  McRenameRules r = rules_new ("same", "[E]");

  PLAN ("!same.txt !same.txt same.pdf", "a.txt b.txt c.pdf", "", &r);
  PLAN ("!same.txt", "a.txt", "same.txt", &r);
  /* the one that has the name goes away with the others: b takes it */
  r = rules_new ("[C]", "");
  r.digits = 1;
  r.start = 2;
  PLAN ("2 3", "1 2", "", &r);
  /* one that keeps its name is in the way as well */
  r = rules_new ("[N]", "[E]");
  r.find = "b";
  r.replace = "a";
  PLAN ("!a !a", "a b", "", &r);
  r = rules_new ("x/y", "");
  PLAN ("!x/y", "a", "", &r);
  r = rules_new ("", "");
  PLAN ("!", "a", "", &r);
  r = rules_new ("..", "");
  PLAN ("!..", "a", "", &r);
}

/* ---- on disk ------------------------------------------------------------------- */

typedef struct {
  gchar *path;
  gchar *uri;
} Folder;

/* A folder where each file has its own name written in it. */
static Folder
folder_new (const gchar *names)
{
  Folder  folder = { g_dir_make_tmp ("manzolo-commander-XXXXXX", NULL) };
  gchar **list = g_strsplit (names, " ", -1);
  guint   i;

  for (i = 0; list[i] != NULL; i++)
    {
      gchar *file = g_build_filename (folder.path, list[i], NULL);

      g_assert_true (g_file_set_contents (file, list[i], -1, NULL));
      g_free (file);
    }
  g_strfreev (list);
  folder.uri = g_filename_to_uri (folder.path, NULL, NULL);
  return folder;
}

static gint
by_name (gconstpointer a, gconstpointer b)
{
  return strcmp (*(gchar *const *) a, *(gchar *const *) b);
}

/* "name=content ..." of all that is there, hidden files too. */
static gchar *
contents (const Folder *folder)
{
  GDir        *dir = g_dir_open (folder->path, 0, NULL);
  GPtrArray   *all = g_ptr_array_new_with_free_func (g_free);
  const gchar *name;
  gchar       *text;

  while ((name = g_dir_read_name (dir)) != NULL)
    {
      gchar *file = g_build_filename (folder->path, name, NULL);
      gchar *content = NULL;

      g_assert_true (g_file_get_contents (file, &content, NULL, NULL));
      g_ptr_array_add (all, g_strconcat (name, "=", content, NULL));
      g_free (content);
      g_free (file);
    }
  g_dir_close (dir);
  g_ptr_array_sort (all, by_name);
  g_ptr_array_add (all, NULL);
  text = g_strjoinv (" ", (gchar **) all->pdata);
  g_ptr_array_unref (all);
  return text;
}

static void
folder_free (Folder *folder)
{
  GDir        *dir = g_dir_open (folder->path, 0, NULL);
  const gchar *name;

  while ((name = g_dir_read_name (dir)) != NULL)
    {
      gchar *file = g_build_filename (folder->path, name, NULL);

      g_unlink (file);
      g_free (file);
    }
  g_dir_close (dir);
  g_rmdir (folder->path);
  g_free (folder->path);
  g_free (folder->uri);
}

#define HAS(folder, expected) \
  G_STMT_START { \
    gchar *has_ = contents (folder); \
    g_assert_cmpstr (has_, ==, expected); \
    g_free (has_); \
  } G_STMT_END

/* "a>b b>a" as steps, whatever the plan would say of them. */
static GPtrArray *
steps_of (const gchar *text)
{
  McRenameRules r = rules_new ("[N]", "[E]");
  gchar       **pairs = g_strsplit (text, " ", -1);
  GString      *names = g_string_new (NULL);
  GPtrArray    *entries, *steps;
  guint         i;

  for (i = 0; pairs[i] != NULL; i++)
    g_string_append_printf (names, "%s%.*s", i > 0 ? " " : "",
                            (int) (strchr (pairs[i], '>') - pairs[i]),
                            pairs[i]);
  entries = entries_new (names->str);
  steps = mc_rename_plan (entries, entries, &r, NULL);
  for (i = 0; i < steps->len; i++)
    {
      McRenameStep *step = g_ptr_array_index (steps, i);

      g_free (step->to);
      step->to = g_strdup (strchr (pairs[i], '>') + 1);
    }
  g_ptr_array_unref (entries);
  g_string_free (names, TRUE);
  g_strfreev (pairs);
  return steps;
}

static void
test_apply (void)
{
  Folder     folder = folder_new ("a b c d");
  GPtrArray *steps = steps_of ("a>b b>c c>a d>e");
  GPtrArray *back;
  GError    *error = NULL;
  guint      changes, problems;

  g_assert_true (mc_rename_apply (folder.uri, steps, &error));
  g_assert_no_error (error);
  HAS (&folder, "a=c b=a c=b e=d");
  back = mc_rename_reverse (steps);
  mc_rename_count (back, &changes, &problems);
  g_assert_cmpuint (changes, ==, 4);
  g_assert_cmpuint (problems, ==, 0);
  g_assert_true (mc_rename_apply (folder.uri, back, &error));
  g_assert_no_error (error);
  HAS (&folder, "a=a b=b c=c d=d");
  g_ptr_array_unref (back);
  g_ptr_array_unref (steps);
  folder_free (&folder);
}

/* Only the letters change: on Windows it is the same file. */
static void
test_apply_case (void)
{
  Folder     folder = folder_new ("Name");
  GPtrArray *steps = steps_of ("Name>name");

  g_assert_true (mc_rename_apply (folder.uri, steps, NULL));
  HAS (&folder, "name=Name");
  g_ptr_array_unref (steps);
  folder_free (&folder);
}

/* A file that came after the plan is not covered: everything is as it was,
 * and nobody is left under a name of passage. */
static void
test_apply_stops (void)
{
  static const gchar *const plans[] = {
    "d>e a>b b>taken c>a",      /* fails in the middle of a round */
    "a>b b>a c>x d>taken",      /* at the last one */
    "a>taken b>c c>b d>e",      /* at the first */
    "a>b gone>a b>c",           /* one that is not there any more */
  };
  guint i;

  for (i = 0; i < G_N_ELEMENTS (plans); i++)
    {
      Folder     folder = folder_new ("a b c d taken");
      GPtrArray *steps = steps_of (plans[i]);
      GPtrArray *back;
      GError    *error = NULL;

      g_assert_false (mc_rename_apply (folder.uri, steps, &error));
      g_assert_nonnull (error);
      g_clear_error (&error);
      HAS (&folder, "a=a b=b c=c d=d taken=taken");
      back = mc_rename_reverse (steps);
      g_assert_cmpuint (back->len, ==, 0);
      g_ptr_array_unref (back);
      g_ptr_array_unref (steps);
      folder_free (&folder);
    }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();
  g_test_add_func ("/multirename/masks", test_masks);
  g_test_add_func ("/multirename/replace", test_replace);
  g_test_add_func ("/multirename/wrong-rules", test_wrong_rules);
  g_test_add_func ("/multirename/problems", test_problems);
  g_test_add_func ("/multirename/apply", test_apply);
  g_test_add_func ("/multirename/apply-case", test_apply_case);
  g_test_add_func ("/multirename/apply-stops", test_apply_stops);
  return g_test_run ();
}
