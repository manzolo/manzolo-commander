/* remote.c - the connections to the servers. See remote.h. */
#include "remote.h"
#include "i18n.h"

#include <string.h>

#include "vfs.h"

/* The connections of this program, by their root: how each was asked for. */
static GHashTable *opened;
/* Roots with a file open in another program, perhaps. */
static GHashTable *used;

/* The folder where SSH Places puts what it mounts with sshfs. */
static gchar *
own_mounts (void)
{
  const gchar *runtime = g_getenv ("XDG_RUNTIME_DIR");

  return runtime != NULL && g_path_is_absolute (runtime)
             ? g_build_filename (runtime, "manzolo-commander", "ssh", NULL)
             : NULL;
}

/* The mount of ours that a file of this computer is in, or NULL. */
static gchar *
own_mount_of (const gchar *uri)
{
  gchar *path = g_filename_from_uri (uri, NULL, NULL);
  gchar *all = own_mounts (), *mount = NULL;
  gsize  n = all != NULL ? strlen (all) : 0;

  if (path != NULL && all != NULL && strncmp (path, all, n) == 0 &&
      G_IS_DIR_SEPARATOR (path[n]) && path[n + 1] != '\0')
    {
      gsize end = n + 1 + strcspn (path + n + 1, G_DIR_SEPARATOR_S);

      mount = g_strndup (path, end);
    }
  g_free (all);
  g_free (path);
  return mount;
}

gchar *
mc_remote_root (const gchar *uri)
{
  static const gchar *const known[] = {
    "sftp", "ftp", "ftps", "ftpis", "dav", "davs", "smb", "afp", "nfs"
  };
  gchar *scheme = uri != NULL ? g_uri_parse_scheme (uri) : NULL;
  gchar *root = NULL;
  gsize  i;

  if (scheme == NULL)
    return NULL;
  if (g_str_equal (scheme, "file"))
    {
      gchar *mount = own_mount_of (uri);

      root = mount != NULL ? g_filename_to_uri (mount, NULL, NULL) : NULL;
      g_free (mount);
    }
  for (i = 0; root == NULL && i < G_N_ELEMENTS (known); i++)
    if (g_str_equal (scheme, known[i]) &&
        g_str_has_prefix (uri + strlen (scheme), "://"))
      {
        const gchar *host = uri + strlen (scheme) + 3;
        gsize        n = strcspn (host, "/");

        /* Of a Windows server each share is a connection. */
        if (g_str_equal (scheme, "smb") && host[n] == '/' &&
            host[n + 1] != '\0' && host[n + 1] != '/')
          n += 1 + strcspn (host + n + 1, "/");
        if (g_str_equal (scheme, "sftp") && n > 3 &&
            strncmp (host + n - 3, ":22", 3) == 0)
          n -= 3;
        if (n > 0)
          root = g_strdup_printf ("%s://%.*s/", scheme, (gint) n, host);
      }
  g_free (scheme);
  return root;
}

void
mc_remote_opened (const gchar *uri)
{
  gchar *root = mc_remote_root (uri);

  if (root == NULL)
    return;
  if (opened == NULL)
    opened = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  g_hash_table_replace (opened, root, g_strdup (uri));
}

void
mc_remote_used (const gchar *uri)
{
  gchar *root = mc_remote_root (uri);

  if (root == NULL)
    return;
  if (used == NULL)
    used = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_hash_table_add (used, root);
}

static gboolean
link_is_in (const gchar *link, const gchar *path)
{
  gchar   *target = g_file_read_link (link, NULL);
  gsize    n = strlen (path);
  gboolean in = target != NULL && strncmp (target, path, n) == 0 &&
                (target[n] == '\0' || target[n] == '/');

  g_free (target);
  return in;
}

