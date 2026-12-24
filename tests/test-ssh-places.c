/* Known connections and fake sshfs commands; no network or FUSE needed. */
#include "ssh-places-core.h"
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <signal.h>

static gchar *root, *bin, *log_path;
static SshPlace place = { "Work server", "example.test", "alice", "/home/alice/a b#%?;$(touch nope)", 2222 };

static void
write_program (const gchar *name, const gchar *body)
{
  gchar *path = g_build_filename (bin, name, NULL);
  gchar *script = g_strconcat ("#!/bin/sh\n", body, NULL);

  g_assert_true (g_file_set_contents (path, script, -1, NULL));
  g_assert_cmpint (g_chmod (path, 0700), ==, 0);
  g_free (script);
  g_free (path);
}

static void
remove_program (const gchar *name)
{
  gchar *path = g_build_filename (bin, name, NULL);

  g_remove (path);
  g_free (path);
}

static void
test_uri_validation (void)
{
  GError *error = NULL;
  gchar *uri;
  SshPlace p = place;

  g_assert_true (ssh_place_validate (&p, &error));
  g_assert_no_error (error);
  uri = ssh_place_uri (&p);
  g_assert_cmpstr (uri, ==, "sftp://alice@example.test:2222/home/alice/a%20b%23%25%3F%3B%24%28touch%20nope%29");
  g_free (uri);
  p.host = "2001:db8::1";
  p.folder = "/";
  uri = ssh_place_uri (&p);
  g_assert_cmpstr (uri, ==, "sftp://alice@[2001:db8::1]:2222/");
  g_assert_true (ssh_place_validate (&p, NULL));
  g_free (uri);
  const gchar *bad_names[] = { "../escape", ".", "..", "", "x/y", "-o", "a\nb", NULL };
  for (guint i = 0; bad_names[i]; i++)
    {
      p = place;
      p.name = (gchar *) bad_names[i];
      g_assert_false (ssh_place_validate (&p, &error));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
      g_clear_error (&error);
    }
  p = place; p.host = "-oProxyCommand=bad";
  g_assert_false (ssh_place_validate (&p, NULL));
  p.host = "user@host";
  g_assert_false (ssh_place_validate (&p, NULL));
  p.host = "bad:ipv6";
  g_assert_false (ssh_place_validate (&p, NULL));
  p = place; p.user = "alice:password";
  g_assert_false (ssh_place_validate (&p, NULL));
  p = place; p.folder = "relative";
  g_assert_false (ssh_place_validate (&p, NULL));
  p = place; p.folder = "/bad\npath";
  g_assert_false (ssh_place_validate (&p, NULL));
  p = place; p.port = 0;
  g_assert_false (ssh_place_validate (&p, NULL));
  p.port = 65536;
  g_assert_false (ssh_place_validate (&p, NULL));
}

