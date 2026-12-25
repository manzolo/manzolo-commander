/* ui.h - the screen of the terminal program: colours, keys, and the small
 * windows that ask and tell (a message, a choice, a line to type, a list). */
#ifndef MANZOLO_COMMANDER_TUI_UI_H
#define MANZOLO_COMMANDER_TUI_UI_H

#define NCURSES_WIDECHAR 1
#include <curses.h>
#include <gio/gio.h>

/* The pairs of colours. */
enum {
  UI_HEAD = 8,          /* the names of the columns */
  UI_RULE = 9,          /* the light lines */
  UI_BAR = 1,           /* the cursor */
  UI_FRAME,             /* the frame of the panel one is in */
  UI_MARK,              /* a marked row */
  UI_MARK_BAR,          /* (as UI_BAR: the dot tells a marked row there) */
  UI_LINK,
  UI_EXEC,
  UI_ERROR,
  UI_DIR = 10,          /* a folder */
  UI_FAINT,             /* what steps back: sizes, dates, hints */
  UI_OFF_BAR,           /* the cursor of the panel one is not in */
  UI_ALERT,             /* something went wrong, said in the bar */
  UI_FOUND,             /* what was looked for, in a text */
  UI_BAND,              /* the names of the columns, over a list */
  UI_BAND_TEXT,         /* what stands out on it */
  UI_TITLE_OFF,         /* the head of the panel one is not in (UI_BAR is
                         * that of the other) */
  UI_MENU,              /* the menu that is open */
  UI_MENU_FAINT,        /* its keys */
  UI_MENU_FRAME,
  UI_MENU_RULE,
  UI_DESK,              /* all that is around the panels: the menus, the
                         * room between, the keys at the bottom */
  UI_DESK_FAINT,
  UI_DESK_KEY,          /* what one presses, on it */
  UI_DESK_ALERT
};

/* Which colours go beside the terminal's own background, which is never
 * painted over: those made for a dark one, those for a light one, or only
 * what the terminal itself calls blue, green and so on, with its own text
 * for everything one has to read. */
typedef enum {
  UI_SCHEME_DARK, UI_SCHEME_LIGHT, UI_SCHEME_TERMINAL
} UiScheme;

/* What the terminal says of itself (COLORFGBG), where it says it: light
 * with a light background, else dark. Nothing is guessed from its name. */
UiScheme ui_scheme_guess (void);
/* Changes the colours while the program runs. */
void     ui_set_scheme   (UiScheme scheme);

/* The looks that are a colour in one scheme and something else in another,
 * or where there are few colours. */
attr_t ui_faint   (void);       /* sizes, dates, hints */
attr_t ui_rule    (void);       /* a light line, the frame one is not in */
attr_t ui_dir     (void);       /* the name of a folder */
/* UI_BAND..., UI_TITLE_OFF, UI_MENU... and UI_DESK...: other grounds, that set
 * what is around a list apart from the list itself. */
attr_t ui_band    (gint pair);
attr_t ui_off_bar (void);       /* where the other panel's cursor waits */

/* One key. `code` is one of curses' KEY_..., UI_KEY_ESC, or 0 for a letter,
 * which is then in `ch` (a control character too: 4 is Ctrl+D). `alt` when
 * Alt was held, or Esc pressed before. */
#define UI_KEY_ESC 0x1b
/* Alt with an arrow or a page key comes as that key, with `alt`. */
typedef struct {
  gint     code;
  gunichar ch;
  gboolean alt;
} UiKey;

/* `accent` is "#rrggbb", or NULL for the terminal's blue. */
void ui_init (const gchar *accent, UiScheme scheme);
void ui_done (void);
/* For a program that takes the terminal for a while (an editor, a shell). */
void ui_suspend (void);
void ui_resume  (void);

/* Waits for a key at most `wait_ms` (-1: for ever); FALSE if none came. */
gboolean ui_read_key (WINDOW *window, gint wait_ms, UiKey *key);

