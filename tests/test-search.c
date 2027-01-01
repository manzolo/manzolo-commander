/* test-search.c - names chosen by what one types, and files found under a
 * folder by name and by what is written in them. */
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>
#include <utime.h>

#include "namematch.h"
#include "search.h"

static gchar *root;

static void
write_bytes (const gchar *relative, const gchar *bytes, gssize length)
{
  gchar *path = g_build_filename (root, relative, NULL);
  gchar *dir = g_path_get_dirname (path);

  g_mkdir_with_parents (dir, 0755);
  g_assert_true (g_file_set_contents (path, bytes, length, NULL));
  g_free (dir);
  g_free (path);
}

static gboolean
matches (const gchar *text, const gchar *name)
{
  McNameMatch *m = mc_name_match_new (text);
  gboolean     result = mc_name_match_test (m, name);

  mc_name_match_free (m);
  return result;
}

static void
test_names (void)
{
  g_assert_true (matches ("", "anything"));
  g_assert_true (matches (NULL, "anything"));
  g_assert_true (matches (" ; ", "anything"));
  g_assert_true (matches ("port", "Report.PDF"));
  g_assert_false (matches ("ports", "Report.PDF"));
  /* with a wildcard it is the whole name */
  g_assert_true (matches ("*.pdf", "Report.PDF"));
  g_assert_false (matches ("*.pdf", "report.pdf.txt"));
  g_assert_true (matches ("repor?.txt", "report.txt"));
  g_assert_true (matches ("*.pdf; *.odt", "a.odt"));
  g_assert_false (matches ("*.pdf;*.odt", "a.ods"));
  g_assert_true (matches ("my file", "This is My File.txt"));
  /* accents count, however they are written; bytes that are not UTF-8 */
  g_assert_true (matches ("PERCHÉ", "perche\xcc\x81.txt"));
  g_assert_false (matches ("perche", "perché.txt"));
  g_assert_true (matches ("*.txt", "caff\xe8.txt"));
}

typedef struct {
  GPtrArray    *names;
  guint         limit;
  guint         entered;
  GCancellable *cancel_at_first;
} Seen;

static gboolean
on_found (const McEntry *entry, gpointer data)
{
  Seen *seen = data;

  g_ptr_array_add (seen->names, g_strdup (entry->name));
  if (seen->cancel_at_first != NULL)
    g_cancellable_cancel (seen->cancel_at_first);
  return seen->limit == 0 || seen->names->len < seen->limit;
}

static void
on_entering (const gchar *uri, gpointer data)
{
  ((Seen *) data)->entered++;
}

/* The names found, in the order they were, as "a b c". */
static gchar *
search (const gchar *names, const gchar *text, gboolean match_case,
        gboolean hidden, guint limit, McSearchCount *count)
{
  McSearchOptions options = { names, text, match_case, hidden };
  Seen            seen = { g_ptr_array_new_with_free_func (g_free), limit };
  gchar          *uri = g_filename_to_uri (root, NULL, NULL);
  GError         *error = NULL;
  gchar          *result;

  g_assert_true (mc_search (uri, &options, on_found, on_entering, &seen,
                            count, NULL, &error));
  g_assert_no_error (error);
  g_ptr_array_add (seen.names, NULL);
  result = g_strjoinv (" ", (gchar **) seen.names->pdata);
  g_ptr_array_unref (seen.names);
  g_free (uri);
  return result;
}

#define FOUND(expected, ...) \
  G_STMT_START { \
    gchar *found_ = search (__VA_ARGS__); \
    g_assert_cmpstr (found_, ==, expected); \
    g_free (found_); \
  } G_STMT_END

/* Chosen by kind, date and size; and the line a text is in. */
static gboolean
on_line (const McEntry *entry, gpointer data)
{
  gchar *line = mc_search_get_line ();

  g_string_append_printf (data, "%s=%s;", entry->name,
                          line != NULL ? line : "(null)");
  g_free (line);
  return TRUE;
}

static gchar *
filtered (const gchar *relative, McSearchOptions options)
{
  GString *text = g_string_new (NULL);
  gchar   *path = g_build_filename (root, relative, NULL);
  gchar   *uri = g_filename_to_uri (path, NULL, NULL);

  g_assert_true (mc_search (uri, &options, on_line, NULL, text, NULL, NULL,
                            NULL));
  g_free (uri);
  g_free (path);
  return g_string_free (text, FALSE);
}

#define FILTERED(expected, folder, ...) \
  G_STMT_START { \
    gchar *got_ = filtered (folder, (McSearchOptions) { __VA_ARGS__ }); \
    g_assert_cmpstr (got_, ==, expected); \
    g_free (got_); \
  } G_STMT_END

static void
remove_all (const gchar *path)
{
  GDir        *dir = g_dir_open (path, 0, NULL);
  const gchar *name;

  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
      gchar *inside = g_build_filename (path, name, NULL);

      remove_all (inside);
      g_free (inside);
    }
  if (dir != NULL)
    g_dir_close (dir);
  g_remove (path);
}

