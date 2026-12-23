/* terminal.h - which terminal to open in a folder. */
#ifndef MANZOLO_COMMANDER_TERMINAL_H
#define MANZOLO_COMMANDER_TERMINAL_H

#include <glib.h>

/* The command that opens one in `dir`, to be started from there: the one of
 * the settings (a program, with arguments if it takes them) or, when that is
 * NULL or not installed, the desktop's, or a known one. NULL: none was
 * found. To be freed with g_strfreev(). */
gchar **mc_terminal_command (const gchar *setting, const gchar *dir);

/* `argument` as it is written in a command line of Windows: in quotes, the
 * backslashes doubled where they would take a quote with them ("C:\\"). To
 * be freed with g_free(). */
gchar *mc_terminal_quote (const gchar *argument);

#endif
