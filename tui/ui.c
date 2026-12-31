/* ui.c - see ui.h. */
#include "ui.h"
#include "text.h"
#include "i18n.h"

#include <locale.h>
#include <stdlib.h>
#include <string.h>

/* The colour of the 256 nearest to "#rrggbb"; blue where there are few. */
static short
colour_of (const gchar *hex)
{
  guint r, g, b;

  if (hex == NULL || COLORS < 256 ||
      sscanf (hex, "#%2x%2x%2x", &r, &g, &b) != 3)
    return COLOR_BLUE;
  /* The cube of 6 x 6 x 6 that starts at 16: its steps are 0, 95, 135,
   * 175, 215, 255. */
#define STEP(v) ((v) < 48 ? 0 : (v) < 115 ? 1 : ((v) - 35) / 40)
  return (short) (16 + 36 * STEP (r) + 6 * STEP (g) + STEP (b));
#undef STEP
}

/* Codes of our own, above those of curses. */
enum { ALT_UP = 1000, ALT_DOWN, ALT_PPAGE, ALT_NPAGE };

static gchar   *the_accent;
static UiScheme the_scheme;

/* The accent as one can read it on the dark desk: half way to white. */
static short
soft_accent (void)
{
  guint r, g, b;
  gchar mixed[8];

  if (the_accent == NULL ||
      sscanf (the_accent, "#%2x%2x%2x", &r, &g, &b) != 3)
    return 111;
  g_snprintf (mixed, sizeof mixed, "#%02x%02x%02x", (r + 255) / 2 & 0xff,
              (g + 255) / 2 & 0xff, (b + 255) / 2 & 0xff);
  return colour_of (mixed);
}

/* Is a colour of the 256 a light one, to be written on in black? */
static gboolean
is_light (short colour)
{
  static const gint level[6] = { 0, 95, 135, 175, 215, 255 };
  gint c = colour - 16;

  if (colour < 16 || colour > 231)
    return FALSE;
  return (299 * level[c / 36] + 587 * level[c / 6 % 6] + 114 * level[c % 6]) /
             1000 > 140;
}

UiScheme
ui_scheme_guess (void)
{
  /* "15;0": the text and the background, as two of the sixteen colours. */
  const gchar *said = g_getenv ("COLORFGBG");
  const gchar *last = said != NULL ? strrchr (said, ';') : NULL;

  if (last != NULL && (g_str_equal (last + 1, "7") ||
                       g_str_equal (last + 1, "15")))
    return UI_SCHEME_LIGHT;
  return UI_SCHEME_DARK;
}

/* The colours beside the terminal's background, which stays as it is. */
static void
set_colours (void)
{
  gboolean many = COLORS >= 256;
  /* With few colours there is only the terminal's own palette. */
  gboolean own = !many || the_scheme == UI_SCHEME_TERMINAL;
  gboolean light = the_scheme == UI_SCHEME_LIGHT;
  short    accent = colour_of (the_accent);
  short    on_accent = many ? (is_light (accent) ? 16 : 231) : COLOR_WHITE;

  if (!has_colors ())
    return;
  init_pair (UI_BAR, on_accent, accent);
  init_pair (UI_MARK_BAR, on_accent, accent);
  init_pair (UI_FRAME, many ? accent : COLOR_CYAN, -1);
  init_pair (UI_HEAD, many ? accent : COLOR_CYAN, -1);
  init_pair (UI_ERROR, many ? 231 : COLOR_WHITE, COLOR_RED);
  init_pair (UI_MARK, own ? COLOR_YELLOW : light ? 130 : 221, -1);
  init_pair (UI_LINK, own ? COLOR_CYAN : light ? 30 : 80, -1);
  init_pair (UI_EXEC, own ? COLOR_GREEN : light ? 28 : 114, -1);
  init_pair (UI_DIR, own ? -1 : light ? 26 : 111, -1);
  init_pair (UI_FAINT, own ? -1 : light ? 243 : 245, -1);
  init_pair (UI_RULE, own ? -1 : light ? 250 : 240, -1);
  init_pair (UI_OFF_BAR, -1, own ? -1 : light ? 251 : 240);
  init_pair (UI_ALERT, own ? COLOR_RED : light ? 160 : 203, -1);
  init_pair (UI_BAND, light ? 240 : 250, light ? 254 : 236);
  init_pair (UI_BAND_TEXT, -1, light ? 254 : 236);
  init_pair (UI_TITLE_OFF, light ? 238 : 252, light ? 248 : 241);
  init_pair (UI_MENU, -1, light ? 252 : 238);
  init_pair (UI_MENU_FAINT, light ? 240 : 249, light ? 252 : 238);
  init_pair (UI_MENU_FRAME, accent, light ? 252 : 238);
  init_pair (UI_MENU_RULE, light ? 246 : 244, light ? 252 : 238);
  /* One ground for all that is around the panels: the colour is left to
   * the head of the panel one is in. */
  init_pair (UI_DESK, -1, light ? 252 : 237);
  init_pair (UI_DESK_FAINT, light ? 240 : 248, light ? 252 : 237);
  init_pair (UI_DESK_KEY, light ? accent : many ? soft_accent () : COLOR_CYAN,
             light ? 252 : 237);
  init_pair (UI_DESK_ALERT, light ? 124 : 210, light ? 252 : 237);
  init_pair (UI_FOUND, own ? COLOR_BLACK : 16, own ? COLOR_YELLOW : 221);
}