static void
test_filters (void)
{
  static const gchar *const all[] = {
    "a.pdf", "b.odt", "c.png", "d.mp3", "e.mp4", "f.zip", "g.tar.gz", "h.txt",
    "i.bin"
  };
  struct utimbuf old = { 1000000000, 1000000000 };
  gchar         *path;
  GString       *line = g_string_new (NULL);
  gchar         *whole = root;
  gsize          i;

  root = g_dir_make_tmp ("manzolo-commander-search-XXXXXX", NULL);
  for (i = 0; i < G_N_ELEMENTS (all); i++)
    {
      gchar *name = g_strconcat ("kinds/", all[i], NULL);

      write_bytes (name, "0123456789", i == 0 ? 10 : 5);
      g_free (name);
    }
  write_bytes ("kinds/sub/j.jpg", "x", 1);
#define K "kinds"
  FILTERED ("sub=(null);", K, .kind = MC_KIND_FOLDER);
  FILTERED ("a.pdf=(null);b.odt=(null);h.txt=(null);", K,
            .kind = MC_KIND_DOCUMENT);
  FILTERED ("c.png=(null);j.jpg=(null);", K, .kind = MC_KIND_IMAGE);
  FILTERED ("d.mp3=(null);", K, .kind = MC_KIND_AUDIO);
  FILTERED ("e.mp4=(null);", K, .kind = MC_KIND_VIDEO);
  FILTERED ("f.zip=(null);g.tar.gz=(null);", K, .kind = MC_KIND_ARCHIVE);
  /* the sizes: a folder has none */
  FILTERED ("a.pdf=(null);", K, .min_size = 6);
  FILTERED ("j.jpg=(null);", K, .max_size = 4);
  /* the date */
  path = g_build_filename (root, "kinds/c.png", NULL);
  g_assert_cmpint (g_utime (path, &old), ==, 0);
  g_free (path);
  FILTERED ("j.jpg=(null);", K, .kind = MC_KIND_IMAGE, .since = 1000000001);
  FILTERED ("c.png=(null);j.jpg=(null);", K, .kind = MC_KIND_IMAGE,
            .since = 1000000000);

  /* the line, without what is round it; cut when long, never in a letter;
   * and of an old file, in Latin-1 */
  write_bytes ("lines/a.txt", "first\n\tthe Needle here \r\nlast", -1);
  FILTERED ("a.txt=the Needle here;", "lines", .text = "needle");
  write_bytes ("lines/a.txt", "citt\xe0 vecchia", -1);
  FILTERED ("a.txt=citt\xc3\xa0 vecchia;", "lines", .text = "vecchia");
  for (i = 0; i < 300; i++)
    g_string_append (line, "\xc3\xa8");
  g_string_insert (line, 300, "needle");
  write_bytes ("lines/a.txt", line->str, -1);
  {
    gchar *got = filtered ("lines", (McSearchOptions) { .text = "needle" });

    g_assert_nonnull (strstr (got, "needle"));
    g_assert_true (g_utf8_validate (got, -1, NULL));
    g_assert_cmpuint (strlen (got), <, 220);
    g_assert_null (strstr (got, "\xef\xbf\xbd"));
    g_assert_null (strstr (got, "\xc3\x83"));     /* read as Latin-1 */
    g_free (got);
  }
  g_string_free (line, TRUE);
  remove_all (root);
  g_free (root);
  root = whole;
}

static void
test_by_name (void)
{
  McSearchCount count;

  FOUND ("deep alpha.txt beta.log leaf.TXT", "", NULL, FALSE, FALSE, 0, &count);
  g_assert_cmpuint (count.folders, ==, 2);
  FOUND ("alpha.txt leaf.TXT", "*.txt", NULL, FALSE, FALSE, 0, NULL);
  FOUND ("alpha.txt", "*.txt", NULL, FALSE, FALSE, 1, NULL);
  FOUND ("deep", "deep", NULL, FALSE, FALSE, 0, NULL);
  FOUND ("alpha.txt inside.txt leaf.TXT", "*.txt", NULL, FALSE, TRUE, 0,
         &count);
  g_assert_cmpuint (count.folders, ==, 3);
}

static void
test_by_text (void)
{
  FOUND ("alpha.txt leaf.TXT", "", "needle", FALSE, FALSE, 0, NULL);
  FOUND ("alpha.txt", "", "needle", TRUE, FALSE, 0, NULL);
  FOUND ("leaf.TXT", "leaf", "NEEDLE", TRUE, FALSE, 0, NULL);
  FOUND ("", "", "nee.le", FALSE, FALSE, 0, NULL);    /* not a pattern */
  /* folders have no text, even with the right name */
  FOUND ("", "deep", "needle", FALSE, FALSE, 0, NULL);
  /* accents: UTF-8 and Latin-1, in either case where it is known */
  FOUND ("beta.log leaf.TXT", "", "perché", FALSE, FALSE, 0, NULL);
  FOUND ("leaf.TXT", "*.txt", "PERCHÉ", FALSE, FALSE, 0, NULL);
}

