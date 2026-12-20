/* archive-list.h - what an archive holds, read with libarchive: names,
 * sizes and totals, without unpacking anything. No GTK here: tested in
 * tests/test-archive-list.c. */
#ifndef MC_ARCHIVE_LIST_H
#define MC_ARCHIVE_LIST_H

#include <gio/gio.h>

typedef struct {
  gchar   *name;      /* the path inside the archive, as stored */
  guint64  size;      /* unpacked, bytes */
  gboolean is_dir;
} ArchiveItem;

typedef struct {
  GPtrArray *items;       /* ArchiveItem*, the first `max_items` */
  guint      files;       /* all of them, not only those listed */
  guint      dirs;
  guint64    size;        /* the files' sizes, unpacked */
  gboolean   incomplete;  /* stopped before the end: too many entries */
  gchar     *format;      /* as libarchive names it, e.g. "ZIP 2.0" */
} ArchiveListing;

/* Reads the headers of the archive at `path`. At most `max_items` are
 * kept in `items`, at most `max_entries` are counted; past that the
 * listing is `incomplete`. NULL with `error` set if it is no archive
 * libarchive reads, or on cancel. */
ArchiveListing *archive_list (const gchar *path, guint max_items,
                              guint max_entries, GCancellable *cancellable,
                              GError **error);

void archive_listing_free (ArchiveListing *listing);

#endif
