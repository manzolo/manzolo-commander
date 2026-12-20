/* activity.c - one timestamped line per result, never written to disk. */
#include "activity.h"

struct _McActivity {
  gchar *lines[MC_ACTIVITY_LIMIT];
  guint  first;
  guint  count;
};

McActivity *
mc_activity_new (void)
{
  return g_new0 (McActivity, 1);
}

void
mc_activity_free (McActivity *activity)
{
  guint i;

  if (activity == NULL)
    return;
  for (i = 0; i < MC_ACTIVITY_LIMIT; i++)
    g_free (activity->lines[i]);
  g_free (activity);
}

void
mc_activity_add (McActivity *activity, const gchar *message)
{
  GDateTime *now = g_date_time_new_now_local ();
  gchar    *time = g_date_time_format (now, "%H:%M");
  gchar    *valid = g_utf8_make_valid (message, -1);
  GString  *line = g_string_new (time);
  const gchar *p;
  guint     slot;

  g_string_append_c (line, ' ');
  /* A filename can contain newlines: it must not impersonate more events. */
  for (p = valid; *p != '\0'; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      g_string_append_unichar (line, g_unichar_iscntrl (c) ||
                                    c == 0x2028 || c == 0x2029 ? ' ' : c);
    }
  if (activity->count == MC_ACTIVITY_LIMIT)
    {
      slot = activity->first;
      g_free (activity->lines[slot]);
      activity->first = (activity->first + 1) % MC_ACTIVITY_LIMIT;
    }
  else
    {
      slot = (activity->first + activity->count) % MC_ACTIVITY_LIMIT;
      activity->count++;
    }
  activity->lines[slot] = g_string_free (line, FALSE);
  g_free (valid);
  g_free (time);
  g_date_time_unref (now);
}

guint
mc_activity_count (const McActivity *activity)
{
  return activity->count;
}

const gchar *
mc_activity_get (const McActivity *activity, guint index)
{
  return index < activity->count
      ? activity->lines[(activity->first + index) % MC_ACTIVITY_LIMIT] : NULL;
}