/* Writes `text` in exactly `cells` cells at (y, x), cut or filled. */
void ui_put (WINDOW *window, gint y, gint x, const gchar *text, gint cells);

/* Over `text`, written at (y, x) from its cell `left` on in `cells` cells:
 * every place where `wanted` is, in the colour of what was looked for. */
void ui_show_found (WINDOW *window, gint y, gint x, const gchar *text,
                    gint left, gint cells, const gchar *wanted);

/* A frame of `height` rows and `width` cells whose corner is at (y, x). Its
 * lines are letters of UTF-8, not the terminal's own drawing set, which
 * some terminals show as letters. */
void ui_frame (WINDOW *window, gint y, gint x, gint height, gint width);

/* A window in the middle of the screen, framed, with its title; at most as
 * big as the screen. `*inner_w` gets the cells inside the frame. */
WINDOW *ui_box (const gchar *title, gint height, gint width, gint *inner_w);

/* Tells something; any of Enter, Esc, Space closes it. */
void ui_message (const gchar *title, const gchar *text);

/* Asks: `buttons` ends with NULL. The button chosen, counted from 0, or -1
 * for Esc. `detail` may be NULL. */
gint ui_choice (const gchar *title, const gchar *text, const gchar *detail,
                const gchar *const *buttons, gint preset);

/* A line to type, which starts as `initial` (may be NULL): the first letter
 * typed replaces it, unless the cursor was moved first. What was typed, to
 * be freed, or NULL for Esc. */
gchar *ui_input (const gchar *title, const gchar *label,
                 const gchar *initial);

/* The same for a password: dots, and nothing to start from. */
gchar *ui_password (const gchar *title, const gchar *label);

/* Does `work` in another thread and waits for it, saying `line` if it lasts;
 * Esc cancels `cancellable`, which the work is to heed. */
typedef void (*UiWork) (gpointer data, GCancellable *cancellable);
void ui_wait (const gchar *title, const gchar *line, UiWork work,
              gpointer data);

/* The menus at the top of the screen. An item with no label is a line
 * between two groups. */
typedef struct {
  const gchar *label;           /* not translated yet; NULL: a line */
  const gchar *keys;            /* "F5", shown at the right; or NULL */
  gint         id;              /* what ui_menu_run() gives back: > 0 */
} UiMenuItem;

typedef struct {
  const gchar      *title;      /* not translated yet */
  const UiMenuItem *items;
  gint              n_items;
} UiMenu;

/* The bar, in the first row: `open` is the menu shown as open, or -1.
 * `note` is told at its right end, or NULL. */
void ui_menu_bar (const UiMenu *menus, gint n_menus, gint open,
                  const gchar *note, gboolean note_is_error);
/* The menu whose title is at column `x` of the bar, or -1. */
gint ui_menu_at (const UiMenu *menus, gint n_menus, gint x);
/* Opens menu `*open` under the bar; Left and Right go to the others, and
 * `*open` says which one was last. The id of the item chosen, or 0. */
gint ui_menu_run (const UiMenu *menus, gint n_menus, gint *open);

/* A list one searches by typing. */
typedef struct {
  const gchar *label;
  const gchar *keys;          /* at the right; or NULL */
  const gchar *group;         /* stepping back, before the keys; or NULL */
  const gchar *others;        /* other words that find it; or NULL */
  const gchar *note;          /* told below while it is the chosen one */
} UiFindItem;
/* The item, or -1 for Esc. */
gint ui_find (const gchar *title, const UiFindItem *items, gint n_items);

/* A list to choose from; `keys`, if not NULL, is shown at the right of each
 * item (may hold NULLs). The item, or -1 for Esc. */
gint ui_pick (const gchar *title, const gchar *const *items,
              const gchar *const *keys, gint n_items, gint preset);

/* What a long job is doing: redrawn at each call. `fraction` below 0 when
 * how far it is is not known. `hint` says how to stop it. */
void ui_progress (const gchar *title, const gchar *line, const gchar *amount,
                  gdouble fraction, const gchar *hint);

#endif
