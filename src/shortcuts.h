/* shortcuts.h - the window with all the keys (F1), and a field to look for
 * one. */
#ifndef MANZOLO_COMMANDER_SHORTCUTS_H
#define MANZOLO_COMMANDER_SHORTCUTS_H

#include <gtk/gtk.h>

/* The keys are asked of the application: what is written is what works. */
void mc_shortcuts_show (GtkWindow *parent);

/* For the tests: whether the window tells of this action. */
gboolean mc_shortcuts_has (const gchar *action);

#endif
