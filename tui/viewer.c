/* viewer.c - see viewer.h. */
#include "viewer.h"
#include "ui.h"
#include "text.h"
#include "i18n.h"

#include <string.h>

/* Text, as far as the beginning tells: nothing that only a program reads. */
static gboolean
looks_binary (const guint8 *bytes, gsize length)
{
  gsize i, look = MIN (length, 8192);

  for (i = 0; i < look; i++)
    if (bytes[i] == 0 || (bytes[i] < 32 && bytes[i] != '\n' &&
                          bytes[i] != '\r' && bytes[i] != '\t' &&
                          bytes[i] != '\f' && bytes[i] != 0x1b))
      return TRUE;
  return FALSE;
}

static void
add_line (GPtrArray *lines, const gchar *start, gsize length)
{
  GString *line = g_string_new (NULL);
  gsize    i;
  gint     column = 0;

  if (length > 0 && start[length - 1] == '\r')
    length--;
  for (i = 0; i < length; i++)
    if (start[i] == '\t')
      do
        g_string_append_c (line, ' ');
      while (++column % 8 != 0);
    else
      {
        g_string_append_c (line, start[i]);
        /* Counted in letters: near enough for where a tab ends. */
        if ((start[i] & 0xc0) != 0x80)
          column++;
      }
  g_ptr_array_add (lines, g_string_free (line, FALSE));
}

TuiDocument *
tui_document_new (guint8 *bytes, gsize length, gboolean cut)
{
  TuiDocument *document = g_new0 (TuiDocument, 1);
  gchar       *text = NULL;
  const gchar *p, *end;

  document->bytes = bytes;
  document->length = length;
  document->cut = cut;
  document->lines = g_ptr_array_new_with_free_func (g_free);
  document->binary = looks_binary (bytes, length);
  if (document->binary)
    return document;

  /* UTF-8 as it is, or without the last letter if the reading cut it in
   * two; anything else is read as Latin-9, which every byte is. */
  if (g_utf8_validate ((const gchar *) bytes, (gssize) length, &end) ||
      (cut && length - (gsize) (end - (const gchar *) bytes) < 4))
    text = g_strndup ((const gchar *) bytes, (gsize) (end - (const gchar *) bytes));
  else
    text = g_convert ((const gchar *) bytes, (gssize) length, "UTF-8",
                      "ISO-8859-15", NULL, NULL, NULL);
  if (text == NULL)
    {
      document->binary = TRUE;
      return document;
    }
  for (p = text; ; )
    {
      const gchar *newline = strchr (p, '\n');

      if (newline == NULL)
        {
          if (*p != '\0' || document->lines->len == 0)
            add_line (document->lines, p, strlen (p));
          break;
        }
      add_line (document->lines, p, (gsize) (newline - p));
      p = newline + 1;
    }
  g_free (text);
  return document;
}

TuiDocument *
tui_document_load (const McEntry *entry, GError **error)
{
  GInputStream *stream = mc_vfs_for_uri (entry->uri)->open_read (
      entry->uri, NULL, error);
  guint8       *bytes;
  gsize         length = 0;
  gboolean      cut = FALSE;

  if (stream == NULL)
    return NULL;
  bytes = g_malloc (TUI_VIEW_LIMIT + 1);
  if (!g_input_stream_read_all (stream, bytes, TUI_VIEW_LIMIT + 1, &length,
                                NULL, error))
    {
      g_object_unref (stream);
      g_free (bytes);
      return NULL;
    }
  g_object_unref (stream);
  if (length > TUI_VIEW_LIMIT)
    {
      length = TUI_VIEW_LIMIT;
      cut = TRUE;
    }
  return tui_document_new (g_realloc (bytes, MAX (length, 1)), length, cut);
}

void
tui_document_free (TuiDocument *document)
{
  if (document == NULL)
    return;
  g_ptr_array_unref (document->lines);
  g_free (document->bytes);
  g_free (document);
}

