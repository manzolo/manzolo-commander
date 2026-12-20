/* drives.h - USB sticks, discs and the other disks and places the desktop
 * knows (GIO's volume monitor: udisks2 for disks, GVfs for network places),
 * as the bar shows them. */
#ifndef MANZOLO_COMMANDER_DRIVES_H
#define MANZOLO_COMMANDER_DRIVES_H

#include <gio/gio.h>

typedef struct {
  gchar   *name;
  GIcon   *icon;      /* may be NULL */
  GVolume *volume;    /* NULL for a place with no volume (a network share) */
  GMount  *mount;     /* NULL while not mounted */
} McDrive;

/* From the monitor's volumes and mounts (not taken: the caller frees them),
 * the list to show, in order: each volume once, with its mount if it has
 * one; then the mounts that have no volume. Left out: what is hidden behind
 * another mount ("shadowed"), and the root of the system. */
GPtrArray *mc_drives_collect (GList *volumes, GList *mounts);

/* The same, from GIO's volume monitor. */
GPtrArray *mc_drives_list (void);

void     mc_drive_free (McDrive *drive);

/* Where the drive is mounted, as a location; NULL while it is not. */
gchar   *mc_drive_get_uri (const McDrive *drive);

gboolean mc_drive_can_eject   (const McDrive *drive);
gboolean mc_drive_can_unmount (const McDrive *drive);

/* TRUE if `uri` is the drive's root or inside it. */
gboolean mc_drive_contains (const McDrive *drive, const gchar *uri);

#endif
