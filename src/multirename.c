/* multirename.c - new names for many files at once. See multirename.h. */
#include "multirename.h"

#include <string.h>

#include "i18n.h"
#include "operations.h"

static void
step_free (gpointer data)
{
  McRenameStep *step = data;

  g_free (step->from);
  g_free (step->to);
  g_free (step->problem);
  g_free (step->left_as);
  g_free (step);
}

static GPtrArray *
steps_new (void)
{
  return g_ptr_array_new_with_free_func (step_free);
}

/* ---- one name --------------------------------------------------------------- */

/* "2-5" or "2-" or "3", letters counted from 1: those of `name`. FALSE if it
 * is not written so. */
static gboolean
append_letters (GString *to, const gchar *name, const gchar *range, gsize n)
{
  gchar  *text = g_strndup (range, n);
  gchar  *end;
  guint64 first = g_ascii_strtoull (text, &end, 10), last = first;
  glong   length = g_utf8_strlen (name, -1);
  gboolean ok = g_ascii_isdigit (*text) && first > 0;

  if (ok && *end == '-')
    {
      const gchar *second = end + 1;

      last = *second == '\0' ? G_MAXUINT32
                             : g_ascii_strtoull (second, &end, 10);
      if (*second == '\0')
        end = (gchar *) second;
      ok = *second == '\0' || g_ascii_isdigit (*second);
    }
  ok = ok && *end == '\0';
  g_free (text);
  if (!ok)
    return FALSE;
  last = MIN (last, (guint64) length);
  if (first <= last)
    {
      const gchar *from = g_utf8_offset_to_pointer (name, first - 1);
      const gchar *to_here = g_utf8_offset_to_pointer (name, last);

      g_string_append_len (to, from, to_here - from);
    }
  return TRUE;
}

static void
append_date (GString *to, gint64 mtime, const gchar *format)
{
  GDateTime *when = g_date_time_new_from_unix_local (mtime);
  gchar     *text = when != NULL ? g_date_time_format (when, format) : NULL;

  if (text != NULL)
    g_string_append (to, text);
  g_free (text);
  if (when != NULL)
    g_date_time_unref (when);
}

/* What is in brackets and is none of these stays as it is written. */
static void
expand (GString *to, const gchar *mask, const McEntry *entry,
        const gchar *stem, const gchar *extension, gint64 counter,
        guint digits)
{
  const gchar *p = mask;

  while (*p != '\0')
    {
      const gchar *close = *p == '[' ? strchr (p, ']') : NULL;
      gsize        n = close != NULL ? close - p - 1 : 0;

      if (n == 1 && p[1] == 'N')
        g_string_append (to, stem);
      else if (n == 1 && p[1] == 'E')
        g_string_append (to, extension);
      else if (n == 1 && p[1] == 'C')
        g_string_append_printf (to, "%s%0*" G_GINT64_FORMAT,
                                counter < 0 ? "-" : "", (int) digits,
                                ABS (counter));
      else if (n == 1 && p[1] == 'D')
        append_date (to, entry->mtime, "%Y-%m-%d");
      else if (n == 1 && p[1] == 'T')
        append_date (to, entry->mtime, "%H-%M-%S");
      else if (!(n > 1 && p[1] == 'N' && append_letters (to, stem, p + 2, n - 1)))
        {
          g_string_append_c (to, *p++);
          continue;
        }
      p = close + 1;
    }
}

static gchar *
new_name (const McEntry *entry, const McRenameRules *rules, const GRegex *find,
          gint64 counter)
{
  const gchar *extension = entry->is_dir ? "" : mc_name_extension (entry->name);
  gchar       *stem = *extension != '\0'
      ? g_strndup (entry->name, extension - entry->name - 1)
      : g_strdup (entry->name);
  GString     *text = g_string_new (NULL);
  GString     *end = g_string_new (NULL);
  gchar       *name, *next;

  expand (text, rules->name, entry, stem, extension, counter, rules->digits);
  expand (end, rules->extension, entry, stem, extension, counter,
          rules->digits);
  if (end->len > 0)
    g_string_append_printf (text, ".%s", end->str);
  g_string_free (end, TRUE);
  g_free (stem);
  name = g_string_free (text, FALSE);

  if (find != NULL && g_utf8_validate (name, -1, NULL))
    {
      const gchar *with = rules->replace != NULL ? rules->replace : "";

      next = rules->regex
          ? g_regex_replace (find, name, -1, 0, with, 0, NULL)
          : g_regex_replace_literal (find, name, -1, 0, with, 0, NULL);
      if (next != NULL)
        {
          g_free (name);
          name = next;
        }
    }
  if (rules->letters != MC_CASE_KEEP && g_utf8_validate (name, -1, NULL))
    {
      next = rules->letters == MC_CASE_LOWER ? g_utf8_strdown (name, -1)
                                             : g_utf8_strup (name, -1);
      g_free (name);
      name = next;
    }
  return name;
}

