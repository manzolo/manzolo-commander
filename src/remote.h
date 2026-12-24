/* remote.h - the folders of a server: is this one of them, and how to take
 * the connection down. Main thread only. */
#ifndef MANZOLO_COMMANDER_REMOTE_H
#define MANZOLO_COMMANDER_REMOTE_H

#include <gio/gio.h>

/* The top of the connection `uri` is on, to be freed; or NULL, if it is not
 * on a server. At once: only the address is looked at. */
gchar *mc_remote_root (const gchar *uri);

/* This program made the connection `uri` is on: when it ends, it is for it
 * to take it down. One that was there before is somebody else's. */
void mc_remote_opened (const gchar *uri);

/* A file of there was given to another program, that may still have it open
 * and want to save it: the end of this one leaves the connection alone. */
void mc_remote_used (const gchar *uri);

/* Has a program a file open in the folder `path`, or is it its folder, as of
 * a shell? Only those of the same person can be seen. Always FALSE where
 * there is no /proc. The folder itself is not touched: its server may be
 * gone. */
gboolean mc_remote_folder_in_use (const gchar *path);

/* The panels are to leave `root` now; FALSE if they cannot. */
typedef gboolean (*McRemoteLeave) (const gchar *root, gpointer user_data);

/* Takes down the connection `uri` is on, unless something is in use there.
 * `leave` may be NULL. `done` is always called, later, with NULL or what
 * went wrong. */
typedef void (*McRemoteDone) (const GError *error, gpointer user_data);
void mc_remote_disconnect (const gchar *uri, GMountOperation *operation,
                           McRemoteLeave leave, McRemoteDone done,
                           gpointer user_data);

/* At the end of the program: takes down the connections it made, those not
 * in use, waiting no longer than this. */
void mc_remote_disconnect_all (guint wait_ms);

#endif
