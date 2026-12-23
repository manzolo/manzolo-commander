/* test-terminal.c - which terminal is chosen, among programs made here. */
#include <glib/gstdio.h>
#include <string.h>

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
  status = g_test_run ();
  g_rmdir (bin);
  g_free (bin);
  return status;
}
