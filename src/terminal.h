/* terminal.h - which terminal to open in a folder. */
#ifndef MANZOLO_COMMANDER_TERMINAL_H
#define MANZOLO_COMMANDER_TERMINAL_H

#include <glib.h>

/* The command that opens one in `dir`, to be started from there: the one of
 * the settings (a program, with arguments if it takes them) or, when that is
 * NULL or not installed, the desktop's, or a known one. NULL: none was
 * found. To be freed with g_strfreev(). */
gchar **mc_terminal_command (const gchar *setting, const gchar *dir);

/* The same terminal, to run `command` in it. */
gchar **mc_terminal_command_running (const gchar *setting,
                                     const gchar *const *command);

/* The ssh that opens a shell in the folder of a server, "sftp://...": with the
 * key file `key` alone, if there is one. NULL: not such a place, or no ssh.
 * To be freed with g_strfreev(). */
gchar **mc_terminal_ssh (const gchar *uri, const gchar *key);

/* The key that SSH Places keeps in `ini` for the server of `uri`; or NULL. */
gchar *mc_terminal_saved_key (const gchar *ini, const gchar *uri);

/* "sftp://..." of a folder that SSH Places has mounted with sshfs; or NULL. */
gchar *mc_terminal_mounted_from (const gchar *path);

/* `argument` as it is written in a command line of Windows: in quotes, the
 * backslashes doubled where they would take a quote with them ("C:\\"). To
 * be freed with g_free(). */
gchar *mc_terminal_quote (const gchar *argument);

#endif
