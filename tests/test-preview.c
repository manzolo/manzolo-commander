/* test-preview.c - telling text from the first bytes of a file whose name
 * says nothing. */
#include <string.h>

#include "preview.h"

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

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/preview/looks-like-text", test_looks_like_text);
  return g_test_run ();
}
