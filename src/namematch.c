/* namematch.c - choosing files by name. See namematch.h. */
#include "namematch.h"

#include <string.h>

struct _McNameMatch {
  GPtrArray *patterns;          /* GPatternSpec*; none: everything */
};

/* Names are compared composed: "è" may be written in two ways. */
static gchar *
comparable (const gchar *text)
{
  gchar *valid = g_utf8_make_valid (text, -1);
  gchar *folded = g_utf8_casefold (valid, -1);
  gchar *composed = g_utf8_normalize (folded, -1, G_NORMALIZE_DEFAULT_COMPOSE);

  g_free (folded);
  g_free (valid);
  return composed;
}

McNameMatch *
mc_name_match_new (const gchar *text)
{
  McNameMatch *match = g_new0 (McNameMatch, 1);
  gchar      **parts = g_strsplit (text != NULL ? text : "", ";", -1);
  guint        i;

  match->patterns = g_ptr_array_new_with_free_func (
      (GDestroyNotify) g_pattern_spec_free);
  for (i = 0; parts[i] != NULL; i++)
    {
      gchar *part = comparable (g_strstrip (parts[i]));

      if (*part != '\0')
        {
          gchar *whole = strpbrk (part, "*?") != NULL
              ? g_strdup (part) : g_strconcat ("*", part, "*", NULL);

          g_ptr_array_add (match->patterns, g_pattern_spec_new (whole));
          g_free (whole);
        }
      g_free (part);
    }
  g_strfreev (parts);
  return match;
}

void
mc_name_match_free (McNameMatch *match)
{
  if (match == NULL)
    return;
  g_ptr_array_unref (match->patterns);
  g_free (match);
}

gboolean
mc_name_match_test (const McNameMatch *match, const gchar *name)
{
  gchar   *name_folded;
  gboolean found = FALSE;
  guint    i;

  if (match == NULL || match->patterns->len == 0)
    return TRUE;
  name_folded = comparable (name);
  for (i = 0; i < match->patterns->len && !found; i++)
#if GLIB_CHECK_VERSION (2, 70, 0)
    found = g_pattern_spec_match_string (
        g_ptr_array_index (match->patterns, i), name_folded);
#else
    found = g_pattern_match_string (
        g_ptr_array_index (match->patterns, i), name_folded);
#endif
  g_free (name_folded);
  return found;
}