void
ui_init (const gchar *accent, UiScheme scheme)
{
  setlocale (LC_ALL, "");
  /* The frames and the names are UTF-8: where the language of the system is
   * not, at least the letters are. */
  if (!g_get_charset (NULL))
    setlocale (LC_CTYPE, "C.UTF-8");
  initscr ();
  /* After initscr(), which reads ESCDELAY from the environment and would
   * put it back: with 300 there, Esc closed a question a third of a second
   * late. What Esc alone is, is decided in ui_read_key(). */
  set_escdelay (25);
  raw ();                       /* Ctrl+Z, Ctrl+Q and Ctrl+C are keys here */
  noecho ();
  nonl ();
  keypad (stdscr, TRUE);
  curs_set (0);
  the_accent = g_strdup (accent);
  the_scheme = scheme;
  if (has_colors ())
    {
      start_color ();
      use_default_colors ();
      set_colours ();
    }
  /* Not every terminal's description has these: without them the end of
   * the sequence would be taken for letters. */
  define_key ("\033[1;3A", ALT_UP);
  define_key ("\033[1;3B", ALT_DOWN);
  define_key ("\033[5;3~", ALT_PPAGE);
  define_key ("\033[6;3~", ALT_NPAGE);
  mouseinterval (0);
  mousemask (BUTTON1_PRESSED | BUTTON3_PRESSED | BUTTON4_PRESSED
#ifdef BUTTON5_PRESSED
             | BUTTON5_PRESSED
#endif
             , NULL);
}

void
ui_set_scheme (UiScheme scheme)
{
  the_scheme = scheme;
  set_colours ();
}

/* Are the colours those of a scheme of ours, and not the terminal's own? */
static gboolean
calibrated (void)
{
  return has_colors () && COLORS >= 256 && the_scheme != UI_SCHEME_TERMINAL;
}

attr_t
ui_faint (void)
{
  return calibrated () ? COLOR_PAIR (UI_FAINT) : A_DIM;
}

attr_t
ui_rule (void)
{
  return calibrated () ? COLOR_PAIR (UI_RULE) : A_DIM;
}

attr_t
ui_dir (void)
{
  /* In the terminal's own text a folder is told by the weight, and by the
   * stroke after its name. */
  return calibrated () ? COLOR_PAIR (UI_DIR) : A_BOLD;
}

attr_t
ui_band (gint pair)
{
  if (calibrated ())
    return COLOR_PAIR (pair) | (pair == UI_BAND_TEXT ? A_BOLD : 0);
  /* In the terminal's own colours: a line under the names, no ground. */
  switch (pair)
    {
    case UI_BAND:       return A_UNDERLINE;
    case UI_BAND_TEXT:  return A_UNDERLINE | A_BOLD;
    case UI_DESK_KEY:
    case UI_MENU_FRAME: return COLOR_PAIR (UI_FRAME);
    case UI_DESK:
    case UI_MENU:       return A_NORMAL;
    case UI_DESK_ALERT: return COLOR_PAIR (UI_ALERT);
    default:            return A_DIM;
    }
}

attr_t
ui_off_bar (void)
{
  return calibrated () ? COLOR_PAIR (UI_OFF_BAR) : A_UNDERLINE;
}

void
ui_done (void)
{
  if (!isendwin ())
    endwin ();
}

void
ui_suspend (void)
{
  def_prog_mode ();
  endwin ();
}

void
ui_resume (void)
{
  reset_prog_mode ();
  clearok (curscr, TRUE);
  refresh ();
}

gboolean
ui_read_key (WINDOW *window, gint wait_ms, UiKey *key)
{
  wint_t got;
  gint   result;

  memset (key, 0, sizeof *key);
  keypad (window, TRUE);
  wtimeout (window, wait_ms);
  result = wget_wch (window, &got);
  if (result == ERR)
    return FALSE;
  if (result == KEY_CODE_YES)
    {
      static const gint plain[] = { KEY_UP, KEY_DOWN, KEY_PPAGE, KEY_NPAGE };

      key->code = (gint) got;
      if (got >= ALT_UP && got <= ALT_NPAGE)
        {
          key->code = plain[got - ALT_UP];
          key->alt = TRUE;
        }
      return TRUE;
    }
  if (got == 0x1b)
    {
      /* Alone it is Esc; with a key right behind it, that key with Alt. */
      wtimeout (window, 30);
      result = wget_wch (window, &got);
      if (result == ERR)
        {
          key->code = UI_KEY_ESC;
          return TRUE;
        }
      key->alt = TRUE;
      if (result == KEY_CODE_YES)
        {
          key->code = (gint) got;
          return TRUE;
        }
    }
  key->ch = (gunichar) got;
  return TRUE;
}

void
ui_put (WINDOW *window, gint y, gint x, const gchar *text, gint cells)
{
  gchar *fitted;

  if (cells <= 0)
    return;
  fitted = tui_fit (text, cells);
  mvwaddstr (window, y, x, fitted);
  g_free (fitted);
}

