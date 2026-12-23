/* plugin-i18n.h - the language of the interface, for the plugins of this
 * folder: the texts are in po/, with those of the program. */
#ifndef PLUGIN_I18N_H
#define PLUGIN_I18N_H

#include <glib.h>

#define _(text)  plugin_translate (text)
#define N_(text) text

/* The program's `translate`, once mc_plugin_init() has put it here; before,
 * and in the tests of the parts alone, the text itself. */
extern const gchar *(*plugin_translate) (const gchar *text) G_GNUC_FORMAT (1);

#endif
