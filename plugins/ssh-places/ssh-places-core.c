/* ssh-places-core.c - no GTK: exercised with local fake programs. */
#define _GNU_SOURCE
#include "ssh-places-core.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <mntent.h>
#include <signal.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../plugin-i18n.h"

void
ssh_place_free (SshPlace *p)
{
  if (p == NULL)
    return;
  g_free (p->name);
  g_free (p->host);
  g_free (p->user);
  g_free (p->folder);
  g_free (p);
}

static gboolean
plain (const gchar *text, const gchar *extra)
{
  const guchar *s = (const guchar *) text;

  if (s == NULL || *s == 0 || *s == '-')
    return FALSE;
  for (; *s; s++)
    if (!g_ascii_isalnum (*s) && strchr (extra, *s) == NULL)
      return FALSE;
  return TRUE;
}

gboolean
ssh_place_validate (const SshPlace *p, GError **error)
{
  const gchar *problem = NULL;

  if (!plain (p->name, "_.- ") || g_str_equal (p->name, ".") ||
      g_str_equal (p->name, "..") || strlen (p->name) > 100)
    problem = _("Use a connection name of up to 100 letters, digits, spaces, dots, underscores or hyphens.");
  else if (!plain (p->host, ".-:"))
    problem = _("Enter a host name or IP address, without a scheme, user or brackets.");
  else if (strchr (p->host, ':') != NULL)
    {
      GInetAddress *address = g_inet_address_new_from_string (p->host);

      if (address == NULL)
        problem = _("Enter a valid IPv6 address, without brackets.");
      g_clear_object (&address);
    }
  if (problem == NULL && !plain (p->user, "_.-"))
    problem = _("Enter an SSH user name (letters, digits, dots, underscores or hyphens).");
  if (problem == NULL && (p->port == 0 || p->port > 65535))
    problem = _("The port must be between 1 and 65535.");
  if (problem == NULL && (p->folder == NULL || p->folder[0] != '/' ||
                           !g_utf8_validate (p->folder, -1, NULL)))
    problem = _("Enter an absolute remote folder, starting with /.");
  if (problem == NULL)
    for (const gchar *s = p->folder; *s; s++)
      if ((guchar) *s < 32 || *s == 127)
        problem = _("The remote folder cannot contain control characters.");
  if (problem != NULL)
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, problem);
  return problem == NULL;
}

static gchar *
remote_host (const SshPlace *p)
{
  return strchr (p->host, ':') != NULL ? g_strdup_printf ("[%s]", p->host)
                                      : g_strdup (p->host);
}

gchar *
ssh_place_uri (const SshPlace *p)
{
  gchar *host = remote_host (p);
  gchar *user = g_uri_escape_string (p->user, NULL, FALSE);
  gchar *folder = g_uri_escape_string (p->folder, "/", FALSE);
  gchar *uri = g_strdup_printf ("sftp://%s@%s:%u%s", user, host, p->port, folder);

  g_free (host);
  g_free (user);
  g_free (folder);
  return uri;
}

gchar *
ssh_places_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "manzolo-commander",
                            "ssh-places.ini", NULL);
}

GPtrArray *
ssh_places_load (const gchar *path, GError **error)
{
  GKeyFile *ini = g_key_file_new ();
  GPtrArray *places = g_ptr_array_new_with_free_func ((GDestroyNotify) ssh_place_free);
  GError *local = NULL;
  gchar **groups = NULL;

  if (!g_key_file_load_from_file (ini, path, G_KEY_FILE_NONE, &local))
    {
      if (g_error_matches (local, G_FILE_ERROR, G_FILE_ERROR_NOENT))
        g_clear_error (&local);
      goto out;
    }
  groups = g_key_file_get_groups (ini, NULL);
  for (guint i = 0; groups[i] != NULL && local == NULL; i++)
    {
      SshPlace *p = g_new0 (SshPlace, 1);

      p->name = g_key_file_get_string (ini, groups[i], "name", NULL);
      p->host = g_key_file_get_string (ini, groups[i], "host", NULL);
      p->user = g_key_file_get_string (ini, groups[i], "user", NULL);
      p->folder = g_key_file_get_string (ini, groups[i], "folder", NULL);
      p->port = g_key_file_get_integer (ini, groups[i], "port", NULL);
      if (ssh_place_validate (p, &local))
        for (guint j = 0; j < places->len; j++)
          if (g_str_equal (p->name, ((SshPlace *) places->pdata[j])->name))
            {
              g_set_error_literal (&local, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                   _("Duplicate SSH connection name."));
              break;
            }
      if (local == NULL)
        g_ptr_array_add (places, p);
      else
        ssh_place_free (p);
    }
out:
  g_strfreev (groups);
  g_key_file_unref (ini);
  if (local != NULL)
    {
      g_propagate_error (error, local);
      g_ptr_array_unref (places);
      return NULL;
    }
  return places;
}