gchar *
tui_document_hex_row (const TuiDocument *document, gsize offset)
{
  GString *row = g_string_new (NULL);
  gsize    i;

  g_string_append_printf (row, "%08" G_GSIZE_MODIFIER "x ", offset);
  for (i = 0; i < 16; i++)
    {
      if (i == 8)
        g_string_append_c (row, ' ');
      if (offset + i < document->length)
        g_string_append_printf (row, " %02x", document->bytes[offset + i]);
      else
        g_string_append (row, "   ");
    }
  g_string_append (row, "  |");
  for (i = 0; i < 16 && offset + i < document->length; i++)
    {
      guint8 byte = document->bytes[offset + i];

      g_string_append_c (row, byte >= 32 && byte < 127 ? (gchar) byte : '.');
    }
  g_string_append_c (row, '|');
  return g_string_free (row, FALSE);
}

gint
tui_document_find (const TuiDocument *document, const gchar *text, gint from)
{
  gchar *wanted;
  guint  i;

  if (text == NULL || *text == '\0')
    return -1;
  wanted = g_utf8_casefold (text, -1);
  for (i = (guint) MAX (from, 0); i < document->lines->len; i++)
    {
      gchar   *line = g_utf8_casefold (g_ptr_array_index (document->lines, i), -1);
      gboolean found = strstr (line, wanted) != NULL;

      g_free (line);
      if (found)
        {
          g_free (wanted);
          return (gint) i;
        }
    }
  g_free (wanted);
  return -1;
}

