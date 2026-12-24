/* terminal.c - which terminal to open in a folder. See terminal.h. */
#include "terminal.h"

#include <gio/gio.h>
#include <string.h>
#ifdef G_OS_UNIX
#include <gio/gunixmounts.h>
#include <stdlib.h>
#endif

#ifdef G_OS_WIN32
static const gchar *const known[] = { "wt.exe", "powershell.exe", "cmd.exe" };
#else
/* The first two ask the desktop which one the person chose. */
static const gchar *const known[] = {
  "xdg-terminal-exec", "x-terminal-emulator", "ptyxis", "gnome-terminal",
  "kgx", "konsole", "xfce4-terminal", "mate-terminal", "qterminal",
  "lxterminal", "foot", "kitty", "alacritty", "wezterm", "ghostty", "xterm"
};
#endif

/* The program with its full path, and the arguments it was written with. */
static gchar **
command_from (const gchar *text)
{
  gchar **argv = NULL;
  gchar  *program;

  if (text == NULL || !g_shell_parse_argv (text, NULL, &argv, NULL))
    return NULL;
  program = g_find_program_in_path (argv[0]);
  if (program == NULL)
    {
      g_strfreev (argv);
      return NULL;
    }
  g_free (argv[0]);
  argv[0] = program;
  return argv;
}

/* Nearly all of them start where they are started from. These, when one is
 * already running, open the window from there: they have to be told. */
static gchar **
tell_folder (gchar **argv, const gchar *dir)
{
  gchar        *name = g_path_get_basename (argv[0]);
  GPtrArray    *all;
  gboolean      ptyxis = g_str_equal (name, "ptyxis");
  gboolean      wt = g_ascii_strcasecmp (name, "wt.exe") == 0;

  g_free (name);
  if ((!ptyxis && !wt) || argv[1] != NULL)
    return argv;
  all = g_ptr_array_new ();
  g_ptr_array_add (all, g_strdup (argv[0]));
  if (ptyxis)
    g_ptr_array_add (all, g_strdup ("--new-window"));
  g_ptr_array_add (all, g_strdup ("-d"));
  g_ptr_array_add (all, g_strdup (dir));
  g_ptr_array_add (all, NULL);
  g_strfreev (argv);
  return (gchar **) g_ptr_array_free (all, FALSE);
}

static gchar **
find_terminal (const gchar *setting)
{
  gchar **argv = command_from (setting);
  gsize   i;

  if (argv == NULL)
    argv = command_from (g_getenv ("TERMINAL"));
  for (i = 0; argv == NULL && i < G_N_ELEMENTS (known); i++)
    argv = command_from (known[i]);
  return argv;
}

gchar **
mc_terminal_command (const gchar *setting, const gchar *dir)
{
  gchar **argv = find_terminal (setting);

  return argv != NULL ? tell_folder (argv, dir) : NULL;
}

/* What each wants before a command to run. All those that can be the
 * x-terminal-emulator of Debian take "-e". */
static const gchar *
before_command (const gchar *program)
{
  static const gchar *const ways[][2] = {
    { "xdg-terminal-exec", NULL }, { "foot", NULL }, { "kitty", NULL },
    { "wt.exe", NULL }, { "ptyxis", "--" }, { "gnome-terminal", "--" },
    { "kgx", "--" }, { "xfce4-terminal", "-x" }, { "mate-terminal", "-x" },
  };
  gchar       *name = g_path_get_basename (program);
  const gchar *way = "-e";
  gsize        i;

#ifdef G_OS_UNIX
  if (g_str_equal (name, "x-terminal-emulator"))
    {
      char *real = realpath (program, NULL);

      if (real != NULL)
        {
          g_free (name);
          name = g_path_get_basename (real);
          free (real);
        }
    }
#endif
  for (i = 0; i < G_N_ELEMENTS (ways); i++)
    if (g_ascii_strcasecmp (name, ways[i][0]) == 0)
      way = ways[i][1];
  g_free (name);
  return way;
}

