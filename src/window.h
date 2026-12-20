/* window.h - the main window: two panels side by side and the commands
 * that work between them. */
#ifndef MANZOLO_COMMANDER_WINDOW_H
#define MANZOLO_COMMANDER_WINDOW_H

#include <gtk/gtk.h>

GtkWidget *mc_window_new (GtkApplication *app);

/* Applies the current view settings (hidden files, previews and activity). */
void mc_window_apply_settings (GtkWidget *window);

/* Lists both panels again. */
void mc_window_refresh (GtkWidget *window);

/* The left (0) or the right (1) panel, a McPanel* (see panel.h). */
gpointer mc_window_get_panel (GtkWidget *window, gint side);

/* Records a completed operation or failure, on the main thread. */
void mc_window_log_activity (GtkWidget *window, const gchar *message);

/* The notice shown now at the bottom of the window, or NULL. */
const gchar *mc_window_get_notice (GtkWidget *window);

/* How the window opens a file with its program and starts the editor. The
 * tests put recorders here, so that nothing is launched; NULL puts back
 * the real ones. */
typedef struct {
  gboolean (*open_with) (GAppInfo *app, const gchar *uri, GError **error);
  gboolean (*spawn)     (gchar **argv, GError **error);
} McLaunchHooks;
void mc_window_set_launch_hooks (const McLaunchHooks *hooks);

/* TRUE while a copy, a move or a delete is running. */
gboolean mc_window_is_busy (GtkWidget *window);

/* For the tests: how many bookmarks the bar has, and the McPreview* of a
 * side (0 left, 1 right). */
guint    mc_window_get_n_bookmarks (GtkWidget *window);
gpointer mc_window_get_preview     (GtkWidget *window, gint side);
/* The McPreview* below both panels, NULL while hidden. */
gpointer mc_window_get_preview_box (GtkWidget *window);

#endif
