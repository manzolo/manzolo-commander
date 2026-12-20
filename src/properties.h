/* properties.h - the Properties window: everything known about one file or
 * folder. */
#ifndef MANZOLO_COMMANDER_PROPERTIES_H
#define MANZOLO_COMMANDER_PROPERTIES_H

#include <gtk/gtk.h>

#include "dirsize.h"
#include "vfs.h"

typedef struct {
  const gchar *key;     /* "size", "modified"...: names the value label */
  gchar       *label;   /* "Modified" */
  gchar       *value;   /* "2026-12-20 10:19:33" */
} McPropertyRow;

/* The rows for an entry. `info` is what GIO says about it (standard::,
 * time::, unix:: and owner:: attributes), or NULL for a location GIO does
 * not serve: then only what the entry has. A folder's size is left to the
 * window, which counts it; its row says "Counting…". The array frees its
 * rows. */
GPtrArray *mc_properties_rows (const McEntry *entry, GFileInfo *info);

/* Opens the window for `entry`, over `parent`. `size`, if not NULL, is
 * what was already counted for this folder: then it is not counted
 * again. The window closes itself. */
GtkWidget *mc_properties_show (GtkWindow *parent, const McEntry *entry,
                               const McDirSize *size);

#endif
