/* test-drives.c - which disks and places the bar shows, from volumes and
 * mounts made here (GIO's interfaces, implemented by two small fakes). */
#include <string.h>

#include "drives.h"

#include "fake-drives.h"

#define ICONS_SRC SOURCE_ICONS_DIR

/* ---- the tests ------------------------------------------------------------ */

static const McDrive *
at (GPtrArray *d, guint i)
{
  return g_ptr_array_index (d, i);
}

static void
test_collect (void)
{
  GMount  *stick_m = fake_mount ("STICK", "/media/u/STICK", TRUE);
  GVolume *stick = fake_volume ("STICK", stick_m, TRUE);
  GVolume *disk = fake_volume ("Backup disk", NULL, FALSE);     /* not mounted */
  GMount  *share = fake_mount ("share on nas", "/run/user/1000/gvfs/smb", FALSE);
  GMount  *hidden = fake_mount ("hidden", "/media/u/hidden", FALSE);
  GMount  *root = fake_mount ("Filesystem", "/", FALSE);
  /* a volume whose mount is hidden behind another (a bind, an overlay) */
  GMount  *under_m = fake_mount ("under", "/media/u/under", TRUE);
  GVolume *under = fake_volume ("under", under_m, TRUE);
  GList   *volumes = NULL, *mounts = NULL;
  GPtrArray *d;
  gchar   *uri;

  g_mount_shadow (hidden);
  g_mount_shadow (under_m);
  volumes = g_list_append (volumes, stick);
  volumes = g_list_append (volumes, under);
  volumes = g_list_append (volumes, disk);
  mounts = g_list_append (mounts, stick_m);   /* has a volume: once only */
  mounts = g_list_append (mounts, share);
  mounts = g_list_append (mounts, hidden);
  mounts = g_list_append (mounts, root);

  d = mc_drives_collect (volumes, mounts);
#ifdef G_OS_WIN32
  /* On Windows every disk is a root: the one at "/" is shown too. */
  g_assert_cmpuint (d->len, ==, 4);
  g_assert_cmpstr (at (d, 3)->name, ==, "Filesystem");
#else
  g_assert_cmpuint (d->len, ==, 3);
#endif
  g_assert_cmpstr (at (d, 0)->name, ==, "STICK");
  g_assert_true (at (d, 0)->mount == stick_m);
  g_assert_cmpstr (at (d, 1)->name, ==, "Backup disk");
  g_assert_null (at (d, 1)->mount);
  g_assert_cmpstr (at (d, 2)->name, ==, "share on nas");
  g_assert_null (at (d, 2)->volume);

  uri = mc_drive_get_uri (at (d, 0));
  g_assert_cmpstr (uri, ==, "file:///media/u/STICK");
  g_free (uri);
  g_assert_null (mc_drive_get_uri (at (d, 1)));

  g_assert_true (mc_drive_can_eject (at (d, 0)));
  g_assert_true (mc_drive_can_unmount (at (d, 0)));
  g_assert_false (mc_drive_can_eject (at (d, 1)));
  g_assert_false (mc_drive_can_unmount (at (d, 1)));     /* not mounted */
  g_assert_false (mc_drive_can_eject (at (d, 2)));
  g_assert_true (mc_drive_can_unmount (at (d, 2)));

  g_assert_true (mc_drive_contains (at (d, 0), "file:///media/u/STICK"));
  g_assert_true (mc_drive_contains (at (d, 0), "file:///media/u/STICK/a/b"));
  g_assert_false (mc_drive_contains (at (d, 0), "file:///media/u/STICKS"));
  g_assert_false (mc_drive_contains (at (d, 0), "file:///home"));
  g_assert_false (mc_drive_contains (at (d, 1), "file:///media"));
  g_assert_false (mc_drive_contains (at (d, 0), NULL));

  g_ptr_array_unref (d);
  g_list_free (volumes);
  g_list_free (mounts);
}

/* The kind of a disk, from the very answers GIO gives on a PC with an NVMe
 * disk, SATA ones and USB ones (gio mount -li). */
