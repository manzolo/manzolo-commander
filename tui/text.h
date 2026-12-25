/* text.h - names, sizes and dates as a terminal shows them: in cells, where
 * a letter may take two (CJK) or none (an accent laid over the one before).
 * No curses here. */
#ifndef MANZOLO_COMMANDER_TUI_TEXT_H
#define MANZOLO_COMMANDER_TUI_TEXT_H

#include <glib.h>

/* How many cells the text takes. What is not UTF-8 counts one per byte. */
gint tui_width (const gchar *text);

/* The text in exactly `cells` cells: cut with "…" at the end when it is
 * longer, filled with spaces when it is shorter. What cannot be printed
 * (a tab, a new line in a name) becomes "?". To be freed. */
gchar *tui_fit (const gchar *text, gint cells);

/* The same, keeping the end and not the beginning: for a path, whose last
 * folders say where one is. */
gchar *tui_fit_end (const gchar *text, gint cells);

/* The same, the text at the right of the cells: for numbers. */
gchar *tui_fit_right (const gchar *text, gint cells);

/* What is seen of the text through a window of `cells` cells that begins
 * `skip` cells in: for a line longer than the screen, moved sideways. Not
 * filled with spaces. To be freed. */
gchar *tui_slice (const gchar *text, gint skip, gint cells);

/* The text in lines of at most `cells` cells, broken at the spaces (inside a
 * word only when it is longer than a line) and at every new line. To be
 * freed with g_strfreev(). */
gchar **tui_wrap (const gchar *text, gint cells);

/* How well what one typed finds a command: every word of it must be in `all`
 * (whatever the case). 0 when `label` begins with it, 1 when a word of the
 * label does, 2 for the rest; -1 when it is not found. */
gint tui_match_rank (const gchar *label, const gchar *all,
                     const gchar *typed);

/* "1.4 MB", "2 MB", in at most 9 cells. To be freed. */
gchar *tui_format_size (guint64 bytes);

/* "2026-12-25 02:08", or the day alone; "" for 0. To be freed. */
gchar *tui_format_date (gint64 mtime, gboolean with_time);

#endif
