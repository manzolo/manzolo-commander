/* localcopy.h - a file that is not on this disk (it is in an archive) copied
 * there for a while, for the programs and the previewers that want one. */
#ifndef MANZOLO_COMMANDER_LOCALCOPY_H
#define MANZOLO_COMMANDER_LOCALCOPY_H

#include "vfs.h"

/* Is it one of those? */
gboolean mc_local_copy_needed (const McEntry *entry);

/* Copies it, in a folder of its own; may take long, for a worker thread.
 * What comes back is the copy, which can only be read: changes to it would
 * go nowhere. NULL with `error`. */
McEntry *mc_local_copy_make (const McEntry *entry, GCancellable *cancellable,
                             GError **error);

/* Deletes it, with its folder, and frees `copy` (may be NULL). */
void mc_local_copy_drop (McEntry *copy);

/* Once at the start: those a program that ended badly left, after a day. */
void mc_local_copy_sweep (void);

#endif