void
ui_show_found (WINDOW *window, gint y, gint x, const gchar *text, gint left,
               gint cells, const gchar *wanted)
{
  gchar       *folded;
  glong        n;
  const gchar *p;

  if (wanted == NULL || *wanted == '\0')
    return;
  folded = g_utf8_casefold (wanted, -1);
  n = g_utf8_strlen (wanted, -1);
  for (p = text; *p != '\0'; p = g_utf8_next_char (p))
    {
      const gchar *end = p;
      gchar       *piece, *piece_folded;
      glong        k;

      for (k = 0; k < n && *end != '\0'; k++)
        end = g_utf8_next_char (end);
      if (k < n)
        break;
      piece = g_strndup (p, (gsize) (end - p));
      piece_folded = g_utf8_casefold (piece, -1);
      if (strcmp (piece_folded, folded) == 0)
        {
          gchar *before = g_strndup (text, (gsize) (p - text));
          gint   at = tui_width (before) - left;

          if (at >= 0 && at + tui_width (piece) <= cells)
            {
              wattrset (window, COLOR_PAIR (UI_FOUND));
              mvwaddstr (window, y, x + at, piece);
              wattrset (window, A_NORMAL);
            }
          g_free (before);
        }
      g_free (piece_folded);
      g_free (piece);
    }
  g_free (folded);
}

void
ui_frame (WINDOW *window, gint y, gint x, gint height, gint width)
{
  gint i;

  if (height < 2 || width < 2)
    return;
  mvwaddstr (window, y, x, "╭");
  mvwaddstr (window, y + height - 1, x, "╰");
  for (i = 1; i < width - 1; i++)
    {
      mvwaddstr (window, y, x + i, "─");
      mvwaddstr (window, y + height - 1, x + i, "─");
    }
  mvwaddstr (window, y, x + width - 1, "╮");
  mvwaddstr (window, y + height - 1, x + width - 1, "╯");
  for (i = 1; i < height - 1; i++)
    {
      mvwaddstr (window, y + i, x, "│");
      mvwaddstr (window, y + i, x + width - 1, "│");
    }
}

WINDOW *
ui_box (const gchar *title, gint height, gint width, gint *inner_w)
{
  WINDOW *window;

  height = CLAMP (height, 3, LINES);
  width = CLAMP (width, 8, COLS);
  window = newwin (height, width, (LINES - height) / 2, (COLS - width) / 2);
  keypad (window, TRUE);
  werase (window);
  wattron (window, COLOR_PAIR (UI_FRAME));
  ui_frame (window, 0, 0, height, width);
  wattroff (window, COLOR_PAIR (UI_FRAME));
  if (title != NULL && width > 6)
    {
      gchar *shown = g_strdup_printf (" %s ", title);
      gint   cells = MIN (tui_width (shown), width - 4);

      wattron (window, A_BOLD);
      ui_put (window, 0, 2, shown, cells);
      wattroff (window, A_BOLD);
      g_free (shown);
    }
  if (inner_w != NULL)
    *inner_w = width - 4;
  return window;
}

/* The buttons in a row, the chosen one as the cursor is. */
static void
draw_buttons (WINDOW *window, gint y, gint width,
              const gchar *const *buttons, gint chosen)
{
  gint total = 0, x, i;

  for (i = 0; buttons[i] != NULL; i++)
    total += tui_width (buttons[i]) + 4 + (i > 0 ? 1 : 0);
  x = MAX (2, (width - total) / 2);
  for (i = 0; buttons[i] != NULL; i++)
    {
      gchar *label = g_strdup_printf ("[ %s ]", buttons[i]);
      gint   cells = MIN (tui_width (label), width - x - 1);

      if (i == chosen)
        wattron (window, COLOR_PAIR (UI_BAR) | A_BOLD);
      ui_put (window, y, x, label, cells);
      if (i == chosen)
        wattroff (window, COLOR_PAIR (UI_BAR) | A_BOLD);
      x += tui_width (label) + 1;
      g_free (label);
    }
}

/* The letter that chooses a button: its first. */
static gint
button_of_letter (const gchar *const *buttons, gunichar letter)
{
  gint i, found = -1;

  for (i = 0; buttons[i] != NULL; i++)
    if (g_unichar_tolower (g_utf8_get_char (buttons[i])) ==
        g_unichar_tolower (letter))
      {
        if (found >= 0)
          return -1;            /* two begin with it: neither */
        found = i;
      }
  return found;
}

