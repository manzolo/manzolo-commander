/* test-dates.c - a date as the panels write it, in each style and in each
 * language. */
#include "dates.h"
#include "i18n.h"

static gint64
at (gint year, gint month, gint day, gint hour, gint minute)
{
  GDateTime *when = g_date_time_new_local (year, month, day, hour, minute, 0);
  gint64     seconds = g_date_time_to_unix (when);

  g_date_time_unref (when);
  return seconds;
}

static void
check (gint64 mtime, const gchar *style, GDateTime *now, const gchar *expected)
{
  gchar *text = mc_date_text (mtime, style, now);

  g_assert_cmpstr (text, ==, expected);
  g_free (text);
}

static void
test_styles (void)
{
  GDateTime *now = g_date_time_new_local (2026, 12, 31, 10, 0, 0);
  gint64     file = at (2025, 10, 6, 16, 31);

  mc_language_set ("en");
  check (0, "iso", now, "");
  check (0, "near", now, "");
  check (file, "iso", now, "2025-10-06 16:31");
  check (file, NULL, now, "2025-10-06 16:31");
  check (file, "no such style", now, "2025-10-06 16:31");
  check (file, "words", now, "6 Oct 2025, 16:31");
  check (at (2026, 1, 9, 7, 5), "words", now, "9 Jan 2026, 07:05");

  /* near: the day counts, not the hours gone */
  check (at (2026, 12, 31, 0, 1), "near", now, "Today 00:01");
  check (at (2026, 12, 31, 23, 59), "near", now, "Today 23:59");
  check (at (2026, 12, 30, 23, 59), "near", now, "Yesterday 23:59");
  check (at (2026, 12, 29, 12, 0), "near", now, "29 Dec, 12:00");
  check (at (2026, 1, 1, 0, 0), "near", now, "1 Jan, 00:00");
  check (file, "near", now, "6 Oct 2025");
  /* a clock that was wrong: tomorrow is a date like the others */
  check (at (2027, 1, 1, 9, 0), "near", now, "1 Jan 2027");
  g_date_time_unref (now);

  /* yesterday across the year */
  now = g_date_time_new_local (2027, 1, 1, 8, 0, 0);
  check (at (2026, 12, 31, 22, 0), "near", now, "Yesterday 22:00");
  check (at (2026, 12, 30, 22, 0), "near", now, "30 Dec 2026");
  g_date_time_unref (now);

  /* without `now`, the real one */
  {
    GDateTime *real = g_date_time_new_now_local ();
    gchar     *text = mc_date_text (g_date_time_to_unix (real), "near", NULL);

    g_assert_true (g_str_has_prefix (text, "Today "));
    g_free (text);
    g_date_time_unref (real);
  }
}

static void
test_italian (void)
{
  GDateTime *now = g_date_time_new_local (2026, 12, 31, 10, 0, 0);

  mc_language_set ("it");
  check (at (2025, 10, 6, 16, 31), "iso", now, "2025-10-06 16:31");
  check (at (2025, 10, 6, 16, 31), "words", now, "6 ott 2025, 16:31");
  check (at (2026, 12, 31, 9, 0), "near", now, "Oggi 09:00");
  check (at (2026, 12, 30, 9, 0), "near", now, "Ieri 09:00");
  check (at (2026, 5, 3, 9, 0), "near", now, "3 mag, 09:00");
  mc_language_set ("en");
  g_date_time_unref (now);
}

static void
test_find (void)
{
  guint i;

  g_assert_cmpstr (mc_date_style_find (NULL)->id, ==, "iso");
  g_assert_cmpstr (mc_date_style_find ("nothing")->id, ==, "iso");
  for (i = 0; i < mc_n_date_styles; i++)
    g_assert_true (mc_date_style_find (mc_date_styles[i].id) ==
                   &mc_date_styles[i]);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/dates/styles", test_styles);
  g_test_add_func ("/dates/italian", test_italian);
  g_test_add_func ("/dates/find", test_find);
  return g_test_run ();
}
