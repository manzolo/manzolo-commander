/* terminal.c - which terminal to open in a folder. See terminal.h. */
#include "terminal.h"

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

gchar **
mc_terminal_command (const gchar *setting, const gchar *dir)
{
  gchar **argv = command_from (setting);
  gsize   i;

  if (argv == NULL)
    argv = command_from (g_getenv ("TERMINAL"));
  for (i = 0; argv == NULL && i < G_N_ELEMENTS (known); i++)
    argv = command_from (known[i]);
  return argv != NULL ? tell_folder (argv, dir) : NULL;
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