gboolean
mc_remote_folder_in_use (const gchar *path)
{
  GDir        *all = g_dir_open ("/proc", 0, NULL);
  const gchar *pid, *fd;
  gboolean     in_use = FALSE;

  while (all != NULL && !in_use && (pid = g_dir_read_name (all)) != NULL)
    if (g_ascii_isdigit (pid[0]))
      {
        gchar *cwd = g_strdup_printf ("/proc/%s/cwd", pid);
        gchar *folder = g_strdup_printf ("/proc/%s/fd", pid);
        GDir  *files = g_dir_open (folder, 0, NULL);

        in_use = link_is_in (cwd, path);
        while (files != NULL && !in_use &&
               (fd = g_dir_read_name (files)) != NULL)
          {
            gchar *link = g_build_filename (folder, fd, NULL);

            in_use = link_is_in (link, path);
            g_free (link);
          }
        g_clear_pointer (&files, g_dir_close);
        g_free (folder);
        g_free (cwd);
      }
  g_clear_pointer (&all, g_dir_close);
  return in_use;
}

/* ---- taking one down ------------------------------------------------------ */

typedef struct {
  gchar           *uri, *root;
  GMountOperation *operation;
  McRemoteLeave    leave;
  McRemoteDone     done;
  gpointer         user_data;
  void           (*close) (const gchar *uri);   /* of a plugin */
} Going;

static void
going_end (Going *g, GError *error)
{
  /* Down already: there is nothing left to do. */
  if (error != NULL && (g_error_matches (error, G_IO_ERROR,
                                         G_IO_ERROR_NOT_MOUNTED) ||
                        g_error_matches (error, G_IO_ERROR,
                                         G_IO_ERROR_NOT_FOUND)))
    g_clear_error (&error);
  if (error == NULL)
    {
      if (opened != NULL)
        g_hash_table_remove (opened, g->root);
      if (used != NULL)
        g_hash_table_remove (used, g->root);
    }
  if (g->done != NULL)
    g->done (error, g->user_data);
  g_clear_error (&error);
  g_clear_object (&g->operation);
  g_free (g->uri);
  g_free (g->root);
  g_free (g);
}

static gboolean
going_leave (Going *g, const gchar *root, GError **error)
{
  if (g->leave == NULL || g->leave (root, g->user_data))
    return TRUE;
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_BUSY,
                       _("The panels could not leave this location, or a file operation is still running."));
  return FALSE;
}

static void
on_unmounted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  GError *error = NULL;

  g_mount_unmount_with_operation_finish (G_MOUNT (source), result, &error);
  going_end (user_data, error);
}

static void
on_mount_found (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Going  *g = user_data;
  GError *error = NULL;
  GMount *mount = g_file_find_enclosing_mount_finish (G_FILE (source), result,
                                                      &error);

  if (mount != NULL)
    {
      GFile *top = g_mount_get_root (mount);
      gchar *root = g_file_get_uri (top);
      /* Where the programs that do not know GVfs see it. */
      gchar *path = g_file_get_path (top);

      /* sshfs refuses by itself; GVfs would cut them off. */
      if (path != NULL && mc_remote_folder_in_use (path))
        g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_BUSY,
                             _("A program has a file or a folder of it open"));
      else if (going_leave (g, root, &error))
        {
          g_mount_unmount_with_operation (mount, G_MOUNT_UNMOUNT_NONE,
                                          g->operation, NULL, on_unmounted, g);
          g = NULL;
        }
      g_free (path);
      g_free (root);
      g_object_unref (top);
      g_object_unref (mount);
    }
  if (g != NULL)
    going_end (g, error);
}

static void
on_sshfs_unmounted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Going  *g = user_data;
  GError *error = NULL;
  gchar  *text = NULL;

  if (g_subprocess_communicate_utf8_finish (G_SUBPROCESS (source), result,
                                            NULL, &text, &error))
    {
      if (g_subprocess_get_successful (G_SUBPROCESS (source)))
        {
          gchar *path = g_filename_from_uri (g->root, NULL, NULL);
          GFile *folder = g_file_new_for_path (path);

          g_file_delete (folder, NULL, NULL);   /* empty now, or it stays */
          g_object_unref (folder);
          g_free (path);
        }
      else
        g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_BUSY,
                             text != NULL && *g_strstrip (text) != '\0'
                                 ? text : _("It is in use"));
    }
  g_free (text);
  going_end (g, error);
}