gboolean
ssh_places_save (const gchar *path, GPtrArray *places, GError **error)
{
  GKeyFile *ini = g_key_file_new ();
  gchar *dir = g_path_get_dirname (path);
  gchar *data = NULL;
  GFile *file;
  gboolean ok = FALSE;

  for (guint i = 0; i < places->len; i++)
    {
      SshPlace *p = places->pdata[i];
      gchar *group = g_strdup_printf ("connection %u", i + 1);

      if (!ssh_place_validate (p, error))
        { g_free (group); goto out; }
      for (guint j = 0; j < i; j++)
        if (g_str_equal (p->name, ((SshPlace *) places->pdata[j])->name))
          {
            g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                                 _("There is already a connection with this name."));
            g_free (group);
            goto out;
          }
      g_key_file_set_string (ini, group, "name", p->name);
      g_key_file_set_string (ini, group, "host", p->host);
      g_key_file_set_string (ini, group, "user", p->user);
      g_key_file_set_string (ini, group, "folder", p->folder);
      g_key_file_set_integer (ini, group, "port", p->port);
      g_free (group);
    }
  if (g_mkdir_with_parents (dir, 0700) != 0)
    {
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errno),
                   _("Cannot create %s: %s"), dir, g_strerror (errno));
      goto out;
    }
  data = g_key_file_to_data (ini, NULL, NULL);
  file = g_file_new_for_path (path);
  /* Replace privately and atomically; only these five fields survive. */
  ok = g_file_replace_contents (file, data, strlen (data), NULL, FALSE,
                                G_FILE_CREATE_PRIVATE | G_FILE_CREATE_REPLACE_DESTINATION,
                                NULL, NULL, error);
  g_object_unref (file);
out:
  g_free (data);
  g_free (dir);
  g_key_file_unref (ini);
  return ok;
}

SshBackend
ssh_backend_choose (const gchar *const *schemes)
{
  gchar *program;

  for (guint i = 0; schemes != NULL && schemes[i] != NULL; i++)
    if (g_str_equal (schemes[i], "sftp"))
      return SSH_BACKEND_GVFS;
  program = g_find_program_in_path ("sshfs");
  if (program == NULL)
    return SSH_BACKEND_NONE;
  g_free (program);
  return SSH_BACKEND_SSHFS;
}

static gboolean
private_directory (const gchar *path, GError **error)
{
  struct stat st;

  if (g_mkdir (path, 0700) != 0 && errno != EEXIST)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Cannot create %s: %s"), path, g_strerror (errno));
      return FALSE;
    }
  if (g_lstat (path, &st) != 0 || !S_ISDIR (st.st_mode) ||
      st.st_uid != getuid () || (st.st_mode & 0077) != 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                   _("%s must be a private directory owned by you, not a link."), path);
      return FALSE;
    }
  return TRUE;
}

gchar *
ssh_place_mountpoint (const SshPlace *p, GError **error)
{
  const gchar *runtime = g_getenv ("XDG_RUNTIME_DIR");

  if (!ssh_place_validate (p, error))
    return NULL;
  if (runtime == NULL || !g_path_is_absolute (runtime))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                           _("sshfs needs an absolute XDG_RUNTIME_DIR for this login session."));
      return NULL;
    }
  return g_build_filename (runtime, "manzolo-commander", "ssh", p->name, NULL);
}