/* The text cut by the end of a block is found all the same. */
static void
test_across_blocks (void)
{
  const gsize block = 256 * 1024;
  gchar      *big = g_malloc (3 * block);
  gsize       at;

  for (at = block - 12; at <= block + 1; at++)
    {
      memset (big, 'x', 3 * block);
      memcpy (big + at, "perché sì", strlen ("perché sì"));
      write_bytes ("big.bin", big, 3 * block);
      FOUND ("big.bin", "big*", "PERCHÉ SÌ", FALSE, FALSE, 0, NULL);
    }
  memset (big, 'x', 3 * block);
  memcpy (big + 3 * block - 6, "needle", 6);
  write_bytes ("big.bin", big, 3 * block);
  FOUND ("big.bin", "big*", "needle", TRUE, FALSE, 0, NULL);
  g_free (big);
  {
    gchar *path = g_build_filename (root, "big.bin", NULL);

    g_unlink (path);
    g_free (path);
  }
}

static void
test_errors (void)
{
  McSearchOptions options = { "", NULL, FALSE, FALSE };
  Seen            seen = { g_ptr_array_new_with_free_func (g_free) };
  GError         *error = NULL;
  gchar          *path = g_build_filename (root, "nothing-here", NULL);
  gchar          *missing = g_filename_to_uri (path, NULL, NULL);
  gchar          *uri = g_filename_to_uri (root, NULL, NULL);
  GCancellable   *cancellable = g_cancellable_new ();

  g_assert_false (mc_search (missing, &options, on_found, NULL, &seen, NULL,
                             NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  seen.cancel_at_first = cancellable;
  g_assert_false (mc_search (uri, &options, on_found, NULL, &seen, NULL,
                             cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_assert_cmpuint (seen.names->len, ==, 1);
  g_object_unref (cancellable);
  g_ptr_array_unref (seen.names);
  g_free (uri);
  g_free (missing);
  g_free (path);
}

#ifdef G_OS_UNIX
#include <sys/stat.h>

/* A pipe nobody writes to is not opened, a link to the folder above is not
 * followed, a folder that cannot be read is counted. */
static void
test_traps (void)
{
  gchar        *pipe_path = g_build_filename (root, "deep/pipe", NULL);
  gchar        *loop = g_build_filename (root, "deep/loop", NULL);
  gchar        *closed = g_build_filename (root, "deep/closed", NULL);
  McSearchCount count;

  g_assert_cmpint (mkfifo (pipe_path, 0644), ==, 0);
  g_assert_cmpint (symlink ("..", loop), ==, 0);
  g_assert_cmpint (g_mkdir (closed, 0), ==, 0);
  FOUND ("alpha.txt leaf.TXT", "", "needle", FALSE, FALSE, 0, &count);
  if (getuid () != 0)
    {
      g_assert_cmpuint (count.unreadable, ==, 1);
      g_assert_cmpuint (count.folders, ==, 2);
    }
  g_rmdir (closed);
  g_unlink (loop);
  g_unlink (pipe_path);
  g_free (closed);
  g_free (loop);
  g_free (pipe_path);
}
#endif

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();
  root = g_dir_make_tmp ("manzolo-commander-search-XXXXXX", NULL);
  write_bytes ("alpha.txt", "one\ntwo needle three\n", -1);
  write_bytes ("beta.log", "Latin-1: perch\xe9\n", -1);
  write_bytes ("deep/leaf.TXT", "a NEEDLE\0 and perché\n", 23);
  write_bytes (".cache/inside.txt", "needle\n", -1);
#ifdef G_OS_WIN32
  {
    /* there hidden is an attribute, not a dot */
    gchar *hidden = g_build_filename (root, ".cache", NULL);
    gchar *command = g_strdup_printf ("attrib +h \"%s\"", hidden);

    g_assert_true (g_spawn_command_line_sync (command, NULL, NULL, NULL, NULL));
    g_free (command);
    g_free (hidden);
  }
#endif
  g_test_add_func ("/search/names", test_names);
  g_test_add_func ("/search/by-name", test_by_name);
  g_test_add_func ("/search/filters", test_filters);
  g_test_add_func ("/search/by-text", test_by_text);
  g_test_add_func ("/search/across-blocks", test_across_blocks);
  g_test_add_func ("/search/errors", test_errors);
#ifdef G_OS_UNIX
  g_test_add_func ("/search/traps", test_traps);
#endif
  {
    int    status = g_test_run ();
    gchar *names[] = { "deep/leaf.TXT", "deep", ".cache/inside.txt",
                       ".cache", "beta.log", "alpha.txt", "." };
    guint  i;

    for (i = 0; i < G_N_ELEMENTS (names); i++)
      {
        gchar *path = g_build_filename (root, names[i], NULL);

        g_remove (path);
        g_free (path);
      }
    g_free (root);
    return status;
  }
}