gchar **
mc_terminal_command_running (const gchar *setting, const gchar *const *command)
{
  gchar      **argv = find_terminal (setting), *name;
  GPtrArray   *all;
  const gchar *way;
  gboolean     wt;
  gsize        i;

#ifdef G_OS_WIN32
  /* Only the Terminal takes a command as it is; the others are the console
   * that Windows gives to any program. */
  name = argv != NULL ? g_path_get_basename (argv[0]) : g_strdup ("");
  wt = g_ascii_strcasecmp (name, "wt.exe") == 0;
  g_free (name);
  if (!wt)
    {
      g_strfreev (argv);
      return g_strdupv ((gchar **) command);
    }
#endif
  if (argv == NULL)
    return NULL;
  name = g_path_get_basename (argv[0]);
  wt = g_ascii_strcasecmp (name, "wt.exe") == 0;
  all = g_ptr_array_new ();
  for (i = 0; argv[i] != NULL; i++)
    g_ptr_array_add (all, g_strdup (argv[i]));
  if (g_str_equal (name, "ptyxis") && argv[1] == NULL)
    g_ptr_array_add (all, g_strdup ("--new-window"));
  g_free (name);
  if ((way = before_command (argv[0])) != NULL)
    g_ptr_array_add (all, g_strdup (way));
  for (i = 0; command[i] != NULL; i++)
    if (wt)
      {
        /* There ";" begins another tab. */
        gchar **parts = g_strsplit (command[i], ";", -1);

        g_ptr_array_add (all, g_strjoinv ("\\;", parts));
        g_strfreev (parts);
      }
    else
      g_ptr_array_add (all, g_strdup (command[i]));
  g_ptr_array_add (all, NULL);
  g_strfreev (argv);
  return (gchar **) g_ptr_array_free (all, FALSE);
}

static GUri *
server_of (const gchar *uri)
{
  GUri *parsed = g_uri_parse (uri, G_URI_FLAGS_NONE, NULL);

  if (parsed != NULL && (!g_str_equal (g_uri_get_scheme (parsed), "sftp") ||
                         g_uri_get_host (parsed) == NULL ||
                         *g_uri_get_host (parsed) == '\0'))
    g_clear_pointer (&parsed, g_uri_unref);
  return parsed;
}

gchar **
mc_terminal_ssh (const gchar *uri, const gchar *key)
{
  GUri        *server = server_of (uri);
  GPtrArray   *all;
  const gchar *folder, *user;
  gchar       *program = g_find_program_in_path ("ssh"), *quoted;

  if (server == NULL || program == NULL)
    {
      g_clear_pointer (&server, g_uri_unref);
      g_free (program);
      return NULL;
    }
  all = g_ptr_array_new ();
  g_ptr_array_add (all, program);
  g_ptr_array_add (all, g_strdup ("-t"));
  if (g_uri_get_port (server) > 0)
    {
      g_ptr_array_add (all, g_strdup ("-p"));
      g_ptr_array_add (all, g_strdup_printf ("%d", g_uri_get_port (server)));
    }
  if (key != NULL && *key != '\0')
    {
      g_ptr_array_add (all, g_strdup ("-i"));
      g_ptr_array_add (all, g_strdup (key));
      g_ptr_array_add (all, g_strdup ("-o"));
      g_ptr_array_add (all, g_strdup ("IdentitiesOnly=yes"));
    }
  user = g_uri_get_user (server) != NULL ? g_uri_get_user (server)
                                         : g_uri_get_userinfo (server);
  if (user != NULL && *user != '\0')
    {
      g_ptr_array_add (all, g_strdup ("-l"));
      g_ptr_array_add (all, g_strdup (user));
    }
  /* A host that begins with "-" is not an option. */
  g_ptr_array_add (all, g_strdup ("--"));
  g_ptr_array_add (all, g_strdup (g_uri_get_host (server)));
  folder = g_uri_get_path (server);
  quoted = g_shell_quote (*folder != '\0' ? folder : "/");
  g_ptr_array_add (all, g_strdup_printf ("cd -- %s && exec $SHELL -l", quoted));
  g_ptr_array_add (all, NULL);
  g_free (quoted);
  g_uri_unref (server);
  return (gchar **) g_ptr_array_free (all, FALSE);
}

