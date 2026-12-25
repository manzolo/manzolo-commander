/* places.h - what the terminal program takes from the plugins of the one
 * with the window, without their windows: archives as folders (libarchive)
 * and the files of a server over SSH (libssh2), where it was built with
 * them; and the questions those places ask. */
#ifndef MANZOLO_COMMANDER_TUI_PLACES_H
#define MANZOLO_COMMANDER_TUI_PLACES_H

#include <glib.h>

/* Once, after mc_vfs_init(). */
void tui_places_register (void);

/* Before a folder is read. For a server not connected yet: connects, asking
 * whether to trust one never seen and for the password where the keys are
 * not enough. TRUE if the folder can be read now, or was never the matter;
 * FALSE if the person gave up, or it failed and was told. */
gboolean tui_places_prepare (const gchar *uri);

/* After a folder could not be read: if its place is closed by a password,
 * asks for it. TRUE if it is open now, and worth reading again. */
gboolean tui_places_unlock (const gchar *uri);

/* Whether servers can be reached from here. */
gboolean tui_places_has_ssh (void);

/* The connections kept, and a new one: the folder to go to, to be freed, or
 * NULL. `current` is where the panel is: on a server, leaving it is offered
 * too, and then `*left` is set and NULL comes back. */
gchar *tui_places_servers (const gchar *current, gboolean *left);

/* Closes the connection of the server of `uri`, if it is one. */
void tui_places_leave (const gchar *uri);

#endif
