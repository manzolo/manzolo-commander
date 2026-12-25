/* test-tui.c - the terminal program without a terminal: the list of a panel,
 * the text cut to the cells of a screen, the file read to be looked at. */
#include "pane.h"
#include "preview.h"
#include "text.h"
#include "viewer.h"

#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

static gchar *
make_tree (void)
{
  gchar *dir = g_dir_make_tmp ("mc-tui-XXXXXX", NULL);
  static const gchar *const files[] = {
    "beta.txt", "Alpha.txt", "gamma.pdf", ".hidden", "delta.PDF", NULL
  };
  guint  i;

  for (i = 0; files[i] != NULL; i++)
    {
      gchar *path = g_build_filename (dir, files[i], NULL);
      gchar *text = g_strnfill (10 * (i + 1), 'x');

      g_assert_true (g_file_set_contents (path, text, -1, NULL));
      g_free (text);
      g_free (path);
    }
  {
    gchar *sub = g_build_filename (dir, "zeta-folder", NULL);

    g_assert_cmpint (g_mkdir (sub, 0700), ==, 0);
    g_free (sub);
  }
  return dir;
}

static void
remove_tree (const gchar *dir)
{
  GDir        *open = g_dir_open (dir, 0, NULL);
  const gchar *name;

  while (open != NULL && (name = g_dir_read_name (open)) != NULL)
    {
      gchar *path = g_build_filename (dir, name, NULL);

      if (g_file_test (path, G_FILE_TEST_IS_DIR) &&
          !g_file_test (path, G_FILE_TEST_IS_SYMLINK))
        remove_tree (path);
      else
        g_unlink (path);
      g_free (path);
    }
  if (open != NULL)
    g_dir_close (open);
  g_rmdir (dir);
}

static gchar *
names_of (const TuiPane *pane)
{
  GString *names = g_string_new (NULL);
  gint     row;

  for (row = 0; row < tui_pane_count (pane); row++)
    {
      const McEntry *entry = tui_pane_entry (pane, row);

      g_string_append_printf (names, "%s%s%s", row > 0 ? " " : "",
                              tui_pane_is_marked (pane, row) ? "*" : "",
                              entry != NULL ? entry->name : "..");
    }
  return g_string_free (names, FALSE);
}

#define assert_names(pane, expected)            \
  G_STMT_START {                                \
    gchar *got_ = names_of (pane);              \
    g_assert_cmpstr (got_, ==, expected);       \
    g_free (got_);                              \
  } G_STMT_END

