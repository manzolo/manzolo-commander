/* i18n.h - the language of the interface: English, as in the sources, or one
 * of those in po/. It changes while the program runs. */
#ifndef MANZOLO_COMMANDER_I18N_H
#define MANZOLO_COMMANDER_I18N_H

#include <glib.h>

/* A text to show, and one only marked, translated where it is used. */
#define _(text)  mc_tr (text)
#define N_(text) text

/* The text in the language of the interface, or itself. Never freed, valid
 * as long as the program runs; from any thread. */
const gchar *mc_tr (const gchar *text) G_GNUC_FORMAT (1);

/* "en", "it"; anything else is English. GTK's own words follow it, where the
 * system has them. Main thread. */
void         mc_language_set (const gchar *language);
const gchar *mc_language_get (void);
/* Whether there is a translation, or it is English. */
gboolean     mc_language_exists (const gchar *language);

/* What po/po.py writes. */
typedef struct {
  const gchar *text, *translated;
} McText;

typedef struct {
  const gchar  *language;       /* NULL ends the list */
  const McText *texts;
} McCatalogue;

extern const McCatalogue mc_catalogues[];

#endif
