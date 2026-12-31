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
  g_clear_object (&drive->disk);
  g_free (drive->disk_name);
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
      drive->disk = g_volume_get_drive (volume);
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
      drive->disk = g_mount_get_drive (mount);
      g_ptr_array_add (drives, drive);
    }
  /* The parts of a disk together: GIO gives them as they were found, one
   * disk's among another's. */
  {
    guint i, j, next;

    for (i = 0; i < drives->len; i++)
      {
        McDrive *first = g_ptr_array_index (drives, i);

        if (first->disk == NULL)
          continue;
        first->disk_name = g_drive_get_name (first->disk);
        for (next = i + 1; next < drives->len &&
             ((McDrive *) g_ptr_array_index (drives, next))->disk == first->disk;
             next++)
          ;
        for (j = next + 1; j < drives->len; j++)
          {
            McDrive *other = g_ptr_array_index (drives, j);

            if (other->disk != first->disk)
              continue;
            memmove (&drives->pdata[next + 1], &drives->pdata[next],
                     (j - next) * sizeof (gpointer));
            drives->pdata[next++] = other;
          }
      }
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

guint
mc_drives_on_same_disk (const GPtrArray *drives, guint index)
{
  const McDrive *drive;
  guint          i, n = 0;

  if (index >= drives->len)
    return 0;
  drive = g_ptr_array_index (drives, index);
  if (drive->disk == NULL)
    return 1;
  for (i = 0; i < drives->len; i++)
    if (((const McDrive *) g_ptr_array_index (drives, i))->disk == drive->disk)
      n++;
  return n;
}

gchar *
mc_drive_get_device (const McDrive *drive)
{
  return drive->volume != NULL
             ? g_volume_get_identifier (drive->volume,
                                        G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE)
             : NULL;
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

gboolean
mc_drive_can_mount (const McDrive *drive)
{
  return drive->mount == NULL && drive->volume != NULL &&
         g_volume_can_mount (drive->volume);
}

/* ---- powering a disk off -------------------------------------------------- */

static const McDrivePower *power;       /* NULL: UDisks2 */

void
mc_drives_set_power (const McDrivePower *fake)
{
  power = fake;
}

#define UDISKS       "org.freedesktop.UDisks2"
#define UDISKS_BLOCK "/org/freedesktop/UDisks2/block_devices/"

/* A property of an object of UDisks2, or NULL; a second at most. */
static GVariant *
udisks_property (GDBusConnection *bus, const gchar *path,
                 const gchar *interface, const gchar *name)
{
  GVariant *answer = g_dbus_connection_call_sync (
      bus, UDISKS, path, "org.freedesktop.DBus.Properties", "Get",
      g_variant_new ("(ss)", interface, name), G_VARIANT_TYPE ("(v)"),
      G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, NULL, NULL);
  GVariant *value = NULL;

  if (answer != NULL)
    {
      g_variant_get (answer, "(v)", &value);
      g_variant_unref (answer);
    }
  return value;
}

G_GNUC_UNUSED static gchar *
udisks_power_id (const McDrive *drive)
{
  GDBusConnection *bus;
  GVariant        *value;
  gchar           *device, *name, *path, *id = NULL;
  const gchar     *c;

  if (drive->volume == NULL)
    return NULL;
  device = g_volume_get_identifier (drive->volume,
                                    G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
  if (device == NULL)
    return NULL;
  name = g_path_get_basename (device);
  g_free (device);
  /* "sdd3", "mmcblk0p1": other names UDisks2 writes in its own way, and
   * they are not disks one unplugs */
  for (c = name; g_ascii_isalnum (*c); c++)
    ;
  bus = *c == '\0' && *name != '\0'
            ? g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL) : NULL;
  if (bus == NULL)
    {
      g_free (name);
      return NULL;
    }
  path = g_strconcat (UDISKS_BLOCK, name, NULL);
  value = udisks_property (bus, path, UDISKS ".Block", "Drive");
  if (value != NULL && g_variant_is_of_type (value, G_VARIANT_TYPE_OBJECT_PATH)
      && !g_str_equal (g_variant_get_string (value, NULL), "/"))
    {
      GVariant *can = udisks_property (bus, g_variant_get_string (value, NULL),
                                       UDISKS ".Drive", "CanPowerOff");

      if (can != NULL && g_variant_is_of_type (can, G_VARIANT_TYPE_BOOLEAN) &&
          g_variant_get_boolean (can))
        id = g_variant_dup_string (value, NULL);
      g_clear_pointer (&can, g_variant_unref);
    }
  g_clear_pointer (&value, g_variant_unref);
  g_free (path);
  g_free (name);
  g_object_unref (bus);
  return id;
}

static void
on_udisks_powered_off (GObject *source, GAsyncResult *result,
                       gpointer user_data)
{
  GTask    *task = user_data;
  GError   *error = NULL;
  GVariant *answer = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source),
                                                    result, &error);

  if (answer == NULL)
    {
      g_dbus_error_strip_remote_error (error);
      g_task_return_error (task, error);
    }
  else
    {
      g_variant_unref (answer);
      g_task_return_boolean (task, TRUE);
    }
  g_object_unref (task);
}

static void
udisks_power_off (const gchar *id, GAsyncReadyCallback callback,
                  gpointer user_data)
{
  GTask           *task = g_task_new (NULL, NULL, callback, user_data);
  GError          *error = NULL;
  GDBusConnection *bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
  GVariantBuilder  options;

  if (bus == NULL)
    {
      g_task_return_error (task, error);
      g_object_unref (task);
      return;
    }
  g_variant_builder_init (&options, G_VARIANT_TYPE ("a{sv}"));
  g_dbus_connection_call (bus, UDISKS, id, UDISKS ".Drive", "PowerOff",
                          g_variant_new ("(a{sv})", &options), NULL,
                          G_DBUS_CALL_FLAGS_NONE, 60000, NULL,
                          on_udisks_powered_off, task);
  g_object_unref (bus);
}

gchar *
mc_drive_power_id (const McDrive *drive)
{
  if (power != NULL)
    return power->id (drive);
#ifdef G_OS_UNIX
  return udisks_power_id (drive);
#else
  return NULL;
#endif
}

gchar *
mc_drive_power_name (const McDrive *drive)
{
  return g_strdup (drive->disk_name != NULL ? drive->disk_name : drive->name);
}

void
mc_drive_power_off (const gchar *id, GAsyncReadyCallback callback,
                    gpointer user_data)
{
  if (power != NULL)
    power->power_off (id, callback, user_data);
  else
    udisks_power_off (id, callback, user_data);
}

gboolean
mc_drive_power_off_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}
