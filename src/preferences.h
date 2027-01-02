/* preferences.h - Edit > Preferences…: how the program looks, what it shows
 * and the programs it starts, in one window. */
#ifndef MANZOLO_COMMANDER_PREFERENCES_H
#define MANZOLO_COMMANDER_PREFERENCES_H

#include <gtk/gtk.h>

/* Opens the window, or brings it to the front. Each choice takes effect at
 * once, through the actions of `app` or in settings_get(). */
void     mc_preferences_show (GtkApplication *app, GtkWindow *parent);

/* The page of the buttons of the toolbar in front, if they are open. */
void     mc_preferences_show_toolbar (void);
gboolean mc_preferences_are_open (void);
/* Says again what is chosen: for a choice that was refused. */
void     mc_preferences_refresh (void);

#endif
