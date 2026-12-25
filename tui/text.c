/* text.c - see text.h. */
#include "text.h"

#include <string.h>

static gint
char_width (gunichar c)
{
  if (g_unichar_iszerowidth (c))
    return 0;
  return g_unichar_iswide (c) ? 2 : 1;
}

/* What can be shown of a text: valid UTF-8, nothing that moves the cursor. */
static gchar *
printable (const gchar *text)
{
  gchar   *valid = g_utf8_make_valid (text != NULL ? text : "", -1);
  GString *out = g_string_new (NULL);
  gchar   *p;

  for (p = valid; *p != '\0'; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (g_unichar_iscntrl (c))
        g_string_append_c (out, '?');
      else
        g_string_append_unichar (out, c);
    }
  g_free (valid);
  return g_string_free (out, FALSE);
}

gint
tui_width (const gchar *text)
{
  gchar *shown = printable (text);
  gint   width = 0;
  gchar *p;

  for (p = shown; *p != '\0'; p = g_utf8_next_char (p))
    width += char_width (g_utf8_get_char (p));
  g_free (shown);
  return width;
}

static void
pad (GString *out, gint cells)
{
  while (cells-- > 0)
    g_string_append_c (out, ' ');
}

gchar *
tui_fit (const gchar *text, gint cells)
{
  gchar   *shown = printable (text);
  GString *out = g_string_new (NULL);
  gint     width = tui_width (shown), used = 0;
  gchar   *p;

  if (cells <= 0)
    {
      g_free (shown);
      return g_string_free (out, FALSE);
    }
  if (width <= cells)
    {
      g_string_append (out, shown);
      pad (out, cells - width);
    }
  else
    {
      /* One cell is for the "…". */
      for (p = shown; *p != '\0'; p = g_utf8_next_char (p))
        {
          gunichar c = g_utf8_get_char (p);

          if (used + char_width (c) > cells - 1)
            break;
          g_string_append_unichar (out, c);
          used += char_width (c);
        }
      g_string_append (out, "…");
      pad (out, cells - used - 1);
    }
  g_free (shown);
  return g_string_free (out, FALSE);
}

gchar *
tui_fit_end (const gchar *text, gint cells)
{
  gchar   *shown = printable (text);
  GString *out = g_string_new (NULL);
  gint     width = tui_width (shown);
  gchar   *p = shown;

  if (cells <= 0)
    {
      g_free (shown);
      return g_string_free (out, FALSE);
    }
  if (width > cells)
    {
      /* Letters are dropped from the left until the rest, and the "…"
       * before it, fit. */
      while (*p != '\0' && width > cells - 1)
        {
          width -= char_width (g_utf8_get_char (p));
          p = g_utf8_next_char (p);
        }
      g_string_append (out, "…");
      width++;
    }
  g_string_append (out, p);
  pad (out, cells - width);
  g_free (shown);
  return g_string_free (out, FALSE);
}

gchar *
tui_fit_right (const gchar *text, gint cells)
{
  gint     width = tui_width (text);
  GString *out;
  gchar   *cut;

  if (width >= cells)
    return tui_fit (text, cells);
  out = g_string_new (NULL);
  pad (out, cells - width);
  cut = tui_fit (text, width);
  g_string_append (out, cut);
  g_free (cut);
  return g_string_free (out, FALSE);
}

gchar *
tui_slice (const gchar *text, gint skip, gint cells)
{
  gchar   *shown = printable (text);
  GString *out = g_string_new (NULL);
  gint     at = 0;
  gchar   *p;

  for (p = shown; *p != '\0'; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);
      gint     w = char_width (c);

      if (at >= skip && at + w <= skip + cells)
        g_string_append_unichar (out, c);
      else if (at < skip && at + w > skip)
        g_string_append_c (out, ' ');   /* half of a wide letter */
      at += w;
      if (at >= skip + cells)
        break;
    }
  g_free (shown);
  return g_string_free (out, FALSE);
}

gchar **
tui_wrap (const gchar *text, gint cells)
{
  GPtrArray *lines = g_ptr_array_new ();
  gchar    **paragraphs = g_strsplit (text != NULL ? text : "", "\n", -1);
  guint      i;

  cells = MAX (cells, 1);
  for (i = 0; paragraphs[i] != NULL; i++)
    {
      gchar  **words = g_strsplit (paragraphs[i], " ", -1);
      GString *line = g_string_new (NULL);
      gint     used = 0;
      guint    j;

      for (j = 0; words[j] != NULL; j++)
        {
          gchar *word = printable (words[j]);
          gchar *rest = word;
          gint   width = tui_width (word);

          if (used > 0 && used + 1 + width > cells)
            {
              g_ptr_array_add (lines, g_string_free (line, FALSE));
              line = g_string_new (NULL);
              used = 0;
            }
          /* A word longer than a line goes on as many as it takes. */
          while (width > cells)
            {
              gchar *piece = tui_slice (rest, 0, cells);

              g_ptr_array_add (lines, piece);
              rest += strlen (piece);
              width = tui_width (rest);
            }
          if (used > 0)
            {
              g_string_append_c (line, ' ');
              used++;
            }
          g_string_append (line, rest);
          used += width;
          g_free (word);
        }
      g_ptr_array_add (lines, g_string_free (line, FALSE));
      g_strfreev (words);
    }
  g_strfreev (paragraphs);
  g_ptr_array_add (lines, NULL);
  return (gchar **) g_ptr_array_free (lines, FALSE);
}

gint
tui_match_rank (const gchar *label, const gchar *all, const gchar *typed)
{
  gchar  *in = g_utf8_casefold (all, -1);
  gchar  *name = g_utf8_casefold (label, -1);
  gchar  *folded = g_utf8_casefold (typed, -1);
  gchar **words;
  gint    rank = 2, i;

  g_strstrip (folded);
  words = g_strsplit (folded, " ", -1);
  for (i = 0; words[i] != NULL; i++)
    if (strstr (in, words[i]) == NULL)
      rank = -1;
  if (rank >= 0)
    {
      gchar *inside = g_strconcat (" ", folded, NULL);

      if (g_str_has_prefix (name, folded))
        rank = 0;
      else if (strstr (name, inside) != NULL)
        rank = 1;
      g_free (inside);
    }
  g_strfreev (words);
  g_free (folded);
  g_free (name);
  g_free (in);
  return rank;
}

gchar *
tui_format_size (guint64 bytes)
{
  static const gchar *const units[] = { "kB", "MB", "GB", "TB", "PB" };
  gdouble value = bytes;
  guint   unit = 0;

  if (bytes < 1000)
    return g_strdup_printf ("%u B", (guint) bytes);
  value /= 1000.0;
  while (value >= 999.95 && unit < G_N_ELEMENTS (units) - 1)
    {
      value /= 1000.0;
      unit++;
    }
  /* "2.3 MB", and "2 MB" rather than "2.0 MB". */
  if ((gint) (value * 10 + 0.5) % 10 == 0)
    return g_strdup_printf ("%.0f %s", value, units[unit]);
  return g_strdup_printf ("%.1f %s", value, units[unit]);
}

gchar *
tui_format_date (gint64 mtime, gboolean with_time)
{
  GDateTime *when;
  gchar     *text;

  if (mtime == 0)
    return g_strdup ("");
  when = g_date_time_new_from_unix_local (mtime);
  if (when == NULL)
    return g_strdup ("");
  text = g_date_time_format (when, with_time ? "%Y-%m-%d %H:%M" : "%Y-%m-%d");
  g_date_time_unref (when);
  return text;
}
