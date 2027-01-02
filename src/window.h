/* window.h - the main window: two panels side by side and the commands
 * that work between them. */
#ifndef MANZOLO_COMMANDER_WINDOW_H
#define MANZOLO_COMMANDER_WINDOW_H

#include <gtk/gtk.h>

#include "mc-plugin.h"

GtkWidget *mc_window_new (GtkApplication *app);

/* For the tests: who gets the menus of the places and of the toolbar, in place
 * of the screen. NULL: the screen again. */
void mc_window_set_menu_observer (void (*observer) (GtkWidget *menu));

/* The drawing of a button of the toolbar (see toolitems.h). */
GtkWidget *mc_window_tool_icon (const gchar *name);

/* Applies the current view settings (hidden files, previews and activity). */
void mc_window_apply_settings (GtkWidget *window);

/* Lists both panels again. */
void mc_window_refresh (GtkWidget *window);

/* Shows a location asked for from outside (the command line, another
 * program): a folder is opened; with `item`, the folder that holds it is
 * opened with the cursor on it, and with `properties` its Properties come
 * up too. `side` is the panel (0 left, 1 right), or -1 for the active one. */
void mc_window_show_location (GtkWidget *window, gint side, const gchar *uri,
                              gboolean item, gboolean properties);

gboolean mc_window_leave_location (GtkWidget *window, const gchar *uri);

/* Where the bar's disks and places come from: GIO's volume monitor, or
 * (for the tests) a function that returns a GPtrArray of McDrive*.
 * NULL puts back the monitor. mc_window_refresh_drives() reads it again. */
void mc_window_set_drives_source (GPtrArray *(*source) (void));

/* What the right button offers on the drive at that place of the bar (for
 * the tests). Free with g_object_unref(). */
GMenuModel *mc_window_get_drive_menu (GtkWidget *window, guint index);

/* What the right button would offer now, on the active panel's cursor (for
 * the tests). Free with g_object_unref(). */
GMenuModel *mc_window_get_context_model (GtkWidget *window);

/* How many times coming back to the window read the panels again. */
guint mc_window_get_focus_refreshes (GtkWidget *window);

/* For the tests: called at each tick of a copy's progress bar with what it
 * shows. NULL to stop. */
void mc_window_set_job_observer (void (*observer) (gdouble fraction,
                                                  const gchar *text));
void mc_window_refresh_drives    (GtkWidget *window);

/* The left (0) or the right (1) panel, a McPanel* (see panel.h). */
gpointer mc_window_get_panel (GtkWidget *window, gint side);

/* Asks for the password of a place that is locked (see McVfsLock), and tries
 * it. Without `contents`, going in only to see the names is an answer too.
 * TRUE if the place can be read now, or was not locked. */
gboolean mc_window_unlock (GtkWidget *window, const gchar *uri,
                           gboolean contents);

/* For the plugins: a sheet over the panels, NULL if one is there already;
 * what is selected, told under its title; the folder of the other panel. */
McSheet *mc_window_sheet_new      (GtkWidget *window, const gchar *icon,
                                   const gchar *title);
void     mc_window_describe       (McSheet *sheet, const McSelection *selection);
gchar   *mc_window_other_location (GtkWidget *window);

/* Records a completed operation or failure, on the main thread. */
void mc_window_log_activity (GtkWidget *window, const gchar *message);

/* The notice shown now at the bottom of the window, or NULL. */
const gchar *mc_window_get_notice (GtkWidget *window);

/* The window that finds files (a McSearchDialog*), made the first time. */
gpointer mc_window_get_search (GtkWidget *window);

/* How the window opens a file with its program and starts the editor. The
 * tests put recorders here, so that nothing is launched; NULL puts back
 * the real ones. */
typedef struct {
  gboolean (*open_with) (GAppInfo *app, const gchar *uri, GError **error);
  gboolean (*spawn)     (gchar **argv, const gchar *cwd, GError **error);
} McLaunchHooks;
void mc_window_set_launch_hooks (const McLaunchHooks *hooks);

/* Another window in the place of this one, which is destroyed: in the language
 * of now, on the same folders. Not while it is busy or asking something: the
 * other function tells, and shows why not. */
GtkWidget *mc_window_replace     (GtkWidget *window);
gboolean   mc_window_can_replace (GtkWidget *window);

/* TRUE while a copy, a move or a delete is running. */
gboolean mc_window_is_busy (GtkWidget *window);

/* For the tests: how many bookmarks the bar has, and the McPreview* of a
 * side (0 left, 1 right). */
guint    mc_window_get_n_bookmarks (GtkWidget *window);
gpointer mc_window_get_preview     (GtkWidget *window, gint side);
/* The McPreview* below both panels, NULL while hidden. */
gpointer mc_window_get_preview_box (GtkWidget *window);
/* The terminal under the panels (McShellPane*): NULL until F12 asked for it. */
gpointer mc_window_get_shell       (GtkWidget *window);

#endif