gchar *
mc_terminal_saved_key (const gchar *ini, const gchar *uri)
{
  GUri     *server = server_of (uri);
  GKeyFile *file = g_key_file_new ();
  gchar    *key = NULL, **groups = NULL;
  gsize     i;

  if (server != NULL && g_key_file_load_from_file (file, ini, G_KEY_FILE_NONE,
                                                   NULL))
    groups = g_key_file_get_groups (file, NULL);
  for (i = 0; groups != NULL && groups[i] != NULL && key == NULL; i++)
    {
      gchar       *host = g_key_file_get_string (file, groups[i], "host", NULL);
      gchar       *user = g_key_file_get_string (file, groups[i], "user", NULL);
      gint         port = g_key_file_get_integer (file, groups[i], "port", NULL);
      const gchar *wanted = g_uri_get_user (server) != NULL
                                ? g_uri_get_user (server)
                                : g_uri_get_userinfo (server);

      if (host != NULL &&
          g_ascii_strcasecmp (host, g_uri_get_host (server)) == 0 &&
          g_strcmp0 (user, wanted) == 0 &&
          port == (g_uri_get_port (server) > 0 ? g_uri_get_port (server) : 22))
        key = g_key_file_get_string (file, groups[i], "key", NULL);
      g_free (user);
      g_free (host);
    }
  g_strfreev (groups);
  g_key_file_unref (file);
  g_clear_pointer (&server, g_uri_unref);
  return key;
}

gchar *
mc_terminal_mounted_from (const gchar *path)
{
  gchar *uri = NULL;
#ifdef G_OS_UNIX
  /* Read from the list of the mounts: the folder itself may be waiting for a
   * server that is gone. */
  GList *mounts, *l;

  G_GNUC_BEGIN_IGNORE_DEPRECATIONS   /* the new names are of GLib 2.84 */
  mounts = g_unix_mounts_get (NULL);

  for (l = mounts; l != NULL; l = l->next)
    {
      const gchar *at = g_unix_mount_get_mount_path (l->data);
      const gchar *from = g_unix_mount_get_device_path (l->data);
      gsize        n = strlen (at);

      if (g_strcmp0 (g_unix_mount_get_fs_type (l->data), "fuse.sshfs") == 0 &&
          g_str_has_prefix (from, "sftp://") && strncmp (path, at, n) == 0 &&
          (path[n] == '\0' || path[n] == '/'))
        {
          gchar *rest = g_uri_escape_string (path + n, "/", FALSE);
          gsize  m = strlen (from);

          g_free (uri);
          while (m > 0 && *rest != '\0' && from[m - 1] == '/')
            m--;
          uri = g_strdup_printf ("%.*s%s", (gint) m, from, rest);
          g_free (rest);
        }
    }
  g_list_free_full (mounts, (GDestroyNotify) g_unix_mount_free);
  G_GNUC_END_IGNORE_DEPRECATIONS
#endif
  return uri;
}

gchar *
mc_terminal_quote (const gchar *argument)
{
  GString *text = g_string_new ("\"");
  guint    slashes = 0;

  for (; *argument != '\0'; argument++)
    {
      if (*argument == '"')     /* all those before it, and one for it */
        for (slashes++; slashes > 0; slashes--)
          g_string_append_c (text, '\\');
      slashes = *argument == '\\' ? slashes + 1 : 0;
      g_string_append_c (text, *argument);
    }
  for (; slashes > 0; slashes--)
    g_string_append_c (text, '\\');
  g_string_append_c (text, '"');
  return g_string_free (text, FALSE);
}
