/* git-status-core.c - what git says of a folder. See git-status-core.h. */
#include "git-status-core.h"

#include <stdlib.h>
#include <string.h>

#include "../plugin-i18n.h"

/* ---- where the repository is ------------------------------------------------- */

gchar *
git_find_root (const gchar *path)
{
  /* git answers with the real names: through a link ours would not match. */
  char  *real = realpath (path, NULL);
  gchar *at = g_strdup (real);

  free (real);
  while (at != NULL)
    {
      gchar *git = g_build_filename (at, ".git", NULL);
      gchar *up;

      if (g_file_test (git, G_FILE_TEST_EXISTS))
        {
          g_free (git);
          return at;
        }
      g_free (git);
      up = g_path_get_dirname (at);
      if (g_str_equal (up, at))
        g_clear_pointer (&up, g_free);
      g_free (at);
      at = up;
    }
  return NULL;
}

/* ---- the signs ------------------------------------------------------------------ */

typedef struct {
  McDecoration *result;
  const gchar  *prefix;
  gchar        *branch;
  gint          ahead, behind;
  guint         changed, ready, fresh, conflicts;
} Status;

static McMark *
mark_new (McMarkKind kind, gchar letter)
{
  McMark *mark = g_new0 (McMark, 1);

  mark->kind = kind;
  mark->text[0] = letter;
  return mark;
}

/* The more serious wins where a folder holds many. */
static void
put_mark (Status *s, const gchar *path, McMarkKind kind, gchar letter)
{
  gsize        n = strlen (s->prefix);
  const gchar *slash;
  gchar       *name;
  McMark      *there;

  if (strncmp (path, s->prefix, n) != 0 || path[n] == '\0')
    return;
  slash = strchr (path + n, '/');
  name = slash != NULL ? g_strndup (path + n, slash - path - n)
                       : g_strdup (path + n);
  there = g_hash_table_lookup (s->result->marks, name);
  if (there != NULL && there->kind >= kind)
    g_free (name);
  else
    g_hash_table_insert (s->result->marks, name, mark_new (kind, letter));
}

/* "XY": X what is ready to be committed, Y what is not yet. */
static void
put_change (Status *s, const gchar *xy, const gchar *path)
{
  gboolean unstaged = xy[1] != '.';
  gchar    letter = unstaged ? xy[1] : xy[0];

  if (unstaged)
    s->changed++;
  else
    s->ready++;
  put_mark (s, path, unstaged ? MC_MARK_CHANGED : MC_MARK_READY, letter);
}

/* After `n` fields: the path is the last one, spaces and all. */
static const gchar *
after_fields (const gchar *record, guint n)
{
  while (n-- > 0 && record != NULL)
    {
      record = strchr (record, ' ');
      if (record != NULL)
        record++;
    }
  return record;
}

static gchar *
describe (const Status *s)
{
  GString *text = g_string_new (s->branch != NULL ? s->branch : "?");

  if (s->ahead > 0)
    g_string_append_printf (text, " ↑%d", s->ahead);
  if (s->behind > 0)
    g_string_append_printf (text, " ↓%d", s->behind);
  if (s->conflicts > 0)
    g_string_append_printf (text, _(" · %u in conflict"), s->conflicts);
  if (s->changed > 0)
    g_string_append_printf (text, _(" · %u changed"), s->changed);
  if (s->ready > 0)
    g_string_append_printf (text, _(" · %u ready"), s->ready);
  if (s->fresh > 0)
    g_string_append_printf (text, _(" · %u new"), s->fresh);
  return g_string_free (text, FALSE);
}

static McDecoration *
decoration_new (void)
{
  McDecoration *d = g_new0 (McDecoration, 1);

  d->marks = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  return d;
}

void
git_decoration_free (McDecoration *d)
{
  if (d == NULL)
    return;
  g_hash_table_unref (d->marks);
  g_free (d->summary);
  g_free (d);
}

