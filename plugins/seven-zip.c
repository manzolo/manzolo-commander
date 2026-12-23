/* seven-zip.c - see seven-zip.h. */
#define _GNU_SOURCE             /* pipe2() */
#include "seven-zip.h"

#include <string.h>

#include "plugin-i18n.h"

#ifdef G_OS_UNIX

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <unistd.h>

struct _Seven {
  GSubprocess *process;
  FILE        *errors;          /* what it says on its standard error */
};

static gchar *
find_program (void)
{
  static const gchar *const names[] = { "7z", "7zz", "7za" };
  const gchar *test = g_getenv ("MC_TEST_SEVEN_ZIP");
  gchar       *path = NULL;
  guint        i;

  if (test != NULL)
    return *test != '\0' ? g_strdup (test) : NULL;
  for (i = 0; i < G_N_ELEMENTS (names) && path == NULL; i++)
    path = g_find_program_in_path (names[i]);
  return path;
}

gboolean
seven_available (void)
{
  gchar   *path = find_program ();
  gboolean there = path != NULL;

  g_free (path);
  return there;
}

/* Away from the terminal the program was started from: it must neither ask
 * there nor get its Ctrl+C. */
static void
in_child (gpointer unused)
{
  setsid ();
}

/* A pipe that already holds the answers, and nothing after them. */
static gint
pipe_with (const gchar *password, GError **error)
{
  gint     ends[2];
  gchar   *twice;
  gsize    length;
  gboolean ok;

  if (strlen (password) > 1000 || strpbrk (password, "\r\n") != NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("This password cannot be used"));
      return -1;
    }
  if (pipe2 (ends, O_CLOEXEC) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "%s",
                   g_strerror (errno));
      return -1;
    }
  twice = g_strdup_printf ("%s\n%s\n", password, password);
  length = strlen (twice);
  ok = write (ends[1], twice, length) == (gssize) length;
  memset (twice, 0, length);
  g_free (twice);
  close (ends[1]);
  if (ok)
    return ends[0];
  close (ends[0]);
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
               _("The password could not be handed over"));
  return -1;
}

Seven *
seven_start (const gchar *const *args, const gchar *cwd,
             const gchar *password, GError **error)
{
  gchar               *program = find_program ();
  GSubprocessLauncher *launcher;
  GPtrArray           *line;
  Seven               *seven;
  gint                 in = -1;
  guint                i;

  if (program == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("It needs the program 7zip, which is not installed"));
      return NULL;
    }
  if (password != NULL && (in = pipe_with (password, error)) < 0)
    {
      g_free (program);
      return NULL;
    }
  seven = g_new0 (Seven, 1);
  seven->errors = tmpfile ();
  launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE);
  /* Names in UTF-8, and messages always in the same words. */
  g_subprocess_launcher_setenv (launcher, "LC_ALL", "C.UTF-8", TRUE);
  g_subprocess_launcher_set_child_setup (launcher, in_child, NULL, NULL);
  if (cwd != NULL)
    g_subprocess_launcher_set_cwd (launcher, cwd);
  if (in >= 0)
    g_subprocess_launcher_take_stdin_fd (launcher, in);
  if (seven->errors != NULL)
    g_subprocess_launcher_take_stderr_fd (
        launcher, fcntl (fileno (seven->errors), F_DUPFD_CLOEXEC, 3));
  line = g_ptr_array_new ();
  g_ptr_array_add (line, program);
  for (i = 0; args[i] != NULL; i++)
    g_ptr_array_add (line, (gpointer) args[i]);
  g_ptr_array_add (line, NULL);
  seven->process = g_subprocess_launcher_spawnv (
      launcher, (const gchar *const *) line->pdata, error);
  g_ptr_array_unref (line);
  g_object_unref (launcher);
  g_free (program);
  if (seven->process == NULL)
    g_clear_pointer (&seven, seven_free);
  return seven;
}

gssize
seven_read (Seven *seven, void *buffer, gsize count,
            GCancellable *cancellable, GError **error)
{
  return g_input_stream_read (g_subprocess_get_stdout_pipe (seven->process),
                              buffer, count, cancellable, error);
}

gboolean
seven_follow (Seven *seven, volatile gint *permille,
              GCancellable *cancellable, GError **error)
{
  gchar  buffer[512];
  gssize n, i;
  gint   number = -1;

  while ((n = seven_read (seven, buffer, sizeof buffer, cancellable,
                          error)) > 0)
    for (i = 0; i < n; i++)
      if (g_ascii_isdigit (buffer[i]))
        number = MIN (1000, MAX (number, 0) * 10 + (buffer[i] - '0'));
      else
        {
          if (buffer[i] == '%' && number >= 0 && number <= 100 &&
              permille != NULL)
            g_atomic_int_set (permille, number * 10);
          number = -1;
        }
  return n == 0;
}

/* The first of its complaints: the others follow from it. */
static gchar *
first_error (FILE *errors)
{
  gchar  text[1024];
  gchar *found = NULL;

  if (errors == NULL)
    return NULL;
  rewind (errors);
  while (found == NULL && fgets (text, sizeof text, errors) != NULL)
    {
      g_strstrip (text);
      if (*text != '\0' && !g_str_equal (text, "ERROR:") &&
          !g_str_equal (text, "WARNING:"))
        found = g_utf8_make_valid (text, -1);
    }
  return found;
}

gboolean
seven_finish (Seven *seven, GError **error)
{
  gchar *why;

  if (g_subprocess_wait_check (seven->process, NULL, NULL))
    return TRUE;
  why = first_error (seven->errors);
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "7z: %s",
               why != NULL ? why : _("unknown error"));
  g_free (why);
  return FALSE;
}

void
seven_free (Seven *seven)
{
  if (seven == NULL)
    return;
  if (seven->process != NULL)
    {
      g_subprocess_force_exit (seven->process);
      g_subprocess_wait (seven->process, NULL, NULL);
      g_object_unref (seven->process);
    }
  if (seven->errors != NULL)
    fclose (seven->errors);
  g_free (seven);
}

#else /* not on Windows yet */

gboolean
seven_available (void)
{
  return FALSE;
}

Seven *
seven_start (const gchar *const *args, const gchar *cwd,
             const gchar *password, GError **error)
{
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
               _("It needs the program 7zip, which is not installed"));
  return NULL;
}

gssize
seven_read (Seven *seven, void *buffer, gsize count,
            GCancellable *cancellable, GError **error)
{
  return -1;
}

gboolean
seven_follow (Seven *seven, volatile gint *permille,
              GCancellable *cancellable, GError **error)
{
  return FALSE;
}

gboolean
seven_finish (Seven *seven, GError **error)
{
  return FALSE;
}

void
seven_free (Seven *seven)
{
}

#endif