gint
ui_choice (const gchar *title, const gchar *text, const gchar *detail,
           const gchar *const *buttons, gint preset)
{
  gint    chosen = preset, n_buttons = 0, result = -2;

  while (buttons[n_buttons] != NULL)
    n_buttons++;
  while (result == -2)
    {
      gint     width = MIN (COLS, 72), inner, y = 1;
      gchar  **lines = tui_wrap (text, width - 4);
      gchar  **more = detail != NULL ? tui_wrap (detail, width - 4) : NULL;
      gint     n_lines = (gint) g_strv_length (lines);
      gint     n_more = more != NULL ? (gint) g_strv_length (more) + 1 : 0;
      WINDOW  *window = ui_box (title, n_lines + n_more + 4, width, &inner);
      UiKey    key;
      gint     i, rows = getmaxy (window);

      for (i = 0; i < n_lines && y < rows - 3; i++)
        ui_put (window, y++, 2, lines[i], inner);
      if (more != NULL)
        {
          y++;
          wattron (window, A_DIM);
          for (i = 0; more[i] != NULL && y < rows - 3; i++)
            ui_put (window, y++, 2, more[i], inner);
          wattroff (window, A_DIM);
        }
      draw_buttons (window, rows - 2, width, buttons, chosen);
      wrefresh (window);
      ui_read_key (window, -1, &key);
      if (key.code == UI_KEY_ESC)
        result = -1;
      else if (key.code == KEY_ENTER || (key.code == 0 && key.ch == '\r') ||
               (key.code == 0 && key.ch == '\n'))
        result = chosen;
      else if (key.code == KEY_LEFT || key.code == KEY_BTAB)
        chosen = (chosen + n_buttons - 1) % n_buttons;
      else if (key.code == KEY_RIGHT || (key.code == 0 && key.ch == '\t'))
        chosen = (chosen + 1) % n_buttons;
      else if (key.code == 0 && button_of_letter (buttons, key.ch) >= 0)
        result = button_of_letter (buttons, key.ch);
      delwin (window);
      g_strfreev (lines);
      g_strfreev (more);
      /* KEY_RESIZE: drawn again in the new size. */
      touchwin (stdscr);
      wnoutrefresh (stdscr);
    }
  return result;
}

void
ui_message (const gchar *title, const gchar *text)
{
  const gchar *const ok[] = { _("OK"), NULL };

  ui_choice (title, text, NULL, ok, 0);
}

static gchar *
input (const gchar *title, const gchar *label, const gchar *initial,
       gboolean secret)
{
  GArray  *letters = g_array_new (FALSE, FALSE, sizeof (gunichar));
  gboolean fresh = initial != NULL && *initial != '\0';
  gboolean done = FALSE, ok = FALSE;
  guint    cursor;
  gint     left = 0;
  gchar   *result = NULL;

  if (initial != NULL)
    {
      gchar *valid = g_utf8_make_valid (initial, -1);
      const gchar *p;

      for (p = valid; *p != '\0'; p = g_utf8_next_char (p))
        {
          gunichar c = g_utf8_get_char (p);

          g_array_append_val (letters, c);
        }
      g_free (valid);
    }
  cursor = letters->len;
  curs_set (1);
  while (!done)
    {
      gint    width = MIN (COLS, 72), inner;
      gchar **lines = tui_wrap (label, width - 4);
      gint    n_lines = (gint) g_strv_length (lines);
      /* The question, the line, a row of air where there is one to spare,
       * and the two keys. */
      gint    air = LINES >= n_lines + 6 ? 1 : 0;
      WINDOW *window = ui_box (title, n_lines + 5 + air, width, &inner);
      gint    rows = getmaxy (window), y = 1, i, at = 0, cursor_at = 0;
      gint    field = rows - 3 - air;
      GString *text = g_string_new (NULL), *dots = g_string_new (NULL);
      gchar  *shown;
      UiKey   key;
      guint   k;

      for (i = 0; i < n_lines && y < field; i++)
        ui_put (window, y++, 2, lines[i], inner);
      /* Where the cursor is, in cells, and the line moved so that it shows. */
      for (k = 0; k < letters->len; k++)
        {
          gunichar c = g_array_index (letters, gunichar, k);

          if (k == cursor)
            cursor_at = at;
          g_string_append_unichar (text, c);
          g_string_append (dots, "•");
          at += secret ? 1
                : g_unichar_iswide (c) ? 2 : g_unichar_iszerowidth (c) ? 0 : 1;
        }
      if (cursor == letters->len)
        cursor_at = at;
      if (cursor_at < left)
        left = cursor_at;
      if (cursor_at >= left + inner)
        left = cursor_at - inner + 1;
      shown = tui_slice (secret ? dots->str : text->str, left, inner);
      /* The line to write on; what is there to begin with is selected, as
       * the next letter takes its place: only that, not the empty cells. */
      wattron (window, A_UNDERLINE);
      ui_put (window, field, 2, shown, inner);
      wattroff (window, A_UNDERLINE);
      if (fresh)
        {
          wattron (window, COLOR_PAIR (UI_BAR));
          mvwaddstr (window, field, 2, shown);
          wattroff (window, COLOR_PAIR (UI_BAR));
        }
      g_free (shown);
      {
        const gchar *const keys[] = { _("Enter"), _("confirm"),
                                      "Esc", _("cancel") };
        gint x = 2;

        for (k = 0; k < G_N_ELEMENTS (keys); k += 2)
          {
            if (x + tui_width (keys[k]) + 1 + tui_width (keys[k + 1]) >
                2 + inner)
              break;
            wattron (window, COLOR_PAIR (UI_FRAME) | A_BOLD);
            mvwaddstr (window, rows - 2, x, keys[k]);
            wattroff (window, COLOR_PAIR (UI_FRAME) | A_BOLD);
            x += tui_width (keys[k]) + 1;
            wattron (window, ui_faint ());
            mvwaddstr (window, rows - 2, x, keys[k + 1]);
            wattroff (window, ui_faint ());
            x += tui_width (keys[k + 1]) + 3;
          }
      }
      wmove (window, field, 2 + cursor_at - left);
      wrefresh (window);

      ui_read_key (window, -1, &key);
      if (key.code == UI_KEY_ESC)
        done = TRUE;
      else if (key.code == KEY_ENTER ||
               (key.code == 0 && (key.ch == '\r' || key.ch == '\n')))
        done = ok = TRUE;
      else if (key.code == KEY_LEFT)
        cursor -= cursor > 0, fresh = FALSE;
      else if (key.code == KEY_RIGHT)
        cursor += cursor < letters->len, fresh = FALSE;
      else if (key.code == KEY_HOME || (key.code == 0 && key.ch == 1))
        cursor = 0, fresh = FALSE;
      else if (key.code == KEY_END || (key.code == 0 && key.ch == 5))
        cursor = letters->len, fresh = FALSE;
      else if (key.code == KEY_BACKSPACE ||
               (key.code == 0 && (key.ch == 127 || key.ch == 8)))
        {
          if (fresh)
            g_array_set_size (letters, 0), cursor = 0;
          else if (cursor > 0)
            g_array_remove_index (letters, --cursor);
          fresh = FALSE;
        }
      else if (key.code == KEY_DC)
        {
          if (fresh)
            g_array_set_size (letters, 0), cursor = 0;
          else if (cursor < letters->len)
            g_array_remove_index (letters, cursor);
          fresh = FALSE;
        }
      else if (key.code == 0 && key.ch == 21)   /* Ctrl+U: empty the line */
        g_array_set_size (letters, 0), cursor = 0, fresh = FALSE;
      else if (key.code == 0 && !key.alt && g_unichar_isprint (key.ch))
        {
          if (fresh)
            g_array_set_size (letters, 0), cursor = 0;
          g_array_insert_val (letters, cursor, key.ch);
          cursor++;
          fresh = FALSE;
        }
      if (done && ok)
        result = g_strdup (text->str);
      /* A password does not stay in memory that was given back. */
      memset (text->str, 0, text->len);
      g_string_free (text, TRUE);
      g_string_free (dots, TRUE);
      g_strfreev (lines);
      delwin (window);
      touchwin (stdscr);
      wnoutrefresh (stdscr);
    }
  curs_set (0);
  g_array_unref (letters);
  return result;
}

