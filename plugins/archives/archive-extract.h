/* archive-extract.h - all of an archive out to a folder, or read to its end
 * to see that it is good. No GTK in use here. */
#ifndef ARCHIVE_EXTRACT_H
#define ARCHIVE_EXTRACT_H

#include "archive-store.h"

/* Puts what is in the archive in `folder`: the one thing in it, if there is
 * only one, or a new folder with the name of the archive. Nothing that is
 * there is touched: a name already taken becomes "name (2)". All is made
 * aside, and appears only when complete; failed or stopped, nothing is left.
 * Links are made as they are, never written through, and an archive with
 * names that lead out of it is refused.
 *
 * Returns the path of what appeared, to be freed. `permille`, which may be
 * NULL, says how far it is. */
gchar *extract_archive (const Store *store, const gchar *folder,
                        volatile gint *permille, GCancellable *cancellable,
                        GError **error);

/* Reads all of it. How many files, and how large, in `files` and `bytes`. */
gboolean verify_archive (const Store *store, guint64 *files, guint64 *bytes,
                         volatile gint *permille, GCancellable *cancellable,
                         GError **error);

/* "photos" for "photos.tar.gz". To be freed. */
gchar *archive_stem (const gchar *name);

#endif
