/* test-activity.c - ordered, bounded, safe single-line session history. */
#include "activity.h"

static void
test_order_and_time (void)
{
  McActivity *activity = mc_activity_new ();
  GDateTime  *before = g_date_time_new_now_local ();
  gchar      *early = g_date_time_format (before, "%H:%M");
  GDateTime  *after;
  gchar      *late;
  const gchar *line;

  g_assert_cmpuint (mc_activity_count (activity), ==, 0);
  g_assert_null (mc_activity_get (activity, 0));
  mc_activity_add (activity, "Copied 3 files to /home/x");
  mc_activity_add (activity, "Deleted 1 item");
  after = g_date_time_new_now_local ();
  late = g_date_time_format (after, "%H:%M");
  line = mc_activity_get (activity, 0);
  g_assert_true (g_str_has_prefix (line, early) || g_str_has_prefix (line, late));
  g_assert_cmpstr (line + 5, ==, " Copied 3 files to /home/x");
  g_assert_cmpstr (mc_activity_get (activity, 1) + 6, ==, "Deleted 1 item");
  g_assert_null (mc_activity_get (activity, 2));
  g_free (early);
  g_free (late);
  g_date_time_unref (before);
  g_date_time_unref (after);
  mc_activity_free (activity);
}

static void
test_capacity (void)
{
  McActivity *activity = mc_activity_new ();
  guint i;

  for (i = 0; i < 650; i++)
    {
      gchar *message = g_strdup_printf ("Result %u", i);

      mc_activity_add (activity, message);
      g_free (message);  /* the history owns its copy */
      g_assert_cmpuint (mc_activity_count (activity), ==, MIN (i + 1, 200));
    }
  for (i = 0; i < 200; i++)
    {
      gchar *expected = g_strdup_printf ("Result %u", i + 450);

      g_assert_cmpstr (mc_activity_get (activity, i) + 6, ==, expected);
      g_free (expected);
    }
  g_assert_null (mc_activity_get (activity, 200));
  mc_activity_free (activity);
  activity = mc_activity_new ();
  g_assert_cmpuint (mc_activity_count (activity), ==, 0);
  mc_activity_free (activity);
}

static void
test_single_line (void)
{
  McActivity *activity = mc_activity_new ();
  const gchar *line;

  mc_activity_add (activity, "Error: <name>\n\r\t\033\342\200\250\342\200\251 café\xff");
  line = mc_activity_get (activity, 0);
  g_assert_true (g_utf8_validate (line, -1, NULL));
  g_assert_cmpstr (line + 6, ==, "Error: <name>       café�");
  mc_activity_free (activity);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/activity/order-and-time", test_order_and_time);
  g_test_add_func ("/activity/capacity", test_capacity);
  g_test_add_func ("/activity/single-line", test_single_line);
  return g_test_run ();
}
