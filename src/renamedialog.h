/* renamedialog.h - the window that renames many files at once (Ctrl+M). */
#ifndef MANZOLO_COMMANDER_RENAMEDIALOG_H
#define MANZOLO_COMMANDER_RENAMEDIALOG_H

#include <gtk/gtk.h>

#include "multirename.h"

/* Asks for the rules, showing what each of `entries` (McEntry*) becomes, and
 * returns the steps to apply; NULL if one changes one's mind. */
GPtrArray *mc_rename_dialog_run (GtkWindow *parent, const GPtrArray *entries,
                                 const GPtrArray *folder);

#endif