/* A separate session prevents SSH from reading the file manager's terminal. */
static void
child_setup (gpointer data)
{
  setsid ();
}

static void
stop_process (GCancellable *cancel, gpointer data)
{
  pid_t pid = GPOINTER_TO_INT (data);

  kill (-pid, SIGKILL);
  kill (pid, SIGKILL);
}

static gboolean
run (const gchar *const *argv, const gchar *helper, GCancellable *cancel,
     GError **error)
{
  GSubprocessLauncher *launcher;
  GSubprocess *process;
  gchar stderr_text[16385] = { 0 };
  gint output, child_output;
  gulong handler = 0;
  gboolean ok;

  if (g_cancellable_set_error_if_cancelled (cancel, error))
    return FALSE;
  /* SSH inherits stderr and outlives sshfs. Wait for sshfs, not pipe EOF.
   * This anonymous file stays in memory and never becomes a log on disk. */
  output = memfd_create ("mc-ssh-stderr", MFD_CLOEXEC);
  child_output = output >= 0 ? fcntl (output, F_DUPFD_CLOEXEC, 3) : -1;
  if (child_output < 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Cannot capture SSH errors: %s"), g_strerror (errno));
      if (output >= 0)
        close (output);
      return FALSE;
    }
  launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
  g_subprocess_launcher_take_stderr_fd (launcher, child_output);
  g_subprocess_launcher_set_child_setup (launcher, child_setup, NULL, NULL);
  if (helper != NULL)
    {
      g_subprocess_launcher_setenv (launcher, "SSH_ASKPASS", helper, TRUE);
      g_subprocess_launcher_setenv (launcher, "SSH_ASKPASS_REQUIRE", "force", TRUE);
    }
  process = g_subprocess_launcher_spawnv (launcher, argv, error);
  g_object_unref (launcher);
  if (process == NULL)
    {
      close (output);
      return FALSE;
    }
  if (cancel != NULL)
    handler = g_cancellable_connect (cancel, G_CALLBACK (stop_process),
        GINT_TO_POINTER ((gint) g_ascii_strtoll (g_subprocess_get_identifier (process), NULL, 10)), NULL);
  ok = g_subprocess_wait (process, NULL, error);
  /* pread does not move the offset still used by a background SSH child. */
  ssize_t length = pread (output, stderr_text, sizeof stderr_text - 1, 0);
  if (length > 0)
    stderr_text[length] = '\0';
  close (output);
  if (handler != 0)
    g_cancellable_disconnect (cancel, handler);
  if (ok && g_cancellable_set_error_if_cancelled (cancel, error))
    ok = FALSE;
  if (ok && !g_subprocess_get_successful (process))
    {
      gchar *valid = g_utf8_make_valid (stderr_text, -1);

      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, _("%s failed: %s"),
                   argv[0], *valid ? valid : _("No details returned."));
      g_free (valid);
      ok = FALSE;
    }
  g_object_unref (process);
  return ok;
}

static gboolean
mounted_here (const gchar *path, const gchar *remote, GError **error)
{
  /* The tests give a table of their own, written by a fake sshfs. */
  const gchar *test = g_getenv ("MC_TEST_MOUNTS");
  FILE *table = setmntent (test != NULL ? test : "/proc/self/mounts", "r");
  struct mntent entry;
  gchar buffer[16384];
  gboolean found = FALSE;

  if (table == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           _("Cannot read the mount table."));
      return FALSE;
    }
  while (getmntent_r (table, &entry, buffer, sizeof buffer) != NULL)
    if (g_str_equal (entry.mnt_dir, path))
      {
        found = TRUE;
        if (!g_str_equal (entry.mnt_type, "fuse.sshfs") ||
            !g_str_has_prefix (entry.mnt_fsname, "sftp://") ||
            (remote != NULL && !g_str_equal (entry.mnt_fsname, remote)))
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                               _("This connection name is already mounted with different settings. Unmount it first."));
        break;
      }
  endmntent (table);
  return found;
}