static void
test_pane_list (void)
{
  gchar   *dir = make_tree ();
  gchar   *uri = g_filename_to_uri (dir, NULL, NULL);
  TuiPane *pane = tui_pane_new ();
  GError  *error = NULL;

  g_assert_true (tui_pane_load (pane, uri, NULL, &error));
  g_assert_no_error (error);
  /* Folders first, names whatever the case, the hidden one left out. */
  assert_names (pane, ".. zeta-folder Alpha.txt beta.txt delta.PDF gamma.pdf");
  g_assert_cmpint (pane->cursor, ==, 0);
  g_assert_null (tui_pane_current (pane));

  tui_pane_set_hidden (pane, TRUE);
  assert_names (pane,
                ".. zeta-folder .hidden Alpha.txt beta.txt delta.PDF gamma.pdf");

  /* By size, the biggest first: delta.PDF has 50 bytes, .hidden 40. */
  tui_pane_set_sort (pane, MC_SORT_SIZE, TRUE);
  assert_names (pane,
                ".. zeta-folder delta.PDF .hidden gamma.pdf Alpha.txt beta.txt");
  tui_pane_set_sort (pane, MC_SORT_EXT, FALSE);
  assert_names (pane,
                ".. zeta-folder .hidden delta.PDF gamma.pdf Alpha.txt beta.txt");

  /* The cursor stays on its file when the order changes. */
  g_assert_true (tui_pane_move_to_name (pane, "gamma.pdf"));
  tui_pane_set_sort (pane, MC_SORT_NAME, FALSE);
  g_assert_cmpstr (tui_pane_current (pane)->name, ==, "gamma.pdf");

  /* A folder that is not there: an error, and the panel as it was. */
  g_assert_false (tui_pane_load (pane, "file:///no/such/folder", NULL, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_cmpstr (pane->uri, ==, uri);
  g_assert_cmpstr (tui_pane_current (pane)->name, ==, "gamma.pdf");

  tui_pane_free (pane);
  remove_tree (dir);
  g_free (uri);
  g_free (dir);
}

static void
test_pane_marks (void)
{
  gchar     *dir = make_tree ();
  gchar     *uri = g_filename_to_uri (dir, NULL, NULL);
  TuiPane   *pane = tui_pane_new ();
  GPtrArray *targets;

  g_assert_true (tui_pane_load (pane, uri, NULL, NULL));

  /* Nothing marked, the cursor on "..": nothing to work on. */
  targets = tui_pane_targets (pane);
  g_assert_cmpuint (targets->len, ==, 0);
  g_ptr_array_unref (targets);
  /* ".." is never marked. */
  tui_pane_toggle_mark (pane, 0);
  g_assert_cmpuint (tui_pane_marked_count (pane), ==, 0);

  /* Nothing marked: the one under the cursor. */
  g_assert_true (tui_pane_move_to_name (pane, "beta.txt"));
  targets = tui_pane_targets (pane);
  g_assert_cmpuint (targets->len, ==, 1);
  g_assert_cmpstr (((McEntry *) targets->pdata[0])->name, ==, "beta.txt");
  g_ptr_array_unref (targets);

  /* "*.pdf" takes both, whatever the case. */
  g_assert_cmpuint (tui_pane_mark_matching (pane, "*.pdf", TRUE), ==, 2);
  assert_names (pane, ".. zeta-folder Alpha.txt beta.txt *delta.PDF *gamma.pdf");
  g_assert_cmpuint (tui_pane_marked_size (pane), ==, 50 + 30);
  /* Marked: those, not the one under the cursor. */
  targets = tui_pane_targets (pane);
  g_assert_cmpuint (targets->len, ==, 2);
  g_assert_cmpstr (((McEntry *) targets->pdata[0])->name, ==, "delta.PDF");
  g_ptr_array_unref (targets);

  tui_pane_invert_marks (pane);
  assert_names (pane, ".. *zeta-folder *Alpha.txt *beta.txt delta.PDF gamma.pdf");
  g_assert_cmpuint (tui_pane_mark_matching (pane, "alpha", FALSE), ==, 1);
  g_assert_cmpuint (tui_pane_marked_count (pane), ==, 2);

  /* A marked file that goes away loses its mark; the cursor stays on its
   * file, or where it was when that one is gone. */
  {
    gchar *gone = g_build_filename (dir, "beta.txt", NULL);

    g_assert_cmpint (g_unlink (gone), ==, 0);
    g_free (gone);
  }
  g_assert_cmpint (pane->cursor, ==, 3);
  tui_pane_reload (pane);
  assert_names (pane, ".. *zeta-folder Alpha.txt delta.PDF gamma.pdf");
  g_assert_cmpint (pane->cursor, ==, 3);

  /* Hidden again: what is not seen is not marked. */
  tui_pane_set_hidden (pane, TRUE);
  g_assert_cmpuint (tui_pane_mark_matching (pane, ".hidden", TRUE), ==, 1);
  tui_pane_set_hidden (pane, FALSE);
  g_assert_cmpuint (tui_pane_marked_count (pane), ==, 1);

  tui_pane_free (pane);
  remove_tree (dir);
  g_free (uri);
  g_free (dir);
}

static void
test_pane_move (void)
{
  gchar   *dir = make_tree ();
  gchar   *uri = g_filename_to_uri (dir, NULL, NULL);
  gchar   *sub = g_build_filename (dir, "zeta-folder", NULL);
  gchar   *sub_uri = g_filename_to_uri (sub, NULL, NULL);
  TuiPane *pane = tui_pane_new ();

  g_assert_true (tui_pane_load (pane, sub_uri, NULL, NULL));
  assert_names (pane, "..");
  /* Up: the cursor on the folder just left. */
  g_assert_true (tui_pane_go_up (pane, NULL));
  g_assert_cmpstr (tui_pane_current (pane)->name, ==, "zeta-folder");

  /* The cursor never leaves the list. */
  tui_pane_move_to (pane, -5);
  g_assert_cmpint (pane->cursor, ==, 0);
  tui_pane_move_to (pane, 99);
  g_assert_cmpint (pane->cursor, ==, 5);
  /* Three rows on the screen: the last three. */
  tui_pane_scroll (pane, 3);
  g_assert_cmpint (pane->top, ==, 3);
  tui_pane_move_to (pane, 1);
  tui_pane_scroll (pane, 3);
  g_assert_cmpint (pane->top, ==, 1);
  /* A taller screen: no empty rows left below while some are above. */
  tui_pane_scroll (pane, 20);
  g_assert_cmpint (pane->top, ==, 0);

  /* Typing a name: what begins with it first, then what holds it. */
  g_assert_cmpint (tui_pane_find (pane, "g", 0), ==, 5);
  g_assert_cmpint (tui_pane_find (pane, "ALP", 0), ==, 2);
  g_assert_cmpint (tui_pane_find (pane, "pdf", 0), ==, 4);
  g_assert_cmpint (tui_pane_find (pane, "pdf", 5), ==, 5);
  g_assert_cmpint (tui_pane_find (pane, "nothing", 0), ==, -1);

  /* The folder shown is deleted: the one above takes its place. */
  g_assert_true (tui_pane_load (pane, sub_uri, NULL, NULL));
  g_assert_cmpint (g_rmdir (sub), ==, 0);
  tui_pane_reload (pane);
  g_assert_cmpstr (pane->uri, ==, uri);

  tui_pane_free (pane);
  remove_tree (dir);
  g_free (sub_uri);
  g_free (sub);
  g_free (uri);
  g_free (dir);
}

#define assert_text(call, expected)             \
  G_STMT_START {                                \
    gchar *got_ = call;                         \
    g_assert_cmpstr (got_, ==, expected);       \
    g_free (got_);                              \
  } G_STMT_END

static void
test_text (void)
{
  gchar **lines;

  g_assert_cmpint (tui_width ("abc"), ==, 3);
  g_assert_cmpint (tui_width ("città"), ==, 5);
  g_assert_cmpint (tui_width ("日本"), ==, 4);
  /* An accent laid over the letter before takes no cell. */
  g_assert_cmpint (tui_width ("e\xcc\x81"), ==, 1);

  assert_text (tui_fit ("abc", 5), "abc  ");
  assert_text (tui_fit ("abcdef", 4), "abc…");
  assert_text (tui_fit ("abcd", 4), "abcd");
  /* A wide letter that does not fit is left out whole. */
  assert_text (tui_fit ("日本語", 4), "日… ");
  assert_text (tui_fit ("a\tb", 3), "a?b");
  assert_text (tui_fit ("abc", 0), "");
  assert_text (tui_fit_end ("/home/user/docs", 8), "…er/docs");
  assert_text (tui_fit_end ("/tmp", 6), "/tmp  ");
  assert_text (tui_fit_right ("12", 5), "   12");
  assert_text (tui_slice ("0123456789", 3, 4), "3456");
  assert_text (tui_slice ("0123", 2, 10), "23");
  assert_text (tui_slice ("0123", 9, 10), "");

  assert_text (tui_format_size (0), "0 B");
  assert_text (tui_format_size (999), "999 B");
  assert_text (tui_format_size (1000), "1 kB");
  assert_text (tui_format_size (1040), "1 kB");
  assert_text (tui_format_size (1060), "1.1 kB");
  assert_text (tui_format_size (1500000), "1.5 MB");
  assert_text (tui_format_size (999999), "1 MB");
  assert_text (tui_format_size (999940), "999.9 kB");
  assert_text (tui_format_date (0, TRUE), "");
  assert_text (tui_format_date (0, FALSE), "");
  {
    gchar *long_one = tui_format_date (1798156800, TRUE);
    gchar *short_one = tui_format_date (1798156800, FALSE);

    g_assert_cmpuint (strlen (long_one), ==, 16);
    g_assert_cmpuint (strlen (short_one), ==, 10);
    g_assert_true (g_str_has_prefix (long_one, short_one));
    g_free (long_one);
    g_free (short_one);
  }

  lines = tui_wrap ("one two three\nfour", 7);
  g_assert_cmpuint (g_strv_length (lines), ==, 3);
  g_assert_cmpstr (lines[0], ==, "one two");
  g_assert_cmpstr (lines[1], ==, "three");
  g_assert_cmpstr (lines[2], ==, "four");
  g_strfreev (lines);
  lines = tui_wrap ("abcdefghij", 4);
  g_assert_cmpuint (g_strv_length (lines), ==, 3);
  g_assert_cmpstr (lines[0], ==, "abcd");
  g_assert_cmpstr (lines[2], ==, "ij");
  g_strfreev (lines);
}

static TuiDocument *
document_of (const gchar *bytes, gssize length)
{
  if (length < 0)
    length = (gssize) strlen (bytes);
  return tui_document_new (g_memdup2 (bytes, (gsize) MAX (length, 1)),
                           (gsize) length, FALSE);
}

static void
test_document (void)
{
  TuiDocument *document = document_of ("one\r\ntwo\tx\n\nlast", -1);
  gchar       *row;

  g_assert_false (document->binary);
  g_assert_cmpuint (document->lines->len, ==, 4);
  g_assert_cmpstr (document->lines->pdata[0], ==, "one");
  g_assert_cmpstr (document->lines->pdata[1], ==, "two     x");
  g_assert_cmpstr (document->lines->pdata[2], ==, "");
  g_assert_cmpstr (document->lines->pdata[3], ==, "last");
  g_assert_cmpint (tui_document_find (document, "LAST", 0), ==, 3);
  g_assert_cmpint (tui_document_find (document, "o", 1), ==, 1);
  g_assert_cmpint (tui_document_find (document, "nothing", 0), ==, -1);
  tui_document_free (document);

  /* A line end at the very end adds no empty line; an empty file has one. */
  document = document_of ("a\n", -1);
  g_assert_cmpuint (document->lines->len, ==, 1);
  tui_document_free (document);
  document = document_of ("", 0);
  g_assert_false (document->binary);
  g_assert_cmpuint (document->lines->len, ==, 1);
  tui_document_free (document);

  /* Latin-9, as old files are: read, not refused. */
  document = document_of ("citt\xe0 \xa4", -1);
  g_assert_false (document->binary);
  g_assert_cmpstr (document->lines->pdata[0], ==, "città €");
  tui_document_free (document);

  /* Bytes that are no text: shown as bytes. */
  document = document_of ("AB\0\x01zz", 6);
  g_assert_true (document->binary);
  row = tui_document_hex_row (document, 0);
  g_assert_cmpstr (row, ==,
      "00000000  41 42 00 01 7a 7a                                 |AB..zz|");
  g_free (row);
  tui_document_free (document);
}

/* The names of what a command would work on, "a b". */
static void
assert_targets (TuiPane *pane, const gchar *expected)
{
  GPtrArray *targets = tui_pane_targets (pane);
  GString   *names = g_string_new (NULL);
  guint      i;

  for (i = 0; i < targets->len; i++)
    g_string_append_printf (names, "%s%s", i > 0 ? " " : "",
                            ((McEntry *) targets->pdata[i])->name);
  g_assert_cmpstr (names->str, ==, expected);
  g_string_free (names, TRUE);
  g_ptr_array_unref (targets);
}

static void
test_pane_filter (void)
{
  gchar   *dir = make_tree ();
  gchar   *uri = g_filename_to_uri (dir, NULL, NULL);
  gchar   *inside = g_strconcat (uri, "/zeta-folder", NULL);
  TuiPane *pane = tui_pane_new ();

  g_assert_true (tui_pane_load (pane, uri, NULL, NULL));
  g_assert_cmpuint (tui_pane_unfiltered (pane), ==, 5);

  /* A piece of the name, whatever the case; the cursor goes to the first
   * that matches, not to "..", and stays on its file while it is there. */
  tui_pane_set_filter (pane, "TA");
  assert_names (pane, ".. zeta-folder beta.txt delta.PDF");
  g_assert_cmpstr (tui_pane_current (pane)->name, ==, "zeta-folder");
  g_assert_cmpuint (tui_pane_unfiltered (pane), ==, 5);
  g_assert_true (tui_pane_move_to_name (pane, "delta.PDF"));
  tui_pane_set_filter (pane, "lta");
  assert_names (pane, ".. delta.PDF");
  g_assert_cmpstr (tui_pane_current (pane)->name, ==, "delta.PDF");
  /* A kind of file; hidden ones stay hidden. */
  tui_pane_set_filter (pane, "*.pdf;*.txt");
  assert_names (pane, ".. Alpha.txt beta.txt delta.PDF gamma.pdf");
  tui_pane_set_filter (pane, "hidden");
  assert_names (pane, "..");
  assert_targets (pane, "");

  /* Marked, then hidden by the filter: not counted, not given to a command,
   * and the one under the cursor is not taken instead. */
  tui_pane_set_filter (pane, NULL);
  g_assert_cmpuint (tui_pane_mark_matching (pane, "*.pdf", TRUE), ==, 2);
  tui_pane_set_filter (pane, "beta");
  assert_names (pane, ".. beta.txt");
  g_assert_cmpstr (tui_pane_current (pane)->name, ==, "beta.txt");
  g_assert_cmpuint (tui_pane_marked_count (pane), ==, 0);
  g_assert_cmpuint (tui_pane_marked_hidden (pane), ==, 2);
  assert_targets (pane, "");
  /* One that is seen is marked: that one alone. */
  tui_pane_toggle_mark (pane, pane->cursor);
  assert_targets (pane, "beta.txt");
  g_assert_cmpuint (tui_pane_marked_size (pane), ==,
                    tui_pane_current (pane)->size);
  /* Read again it keeps the filter and all the marks; what clears the marks
   * after a copy leaves those that were not part of it. */
  tui_pane_reload (pane);
  assert_names (pane, ".. *beta.txt");
  g_assert_cmpuint (tui_pane_marked_hidden (pane), ==, 2);
  tui_pane_clear_marks (pane);
  tui_pane_set_filter (pane, NULL);
  assert_names (pane, ".. zeta-folder Alpha.txt beta.txt *delta.PDF *gamma.pdf");
  assert_targets (pane, "delta.PDF gamma.pdf");

  /* Another folder begins without. */
  tui_pane_set_filter (pane, "zeta");
  g_assert_true (tui_pane_load (pane, inside, NULL, NULL));
  g_assert_null (pane->filter);

  tui_pane_free (pane);
  remove_tree (dir);
  g_free (inside);
  g_free (uri);
  g_free (dir);
}

static void
test_match_rank (void)
{
  g_assert_cmpint (tui_match_rank ("Copia…", "Copia… File Copy…", "cop"), ==, 0);
  g_assert_cmpint (tui_match_rank ("Nuova cartella…", "Nuova cartella… File",
                                   "CART"), ==, 1);
  g_assert_cmpint (tui_match_rank ("Copia…", "Copia… File Copy…", "copy"), ==, 2);
  /* Every word, in any order. */
  g_assert_cmpint (tui_match_rank ("Sort by size", "Sort by size Panel",
                                   "size sort"), ==, 2);
  g_assert_cmpint (tui_match_rank ("Sort by size", "Sort by size Panel",
                                   "sort date"), ==, -1);
  g_assert_cmpint (tui_match_rank ("Quit", "Quit File", ""), ==, 0);
}

/* Waits for what is being read. */
static void
settle (TuiPreview *preview)
{
  gint64 until = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;

  while (tui_preview_tick (preview))
    {
      g_assert_cmpint (g_get_monotonic_time (), <, until);
      g_usleep (5000);
    }
}

static void
test_preview (void)
{
  gchar      *dir = make_tree ();
  gchar      *uri = g_filename_to_uri (dir, NULL, NULL);
  gchar      *path = g_build_filename (dir, "long.txt", NULL);
  gchar      *pipe_path = g_build_filename (dir, "pipe", NULL);
  gchar      *bytes_path = g_build_filename (dir, "bytes.bin", NULL);
  GString    *text = g_string_new (NULL);
  TuiPane    *pane = tui_pane_new ();
  TuiPreview *preview = tui_preview_new ();
  McEntry    *remote;
  gint        i;

  for (i = 1; i <= 30000; i++)
    g_string_append_printf (text, "line %d of it\n", i);
  g_assert_cmpuint (text->len, >, TUI_PREVIEW_LIMIT);
  g_assert_true (g_file_set_contents (path, text->str, -1, NULL));
  g_assert_true (g_file_set_contents (bytes_path, "AB\0\1", 4, NULL));
  g_assert_cmpint (mkfifo (pipe_path, 0600), ==, 0);
  g_assert_true (tui_pane_load (pane, uri, NULL, NULL));

  /* On "..": nothing. */
  tui_preview_aim (preview, NULL, FALSE);
  g_assert_false (tui_preview_tick (preview));
  g_assert_cmpint (preview->kind, ==, TUI_PREVIEW_NOTHING);

  /* A long text: its beginning, and that there is more. */
  g_assert_true (tui_pane_move_to_name (pane, "long.txt"));
  tui_preview_aim (preview, tui_pane_current (pane), FALSE);
  g_assert_cmpint (preview->kind, ==, TUI_PREVIEW_LOADING);
  settle (preview);
  g_assert_cmpint (preview->kind, ==, TUI_PREVIEW_TEXT);
  g_assert_true (preview->cut);
  g_assert_cmpstr (preview->lines->pdata[0], ==, "line 1 of it");
  g_assert_cmpuint (preview->lines->len, <, 30000);
  /* Moved in it, never out of it; aimed again at the same, it stays. */
  tui_preview_move (preview, 5, 10);
  tui_preview_aim (preview, tui_pane_current (pane), FALSE);
  g_assert_cmpint (preview->top, ==, 5);
  tui_preview_move (preview, -50, 10);
  g_assert_cmpint (preview->top, ==, 0);
  tui_preview_move (preview, 1000000, 10);
  g_assert_cmpint (preview->top, ==, (gint) preview->lines->len - 10);

  /* Left while it is being read: what comes is of the last one. */
  tui_preview_aim (preview, tui_pane_entry (pane, 1), FALSE);
  while (preview->job == NULL && tui_preview_tick (preview))
    g_usleep (5000);
  g_assert_true (tui_pane_move_to_name (pane, "bytes.bin"));
  tui_preview_aim (preview, tui_pane_current (pane), FALSE);
  settle (preview);
  g_assert_cmpint (preview->kind, ==, TUI_PREVIEW_FACTS);
  g_assert_cmpstr (preview->entry->name, ==, "bytes.bin");
  g_assert_null (preview->lines);

  /* A pipe nobody writes to: told, not waited for. */
  g_assert_true (tui_pane_move_to_name (pane, "pipe"));
  tui_preview_aim (preview, tui_pane_current (pane), FALSE);
  settle (preview);
  g_assert_cmpint (preview->kind, ==, TUI_PREVIEW_SPECIAL);

  /* A server is left alone. */
  remote = mc_entry_copy (tui_pane_current (pane));
  g_free (remote->uri);
  remote->uri = g_strdup ("sftp://nobody@nowhere.invalid/file");
  tui_preview_aim (preview, remote, FALSE);
  g_assert_false (tui_preview_tick (preview));
  g_assert_cmpint (preview->kind, ==, TUI_PREVIEW_REMOTE);
  mc_entry_free (remote);

  /* Gone in the meantime: the reason. */
  g_assert_true (tui_pane_move_to_name (pane, "bytes.bin"));
  g_assert_cmpint (g_unlink (bytes_path), ==, 0);
  tui_preview_aim (preview, tui_pane_current (pane), FALSE);
  settle (preview);
  g_assert_cmpint (preview->kind, ==, TUI_PREVIEW_ERROR);
  g_assert_nonnull (preview->error);

  g_assert_cmpint (g_unlink (pipe_path), ==, 0);
  tui_preview_free (preview);
  tui_pane_free (pane);
  g_string_free (text, TRUE);
  remove_tree (dir);
  g_free (bytes_path);
  g_free (pipe_path);
  g_free (path);
  g_free (uri);
  g_free (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();
  g_test_add_func ("/tui/pane/list", test_pane_list);
  g_test_add_func ("/tui/pane/marks", test_pane_marks);
  g_test_add_func ("/tui/pane/filter", test_pane_filter);
  g_test_add_func ("/tui/match", test_match_rank);
  g_test_add_func ("/tui/preview", test_preview);
  g_test_add_func ("/tui/pane/move", test_pane_move);
  g_test_add_func ("/tui/text", test_text);
  g_test_add_func ("/tui/document", test_document);
  return g_test_run ();
}