gchar *
ui_input (const gchar *title, const gchar *label, const gchar *initial)
{
  return input (title, label, initial, FALSE);
}

gchar *
ui_password (const gchar *title, const gchar *label)
{
  return input (title, label, NULL, TRUE);
}

typedef struct {
  UiWork        work;
  gpointer      data;
  GCancellable *cancellable;
  gint          finished;
} Waited;

static gpointer
waited_thread (gpointer user_data)
{
  Waited *waited = user_data;

  waited->work (waited->data, waited->cancellable);
  g_atomic_int_set (&waited->finished, 1);
  return NULL;
}

void
ui_wait (const gchar *title, const gchar *line, UiWork work, gpointer data)
{
  Waited   waited = { work, data, g_cancellable_new (), 0 };
  GThread *thread = g_thread_new ("mc-wait", waited_thread, &waited);
  gint     ticks = 0;

  while (!g_atomic_int_get (&waited.finished))
    {
      UiKey key;

      if (++ticks > 3)
        ui_progress (title, line, NULL, -1, _("Esc stops"));
      if (ui_read_key (stdscr, 100, &key) && key.code == UI_KEY_ESC)
        g_cancellable_cancel (waited.cancellable);
    }
  g_thread_join (thread);
  g_object_unref (waited.cancellable);
  touchwin (stdscr);
  wnoutrefresh (stdscr);
}

