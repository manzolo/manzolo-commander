/* winshell.h - what Windows has windows of its own for: the Recycle Bin and
 * the properties of a file. Only built there. */
#ifndef MANZOLO_COMMANDER_WINSHELL_H
#define MANZOLO_COMMANDER_WINSHELL_H

#include <gio/gio.h>

/* Main thread only. FALSE, with `error`, if Windows would not. */
gboolean mc_shell_open_recycle_bin (GError **error);

/* `paths`: files and folders, all of the same folder. */
gboolean mc_shell_properties (GPtrArray *paths, GError **error);

#endif
