/* drives.h - USB sticks, discs and the other disks and places the desktop
 * knows (GIO's volume monitor: udisks2 for disks, GVfs for network places),
 * as the bar shows them. */
#ifndef MANZOLO_COMMANDER_DRIVES_H
#define MANZOLO_COMMANDER_DRIVES_H

#include <gio/gio.h>

/* What kind of thing it is, for the picture beside its name: the themes
 * draw a USB disk, an NVMe one and a SATA one all alike. */
typedef enum {
  MC_DRIVE_OTHER,     /* not known: the theme's own icon */
  MC_DRIVE_USB,
  MC_DRIVE_NVME,
  MC_DRIVE_SSD,
  MC_DRIVE_HDD,
  MC_DRIVE_OPTICAL,
  MC_DRIVE_CARD,
  MC_DRIVE_NETWORK,
  MC_DRIVE_PHONE
} McDriveKind;

typedef struct {
  gchar   *name;
  GIcon   *icon;      /* may be NULL */
  GVolume *volume;    /* NULL for a place with no volume (a network share) */
  GMount  *mount;     /* NULL while not mounted */
  McDriveKind kind;
  GDrive  *disk;      /* the disk it is a part of, as GIO knows it; may be NULL */
  gchar   *disk_name; /* "Samsung PSSD T7"; NULL with no disk */
} McDrive;

/* From the monitor's volumes and mounts (not taken: the caller frees them),
 * the list to show, in order: each volume once, with its mount if it has
 * one; then the mounts that have no volume. Left out: what is hidden behind
 * another mount ("shadowed"), and the root of the system. The parts of one
 * disk stand together, where the first of them was. */
GPtrArray *mc_drives_collect (GList *volumes, GList *mounts);

/* How many of the list are on the disk of the one at `index`, itself
 * counted: 1 for a disk with one part, or with no disk known. */
guint mc_drives_on_same_disk (const GPtrArray *drives, guint index);

/* Where the system has it ("/dev/sdd3"), or NULL. Free with g_free(). */
gchar *mc_drive_get_device (const McDrive *drive);

/* The same, from GIO's volume monitor. */
GPtrArray *mc_drives_list (void);

void     mc_drive_free (McDrive *drive);

/* The kind, from what GIO says: the names of the icon it proposes
 * ("drive-harddisk-solidstate-usb"...), the device ("/dev/nvme0n1p2") and
 * where it is mounted (a location: "smb://nas/share"). Any may be NULL. */
McDriveKind mc_drive_kind_from (const gchar *const *icon_names,
                                const gchar *device, const gchar *uri);

/* The program's own icon of a kind ("mc-drive-usb-symbolic"); NULL for
 * MC_DRIVE_OTHER. */
const gchar *mc_drive_kind_icon_name (McDriveKind kind);

/* Where the drive is mounted, as a location; NULL while it is not. */
gchar   *mc_drive_get_uri (const McDrive *drive);

gboolean mc_drive_can_eject   (const McDrive *drive);
gboolean mc_drive_can_unmount (const McDrive *drive);
/* Not mounted, and it can be. */
gboolean mc_drive_can_mount   (const McDrive *drive);

/* Powering off the whole disk a drive is a part of (a USB disk, with all
 * its partitions), so that it can be unplugged. GIO does not say that a
 * USB disk without removable media can be stopped, so UDisks2 is asked
 * itself, on the system bus; on Windows nothing can be powered off.
 *
 * mc_drive_power_id(): what names that disk (UDisks2's object path), the
 * same for every partition of it; NULL if it cannot be powered off. Free
 * with g_free(). It asks the bus and waits for the answer.
 * mc_drive_power_name(): how the disk is called ("Samsung PSSD T7").
 * mc_drive_power_off(): everything on it must be unmounted first. */
gchar   *mc_drive_power_id   (const McDrive *drive);
gchar   *mc_drive_power_name (const McDrive *drive);
void     mc_drive_power_off  (const gchar *id, GAsyncReadyCallback callback,
                              gpointer user_data);
gboolean mc_drive_power_off_finish (GAsyncResult *result, GError **error);

/* For the tests: other functions in place of UDisks2. NULL: the real ones. */
typedef struct {
  gchar *(*id)        (const McDrive *drive);
  void   (*power_off) (const gchar *id, GAsyncReadyCallback callback,
                       gpointer user_data);
} McDrivePower;
void mc_drives_set_power (const McDrivePower *power);

/* TRUE if `uri` is the drive's root or inside it. */
gboolean mc_drive_contains (const McDrive *drive, const gchar *uri);

#endif
