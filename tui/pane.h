/* pane.h - one of the two lists of files: what is in a folder, in which
 * order, where the cursor is and what is marked. No curses here: the screen
 * (main.c) draws it, the tests drive it without a terminal. */
#ifndef MANZOLO_COMMANDER_TUI_PANE_H
#define MANZOLO_COMMANDER_TUI_PANE_H

#include "vfs.h"

typedef struct {
  gchar       *uri;           /* the folder shown; NULL before the first */
  GPtrArray   *all;           /* McEntry*, everything in it */
  GPtrArray   *rows;          /* of `all`, what is shown, in order */
  gboolean     has_parent;    /* then the first row is ".." */
  GHashTable  *marked;        /* the names marked */
  gint         cursor;        /* a row; 0 is ".." when has_parent */
  gint         top;           /* the first row on the screen */
  McSortColumn sort;
  gboolean     descending;
  gboolean     show_hidden;
  gchar       *filter;        /* only the names that match; NULL: all */
} TuiPane;

TuiPane *tui_pane_new  (void);
void     tui_pane_free (TuiPane *pane);

/* Shows the folder at `uri`, the cursor on the item called `on` (NULL: the
 * first). FALSE with `error`, and the pane as it was, if it cannot be read. */
gboolean tui_pane_load (TuiPane *pane, const gchar *uri, const gchar *on,
                        GError **error);
/* Reads the same folder again: the cursor stays on its item, or near where
 * it was; what is marked and still there stays marked. If the folder is
 * gone, the nearest one above that is still there is shown. */
void     tui_pane_reload (TuiPane *pane);

/* The folder above, the cursor on the one just left. FALSE at the top. */
gboolean tui_pane_go_up (TuiPane *pane, GError **error);

/* How many rows, ".." included. */
gint           tui_pane_count (const TuiPane *pane);
/* The entry of a row; NULL for ".." and outside the list. */
const McEntry *tui_pane_entry (const TuiPane *pane, gint row);
/* The one under the cursor; NULL on "..". */
const McEntry *tui_pane_current (const TuiPane *pane);

/* Moves the cursor to a row, kept inside the list. */
void tui_pane_move_to (TuiPane *pane, gint row);
/* Onto the item of this name; FALSE if it is not shown. */
gboolean tui_pane_move_to_name (TuiPane *pane, const gchar *name);
/* Changes `top` so that the cursor is among `height` rows on the screen. */
void tui_pane_scroll (TuiPane *pane, gint height);

void tui_pane_set_sort   (TuiPane *pane, McSortColumn column,
                          gboolean descending);
void tui_pane_set_hidden (TuiPane *pane, gboolean show_hidden);

/* Shows only the names that match (as in namematch.h; "" matches all), or
 * all of them again with NULL. The cursor stays on its item if it is still
 * there, else it goes to the first that matches. Another folder has no
 * filter. */
void  tui_pane_set_filter (TuiPane *pane, const gchar *text);
/* How many there would be without the filter, ".." not counted. */
guint tui_pane_unfiltered (const TuiPane *pane);

/* Marks. ".." is never marked. What the filter hides keeps its mark, but
 * nothing here counts it, changes it or gives it to a command: only
 * tui_pane_marked_hidden() tells that it is there. */
gboolean tui_pane_is_marked   (const TuiPane *pane, gint row);
void     tui_pane_toggle_mark (TuiPane *pane, gint row);
/* Marks (or unmarks) the names that match, as in namematch.h; how many
 * changed. */
guint    tui_pane_mark_matching (TuiPane *pane, const gchar *pattern,
                                 gboolean mark);
void     tui_pane_invert_marks (TuiPane *pane);
void     tui_pane_clear_marks  (TuiPane *pane);
guint    tui_pane_marked_count (const TuiPane *pane);
guint    tui_pane_marked_hidden (const TuiPane *pane);
/* The bytes of the marked files; folders count nothing. */
guint64  tui_pane_marked_size  (const TuiPane *pane);

/* What a command works on: the marked items in the order shown, or the one
 * under the cursor when nothing is marked, not even behind the filter: then
 * there is nothing to work on. Copies (McEntry*), in an array
 * that frees them; empty on ".." with nothing marked. */
GPtrArray *tui_pane_targets (const TuiPane *pane);

/* The first row, from `from` on and round again, whose name begins with
 * `text` (or, failing that, holds it), whatever the case; -1 for none. */
gint tui_pane_find (const TuiPane *pane, const gchar *text, gint from);

#endif
