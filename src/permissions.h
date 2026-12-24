/* permissions.h - who can read, write and run a file: the page of the
 * Properties window where it is changed. */
#ifndef MANZOLO_COMMANDER_PERMISSIONS_H
#define MANZOLO_COMMANDER_PERMISSIONS_H

#include <gtk/gtk.h>

#include "mc-plugin.h"

typedef void (*McPermissionsDone) (guint32 mode, gpointer user_data);

/* The page for `entry`, or NULL where there is nothing to change: not a file
 * of this computer, a link (it has none of its own), Windows. `info` has its
 * unix:: and owner:: attributes. `done` is called after each change. */
GtkWidget *mc_permissions_page (const McEntry *entry, GFileInfo *info,
                                McPermissionsDone done, gpointer user_data);

/* "755", "0644" or "4755" as a number; FALSE if it is none. */
gboolean mc_permissions_parse (const gchar *text, guint32 *mode);

/* Sets them on what is at `path`, if it is still the file `inode` of
 * `device` and not a link. */
gboolean mc_permissions_set (const gchar *path, guint64 device,
                             guint64 inode, guint32 mode, GError **error);

#endif
