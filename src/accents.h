/* accents.h - the colours the program can wear: one accent each, that the
 * style (app.c) uses in several strengths. */
#ifndef MANZOLO_COMMANDER_ACCENTS_H
#define MANZOLO_COMMANDER_ACCENTS_H

#include <glib.h>

typedef struct {
  const gchar *id;              /* in the settings */
  const gchar *label;           /* to be translated */
  const gchar *colour;          /* "#rrggbb", white is read on it; NULL: the
                                 * one of the desktop's theme */
} McAccent;

/* The first is the one the program comes with. */
extern const McAccent mc_accents[];
extern const guint    mc_n_accents;

/* The one with this id; the first for NULL or one there is not. */
const McAccent *mc_accent_find (const gchar *id);

#endif