gint
ui_find (const gchar *title, const UiFindItem *items, gint n_items)
{
  GString *typed = g_string_new (NULL);
  gint    *found = g_new (gint, MAX (1, n_items));
  gint     chosen = 0, top = 0, result = -2, i;

  while (result == -2)
    {
      gint    n = 0, rank, inner, rows, key_cells = 0;
      gint    width = MIN (COLS - 2, 68), height = MIN (LINES - 2, n_items + 6);
      WINDOW *window;
      UiKey   key;

      height = MIN (height, 18);
      /* Best first; those equally good as they are in the menus. */
      for (rank = 0; rank <= 2; rank++)
        for (i = 0; i < n_items; i++)
          {
            gchar *all = g_strjoin (" ", items[i].label,
                                    items[i].group != NULL ? items[i].group : "",
                                    items[i].others != NULL ? items[i].others : "",
                                    NULL);

            if (tui_match_rank (items[i].label, all, typed->str) == rank)
              found[n++] = i;
            g_free (all);
          }
      for (i = 0; i < n_items; i++)
        if (items[i].keys != NULL)
          key_cells = MAX (key_cells, tui_width (items[i].keys));
      chosen = CLAMP (chosen, 0, MAX (0, n - 1));
      window = ui_box (title, height, width, &inner);
      rows = getmaxy (window) - 6;
      if (chosen < top)
        top = chosen;
      if (chosen >= top + rows)
        top = chosen - rows + 1;
      top = CLAMP (top, 0, MAX (0, n - rows));

      wattrset (window, A_UNDERLINE);
      ui_put (window, 1, 2, "", inner);
      {
        gchar *shown = tui_width (typed->str) < inner
            ? g_strdup (typed->str) : tui_fit_end (typed->str, inner - 1);

        mvwaddstr (window, 1, 2, shown);
        wattrset (window, COLOR_PAIR (UI_BAR));
        waddstr (window, " ");              /* where the next letter goes */
        g_free (shown);
      }
      wattrset (window, A_NORMAL);
      for (i = 0; i < rows && top + i < n; i++)
        {
          const UiFindItem *item = &items[found[top + i]];
          gboolean          on = top + i == chosen;
          gint              group_w = item->group != NULL
                                          ? tui_width (item->group) + 2 : 0;
          gint              label_w = inner - key_cells - 2 - group_w;

          wattrset (window, on ? COLOR_PAIR (UI_BAR) | A_BOLD : A_NORMAL);
          ui_put (window, 3 + i, 1, "", inner + 2);
          ui_put (window, 3 + i, 2, item->label, label_w);
          if (!on)
            {
              gchar *fitted = tui_fit (item->label, label_w);

              ui_show_found (window, 3 + i, 2, fitted, 0, label_w, typed->str);
              g_free (fitted);
            }
          wattrset (window, on ? COLOR_PAIR (UI_BAR) : ui_faint ());
          if (item->group != NULL)
            mvwaddstr (window, 3 + i, 2 + label_w + 2, item->group);
          if (item->keys != NULL)
            mvwaddstr (window, 3 + i, 2 + inner - tui_width (item->keys),
                       item->keys);
          wattrset (window, A_NORMAL);
        }
      wattrset (window, ui_faint ());
      if (n == 0)
        ui_put (window, 3, 2, _("No command like this"), inner);
      else if (items[found[chosen]].note != NULL)
        ui_put (window, getmaxy (window) - 2, 2, items[found[chosen]].note,
                inner);
      wattrset (window, A_NORMAL);
      wrefresh (window);

      ui_read_key (window, -1, &key);
      if (key.code == UI_KEY_ESC || key.code == KEY_F (10) ||
          key.code == KEY_F (9))
        result = -1;
      else if (key.code == KEY_ENTER ||
               (key.code == 0 && (key.ch == '\r' || key.ch == '\n')))
        {
          if (n > 0)
            result = found[chosen];
        }
      else if (key.code == KEY_UP)
        chosen--;
      else if (key.code == KEY_DOWN)
        chosen++;
      else if (key.code == KEY_PPAGE)
        chosen -= rows;
      else if (key.code == KEY_NPAGE)
        chosen += rows;
      else if (key.code == KEY_BACKSPACE ||
               (key.code == 0 && (key.ch == 127 || key.ch == 8)))
        {
          if (typed->len > 0)
            g_string_truncate (typed, (gsize) (g_utf8_find_prev_char (
                typed->str, typed->str + typed->len) - typed->str));
          chosen = 0;
        }
      else if (key.code == 0 && key.ch == 21)     /* Ctrl+U */
        g_string_truncate (typed, 0), chosen = 0;
      else if (key.code == 0 && !key.alt && g_unichar_isprint (key.ch))
        g_string_append_unichar (typed, key.ch), chosen = 0;
      delwin (window);
      touchwin (stdscr);
      wnoutrefresh (stdscr);
    }
  g_free (found);
  g_string_free (typed, TRUE);
  return result;
}

gint
ui_pick (const gchar *title, const gchar *const *items,
         const gchar *const *keys, gint n_items, gint preset)
{
  gint chosen = CLAMP (preset, 0, MAX (0, n_items - 1)), top = 0;
  gint result = -2;

  if (n_items <= 0)
    return -1;
  while (result == -2)
    {
      gint    widest = tui_width (title) + 4, key_cells = 0, i;
      gint    height, width, inner, rows;
      WINDOW *window;
      UiKey   key;

      for (i = 0; i < n_items; i++)
        {
          widest = MAX (widest, tui_width (items[i]));
          if (keys != NULL && keys[i] != NULL)
            key_cells = MAX (key_cells, tui_width (keys[i]));
        }
      if (key_cells > 0)
        widest += key_cells + 2;
      height = MIN (n_items + 2, LINES - 2);
      width = MIN (widest + 4, COLS - 2);
      window = ui_box (title, height, width, &inner);
      rows = getmaxy (window) - 2;
      if (chosen < top)
        top = chosen;
      if (chosen >= top + rows)
        top = chosen - rows + 1;
      for (i = 0; i < rows && top + i < n_items; i++)
        {
          gint item = top + i;

          if (item == chosen)
            wattron (window, COLOR_PAIR (UI_BAR));
          ui_put (window, 1 + i, 1, "", inner + 2);
          ui_put (window, 1 + i, 2, items[item],
                  inner - (key_cells > 0 ? key_cells + 2 : 0));
          if (keys != NULL && keys[item] != NULL)
            {
              if (item != chosen)
                wattron (window, A_DIM);
              ui_put (window, 1 + i, 2 + inner - key_cells, keys[item],
                      key_cells);
              if (item != chosen)
                wattroff (window, A_DIM);
            }
          if (item == chosen)
            wattroff (window, COLOR_PAIR (UI_BAR));
        }
      wrefresh (window);
      ui_read_key (window, -1, &key);
      if (key.code == UI_KEY_ESC || key.code == KEY_F (10) ||
          key.code == KEY_F (9))
        result = -1;
      else if (key.code == KEY_ENTER ||
               (key.code == 0 && (key.ch == '\r' || key.ch == '\n')))
        result = chosen;
      else if (key.code == KEY_UP)
        chosen = MAX (0, chosen - 1);
      else if (key.code == KEY_DOWN)
        chosen = MIN (n_items - 1, chosen + 1);
      else if (key.code == KEY_PPAGE)
        chosen = MAX (0, chosen - rows);
      else if (key.code == KEY_NPAGE)
        chosen = MIN (n_items - 1, chosen + rows);
      else if (key.code == KEY_HOME)
        chosen = 0;
      else if (key.code == KEY_END)
        chosen = n_items - 1;
      else if (key.code == 0 && !key.alt && g_unichar_isprint (key.ch))
        {
          /* A letter: the next item that begins with it. */
          for (i = 1; i <= n_items; i++)
            {
              gint item = (chosen + i) % n_items;

              if (g_unichar_tolower (g_utf8_get_char (items[item])) ==
                  g_unichar_tolower (key.ch))
                {
                  chosen = item;
                  break;
                }
            }
        }
      delwin (window);
      touchwin (stdscr);
      wnoutrefresh (stdscr);
    }
  return result;
}

