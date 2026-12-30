/* drives.c - the disks and places of GIO's volume monitor. */
#include "drives.h"

#include <string.h>

void
mc_drive_free (McDrive *drive)
{
  if (drive == NULL)
    return;
  g_free (drive->name);
  g_clear_object (&drive->icon);
  g_clear_object (&drive->volume);
  g_clear_object (&drive->mount);
  g_free (drive);
}

/* The root of the Unix tree is not a disk to show: it is where the others
 * hang. On Windows every disk is a root of its own, C: included. */
static gboolean
is_system_root (GMount *mount)
{
#ifdef G_OS_WIN32
  return FALSE;
#else
  GFile   *root = g_mount_get_root (mount);
  gchar   *path = g_file_get_path (root);
  gboolean result = g_strcmp0 (path, "/") == 0;

  g_free (path);
  g_object_unref (root);
  return result;
#endif
}

static gboolean
any_name_has (const gchar *const *names, const gchar *word)
{
  guint i;

  for (i = 0; names != NULL && names[i] != NULL; i++)
    if (strstr (names[i], word) != NULL)
      return TRUE;
  return FALSE;
}

McDriveKind
mc_drive_kind_from (const gchar *const *icon_names, const gchar *device,
                    const gchar *uri)
{
  if (device == NULL)
    device = "";
  if (g_str_has_prefix (device, "/dev/sr") ||
      any_name_has (icon_names, "optical") || any_name_has (icon_names, "cdrom"))
    return MC_DRIVE_OPTICAL;
  /* Before the network: a phone is reached through GVfs too (mtp://). */
  if (any_name_has (icon_names, "phone") || any_name_has (icon_names, "player") ||
      any_name_has (icon_names, "camera"))
    return MC_DRIVE_PHONE;
  /* Mounted somewhere that is not a file of this computer. */
  if ((uri != NULL && !g_str_has_prefix (uri, "file:")) ||
      any_name_has (icon_names, "network") || any_name_has (icon_names, "remote"))
    return MC_DRIVE_NETWORK;
  if (g_str_has_prefix (device, "/dev/mmcblk") || any_name_has (icon_names, "flash"))
    return MC_DRIVE_CARD;
  /* Before the rest: an SSD in a USB box is, to who plugs it, a USB disk. */
  if (any_name_has (icon_names, "usb"))
    return MC_DRIVE_USB;
  if (g_str_has_prefix (device, "/dev/nvme"))
    return MC_DRIVE_NVME;
  if (any_name_has (icon_names, "solidstate"))
    return MC_DRIVE_SSD;
  if (any_name_has (icon_names, "harddisk"))
    return MC_DRIVE_HDD;
  return MC_DRIVE_OTHER;
}

const gchar *
mc_drive_kind_icon_name (McDriveKind kind)
{
  switch (kind)
    {
    case MC_DRIVE_USB:     return "mc-drive-usb-symbolic";
    case MC_DRIVE_NVME:    return "mc-drive-nvme-symbolic";
    case MC_DRIVE_SSD:     return "mc-drive-ssd-symbolic";
    case MC_DRIVE_HDD:     return "mc-drive-hdd-symbolic";
    case MC_DRIVE_OPTICAL: return "mc-drive-optical-symbolic";
    case MC_DRIVE_CARD:    return "mc-drive-card-symbolic";
    case MC_DRIVE_NETWORK: return "mc-drive-network-symbolic";
    case MC_DRIVE_PHONE:   return "mc-drive-phone-symbolic";
    case MC_DRIVE_OTHER:
    default:               return NULL;
    }
}

static McDriveKind
kind_of (const McDrive *drive)
{
  const gchar *const *names = NULL;
  gchar      *device = NULL, *uri = mc_drive_get_uri (drive);
  McDriveKind kind;

  if (drive->icon != NULL && G_IS_THEMED_ICON (drive->icon))
    names = g_themed_icon_get_names (G_THEMED_ICON (drive->icon));
  if (drive->volume != NULL)
    device = g_volume_get_identifier (drive->volume,
                                      G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
  kind = mc_drive_kind_from (names, device, uri);
  g_free (device);
  g_free (uri);
  return kind;
}

GPtrArray *
mc_drives_collect (GList *volumes, GList *mounts)
{
  GPtrArray *drives = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_drive_free);
  GList     *l;

  for (l = volumes; l != NULL; l = l->next)
    {
      GVolume *volume = l->data;
      GMount  *mount = g_volume_get_mount (volume);
      McDrive *drive;

      if (mount != NULL && (g_mount_is_shadowed (mount) || is_system_root (mount)))
        {
          g_object_unref (mount);
          continue;
        }
      drive = g_new0 (McDrive, 1);
      drive->volume = g_object_ref (volume);
      drive->mount = mount;
      drive->name = g_volume_get_name (volume);
      drive->icon = g_volume_get_icon (volume);
      drive->kind = kind_of (drive);
      g_ptr_array_add (drives, drive);
    }
  for (l = mounts; l != NULL; l = l->next)
    {
      GMount  *mount = l->data;
      GVolume *volume = g_mount_get_volume (mount);
      McDrive *drive;

      if (volume != NULL)
        {
          g_object_unref (volume);   /* shown through its volume */
          continue;
        }
      if (g_mount_is_shadowed (mount) || is_system_root (mount))
        continue;
      drive = g_new0 (McDrive, 1);
      drive->mount = g_object_ref (mount);
      drive->name = g_mount_get_name (mount);
      drive->icon = g_mount_get_icon (mount);
      drive->kind = kind_of (drive);
      g_ptr_array_add (drives, drive);
    }
  return drives;
}

GPtrArray *
mc_drives_list (void)
{
  GVolumeMonitor *monitor = g_volume_monitor_get ();
  GList          *volumes = g_volume_monitor_get_volumes (monitor);
  GList          *mounts = g_volume_monitor_get_mounts (monitor);
  GPtrArray      *drives = mc_drives_collect (volumes, mounts);

  g_list_free_full (volumes, g_object_unref);
  g_list_free_full (mounts, g_object_unref);
  g_object_unref (monitor);
  return drives;
}

gchar *
mc_drive_get_uri (const McDrive *drive)
{
  GFile *root;
  gchar *uri;

  if (drive->mount == NULL)
    return NULL;
  root = g_mount_get_root (drive->mount);
  uri = g_file_get_uri (root);
  g_object_unref (root);
  return uri;
}

gboolean
mc_drive_can_eject (const McDrive *drive)
{
  if (drive->mount != NULL)
    return g_mount_can_eject (drive->mount);
  return drive->volume != NULL && g_volume_can_eject (drive->volume);
}

gboolean
mc_drive_can_unmount (const McDrive *drive)
{
  return drive->mount != NULL && g_mount_can_unmount (drive->mount);
}

gboolean
mc_drive_contains (const McDrive *drive, const gchar *uri)
{
  gchar   *root = mc_drive_get_uri (drive);
  gsize    n;
  gboolean result;

  if (root == NULL || uri == NULL)
    {
      g_free (root);
      return FALSE;
    }
  n = strlen (root);
  /* "file:///media/a" holds "file:///media/a/x", not "file:///media/ab" */
  result = strncmp (uri, root, n) == 0 &&
           (uri[n] == '\0' || uri[n] == '/' || (n > 0 && root[n - 1] == '/'));
  g_free (root);
  return result;
}