/* ---- the plan ------------------------------------------------------------------ */

/* Windows takes two names that differ only in the case for the same one. */
static gchar *
key_of (const gchar *name)
{
#ifdef G_OS_WIN32
  return g_utf8_casefold (name, -1);
#else
  return g_strdup (name);
#endif
}

static const gchar *
why_not_a_name (const gchar *name)
{
  if (*name == '\0')
    return _("no name is left");
  if (g_str_equal (name, ".") || g_str_equal (name, "..") ||
      strchr (name, '/') != NULL)
    return _("it is not a name");
  if (!g_utf8_validate (name, -1, NULL))
    return _("its letters are not written in UTF-8");
#ifdef G_OS_WIN32
  if (strpbrk (name, "\\:*?\"<>|") != NULL ||
      g_str_has_suffix (name, ".") || g_str_has_suffix (name, " "))
    return _("Windows does not take this name");
#endif
  return NULL;
}

GPtrArray *
mc_rename_plan (const GPtrArray *entries, const GPtrArray *folder,
                const McRenameRules *rules, GError **error)
{
  GPtrArray  *steps;
  GRegex     *find = NULL;
  GHashTable *there;            /* names of the folder that stay as they are */
  GHashTable *made;             /* new name -> how many files want it */
  guint       i;

  if (rules->find != NULL && *rules->find != '\0')
    {
      gchar *pattern = rules->regex ? g_strdup (rules->find)
                                    : g_regex_escape_string (rules->find, -1);

      find = g_regex_new (pattern,
                          rules->match_case ? 0 : G_REGEX_CASELESS, 0, error);
      g_free (pattern);
      if (find == NULL)
        return NULL;
      if (rules->regex && rules->replace != NULL &&
          !g_regex_check_replacement (rules->replace, NULL, error))
        {
          g_regex_unref (find);
          return NULL;
        }
    }

  steps = steps_new ();
  there = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  made = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  for (i = 0; i < folder->len; i++)
    g_hash_table_add (there, key_of (((McEntry *) g_ptr_array_index (
        folder, i))->name));
  for (i = 0; i < entries->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (entries, i);
      McRenameStep  *step = g_new0 (McRenameStep, 1);
      gchar         *key;

      step->from = g_strdup (entry->name);
      step->to = new_name (entry, rules, find,
                           rules->start + (gint64) i * rules->step);
      g_ptr_array_add (steps, step);
      key = key_of (step->from);
      g_hash_table_remove (there, key);
      g_free (key);
      key = key_of (step->to);
      g_hash_table_insert (made, key, GUINT_TO_POINTER (
          GPOINTER_TO_UINT (g_hash_table_lookup (made, key)) + 1));
    }

  for (i = 0; i < steps->len; i++)
    {
      McRenameStep *step = g_ptr_array_index (steps, i);
      gchar        *key = key_of (step->to);

      if (g_strcmp0 (step->from, step->to) != 0)
        step->problem = g_strdup (why_not_a_name (step->to));
      if (step->problem == NULL &&
          GPOINTER_TO_UINT (g_hash_table_lookup (made, key)) > 1)
        step->problem = g_strdup (_("two files would have this name"));
      if (step->problem == NULL && g_hash_table_contains (there, key))
        step->problem = g_strdup (_("there is already one with this name"));
      g_free (key);
    }
  g_hash_table_unref (there);
  g_hash_table_unref (made);
  g_clear_pointer (&find, g_regex_unref);
  return steps;
}

void
mc_rename_count (const GPtrArray *steps, guint *changes, guint *problems)
{
  guint i;

  *changes = *problems = 0;
  for (i = 0; i < steps->len; i++)
    {
      const McRenameStep *step = g_ptr_array_index (steps, i);

      if (step->problem != NULL)
        (*problems)++;
      else if (g_strcmp0 (step->from, step->to) != 0)
        (*changes)++;
    }
}

/* ---- the renaming ---------------------------------------------------------------- */

static gboolean
rename_in (const gchar *folder_uri, const gchar *from, const gchar *to,
           GError **error)
{
  gchar   *uri = mc_vfs_for_uri (folder_uri)->get_child (folder_uri, from);
  gboolean ok = mc_op_rename (uri, to, error);

  g_free (uri);
  return ok;
}