/* ---- the menus ------------------------------------------------------------ */

static gint
menu_x (const UiMenu *menus, gint index)
{
  gint x = 1, i;

  for (i = 0; i < index; i++)
    x += tui_width (_(menus[i].title)) + 2;
  return x;
}

gint
ui_menu_at (const UiMenu *menus, gint n_menus, gint x)
{
  gint i;

  for (i = 0; i < n_menus; i++)
    if (x >= menu_x (menus, i) && x < menu_x (menus, i + 1))
      return i;
  return -1;
}

void
ui_menu_bar (const UiMenu *menus, gint n_menus, gint open, const gchar *note,
             gboolean note_is_error)
{
  gint end = menu_x (menus, n_menus), i;

  attrset (ui_band (UI_DESK));
  ui_put (stdscr, 0, 0, "", COLS);
  attrset (A_NORMAL);
  for (i = 0; i < n_menus; i++)
    {
      gchar *title = g_strdup_printf (" %s ", _(menus[i].title));
      /* The open one wears the colour of the cursor. */
      attr_t look = i == open ? (COLOR_PAIR (UI_BAR) | A_BOLD)
                                : ui_band (UI_DESK);

      attrset (look);
      if (menu_x (menus, i) + tui_width (title) <= COLS)
        mvaddstr (0, menu_x (menus, i), title);
      attrset (A_NORMAL);
      g_free (title);
    }
  /* At the right: what was just done, or how to get in here. */
  if (COLS - end - 3 > 8)
    {
      gboolean said = note != NULL && *note != '\0';
      gint     room = COLS - end - 3;
      const gchar *hint = _("Esc: menus   Ctrl+P: find a command");
      gchar   *text;
      gint     cells;
      attr_t   look = !said ? ui_band (UI_DESK_FAINT)
                    : ui_band (note_is_error ? UI_DESK_ALERT : UI_DESK) | A_BOLD;

      /* Whole, or the short one: half a hint tells nothing. */
      if (tui_width (hint) + 2 > room)
        hint = _("Esc: menus");
      text = g_strdup_printf (" %s ", said ? note : hint);
      cells = MIN (tui_width (text), room);
      if (open < 0 || said)
        {
          attrset (look);
          ui_put (stdscr, 0, COLS - 1 - cells, text, cells);
          attrset (A_NORMAL);
        }
      g_free (text);
    }
}

/* The next item from `from`, `step` at a time, that is not a line. */
static gint
menu_next (const UiMenu *menu, gint from, gint step)
{
  gint i, at = from;

  for (i = 0; i < menu->n_items; i++)
    {
      at = (at + step + menu->n_items) % menu->n_items;
      if (menu->items[at].label != NULL)
        return at;
    }
  return from;
}