gboolean
ssh_place_is_mounted (const SshPlace *p)
{
  gchar *path = ssh_place_mountpoint (p, NULL);
  GError *error = NULL;
  gboolean mounted = path != NULL && mounted_here (path, NULL, &error);

  mounted = mounted && error == NULL;
  g_clear_error (&error);
  g_free (path);
  return mounted;
}

/* The lock is outside the mount tree, so names ending in .lock also work. */
static gint
connection_lock (const gchar *path, GError **error)
{
  const gchar *runtime = g_getenv ("XDG_RUNTIME_DIR");
  gchar *base = g_build_filename (runtime, "manzolo-commander", NULL);
  gchar *parent = g_path_get_dirname (path);
  gchar *locks = g_build_filename (base, "ssh-locks", NULL);
  gchar *name = g_path_get_basename (path);
  gchar *lockpath = g_build_filename (locks, name, NULL);
  gint fd = -1;
  struct stat st;

  if (!private_directory (runtime, error) || !private_directory (base, error) ||
      !private_directory (parent, error) || !private_directory (locks, error))
    goto out;
  fd = open (lockpath, O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_RDWR, 0600);
  if (fd < 0 || fstat (fd, &st) != 0 || !S_ISREG (st.st_mode) ||
      st.st_uid != getuid () || (st.st_mode & 0077) != 0 ||
      flock (fd, LOCK_EX | LOCK_NB) != 0)
    {
      if (fd >= 0)
        close (fd);
      fd = -1;
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_BUSY,
                           _("This SSH connection is already being changed or its lock is not private."));
    }
out:
  g_free (lockpath);
  g_free (name);
  g_free (locks);
  g_free (parent);
  g_free (base);
  return fd;
}

static gboolean
unmount_path (const gchar *path, GCancellable *cancel, GError **error)
{
  gchar *program = g_find_program_in_path ("fusermount3");
  gboolean ok = FALSE;

  if (program == NULL)
    program = g_find_program_in_path ("fusermount");
  if (program == NULL)
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                         _("Install fusermount3 or fusermount to unmount SSH folders."));
  else
    {
      const gchar *argv[] = { program, "-u", "--", path, NULL };

      ok = run (argv, NULL, cancel, error);
      if (ok)
        g_rmdir (path);
    }
  g_free (program);
  return ok;
}

static gboolean
has_display (void)
{
  const gchar *x = g_getenv ("DISPLAY");
  const gchar *wayland = g_getenv ("WAYLAND_DISPLAY");

  return (x != NULL && *x != '\0') || (wayland != NULL && *wayland != '\0');
}

/* ssh's own words about the server's key say nothing to most people: the
 * first time a server is seen, and when its key changed. */
static void
explain_host_key (GError **error, const SshPlace *p)
{
  gchar *known = p->port == 22 ? g_strdup (p->host)
                               : g_strdup_printf ("[%s]:%u", p->host, p->port);
  gchar *text = NULL;

  if (strstr ((*error)->message, "IDENTIFICATION HAS CHANGED") != NULL)
    text = g_strdup_printf (
        _("The key of %s is not the one it had before: the server may have been "
        "reinstalled, or someone may be in between. Check with its "
        "administrator, then remove the old key with: ssh-keygen -R \"%s\""),
        p->host, known);
  else if (strstr ((*error)->message, "Host key verification failed") != NULL)
    text = g_strdup_printf (
        _("%s is not known yet, and its key must be accepted once. From a "
        "terminal: ssh -p %u %s@%s, answer yes, then Connect again."),
        p->host, p->port, p->user, p->host);
  if (text != NULL)
    {
      g_clear_error (error);
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, text);
      g_free (text);
    }
  g_free (known);
}

