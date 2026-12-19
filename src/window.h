/* window.h - the main window: two panels side by side and the commands
 * that work between them. */
#ifndef MANZOLO_COMMANDER_WINDOW_H
#define MANZOLO_COMMANDER_WINDOW_H

#include <gtk/gtk.h>

GtkWidget *mc_window_new (GtkApplication *app);

/* Applies the current settings (hidden files) to both panels. */
void mc_window_apply_settings (GtkWidget *window);

/* Lists both panels again. */
void mc_window_refresh (GtkWidget *window);

/* The left (0) or the right (1) panel, a McPanel* (see panel.h). */
gpointer mc_window_get_panel (GtkWidget *window, gint side);

/* TRUE while a copy, a move or a delete is running. */
gboolean mc_window_is_busy (GtkWidget *window);

#endif
