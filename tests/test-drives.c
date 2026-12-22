/* test-drives.c - which disks and places the bar shows, from volumes and
 * mounts made here (GIO's interfaces, implemented by two small fakes). */
#include <string.h>

#include "drives.h"

#include "fake-drives.h"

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

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/drives/collect", test_collect);
  return g_test_run ();
}
