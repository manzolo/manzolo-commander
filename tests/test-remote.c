/* The connections to the servers: which places are on one and, in a session
 * made for it (tests/remote-session.sh, in a container), taking down one of
 * GVfs. */
#include "remote.h"
#include "vfs.h"

#include <glib/gstdio.h>
#include <signal.h>

static void
root_is (const gchar *uri, const gchar *root)
{
  gchar *found = mc_remote_root (uri);

  g_assert_cmpstr (found, ==, root);
  g_free (found);
}

static void
test_root (void)
{
  gchar *runtime = g_build_filename (g_get_tmp_dir (), "run time", NULL);
  gchar *mount = g_build_filename (runtime, "manzolo-commander", "ssh", "My è", NULL);
  gchar *beside = g_build_filename (runtime, "manzolo-commander", "ssh-locks", "a", NULL);
  gchar *above = g_build_filename (runtime, "manzolo-commander", "ssh", NULL);
  gchar *root = g_filename_to_uri (mount, NULL, NULL);
  gchar *inside = g_strconcat (root, "/a/b", NULL);
  gchar *other = g_filename_to_uri (beside, NULL, NULL);
  gchar *top = g_filename_to_uri (above, NULL, NULL);

  root_is (NULL, NULL);
  root_is ("not an address", NULL);
  root_is ("file:///home/a", NULL);
  root_is ("trash:///", NULL);
  root_is ("archive:///a.zip", NULL);
  root_is ("sftp://", NULL);
  root_is ("sftp://a@b/", "sftp://a@b/");
  root_is ("sftp://a@b", "sftp://a@b/");
  root_is ("sftp://a@b:22/c/d", "sftp://a@b/");
  root_is ("sftp://a@b:2222/c/d", "sftp://a@b:2222/");
  root_is ("ftp://b/c", "ftp://b/");
  root_is ("smb://b/share/c/d", "smb://b/share/");
  root_is ("smb://b/", "smb://b/");

  g_setenv ("XDG_RUNTIME_DIR", runtime, TRUE);
  root_is (root, root);
  root_is (inside, root);
  root_is (other, NULL);
  root_is (top, NULL);
  g_free (top);
  g_free (other);
  g_free (inside);
  g_free (root);
  g_free (above);
  g_free (beside);
  g_free (mount);
  g_free (runtime);
}

/* A shell in the folder, a file being read; not a folder with a longer name. */
static void
test_in_use (void)
{
  gchar *folder = g_dir_make_tmp ("mc-remote-XXXXXX", NULL);
  gchar *inside = g_build_filename (folder, "a", NULL);
  gchar *longer = g_build_filename (folder, "ab", NULL);
  gchar *file = g_build_filename (inside, "x", NULL);
#ifdef G_OS_UNIX
  gchar *sleeping[] = { (gchar *) "sleep", (gchar *) "60", NULL };
  GPid   pid;
#endif
  FILE  *reading;

  if (!g_file_test ("/proc/self/fd", G_FILE_TEST_IS_DIR))
    {
      g_test_skip ("no /proc here");
      goto out;
    }
  g_assert_cmpint (g_mkdir (inside, 0700), ==, 0);
  g_assert_cmpint (g_mkdir (longer, 0700), ==, 0);
  g_assert_true (g_file_set_contents (file, "x", 1, NULL));
  g_assert_false (mc_remote_folder_in_use (inside));
  reading = g_fopen (file, "r");
  g_assert_true (mc_remote_folder_in_use (inside));
  fclose (reading);
  g_assert_false (mc_remote_folder_in_use (inside));
#ifdef G_OS_UNIX
  g_assert_true (g_spawn_async (longer, sleeping, NULL, G_SPAWN_SEARCH_PATH,
                                NULL, NULL, &pid, NULL));
  g_assert_false (mc_remote_folder_in_use (inside));
  g_assert_true (mc_remote_folder_in_use (longer));
  g_assert_true (mc_remote_folder_in_use (folder));
  kill (pid, SIGKILL);
#endif
  g_remove (file);
  g_rmdir (inside);
  g_rmdir (longer);
out:
  g_rmdir (folder);
  g_free (file);
  g_free (longer);
  g_free (inside);
  g_free (folder);
}

/* ---- with GVfs and a server ----------------------------------------------- */

static void
on_answer (GObject *source, GAsyncResult *result, gpointer user_data)
{
  GError *error = NULL;

  g_file_mount_enclosing_volume_finish (G_FILE (source), result, &error);
  g_assert_no_error (error);
  *(gboolean *) user_data = TRUE;
}

static void
get_in (GFile *file)
{
  gboolean done = FALSE;

  g_file_mount_enclosing_volume (file, G_MOUNT_MOUNT_NONE, NULL, NULL,
                                 on_answer, &done);
  while (!done)
    g_main_context_iteration (NULL, TRUE);
}

static gboolean
is_in (GFile *file)
{
  GMount *mount = g_file_find_enclosing_mount (file, NULL, NULL);

  if (mount == NULL)
    return FALSE;
  g_object_unref (mount);
  return TRUE;
}

static void
test_gvfs (void)
{
  const gchar      *uri = g_getenv ("MC_TEST_REMOTE");
  GFile            *file;

  if (uri == NULL)
    {
      g_test_skip ("in packaging/ci-test.sh only");
      return;
    }
  file = g_file_new_for_uri (uri);
  get_in (file);
  g_assert_true (is_in (file));

  /* Somebody else's. */
  mc_remote_disconnect_all (5000);
  g_assert_true (is_in (file));

  /* Ours, but a file may be open in an editor. */
  mc_remote_opened (uri);
  mc_remote_used (uri);
  mc_remote_disconnect_all (5000);
  g_assert_true (is_in (file));

  /* Asked for with the button: that counts more. */
  mc_remote_disconnect (uri, NULL, NULL, NULL, NULL);
  for (gint i = 0; i < 500 && is_in (file); i++)
    {
      while (g_main_context_iteration (NULL, FALSE));
      g_usleep (10000);
    }
  g_assert_false (is_in (file));

  /* Ours, and nothing in use. */
  get_in (file);
  mc_remote_opened (uri);
  mc_remote_disconnect_all (5000);
  g_assert_false (is_in (file));
  g_object_unref (file);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();
  if (g_getenv ("MC_TEST_REMOTE") == NULL)
    {
      g_test_add_func ("/remote/root", test_root);
      g_test_add_func ("/remote/in-use", test_in_use);
    }
  g_test_add_func ("/remote/gvfs", test_gvfs);
  return g_test_run ();
}
