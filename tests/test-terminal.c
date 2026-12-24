/* test-terminal.c - which terminal is chosen, among programs made here. */
#include <glib/gstdio.h>
#include <string.h>

#ifdef G_OS_UNIX
#include <unistd.h>
#endif

#include "terminal.h"

#ifdef G_OS_WIN32
#define EXE ".exe"
#define KNOWN "powershell.exe"
#define TOLD "wt.exe"
#else
#define EXE ""
#define KNOWN "xterm"
#define TOLD "ptyxis"
#endif

static gchar *bin;

static void
install (const gchar *name)
{
  gchar *path = g_build_filename (bin, name, NULL);

  g_assert_true (g_file_set_contents (path, "", 0, NULL));
  g_chmod (path, 0755);
  g_free (path);
}

static void
uninstall (const gchar *name)
{
  gchar *path = g_build_filename (bin, name, NULL);

  g_unlink (path);
  g_free (path);
}

/* The program's name and the arguments, "xterm -a". */
static gchar *
chosen (const gchar *setting)
{
  gchar **argv = mc_terminal_command (setting, "/some/dir");
  gchar  *text, *name;

  if (argv == NULL)
    return g_strdup ("none");
  g_assert_true (g_path_is_absolute (argv[0]));
  name = g_path_get_basename (argv[0]);
  g_free (argv[0]);
  argv[0] = name;
  text = g_strjoinv (" ", argv);
  g_strfreev (argv);
  return text;
}

#define CHOSEN(expected, setting) \
  G_STMT_START { \
    gchar *chosen_ = chosen (setting); \
    g_assert_cmpstr (chosen_, ==, expected); \
    g_free (chosen_); \
  } G_STMT_END

static void
test_choice (void)
{
#ifndef G_OS_WIN32    /* there the system's own are always found */
  CHOSEN ("none", NULL);
  CHOSEN ("none", "mine");
#endif
  install (KNOWN);
#ifndef G_OS_WIN32
  CHOSEN (KNOWN, NULL);
  CHOSEN (KNOWN, "not-installed --at all");
  CHOSEN (KNOWN, "\"broken");
#endif
  install ("theirs" EXE);
  g_setenv ("TERMINAL", "theirs" EXE " -x", TRUE);
  CHOSEN ("theirs" EXE " -x", NULL);
  install ("mine" EXE);
  CHOSEN ("mine" EXE, "mine" EXE);
  CHOSEN ("mine" EXE " --two words", "mine" EXE " --two words");
  g_unsetenv ("TERMINAL");
  install (TOLD);
#ifdef G_OS_WIN32
  CHOSEN (TOLD " -d /some/dir", TOLD);
#else
  CHOSEN (TOLD " --new-window -d /some/dir", NULL);
#endif
  CHOSEN (TOLD " -p Work", TOLD " -p Work");
  uninstall (KNOWN);
  uninstall ("theirs" EXE);
  uninstall ("mine" EXE);
  uninstall (TOLD);
}

static gchar *
joined (gchar **argv)
{
  gchar *text, *name;

  if (argv == NULL)
    return g_strdup ("none");
  name = g_path_get_basename (argv[0]);
  g_free (argv[0]);
  argv[0] = name;
  text = g_strjoinv ("|", argv);
  g_strfreev (argv);
  return text;
}

#define JOINED(expected, argv) \
  G_STMT_START { \
    gchar *joined_ = joined (argv); \
    g_assert_cmpstr (joined_, ==, expected); \
    g_free (joined_); \
  } G_STMT_END

/* A shell of the server, in the folder. */
static void
test_ssh (void)
{
  JOINED ("none", mc_terminal_ssh ("sftp://a@b/", NULL));
  install ("ssh" EXE);
  JOINED ("ssh" EXE "|-t|-l|a|--|b|cd -- '/' && exec $SHELL -l",
          mc_terminal_ssh ("sftp://a@b", NULL));
  JOINED ("ssh" EXE "|-t|-p|2222|-i|/k|-o|IdentitiesOnly=yes|-l|a|--|::1|"
          "cd -- '/x y/it'\\''s; $(no)' && exec $SHELL -l",
          mc_terminal_ssh ("sftp://a@[::1]:2222/x%20y/it's;%20$(no)", "/k"));
  /* No user: ssh knows. A host that would be an option is not. */
  JOINED ("ssh" EXE "|-t|--|-oProxyCommand=x|cd -- '/' && exec $SHELL -l",
          mc_terminal_ssh ("sftp://-oProxyCommand=x/", ""));
  JOINED ("none", mc_terminal_ssh ("smb://b/x", NULL));
  JOINED ("none", mc_terminal_ssh ("file:///x", NULL));
  uninstall ("ssh" EXE);
}