McDecoration *
git_parse_status (const gchar *output, gsize length, const gchar *prefix)
{
  Status       s = { decoration_new (), prefix };
  const gchar *end = output + length;
  const gchar *record = output;
  gchar       *commit = NULL;

  while (record < end)
    {
      const gchar *next = memchr (record, '\0', end - record);
      const gchar *path;

      if (next == NULL)
        break;                  /* cut short: not a whole record */
      if (g_str_has_prefix (record, "# branch.head "))
        {
          g_free (s.branch);
          s.branch = g_strdup (record + strlen ("# branch.head "));
        }
      else if (g_str_has_prefix (record, "# branch.oid "))
        {
          g_free (commit);
          commit = g_strndup (record + strlen ("# branch.oid "), 7);
        }
      else if (g_str_has_prefix (record, "# branch.ab +"))
        {
          gchar *rest;

          s.ahead = strtol (record + strlen ("# branch.ab +"), &rest, 10);
          s.behind = g_str_has_prefix (rest, " -") ? atoi (rest + 2) : 0;
        }
      else if (record[0] == '1' && (path = after_fields (record, 8)) != NULL)
        put_change (&s, record + 2, path);
      else if (record[0] == '2' && (path = after_fields (record, 9)) != NULL)
        {
          put_change (&s, record + 2, path);
          /* The name it had follows, as a record of its own. */
          next = next + 1 < end ? memchr (next + 1, '\0', end - next - 1)
                                : NULL;
          if (next == NULL)
            break;
        }
      else if (record[0] == 'u' && (path = after_fields (record, 10)) != NULL)
        {
          s.conflicts++;
          put_mark (&s, path, MC_MARK_WARNING, '!');
        }
      else if (record[0] == '?' && record[1] == ' ')
        {
          s.fresh++;
          put_mark (&s, record + 2, MC_MARK_NEW, '?');
        }
      record = next + 1;
    }
  /* No branch, but a commit looked at: say which. */
  if (g_strcmp0 (s.branch, "(detached)") == 0 && commit != NULL)
    {
      g_free (s.branch);
      s.branch = g_strdup_printf (_("at %s"), commit);
    }
  s.result->summary = describe (&s);
  g_free (s.branch);
  g_free (commit);
  return s.result;
}

/* ---- git --------------------------------------------------------------------------- */

