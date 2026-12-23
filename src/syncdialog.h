/* syncdialog.h - the window that compares the folders of the two panels. */
#ifndef MANZOLO_COMMANDER_SYNCDIALOG_H
#define MANZOLO_COMMANDER_SYNCDIALOG_H

#include <gtk/gtk.h>

#include "foldersync.h"

/* Shows what differs, with the way each file would go, and returns the
 * copies to do (McSyncCopy*); NULL if one only wanted to look. */
GPtrArray *mc_sync_dialog_run (GtkWindow *parent, const gchar *left_uri,
                               const gchar *right_uri, gboolean hidden);

#endif