static void
test_running (void)
{
  static const gchar *const command[] = { "/bin/ssh", "a;b", NULL };

#ifdef G_OS_WIN32
  install ("wt.exe");
  JOINED ("wt.exe|/bin/ssh|a\\;b", mc_terminal_command_running (NULL, command));
  uninstall ("wt.exe");
  install ("mine.exe");
  JOINED ("ssh|a;b", mc_terminal_command_running ("mine.exe", command));
  uninstall ("mine.exe");
#else
  static const gchar *const ways[][2] = {
    { "xterm", "xterm|-e|/bin/ssh|a;b" },
    { "foot", "foot|/bin/ssh|a;b" },
    { "ptyxis", "ptyxis|--new-window|--|/bin/ssh|a;b" },
    { "xfce4-terminal", "xfce4-terminal|-x|/bin/ssh|a;b" },
  };
  gchar *link = g_build_filename (bin, "x-terminal-emulator", NULL);
  gsize  i;

  JOINED ("none", mc_terminal_command_running (NULL, command));
  for (i = 0; i < G_N_ELEMENTS (ways); i++)
    {
      install (ways[i][0]);
      JOINED (ways[i][1], mc_terminal_command_running (NULL, command));
      uninstall (ways[i][0]);
    }
  /* What it stands for. */
  install ("gnome-terminal");
  {
    gchar *real = g_build_filename (bin, "gnome-terminal", NULL);

    g_assert_cmpint (symlink (real, link), ==, 0);
    g_free (real);
  }
  JOINED ("x-terminal-emulator|--|/bin/ssh|a;b",
          mc_terminal_command_running (NULL, command));
  g_remove (link);
  uninstall ("gnome-terminal");
  g_free (link);
#endif
}

static void
test_saved_key (void)
{
  gchar *ini = g_build_filename (bin, "places.ini", NULL);

  g_assert_true (g_file_set_contents (ini,
      "[connection 1]\nhost=b\nuser=a\nport=22\nkey=/k1\n"
      "[connection 2]\nhost=b\nuser=c\nport=22\n"
      "[connection 3]\nhost=b\nuser=a\nport=2222\nkey=/k3\n", -1, NULL));
#define KEY(expected, uri) \
  G_STMT_START { \
    gchar *key_ = mc_terminal_saved_key (ini, uri); \
    g_assert_cmpstr (key_, ==, expected); \
    g_free (key_); \
  } G_STMT_END
  KEY ("/k1", "sftp://a@b/x");
  KEY ("/k1", "sftp://a@B:22/x");
  KEY ("/k3", "sftp://a@b:2222/x");
  KEY (NULL, "sftp://c@b/x");
  KEY (NULL, "sftp://a@other/x");
  KEY (NULL, "sftp://b/x");
  g_remove (ini);
  KEY (NULL, "sftp://a@b/x");
  g_free (ini);
  g_assert_null (mc_terminal_mounted_from ("/"));
}

/* As Windows takes a command line apart. */
static void
test_quote (void)
{
  static const gchar *const pairs[][2] = {
    { "C:\\", "\"C:\\\\\"" },
    { "C:\\My Files", "\"C:\\My Files\"" },
    { "\\\\server\\share\\", "\"\\\\server\\share\\\\\"" },
    { "say \"hi\"", "\"say \\\"hi\\\"\"" },
    { "a\\\"b", "\"a\\\\\\\"b\"" },
    { "", "\"\"" },
  };
  guint i;

  for (i = 0; i < G_N_ELEMENTS (pairs); i++)
    {
      gchar *quoted = mc_terminal_quote (pairs[i][0]);

      g_assert_cmpstr (quoted, ==, pairs[i][1]);
      g_free (quoted);
    }
}

int
main (int argc, char **argv)
{
  int status;

  g_test_init (&argc, &argv, NULL);
  bin = g_dir_make_tmp ("manzolo-commander-XXXXXX", NULL);
  g_setenv ("PATH", bin, TRUE);
  g_unsetenv ("TERMINAL");
  g_test_add_func ("/terminal/choice", test_choice);
  g_test_add_func ("/terminal/quote", test_quote);
  g_test_add_func ("/terminal/ssh", test_ssh);
  g_test_add_func ("/terminal/running", test_running);
  g_test_add_func ("/terminal/saved-key", test_saved_key);
  status = g_test_run ();
  g_rmdir (bin);
  g_free (bin);
  return status;
}