/* Its output, or NULL if it failed or was stopped. */
static gchar *
run_git (const gchar *root, const gchar *const *arguments, gsize *length,
         GCancellable *cancellable)
{
  static const gchar *const not_ours[] = {
    "GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR",
    "GIT_NAMESPACE", "GIT_OBJECT_DIRECTORY", "GIT_PREFIX"
  };
  GSubprocessLauncher *launcher = g_subprocess_launcher_new (
      G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
  GPtrArray           *argv = g_ptr_array_new ();
  GSubprocess         *process;
  GBytes              *out = NULL;
  gchar               *text = NULL;
  guint                i;

  for (i = 0; i < G_N_ELEMENTS (not_ours); i++)
    g_subprocess_launcher_unsetenv (launcher, not_ours[i]);
  /* What is missing is not fetched: the repository would say with which
   * program. The first is for git 2.45 and later, the second, no protocol
   * allowed, for those before. */
  g_subprocess_launcher_setenv (launcher, "GIT_NO_LAZY_FETCH", "1", TRUE);
  g_subprocess_launcher_setenv (launcher, "GIT_ALLOW_PROTOCOL", "none", TRUE);
  g_ptr_array_add (argv, "git");
  /* Only looking: no lock for the person's own git to stumble on, and no
   * program the repository names. */
  g_ptr_array_add (argv, "--no-optional-locks");
  g_ptr_array_add (argv, "-c");
  g_ptr_array_add (argv, "core.fsmonitor=false");
  g_ptr_array_add (argv, "-C");
  g_ptr_array_add (argv, (gpointer) root);
  for (i = 0; arguments[i] != NULL; i++)
    g_ptr_array_add (argv, (gpointer) arguments[i]);
  g_ptr_array_add (argv, NULL);
  process = g_subprocess_launcher_spawnv (
      launcher, (const gchar *const *) argv->pdata, NULL);
  if (process != NULL)
    {
      if (!g_subprocess_communicate (process, NULL, cancellable, &out, NULL,
                                     NULL))
        g_subprocess_force_exit (process);
      else if (g_subprocess_get_successful (process))
        {
          *length = g_bytes_get_size (out);
          text = g_malloc (*length + 1);
          if (*length > 0)
            memcpy (text, g_bytes_get_data (out, NULL), *length);
          text[*length] = '\0';
        }
      g_clear_pointer (&out, g_bytes_unref);
      g_object_unref (process);
    }
  g_ptr_array_unref (argv);
  g_object_unref (launcher);
  return text;
}

/* A repository can name programs for git to run on its files (filters): one
 * that came in an archive could run anything, only by being looked at. Those
 * of the person's own configuration (git-lfs) are theirs. TRUE also if git
 * does not say. */
static gboolean
has_filters_of_its_own (const gchar *root, GCancellable *cancellable)
{
  static const gchar *const arguments[] = {
    "config", "--show-scope", "-z", "--list", NULL
  };
  gsize        length = 0;
  gchar       *out = run_git (root, arguments, &length, cancellable);
  const gchar *at = out, *end;
  gboolean     found = out == NULL;

  /* Scope, zero, "key\nvalue", zero. */
  for (end = out + length; !found && at != NULL && at < end;)
    {
      const gchar *scope = at;
      const gchar *key = scope + strlen (scope) + 1;

      if (key >= end)
        break;
      found = !g_str_equal (scope, "system") && !g_str_equal (scope, "global") &&
              !g_str_equal (scope, "command") &&
              g_ascii_strncasecmp (key, "filter.", 7) == 0;
      at = key + strlen (key) + 1;
    }
  g_free (out);
  return found;
}

/* All that is in a folder git knows nothing of is new. */
static void
mark_all_new (McDecoration *d, const gchar *path)
{
  GDir        *dir = g_dir_open (path, 0, NULL);
  const gchar *name;

  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    if (g_hash_table_size (d->marks) < 10000)
      g_hash_table_insert (d->marks, g_strdup (name),
                           mark_new (MC_MARK_NEW, '?'));
  if (dir != NULL)
    g_dir_close (dir);
}

/* "? src/" while "src/deep/" is shown. */
static gboolean
is_inside_new (const gchar *output, gsize length, const gchar *prefix)
{
  const gchar *at;

  for (at = output; at < output + length; at += strlen (at) + 1)
    if (g_str_has_prefix (at, "? ") && g_str_has_suffix (at, "/") &&
        g_str_has_prefix (prefix, at + 2))
      return TRUE;
  return FALSE;
}

McDecoration *
git_read_status (const gchar *path, GCancellable *cancellable)
{
  /* Not inside the submodules: each has a configuration of its own. */
  static const gchar *const arguments[] = {
    "status", "--porcelain=v2", "--branch", "-z", "--untracked-files=normal",
    "--ignore-submodules=dirty", NULL
  };
  gchar        *root = git_find_root (path);
  char         *real;
  gchar        *prefix, *output;
  gsize         length = 0;
  McDecoration *result = NULL;

  if (root == NULL)
    return NULL;
  real = realpath (path, NULL);
  if (real == NULL || !g_str_has_prefix (real, root))
    {
      free (real);
      g_free (root);
      return NULL;
    }
  prefix = g_strdup (real + strlen (root));
  if (*prefix == '/')
    memmove (prefix, prefix + 1, strlen (prefix));
  if (*prefix != '\0')
    {
      gchar *with_slash = g_strconcat (prefix, "/", NULL);

      g_free (prefix);
      prefix = with_slash;
    }

  /* In ".git" itself there is nothing to say. */
  if (g_str_has_prefix (prefix, ".git/"))
    ;
  else if (has_filters_of_its_own (root, cancellable))
    {
      static const gchar *const head[] = {
        "symbolic-ref", "--short", "-q", "HEAD", NULL
      };

      output = run_git (root, head, &length, cancellable);
      if (output != NULL)
        {
          result = decoration_new ();
          result->summary = g_strdup_printf (
              _("%s · not looked into: it has filters of its own"),
              g_strstrip (output));
        }
      g_free (output);
    }
  else
    {
      output = run_git (root, arguments, &length, cancellable);
      if (output != NULL)
        {
          result = git_parse_status (output, length, prefix);
          if (is_inside_new (output, length, prefix))
            mark_all_new (result, real);
        }
      g_free (output);
    }
  g_free (prefix);
  free (real);
  g_free (root);
  return result;
}