static void
test_storage (void)
{
  gchar *path = g_build_filename (root, "settings", "ssh-places.ini", NULL);
  GError *error = NULL;
  GPtrArray *places = ssh_places_load (path, &error);
  gchar *text;
  struct stat st;

  g_assert_no_error (error);
  g_assert_cmpuint (places->len, ==, 0);
  /* The saver borrows entries; this one is static. */
  g_ptr_array_set_free_func (places, NULL);
  g_ptr_array_add (places, &place);
  g_assert_true (ssh_places_save (path, places, &error));
  g_assert_no_error (error);
  g_ptr_array_unref (places);
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);
  places = ssh_places_load (path, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (places->len, ==, 1);
  SshPlace *loaded = places->pdata[0];
  g_assert_cmpstr (loaded->name, ==, place.name);
  g_assert_cmpstr (loaded->host, ==, place.host);
  g_assert_cmpstr (loaded->user, ==, place.user);
  g_assert_cmpstr (loaded->folder, ==, place.folder);
  g_assert_cmpuint (loaded->port, ==, 2222);
  g_assert_null (loaded->key);
  g_assert_cmpint (g_chmod (path, 0644), ==, 0);
  g_assert_true (ssh_places_save (path, places, &error));
  g_assert_no_error (error);
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  gchar *extra = g_strconcat (text, "password=must-not-survive\n", NULL);
  g_assert_true (g_file_set_contents (path, extra, -1, NULL));
  g_ptr_array_unref (places);
  places = ssh_places_load (path, &error);
  g_assert_no_error (error);
  g_assert_true (ssh_places_save (path, places, &error));
  g_assert_no_error (error);
  g_free (text);
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  g_assert_null (strstr (text, "password"));
  g_ptr_array_set_size (places, 0);
  g_assert_true (ssh_places_save (path, places, &error));
  g_ptr_array_unref (places);
  places = ssh_places_load (path, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (places->len, ==, 0);
  g_ptr_array_unref (places);
  g_assert_true (g_file_set_contents (path, "[broken\n", -1, NULL));
  g_assert_null (ssh_places_load (path, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_true (g_file_set_contents (path, "[missing-fields]\nname=test\n", -1, NULL));
  g_assert_null (ssh_places_load (path, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  g_free (text);
  g_free (extra);
  g_free (path);
}

static void
test_backends (void)
{
  const gchar *gio[] = { "file", "sftp", NULL };
  const gchar *local[] = { "file", NULL };

  remove_program ("sshfs");
  g_assert_cmpint (ssh_backend_choose (gio), ==, SSH_BACKEND_GVFS);
  g_assert_cmpint (ssh_backend_choose (local), ==, SSH_BACKEND_NONE);
  write_program ("sshfs", "exit 0\n");
  g_assert_cmpint (ssh_backend_choose (local), ==, SSH_BACKEND_SSHFS);
  g_assert_cmpint (ssh_backend_choose (gio), ==, SSH_BACKEND_GVFS);
}

/* The key is kept; one that sshfs would misread is refused. */
static void
test_key (void)
{
  gchar     *path = g_build_filename (root, "key.ini", NULL);
  GPtrArray *places = g_ptr_array_new ();
  SshPlace   p = place;
  GError    *error = NULL;
  static const gchar *const bad[] = {
    "relative/key", "~/.ssh/key", "/a,b", "/a b", "/a%h", "/a\nb", "/a\"b"
  };

  p.key = (gchar *) "/home/alice/.ssh/work_key";
  g_ptr_array_add (places, &p);
  g_assert_true (ssh_places_save (path, places, &error));
  g_ptr_array_unref (places);
  places = ssh_places_load (path, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (((SshPlace *) places->pdata[0])->key, ==, p.key);
  g_ptr_array_unref (places);
  for (guint i = 0; i < G_N_ELEMENTS (bad); i++)
    {
      p.key = (gchar *) bad[i];
      g_assert_false (ssh_place_validate (&p, &error));
      g_clear_error (&error);
    }
  p.key = (gchar *) "";
  g_assert_true (ssh_place_validate (&p, &error));
  g_free (path);
}

static void
test_mount_commands (void)
{
  GError *error = NULL;
  gchar *uri, *path, *text, *expected;

  write_program ("sshfs", "printf '%s\\n' \"$@\" > \"$MC_SSH_LOG\"\nexit 0\n");
  uri = ssh_place_mount (&place, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (uri);
  path = ssh_place_mountpoint (&place, &error);
  expected = g_filename_to_uri (path, NULL, NULL);
  g_assert_cmpstr (uri, ==, expected);
  g_assert_true (g_file_get_contents (log_path, &text, NULL, NULL));
  gchar *want = g_strdup_printf ("-p\n2222\n-o\nBatchMode=yes\n-o\nConnectTimeout=15\n-o\nConnectionAttempts=1\n-o\nfsname=sftp://alice@example.test:2222/home/alice/a%%20b%%23%%25%%3F%%3B%%24%%28touch%%20nope%%29\nalice@example.test:/home/alice/a b#%%?;$(touch nope)\n%s\n", path);
  g_assert_cmpstr (text, ==, want);
  g_free (want);
  g_free (text);
  /* With a key that was chosen: that one only. */
  place.key = (gchar *) "/home/alice/.ssh/work_key";
  g_free (ssh_place_mount (&place, NULL, &error));
  g_assert_no_error (error);
  place.key = NULL;
  g_assert_true (g_file_get_contents (log_path, &text, NULL, NULL));
  g_assert_true (g_str_has_suffix (
      text, "\n-o\nIdentityFile=/home/alice/.ssh/work_key\n-o\nIdentitiesOnly=yes\n"));
  g_free (text);
  remove_program ("fusermount3");
  remove_program ("fusermount");
  g_assert_false (ssh_place_unmount (&place, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  write_program ("fusermount", "printf '%s\\n' \"$@\" > \"$MC_SSH_LOG\"\nexit 0\n");
  g_assert_true (ssh_place_unmount (&place, NULL, &error));
  g_assert_no_error (error);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_get_contents (log_path, &text, NULL, NULL));
  want = g_strdup_printf ("-u\n--\n%s\n", path);
  g_assert_cmpstr (text, ==, want);
  g_free (want);
  g_free (text);
  write_program ("fusermount3", "echo busy >&2\nexit 1\n");
  g_assert_false (ssh_place_unmount (&place, NULL, &error));
  g_assert_nonnull (strstr (error->message, "busy"));
  g_clear_error (&error);
  write_program ("fusermount3", "exit 0\n");
  g_assert_true (ssh_place_unmount (&place, NULL, &error));
  g_assert_no_error (error);
  g_free (expected);
  g_free (path);
  g_free (uri);
}

static void
test_failures_and_prompt (void)
{
  GError *error = NULL;
  gchar *path = ssh_place_mountpoint (&place, NULL);
  gchar *uri, *text;

  write_program ("sshfs", "echo 'Permission denied' >&2\nexit 1\n");
  g_assert_null (ssh_place_mount (&place, NULL, &error));
  g_assert_nonnull (strstr (error->message, "Permission denied"));
  g_assert_nonnull (strstr (error->message, "SSH_ASKPASS"));
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_clear_error (&error);
  /* The server's key: not known yet, or changed. */
  write_program ("sshfs", "echo 'Host key verification failed.' >&2\nexit 1\n");
  g_assert_null (ssh_place_mount (&place, NULL, &error));
  g_assert_nonnull (strstr (error->message, "is not known yet"));
  g_assert_nonnull (strstr (error->message, "ssh -p 2222 alice@example.test"));
  g_clear_error (&error);
  write_program ("sshfs", "echo '@ WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED! @' >&2\n"
                          "echo 'Host key verification failed.' >&2\nexit 1\n");
  g_assert_null (ssh_place_mount (&place, NULL, &error));
  g_assert_nonnull (strstr (error->message, "ssh-keygen -R \"[example.test]:2222\""));
  g_clear_error (&error);

  /* A helper, but no display to show it on: not tried. */
  write_program ("ssh-askpass", "exit 0\n");
  write_program ("sshfs", "echo \"$4\" >> \"$MC_SSH_LOG\"\nexit 1\n");
  g_remove (log_path);
  {
    gchar *display = g_strdup (g_getenv ("DISPLAY"));
    gchar *wayland = g_strdup (g_getenv ("WAYLAND_DISPLAY"));

    g_unsetenv ("DISPLAY");
    g_unsetenv ("WAYLAND_DISPLAY");
    g_assert_null (ssh_place_mount (&place, NULL, &error));
    g_clear_error (&error);
    g_assert_true (g_file_get_contents (log_path, &text, NULL, NULL));
    g_assert_cmpstr (text, ==, "BatchMode=yes\n");
    g_free (text);
    g_setenv ("DISPLAY", display != NULL ? display : ":99", TRUE);
    if (wayland != NULL)
      g_setenv ("WAYLAND_DISPLAY", wayland, TRUE);
    g_free (display);
    g_free (wayland);
  }
  write_program ("ssh-askpass", "exit 0\n");
  write_program ("sshfs",
      "printf '%s\\n' \"$@\" >> \"$MC_SSH_LOG\"\n"
      "case \"$4\" in BatchMode=yes) exit 1;; esac\n"
      "printf '%s\\n' \"$SSH_ASKPASS_REQUIRE\" \"$SSH_ASKPASS\" >> \"$MC_SSH_LOG\"\nexit 0\n");
  g_remove (log_path);
  uri = ssh_place_mount (&place, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (uri);
  g_assert_true (g_file_get_contents (log_path, &text, NULL, NULL));
  g_assert_nonnull (strstr (text, "BatchMode=yes\n"));
  g_assert_nonnull (strstr (text, "BatchMode=no\n"));
  g_assert_nonnull (strstr (text, "\nforce\n"));
  g_assert_nonnull (strstr (text, "/ssh-askpass\n"));
  g_assert_true (ssh_place_unmount (&place, NULL, &error));
  g_assert_no_error (error);
  remove_program ("ssh-askpass");
  g_free (uri);
  g_free (text);
  g_free (path);
}

static gpointer
cancel_later (gpointer data)
{
  g_usleep (100000);
  g_cancellable_cancel (data);
  return NULL;
}

static void
test_cancel (void)
{
  GCancellable *cancel = g_cancellable_new ();
  GError *error = NULL;
  GThread *thread;
  gchar *path = ssh_place_mountpoint (&place, NULL);

  write_program ("sshfs", "exec /bin/sleep 30\n");
  thread = g_thread_new ("cancel", cancel_later, cancel);
  g_assert_null (ssh_place_mount (&place, cancel, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_clear_error (&error);
  g_thread_join (thread);
  g_object_unref (cancel);
  g_free (path);
}

static void
test_background_child (void)
{
  GError *error = NULL;
  gint64 start = g_get_monotonic_time ();
  gchar *uri;

  /* A daemon's child still owns stderr when its parent returns success. */
  write_program ("sshfs", "/bin/sleep 30 &\necho $! > \"$MC_SSH_LOG\"\nexit 0\n");
  uri = ssh_place_mount (&place, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (uri);
  gchar *pid = NULL;
  g_assert_true (g_file_get_contents (log_path, &pid, NULL, NULL));
  g_assert_cmpint (kill ((pid_t) g_ascii_strtoll (pid, NULL, 10), SIGTERM), ==, 0);
  g_free (pid);
  g_assert_cmpint (g_get_monotonic_time () - start, <, 5 * G_TIME_SPAN_SECOND);
  g_assert_true (ssh_place_unmount (&place, NULL, &error));
  g_assert_no_error (error);
  g_free (uri);
}

static void
test_mount_safety (void)
{
  GError *error = NULL;
  gchar *path = ssh_place_mountpoint (&place, NULL);
  gchar *child = g_build_filename (path, "keep", NULL);

  g_assert_cmpint (g_mkdir_with_parents (path, 0700), ==, 0);
  g_assert_true (g_file_set_contents (child, "keep", -1, NULL));
  g_assert_null (ssh_place_mount (&place, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY);
  g_clear_error (&error);
  g_assert_true (g_file_test (child, G_FILE_TEST_EXISTS));
  g_remove (child);
  g_rmdir (path);
  GFile *link = g_file_new_for_path (path);
  g_assert_true (g_file_make_symbolic_link (link, root, NULL, NULL));
  g_assert_null (ssh_place_mount (&place, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
  g_clear_error (&error);
  g_object_unref (link);
  g_remove (path);
  g_unsetenv ("XDG_RUNTIME_DIR");
  g_assert_null (ssh_place_mountpoint (&place, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_setenv ("XDG_RUNTIME_DIR", root, TRUE);
  g_free (child);
  g_free (path);
}

static void
remove_tree (const gchar *path)
{
  GDir *dir = g_dir_open (path, 0, NULL);
  const gchar *name;

  if (dir != NULL)
    {
      while ((name = g_dir_read_name (dir)) != NULL)
        {
          gchar *child = g_build_filename (path, name, NULL);
          remove_tree (child);
          g_free (child);
        }
      g_dir_close (dir);
      g_rmdir (path);
    }
  else
    g_remove (path);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  root = g_dir_make_tmp ("mc-ssh-test-XXXXXX", NULL);
  bin = g_build_filename (root, "bin", NULL);
  log_path = g_build_filename (root, "argv", NULL);
  g_mkdir (bin, 0700);
  g_setenv ("XDG_RUNTIME_DIR", root, TRUE);
  g_setenv ("PATH", bin, TRUE);
  g_setenv ("MC_SSH_LOG", log_path, TRUE);
  g_unsetenv ("SSH_ASKPASS");
  g_test_add_func ("/ssh/uri-validation", test_uri_validation);
  g_test_add_func ("/ssh/storage", test_storage);
  g_test_add_func ("/ssh/backends", test_backends);
  g_test_add_func ("/ssh-places/key", test_key);
  g_test_add_func ("/ssh/mount-commands", test_mount_commands);
  g_test_add_func ("/ssh/failures-and-prompt", test_failures_and_prompt);
  g_test_add_func ("/ssh/mount-safety", test_mount_safety);
  g_test_add_func ("/ssh/cancel", test_cancel);
  g_test_add_func ("/ssh/background-child", test_background_child);
  gint result = g_test_run ();
  remove_tree (root);
  g_free (log_path);
  g_free (bin);
  g_free (root);
  return result;
}