static void
test_kind (void)
{
  static const gchar *const ssd[] = { "drive-harddisk-solidstate", "drive-harddisk", "drive", NULL };
  static const gchar *const usb_ssd[] = { "drive-harddisk-solidstate-usb", "drive-harddisk-solidstate", "drive-harddisk", NULL };
  static const gchar *const stick[] = { "drive-removable-media-usb", "drive-removable-media", NULL };
  static const gchar *const disk[] = { "drive-harddisk", "drive", NULL };
  static const gchar *const disc[] = { "drive-optical", "drive", NULL };
  static const gchar *const flash[] = { "media-flash-sd", "media-flash", NULL };
  static const gchar *const share[] = { "folder-remote", "folder", NULL };
  static const gchar *const phone[] = { "phone", NULL };
  static const gchar *const odd[] = { "drive-removable-media", NULL };

  g_assert_cmpint (mc_drive_kind_from (ssd, "/dev/nvme0n1p2", "file:///mnt/a"), ==, MC_DRIVE_NVME);
  g_assert_cmpint (mc_drive_kind_from (ssd, "/dev/sda2", "file:///mnt/a"), ==, MC_DRIVE_SSD);
  g_assert_cmpint (mc_drive_kind_from (usb_ssd, "/dev/sdd3", NULL), ==, MC_DRIVE_USB);
  g_assert_cmpint (mc_drive_kind_from (stick, "/dev/sdf1", NULL), ==, MC_DRIVE_USB);
  g_assert_cmpint (mc_drive_kind_from (disk, "/dev/sdb1", NULL), ==, MC_DRIVE_HDD);
  g_assert_cmpint (mc_drive_kind_from (disc, "/dev/sr0", NULL), ==, MC_DRIVE_OPTICAL);
  g_assert_cmpint (mc_drive_kind_from (odd, "/dev/sr0", NULL), ==, MC_DRIVE_OPTICAL);
  g_assert_cmpint (mc_drive_kind_from (flash, "/dev/mmcblk0p1", NULL), ==, MC_DRIVE_CARD);
  g_assert_cmpint (mc_drive_kind_from (share, NULL, "smb://nas/share"), ==, MC_DRIVE_NETWORK);
  g_assert_cmpint (mc_drive_kind_from (disk, NULL, "sftp://host/"), ==, MC_DRIVE_NETWORK);
  g_assert_cmpint (mc_drive_kind_from (phone, NULL, NULL), ==, MC_DRIVE_PHONE);
  g_assert_cmpint (mc_drive_kind_from (phone, NULL, "mtp://phone/"), ==, MC_DRIVE_PHONE);
  g_assert_cmpint (mc_drive_kind_from (odd, "/dev/sdz1", "file:///media/x"), ==, MC_DRIVE_OTHER);
  g_assert_cmpint (mc_drive_kind_from (NULL, NULL, NULL), ==, MC_DRIVE_OTHER);

  /* every kind but the unknown one has its own icon, and the file is there */
  {
    gint k;

    g_assert_null (mc_drive_kind_icon_name (MC_DRIVE_OTHER));
    for (k = MC_DRIVE_USB; k <= MC_DRIVE_PHONE; k++)
      {
        gchar *file = g_strconcat (ICONS_SRC, "/", mc_drive_kind_icon_name (k), ".svg", NULL);

        g_assert_true (g_file_test (file, G_FILE_TEST_IS_REGULAR));
        g_free (file);
      }
  }
}

/* A disk made from a volume knows its kind. */
static void
test_kind_of_volume (void)
{
  GVolume  *v = fake_volume ("Backup disk", NULL, FALSE);   /* "drive-harddisk" */
  GList    *volumes = g_list_append (NULL, v);
  GPtrArray *d = mc_drives_collect (volumes, NULL);

  g_assert_cmpint (at (d, 0)->kind, ==, MC_DRIVE_HDD);
  g_assert_cmpstr (mc_drive_kind_icon_name (at (d, 0)->kind), ==,
                   "mc-drive-hdd-symbolic");
  g_ptr_array_unref (d);
  g_list_free (volumes);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/drives/collect", test_collect);
  g_test_add_func ("/drives/kind", test_kind);
  g_test_add_func ("/drives/kind-of-volume", test_kind_of_volume);
  return g_test_run ();
}
