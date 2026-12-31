/* shellpane.h - the terminal inside the window, under the panels (F12): one
 * shell, in the terminal widget of GNOME (VTE). The library is looked for
 * when the terminal is first asked for: without it the program works all
 * the same, and F12 opens the terminal of the desktop as it did. Not on
 * Windows, where VTE does not exist. (terminal.h is the other one: which
 * program to start in a window of its own.) */
#ifndef MC_SHELLPANE_H
#define MC_SHELLPANE_H

#include <gtk/gtk.h>

#ifdef G_OS_UNIX

typedef struct _McShellPane McShellPane;

/* The shell ended, by itself ("exit") or because it did not start (`error`,
 * else NULL). */
typedef void (*McShellPaneEnded) (const GError *error, gpointer user_data);

/* Is the library there? */
gboolean mc_shell_pane_available (void);

/* NULL if the library is missing. `close_action` is what its close button
 * does ("win.shell"). Freed together with its widget. */
McShellPane *mc_shell_pane_new        (const gchar *close_action,
                                       McShellPaneEnded ended,
                                       gpointer user_data);
GtkWidget   *mc_shell_pane_get_widget (McShellPane *p);

/* Starts `shell` in `folder`, unless there is one already. */
void mc_shell_pane_start (McShellPane *p, const gchar *shell,
                          const gchar *folder);

/* Is there a shell, and is a program running in it in place of the prompt? */
gboolean mc_shell_pane_is_running (McShellPane *p);
gboolean mc_shell_pane_is_busy    (McShellPane *p);

/* Where the shell is now; NULL without one, or if the system does not say.
 * Free with g_free(). */
gchar *mc_shell_pane_get_folder (McShellPane *p);

/* Takes the shell to `folder` with a "cd" at its prompt, as if typed. Not
 * while a program is running in it, and not when it is there already:
 * FALSE then. A shell just started gets it when its prompt is there. */
gboolean mc_shell_pane_go_to (McShellPane *p, const gchar *folder);

/* The line mc_shell_pane_go_to() writes for `folder`, Enter included. Free
 * with g_free(). */
gchar *mc_shell_pane_line_for (const gchar *folder);

void     mc_shell_pane_grab_focus (McShellPane *p);
gboolean mc_shell_pane_has_focus  (McShellPane *p);
void     mc_shell_pane_copy       (McShellPane *p);
void     mc_shell_pane_paste      (McShellPane *p);

#endif
#endif