gchar *
ssh_place_mount (const SshPlace *p, GCancellable *cancel, GError **error)
{
  gchar *path = ssh_place_mountpoint (p, error);
  gchar *hostname = NULL, *remote = NULL;
  gchar *port = NULL, *helper = NULL, *uri = NULL;
  gint lock = -1;
  GError *local = NULL;
  gboolean mounted;

  if (path == NULL)
    return NULL;
  lock = connection_lock (path, error);
  if (lock < 0)
    goto out;
  hostname = remote_host (p);
  remote = g_strdup_printf ("%s@%s:%s", p->user, hostname, p->folder);
  /* Include the port in the mount identity so edited settings never reuse it. */
  gchar *identity = ssh_place_uri (p);
  mounted = mounted_here (path, identity, &local);
  if (local != NULL)
    { g_propagate_error (error, local); g_free (identity); goto out; }
  if (mounted)
    { uri = g_filename_to_uri (path, NULL, error); g_free (identity); goto out; }
  if (!private_directory (path, error))
    { g_free (identity); goto out; }
  GDir *dir = g_dir_open (path, 0, error);
  if (dir == NULL)
    { g_free (identity); goto out; }
  gboolean empty = g_dir_read_name (dir) == NULL;
  g_dir_close (dir);
  if (!empty)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY,
                           _("The SSH mount folder is not empty."));
      g_free (identity);
      goto out;
    }
  port = g_strdup_printf ("%u", p->port);
  gchar *fsname = g_strconcat ("fsname=", identity, NULL);
  const gchar *argv[] = { "sshfs", "-p", port,
    "-o", "BatchMode=yes", "-o", "ConnectTimeout=15", "-o", "ConnectionAttempts=1",
    "-o", fsname, remote, path, NULL };
  gboolean ok = run (argv, NULL, cancel, &local);
  if (!ok && !g_error_matches (local, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      const gchar *configured = g_getenv ("SSH_ASKPASS");

      helper = g_find_program_in_path (configured != NULL && *configured ? configured : "ssh-askpass");
      /* The helper is a window: without a display it only fails, and the
       * server then counts one more wrong login. */
      if (helper != NULL && !has_display ())
        g_clear_pointer (&helper, g_free);
      if (helper != NULL)
        {
          g_clear_error (&local);
          argv[4] = "BatchMode=no";
          ok = run (argv, helper, cancel, &local);
        }
      else
        g_prefix_error (&local, _("Keys and the SSH agent did not connect. For a password or host confirmation, install an SSH askpass helper and set SSH_ASKPASS. "));
    }
  g_free (fsname);
  if (!ok && local != NULL)
    explain_host_key (&local, p);
  if (ok)
    uri = g_filename_to_uri (path, NULL, error);
  else
    {
      GError *cleanup_error = NULL;

      /* A daemon may have mounted just before cancellation reached it. */
      if (mounted_here (path, identity, &cleanup_error) && cleanup_error == NULL)
        unmount_path (path, NULL, &cleanup_error);
      if (cleanup_error != NULL)
        {
          g_prefix_error (&local, _("The mount at %s may still need Disconnect: %s. "),
                          path, cleanup_error->message);
          g_clear_error (&cleanup_error);
        }
      g_rmdir (path);
      g_propagate_error (error, local);
    }
  g_free (identity);
out:
  if (lock >= 0)
    close (lock);
  g_free (helper);
  g_free (port);
  g_free (remote);
  g_free (hostname);
  g_free (path);
  return uri;
}

gboolean
ssh_place_unmount (const SshPlace *p, GCancellable *cancel, GError **error)
{
  gchar *path = ssh_place_mountpoint (p, error);
  gboolean ok = FALSE;
  gint lock;

  if (path == NULL)
    return FALSE;
  lock = connection_lock (path, error);
  if (lock >= 0)
    {
      struct stat st;
      GError *local = NULL;
      gboolean mounted = mounted_here (path, NULL, &local);

      if (local != NULL)
        g_propagate_error (error, local);
      else if (!mounted && g_lstat (path, &st) == 0 && S_ISLNK (st.st_mode))
        g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                             _("The SSH mount folder must not be a link."));
      else
        ok = unmount_path (path, cancel, error);
      close (lock);
    }
  g_free (path);
  return ok;
}