static void
unmount_sshfs (Going *g)
{
  gchar  *program = g_find_program_in_path ("fusermount3");
  gchar  *path = g_filename_from_uri (g->root, NULL, NULL);
  GError *error = NULL;

  if (program == NULL)
    program = g_find_program_in_path ("fusermount");
  if (program == NULL)
    g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                         _("Install fusermount3 or fusermount to unmount SSH folders."));
  else
    {
      /* No "-z": what is in use is not taken away. */
      GSubprocess *process = g_subprocess_new (
          G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
          &error, program, "-u", "--", path, NULL);

      if (process != NULL)
        {
          g_subprocess_communicate_utf8_async (process, NULL, NULL,
                                               on_sshfs_unmounted, g);
          g_object_unref (process);
          g = NULL;
        }
    }
  g_free (program);
  g_free (path);
  if (g != NULL)
    going_end (g, error);
}

static void
close_in_thread (GTask *task, gpointer source, gpointer data,
                 GCancellable *cancellable)
{
  Going *g = data;

  g->close (g->uri);
  g_task_return_boolean (task, TRUE);
}

static void
on_closed (GObject *source, GAsyncResult *result, gpointer user_data)
{
  going_end (user_data, NULL);
}

static gboolean
start_going (gpointer user_data)
{
  Going  *g = user_data;
  GError *error = NULL;

  g->close = mc_vfs_get_disconnect (g->uri);
  if (g->close != NULL || g_str_has_prefix (g->root, "file:"))
    {
      /* The usual port may be written in the address of a panel, or not. */
      gchar *other = g_str_has_prefix (g->root, "sftp:")
          ? g_strdup_printf ("%.*s:22/", (gint) strlen (g->root) - 1, g->root)
          : g_strdup (g->root);

      if (!going_leave (g, g->root, &error) || !going_leave (g, other, &error))
        going_end (g, error);
      else if (g->close != NULL)
        {
          GTask *task = g_task_new (NULL, NULL, on_closed, g);

          g_task_set_task_data (task, g, NULL);
          g_task_run_in_thread (task, close_in_thread);
          g_object_unref (task);
        }
      else
        unmount_sshfs (g);
      g_free (other);
    }
  else
    {
      GFile *file = g_file_new_for_uri (g->uri);

      g_file_find_enclosing_mount_async (file, G_PRIORITY_DEFAULT, NULL,
                                         on_mount_found, g);
      g_object_unref (file);
    }
  return G_SOURCE_REMOVE;
}

void
mc_remote_disconnect (const gchar *uri, GMountOperation *operation,
                      McRemoteLeave leave, McRemoteDone done,
                      gpointer user_data)
{
  Going *g;
  gchar *root = mc_remote_root (uri);

  g_return_if_fail (root != NULL);
  g = g_new0 (Going, 1);
  g->uri = g_strdup (uri);
  g->root = root;
  g->operation = operation != NULL ? g_object_ref (operation) : NULL;
  g->leave = leave;
  g->done = done;
  g->user_data = user_data;
  g_idle_add (start_going, g);
}

/* ---- the end of the program ----------------------------------------------- */

static void
on_one_down (const GError *error, gpointer user_data)
{
  /* In use: it stays, as it would without us. */
  if (error != NULL)
    g_debug ("a connection stays: %s", error->message);
  (*(guint *) user_data)--;
}

static gboolean
on_enough (gpointer user_data)
{
  *(gboolean *) user_data = TRUE;
  return G_SOURCE_REMOVE;
}

void
mc_remote_disconnect_all (guint wait_ms)
{
  /* Static: an answer may come after we gave up waiting. */
  static guint   left;
  GHashTableIter iter;
  gpointer       root, uri;
  gboolean       enough = FALSE;
  guint          timer;

  if (opened == NULL || g_hash_table_size (opened) == 0)
    return;
  g_hash_table_iter_init (&iter, opened);
  while (g_hash_table_iter_next (&iter, &root, &uri))
    if (used == NULL || !g_hash_table_contains (used, root))
      {
        left++;
        mc_remote_disconnect (uri, NULL, NULL, on_one_down, &left);
      }
  timer = g_timeout_add (wait_ms, on_enough, &enough);
  while (left > 0 && !enough)
    g_main_context_iteration (NULL, TRUE);
  if (!enough)
    g_source_remove (timer);
}