void
tui_view (const McEntry *entry)
{
  GError      *error = NULL;
  TuiDocument *document = tui_document_load (entry, &error);
  gboolean     hex, done = FALSE;
  gint         top = 0, left = 0;
  gchar       *name, *wanted = NULL, *note = NULL;

  if (document == NULL)
    {
      ui_message (_("Cannot read the file"), error->message);
      g_error_free (error);
      return;
    }
  hex = document->binary;
  name = g_filename_display_name (entry->name);
  while (!done)
    {
      gint   rows = MAX (LINES - 2, 1), i;
      gint   count = hex ? (gint) ((document->length + 15) / 16)
                         : (gint) document->lines->len;
      gint   last = MAX (0, count - rows);
      /* A cell of air at the sides, where the 16 bytes of a row still fit. */
      gint   margin = hex && COLS < 80 ? 0 : 1;
      gchar *head;
      UiKey  key;

      top = CLAMP (top, 0, last);
      erase ();
      /* The name, what one is looking at, and how far down: no stripe. */
      head = g_strdup_printf ("%s  %d%% ", hex ? _("Bytes") : _("Text"),
                              count <= rows ? 100
                              : (gint) (100.0 * (top + rows) / count));
      {
        const gchar *warning = document->cut ? _("only the beginning") : "";
        gint         right = tui_width (head);
        gint         warn_w = *warning != '\0' ? tui_width (warning) + 2 : 0;
        gint         name_w;

        /* The warning keeps its place: the name gives way. */
        if (right + warn_w + 6 > COLS)
          warn_w = 0;
        name_w = MAX (0, COLS - 1 - right - warn_w - 2);
        attron (A_BOLD);
        ui_put (stdscr, 0, margin, name, MIN (name_w, tui_width (name)));
        attroff (A_BOLD);
        if (warn_w > 0)
          {
            attron (COLOR_PAIR (UI_ALERT));
            mvaddstr (0, margin + MIN (name_w, tui_width (name)) + 2, warning);
            attroff (COLOR_PAIR (UI_ALERT));
          }
        attron (ui_faint ());
        if (right < COLS)
          mvaddstr (0, COLS - right, head);
        attroff (ui_faint ());
      }
      g_free (head);
      if (document->length == 0)
        {
          attron (ui_faint ());
          ui_put (stdscr, 2, margin, _("This file is empty"), COLS - margin);
          attroff (ui_faint ());
        }
      for (i = 0; i < rows && top + i < count && document->length > 0; i++)
        {
          gchar *row = hex
              ? tui_document_hex_row (document, (gsize) (top + i) * 16)
              : NULL;
          const gchar *line = hex ? row
                                  : g_ptr_array_index (document->lines, top + i);
          gchar *shown = tui_slice (line, left, COLS - 2 * margin);

          mvaddstr (1 + i, margin, shown);
          g_free (shown);
          /* What was looked for, where it is in the rows on the screen. */
          if (!hex && wanted != NULL && *wanted != '\0')
            {
              gchar       *folded = g_utf8_casefold (wanted, -1);
              glong        n = g_utf8_strlen (wanted, -1);
              const gchar *p;

              for (p = line; *p != '\0'; p = g_utf8_next_char (p))
                {
                  const gchar *end = p;
                  glong        k;
                  gchar       *piece, *piece_folded;

                  for (k = 0; k < n && *end != '\0'; k++)
                    end = g_utf8_next_char (end);
                  if (k < n)
                    break;
                  piece = g_strndup (p, end - p);
                  piece_folded = g_utf8_casefold (piece, -1);
                  if (g_str_equal (piece_folded, folded))
                    {
                      gchar *before = g_strndup (line, p - line);
                      gint   col = tui_width (before) - left;

                      if (col >= 0 &&
                          col + tui_width (piece) <= COLS - 2 * margin)
                        {
                          attron (COLOR_PAIR (UI_FOUND));
                          mvaddstr (1 + i, margin + col, piece);
                          attroff (COLOR_PAIR (UI_FOUND));
                        }
                      g_free (before);
                    }
                  g_free (piece_folded);
                  g_free (piece);
                }
              g_free (folded);
            }
          g_free (row);
        }
      /* The keys, as in the row at the foot of the panels. */
      if (note != NULL)
        {
          attron (COLOR_PAIR (UI_ALERT));
          ui_put (stdscr, LINES - 1, 0, note, COLS);
          attroff (COLOR_PAIR (UI_ALERT));
        }
      else
        {
          static const struct { const gchar *key, *does; gboolean text_only; }
          keys[] = {
            { "↑↓ PgUp PgDn", N_("move"), FALSE },
            { "/", N_("find"), TRUE },
            { "n", N_("next"), TRUE },
            { "h", N_("bytes or text"), TRUE },
            { "Esc", N_("close"), FALSE },
          };
          gint  x = margin;
          guint k;

          for (k = 0; k < G_N_ELEMENTS (keys); k++)
            {
              const gchar *does = _(keys[k].does);

              if (keys[k].text_only && document->binary)
                continue;
              if (x + tui_width (keys[k].key) + 1 + tui_width (does) >= COLS)
                break;
              attron (COLOR_PAIR (UI_FRAME) | A_BOLD);
              mvaddstr (LINES - 1, x, keys[k].key);
              attroff (COLOR_PAIR (UI_FRAME) | A_BOLD);
              x += tui_width (keys[k].key) + 1;
              mvaddstr (LINES - 1, x, does);
              x += tui_width (does) + 3;
            }
        }
      g_clear_pointer (&note, g_free);
      refresh ();

      ui_read_key (stdscr, -1, &key);
      if (key.code == UI_KEY_ESC || key.code == KEY_F (3) ||
          key.code == KEY_F (10) || (key.code == 0 && key.ch == 'q'))
        done = TRUE;
      else if (key.code == KEY_UP)
        top--;
      else if (key.code == KEY_DOWN ||
               (key.code == 0 && (key.ch == '\r' || key.ch == '\n')))
        top++;
      else if (key.code == KEY_PPAGE)
        top -= rows;
      else if (key.code == KEY_NPAGE || (key.code == 0 && key.ch == ' '))
        top += rows;
      else if (key.code == KEY_HOME)
        top = 0, left = 0;
      else if (key.code == KEY_END)
        top = last;
      else if (key.code == KEY_LEFT)
        left = MAX (0, left - 8);
      else if (key.code == KEY_RIGHT)
        left += 8;
      else if (key.code == 0 && key.ch == 'h' && !document->binary)
        {
          hex = !hex;
          top = 0;
          left = 0;
        }
      else if (!hex && (key.code == KEY_F (7) ||
                        (key.code == 0 && (key.ch == '/' || key.ch == 'n'))))
        {
          gint found;

          if (key.code != 0 || key.ch != 'n' || wanted == NULL)
            {
              gchar *typed = ui_input (_("Find"), _("Text to look for:"),
                                       wanted);

              if (typed == NULL)
                continue;
              g_free (wanted);
              wanted = typed;
              found = tui_document_find (document, wanted, top);
            }
          else
            found = tui_document_find (document, wanted, top + 1);
          if (found >= 0)
            top = found;
          else
            note = g_strdup_printf (_(" “%s” is not there, from here on"),
                                    wanted);
        }
    }
  g_free (wanted);
  g_free (name);
  tui_document_free (document);
}
