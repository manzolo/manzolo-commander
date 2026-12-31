/* dates.h - how the panels write when a file was last changed. */
#ifndef MANZOLO_COMMANDER_DATES_H
#define MANZOLO_COMMANDER_DATES_H

#include <glib.h>

typedef struct {
  const gchar *id;      /* as the settings keep it */
  const gchar *label;   /* an example, to be translated */
} McDateStyle;

extern const McDateStyle mc_date_styles[];
extern const guint       mc_n_date_styles;

/* The style of that id; the first one (numbers, as ever) for NULL or an id
 * that is not known. Never NULL. */
const McDateStyle *mc_date_style_find (const gchar *id);

/* `mtime` (seconds, local time) written in the style `id`, in the language
 * of the interface; "" for 0. `now` is the moment "today" is counted from:
 * NULL for the real one.
 *   "iso"    2025-10-06 16:31
 *   "words"  6 Oct 2025, 16:31
 *   "near"   Today 16:31, Yesterday 19:14, 6 Oct, 16:31 in this year,
 *            6 Oct 2025 before */
gchar *mc_date_text (gint64 mtime, const gchar *id, GDateTime *now);

#endif
