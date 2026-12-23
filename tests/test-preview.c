/* test-preview.c - telling text from the first bytes of a file whose name
 * says nothing, and the kind of a file from its name where the system
 * does not say it as a MIME type. */
#include <string.h>

#include "preview.h"
#include "vfs.h"

static void
test_looks_like_text (void)
{
  static const struct {
    const gchar *data;
    gsize        length;   /* 0: strlen */
    gboolean     text;
  } cases[] = {
    { "export PATH=$HOME/bin:$PATH\n", 0, TRUE },
    { "caff\xe8 forte\n", 0, TRUE },              /* Latin-1, not UTF-8 */
    { "caffè\tforte\r\n\f", 0, TRUE },
    { "\x1b[31mred\x1b[0m\n", 0, TRUE },          /* a coloured log */
    { "ELF\0\1\2\3", 7, FALSE },                  /* a zero byte */
    { "\1\2\3\4\5\6\7\10", 0, FALSE },            /* controls */
    { "", 0, TRUE },
  };
  gchar  hundred[101];
  gsize  i;

  for (i = 0; i < G_N_ELEMENTS (cases); i++)
    g_assert_cmpint (mc_preview_looks_like_text (
                         (const guchar *) cases[i].data,
                         cases[i].length != 0 ? cases[i].length
                                              : strlen (cases[i].data)),
                     ==, cases[i].text);

  /* One control character in a hundred is let through, two are not. */
  memset (hundred, 'a', 100);
  hundred[100] = '\0';
  hundred[10] = '\2';
  g_assert_true (mc_preview_looks_like_text ((const guchar *) hundred, 100));
  hundred[20] = '\x7f';
  g_assert_false (mc_preview_looks_like_text ((const guchar *) hundred, 100));

  /* A single zero byte in plain text: not text (UTF-16, a database...). */
  memset (hundred, 'a', 100);
  hundred[50] = '\0';
  g_assert_false (mc_preview_looks_like_text ((const guchar *) hundred, 100));
}

/* The kinds of file the previewers are for, told from the name alone. */
static void
test_type_from_name (void)
{
  g_assert_cmpstr (mc_mime_type_from_name ("report.PDF"), ==,
                   "application/pdf");
  g_assert_cmpstr (mc_mime_type_from_name ("a.zip"), ==, "application/zip");
  g_assert_cmpstr (mc_mime_type_from_name ("plain.tar"), ==,
                   "application/x-tar");
  /* The longer ending wins: a .tar.gz is not whatever a .gz would be. */
  g_assert_cmpstr (mc_mime_type_from_name ("backup.tar.gz"), ==,
                   "application/x-compressed-tar");
  g_assert_cmpstr (mc_mime_type_from_name ("backup.TGZ"), ==,
                   "application/x-compressed-tar");
  g_assert_cmpstr (mc_mime_type_from_name ("photo.jpeg"), ==, "image/jpeg");
  g_assert_cmpstr (mc_mime_type_from_name ("notes.txt"), ==, "text/plain");

  /* Only the end of the name counts, and only these endings. */
  g_assert_null (mc_mime_type_from_name ("a.zip.part"));
  g_assert_null (mc_mime_type_from_name ("archive.zipx"));
  g_assert_null (mc_mime_type_from_name ("notes.gz"));
  g_assert_null (mc_mime_type_from_name ("Makefile"));
  g_assert_null (mc_mime_type_from_name (""));
  g_assert_null (mc_mime_type_from_name (NULL));
}

/* What a previewer is asked with is a MIME type on every system, also
 * where GIO calls a PDF ".pdf". */
static void
test_mime_type_of_an_entry (void)
{
  static const struct {
    const gchar *name;
    const gchar *mime;
  } cases[] = {
    { "doc.pdf", "application/pdf" },
    { "photo.JPG", "image/jpeg" },
    { "pack.zip", "application/zip" },
    { "notes.txt", "text/plain" },
  };
  McEntry entry = { 0 };
  gchar  *mime;
  gsize   i;

  for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      entry.name = (gchar *) cases[i].name;
      entry.uri = (gchar *) "file:///tmp/whatever";
      mime = mc_entry_get_mime_type (&entry);
      g_assert_cmpstr (mime, ==, cases[i].mime);
      g_free (mime);
    }

  entry.name = (gchar *) "pictures.zip";       /* a folder with that name */
  entry.is_dir = TRUE;
  mime = mc_entry_get_mime_type (&entry);
  g_assert_cmpstr (mime, ==, "inode/directory");
  g_free (mime);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/preview/looks-like-text", test_looks_like_text);
  g_test_add_func ("/preview/type-from-name", test_type_from_name);
  g_test_add_func ("/preview/mime-type-of-an-entry",
                   test_mime_type_of_an_entry);
  return g_test_run ();
}
