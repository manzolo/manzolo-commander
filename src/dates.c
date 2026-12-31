/* dates.c - how the panels write when a file was last changed. See dates.h. */
#include "dates.h"

#include "i18n.h"

const McDateStyle mc_date_styles[] = {
  { "iso", N_ ("2025-10-06 16:31") },
  { "words", N_ ("6 Oct 2025, 16:31") },
  { "near", N_ ("Today, Yesterday, 6 Oct") },
};
const guint mc_n_date_styles = G_N_ELEMENTS (mc_date_styles);

/* Not the locale's: the language is the one chosen in the program. */
static const gchar *const months[] = {
  N_ ("Jan"), N_ ("Feb"), N_ ("Mar"), N_ ("Apr"), N_ ("May"), N_ ("Jun"),
  N_ ("Jul"), N_ ("Aug"), N_ ("Sep"), N_ ("Oct"), N_ ("Nov"), N_ ("Dec"),
};

const McDateStyle *
mc_date_style_find (const gchar *id)
{
  guint i;

  for (i = 0; i < mc_n_date_styles; i++)
    if (g_strcmp0 (mc_date_styles[i].id, id) == 0)
      return &mc_date_styles[i];
  return &mc_date_styles[0];
}

/* How many days `when` is before the day of `now`: 0 today, 1 yesterday,
 * negative in the days to come. */
static gint
days_ago (GDateTime *when, GDateTime *now)
{
  GDate a, b;

  g_date_set_dmy (&a, g_date_time_get_day_of_month (when),
                  g_date_time_get_month (when), g_date_time_get_year (when));
  g_date_set_dmy (&b, g_date_time_get_day_of_month (now),
                  g_date_time_get_month (now), g_date_time_get_year (now));
  return g_date_days_between (&a, &b);
}

gchar *
mc_date_text (gint64 mtime, const gchar *id, GDateTime *now)
{
  const McDateStyle *style = mc_date_style_find (id);
  GDateTime         *when, *today = NULL;
  const gchar       *month;
  gchar             *text, *hour;
  gint               day, year, ago;

  if (mtime == 0)
    return g_strdup ("");
  when = g_date_time_new_from_unix_local (mtime);
  if (when == NULL)
    return g_strdup ("");
  if (g_str_equal (style->id, "iso"))
    {
      text = g_date_time_format (when, "%Y-%m-%d %H:%M");
      g_date_time_unref (when);
      return text;
    }

  day = g_date_time_get_day_of_month (when);
  year = g_date_time_get_year (when);
  month = _(months[g_date_time_get_month (when) - 1]);
  hour = g_strdup_printf ("%02d:%02d", g_date_time_get_hour (when),
                          g_date_time_get_minute (when));
  if (g_str_equal (style->id, "words"))
    text = g_strdup_printf ("%d %s %d, %s", day, month, year, hour);
  else
    {
      if (now == NULL)
        now = today = g_date_time_new_now_local ();
      ago = days_ago (when, now);
      if (ago == 0)
        text = g_strdup_printf (_("Today %s"), hour);
      else if (ago == 1)
        text = g_strdup_printf (_("Yesterday %s"), hour);
      else if (year == g_date_time_get_year (now))
        text = g_strdup_printf ("%d %s, %s", day, month, hour);
      else
        text = g_strdup_printf ("%d %s %d", day, month, year);
      g_clear_pointer (&today, g_date_time_unref);
    }
  g_free (hour);
  g_date_time_unref (when);
  return text;
}