gint
ui_menu_run (const UiMenu *menus, gint n_menus, gint *open)
{
  gint result = -1, chosen = -1;

  *open = CLAMP (*open, 0, n_menus - 1);
  while (result == -1)
    {
      const UiMenu *menu = &menus[*open];
      gint    widest = 0, key_cells = 0, width, height, x, i;
      WINDOW *window;
      UiKey   key;

      if (chosen < 0 || chosen >= menu->n_items ||
          menu->items[chosen].label == NULL)
        chosen = menu_next (menu, -1, 1);
      for (i = 0; i < menu->n_items; i++)
        {
          if (menu->items[i].label != NULL)
            widest = MAX (widest, tui_width (_(menu->items[i].label)));
          if (menu->items[i].keys != NULL)
            key_cells = MAX (key_cells, tui_width (menu->items[i].keys));
        }
      width = MIN (COLS, widest + (key_cells > 0 ? key_cells + 3 : 0) + 4);
      height = MIN (LINES - 1, menu->n_items + 2);
      x = CLAMP (menu_x (menus, *open) - 1, 0, MAX (0, COLS - width));
      ui_menu_bar (menus, n_menus, *open, NULL, FALSE);
      wnoutrefresh (stdscr);
      window = newwin (height, width, 1, x);
      keypad (window, TRUE);
      werase (window);
      wattrset (window, ui_band (UI_MENU_FRAME));
      ui_frame (window, 0, 0, height, width);
      wattrset (window, A_NORMAL);
      for (i = 0; i < height - 2; i++)
        {
          const UiMenuItem *item = &menu->items[i];

          if (item->label == NULL)
            {
              gint j;

              /* a light line, that does not reach the frame */
              wattrset (window, ui_band (UI_MENU));
              ui_put (window, 1 + i, 1, "", width - 2);
              wattrset (window, ui_band (UI_MENU_RULE));
              wmove (window, 1 + i, 2);
              for (j = 2; j < width - 2; j++)
                waddstr (window, "─");
              wattrset (window, A_NORMAL);
              continue;
            }
          wattrset (window, i == chosen ? COLOR_PAIR (UI_BAR) | A_BOLD
                                        : ui_band (UI_MENU));
          ui_put (window, 1 + i, 1, "", width - 2);
          ui_put (window, 1 + i, 2, _(item->label),
                  width - 4 - (key_cells > 0 ? key_cells + 3 : 0));
          if (item->keys != NULL)
            {
              /* against the right edge, stepping back */
              if (i != chosen)
                wattrset (window, ui_band (UI_MENU_FAINT));
              mvwaddstr (window, 1 + i,
                         MAX (2, width - 2 - tui_width (item->keys)),
                         item->keys);
            }
          wattrset (window, A_NORMAL);
        }
      wrefresh (window);
      ui_read_key (window, -1, &key);
      if (key.code == UI_KEY_ESC || key.code == KEY_F (9) ||
          key.code == KEY_F (10) || key.code == KEY_RESIZE)
        result = 0;
      else if (key.code == KEY_ENTER ||
               (key.code == 0 && (key.ch == '\r' || key.ch == '\n')))
        result = menu->items[chosen].id;
      else if (key.code == KEY_UP)
        chosen = menu_next (menu, chosen, -1);
      else if (key.code == KEY_DOWN)
        chosen = menu_next (menu, chosen, 1);
      else if (key.code == KEY_HOME)
        chosen = menu_next (menu, -1, 1);
      else if (key.code == KEY_END)
        chosen = menu_next (menu, 0, -1);
      else if (key.code == KEY_LEFT || key.code == KEY_RIGHT)
        {
          *open = (*open + (key.code == KEY_LEFT ? -1 : 1) + n_menus) % n_menus;
          chosen = -1;
        }
      else if (key.code == KEY_MOUSE)
        {
          MEVENT event;

          if (getmouse (&event) == OK && (event.bstate & BUTTON1_PRESSED))
            {
              gint other = event.y == 0
                  ? ui_menu_at (menus, n_menus, event.x) : -1;
              gint row = event.y - 2;

              if (other >= 0 && other != *open)
                {
                  *open = other;
                  chosen = -1;
                }
              else if (event.y >= 2 && row < height - 2 && event.x > x &&
                       event.x < x + width - 1 &&
                       menu->items[row].label != NULL)
                result = menu->items[row].id;
              else
                result = 0;
            }
        }
      else if (key.code == 0 && !key.alt && g_unichar_isprint (key.ch))
        {
          /* A letter: the next item that begins with it. */
          gint at = chosen;

          for (i = 0; i < menu->n_items; i++)
            {
              at = menu_next (menu, at, 1);
              if (g_unichar_tolower (g_utf8_get_char (_(menu->items[at].label))) ==
                  g_unichar_tolower (key.ch))
                {
                  chosen = at;
                  break;
                }
            }
        }
      delwin (window);
      touchwin (stdscr);
      wnoutrefresh (stdscr);
    }
  return result;
}

void
ui_progress (const gchar *title, const gchar *line, const gchar *amount,
             gdouble fraction, const gchar *hint)
{
  gint    width = MIN (COLS, 64), inner;
  WINDOW *window = ui_box (title, 7, width, &inner);
  gint    filled, i;

  ui_put (window, 1, 2, line != NULL ? line : "", inner);
  wattron (window, ui_faint ());
  ui_put (window, 2, 2, amount != NULL ? amount : "", inner);
  wattroff (window, ui_faint ());
  if (fraction >= 0)
    {
      /* A line that fills up, and how far it is in figures. */
      gchar *percent = g_strdup_printf ("%3d%%", (gint) (CLAMP (fraction, 0.0,
                                                                1.0) * 100));
      gint   cells = MAX (1, inner - 5);

      filled = (gint) (CLAMP (fraction, 0.0, 1.0) * cells + 0.5);
      wattron (window, COLOR_PAIR (UI_FRAME) | A_BOLD);
      for (i = 0; i < filled; i++)
        mvwaddstr (window, 3, 2 + i, "━");
      wattroff (window, COLOR_PAIR (UI_FRAME) | A_BOLD);
      wattron (window, ui_rule ());
      for (i = filled; i < cells; i++)
        mvwaddstr (window, 3, 2 + i, "─");
      wattroff (window, ui_rule ());
      mvwaddstr (window, 3, 2 + inner - 4, percent);
      g_free (percent);
    }
  wattron (window, ui_faint ());
  ui_put (window, 5, 2, hint != NULL ? hint : "", inner);
  wattroff (window, ui_faint ());
  wrefresh (window);
  delwin (window);
}