static gboolean
rename_all (const gchar *folder_uri, GPtrArray *steps, GError **error)
{
  GHashTable *wanted = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                              NULL);
  gchar     **aside = g_new0 (gchar *, steps->len);
  gboolean    ok = TRUE;
  guint       i;

  for (i = 0; i < steps->len; i++)
    {
      McRenameStep *step = g_ptr_array_index (steps, i);

      step->done = FALSE;
      g_clear_pointer (&step->left_as, g_free);
      if (g_strcmp0 (step->from, step->to) != 0)
        g_hash_table_add (wanted, key_of (step->to));
    }

  /* A name that another file is waiting for (or the same one, in another
   * case) is left first, for one of nobody's. */
  for (i = 0; i < steps->len && ok; i++)
    {
      const McRenameStep *step = g_ptr_array_index (steps, i);
      gchar              *key = key_of (step->from);

      if (g_strcmp0 (step->from, step->to) != 0 &&
          g_hash_table_contains (wanted, key))
        {
          aside[i] = g_strdup_printf (".mc-rename-%08x-%u", g_random_int (), i);
          ok = rename_in (folder_uri, step->from, aside[i], error);
          if (!ok)
            g_clear_pointer (&aside[i], g_free);
        }
      g_free (key);
    }
  for (i = 0; i < steps->len && ok; i++)
    {
      McRenameStep *step = g_ptr_array_index (steps, i);

      if (g_strcmp0 (step->from, step->to) == 0)
        continue;
      ok = rename_in (folder_uri, aside[i] != NULL ? aside[i] : step->from,
                      step->to, error);
      step->done = ok;
    }

  /* Stopped half way: the same road backwards, first out of the new names
   * and then back to the old ones, which are all free again by then. */
  if (!ok)
    {
      for (i = steps->len; i-- > 0;)
        {
          McRenameStep *step = g_ptr_array_index (steps, i);

          if (step->done)
            step->done = !rename_in (folder_uri, step->to,
                                     aside[i] != NULL ? aside[i] : step->from,
                                     NULL);
        }
      for (i = steps->len; i-- > 0;)
        {
          McRenameStep *step = g_ptr_array_index (steps, i);

          if (aside[i] != NULL && !step->done &&
              !rename_in (folder_uri, aside[i], step->from, NULL))
            {
              step->done = rename_in (folder_uri, aside[i], step->to, NULL);
              if (!step->done)
                step->left_as = g_steal_pointer (&aside[i]);
            }
        }
    }
  for (i = 0; i < steps->len; i++)
    g_free (aside[i]);
  g_free (aside);
  g_hash_table_unref (wanted);
  return ok;
}

/* Adds to the error which files are under a name nobody gave them. */
static void
tell_left (const GPtrArray *steps, GError **error)
{
  guint i;

  for (i = 0; i < steps->len && error != NULL && *error != NULL; i++)
    {
      const McRenameStep *step = g_ptr_array_index (steps, i);

      if (step->left_as != NULL)
        {
          gchar *name = g_filename_display_name (step->from);
          gchar *text = g_strdup_printf (
              _("“%s” could not have its name back: now it is “%s”"), name,
              step->left_as);
          gchar *whole = g_strconcat ((*error)->message, "\n", text, NULL);

          g_free ((*error)->message);
          (*error)->message = whole;
          g_free (text);
          g_free (name);
        }
    }
}

/* In an archive they are written once, all together. */
gboolean
mc_rename_apply (const gchar *folder_uri, GPtrArray *steps, GError **error)
{
  gboolean ok;
  guint    i;

  mc_vfs_batch_begin ();
  ok = rename_all (folder_uri, steps, error);
  if (!mc_vfs_batch_end (ok, NULL, ok ? error : NULL))
    {
      ok = FALSE;
      for (i = 0; i < steps->len; i++)
        {
          McRenameStep *step = g_ptr_array_index (steps, i);

          step->done = FALSE;
          g_clear_pointer (&step->left_as, g_free);
        }
    }
  if (!ok)
    tell_left (steps, error);
  return ok;
}

GPtrArray *
mc_rename_reverse (const GPtrArray *steps)
{
  GPtrArray *back = steps_new ();
  guint      i;

  for (i = 0; i < steps->len; i++)
    {
      const McRenameStep *step = g_ptr_array_index (steps, i);

      if (step->done || step->left_as != NULL)
        {
          McRenameStep *undo = g_new0 (McRenameStep, 1);

          undo->from = g_strdup (step->done ? step->to : step->left_as);
          undo->to = g_strdup (step->from);
          g_ptr_array_add (back, undo);
        }
    }
  return back;
}

GPtrArray *
mc_rename_remaining (const gchar *folder_uri, const GPtrArray *steps)
{
  GPtrArray *rest = steps_new ();
  guint      i;

  for (i = 0; i < steps->len; i++)
    {
      const McRenameStep *step = g_ptr_array_index (steps, i);
      const gchar        *now = step->left_as != NULL ? step->left_as
                                                      : step->from;

      if (!step->done && g_strcmp0 (now, step->to) != 0 &&
          mc_op_exists (folder_uri, now))
        {
          McRenameStep *again = g_new0 (McRenameStep, 1);

          again->from = g_strdup (now);
          again->to = g_strdup (step->to);
          g_ptr_array_add (rest, again);
        }
    }
  return rest;
}
