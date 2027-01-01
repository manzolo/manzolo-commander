/* altmenu.h - Alt pressed and let go by itself opens the menu bar. GTK has
 * only F10 for that, which here quits. */
#ifndef MANZOLO_COMMANDER_ALTMENU_H
#define MANZOLO_COMMANDER_ALTMENU_H

#include <gtk/gtk.h>

/* `may` tells whether the menus can be opened now. */
void mc_alt_menu_attach (GtkWidget *window, gboolean (*may) (gpointer data),
                         gpointer data);

#endif
