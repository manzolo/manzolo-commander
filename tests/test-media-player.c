/* test-media-player - the player of the media-preview plugin on files made
 * here by GStreamer: a song of 2 s with a title, a video of 2 s, a file that
 * is not media, and one that is not there. Needs a display (broadwayd, see
 * media-player.sh) and GStreamer's base and good plugins and its GTK sink:
 * without them, skipped (77). */
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <gtk/gtk.h>

#include "media-player.h"

static gchar *dir;

static void
wait_ms (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (5000);
}

static gboolean
wait_for (gboolean (*done) (GtkWidget *), GtkWidget *player, guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    {
      if (done (player))
        return TRUE;
      if (!g_main_context_iteration (NULL, FALSE))
        g_usleep (5000);
    }
  return done (player);
}

static gboolean
has_error (GtkWidget *player)
{
  return mc_media_player_get_error (player) != NULL;
}

static gboolean
stopped (GtkWidget *player)
{
  return !mc_media_player_is_playing (player);
}

/* Writes a file with a GStreamer pipeline ending in "filesink location=". */
static gchar *
make (const gchar *name, const gchar *pipeline)
{
  gchar      *path = g_build_filename (dir, name, NULL);
  gchar      *text = g_strdup_printf ("%s ! filesink location=\"%s\"",
                                      pipeline, path);
  GError     *error = NULL;
  GstElement *p = gst_parse_launch (text, &error);
  GstBus     *bus;
  GstMessage *m;

  g_assert_no_error (error);
  gst_element_set_state (p, GST_STATE_PLAYING);
  bus = gst_element_get_bus (p);
  m = gst_bus_timed_pop_filtered (bus, 30 * GST_SECOND,
                                  GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  g_assert_nonnull (m);
  g_assert_cmpint (GST_MESSAGE_TYPE (m), ==, GST_MESSAGE_EOS);
  gst_message_unref (m);
  gst_object_unref (bus);
  gst_element_set_state (p, GST_STATE_NULL);
  gst_object_unref (p);
  g_free (text);
  return path;
}

static GtkWidget *
open_player (const gchar *path)
{
  gchar     *uri = g_filename_to_uri (path, NULL, NULL);
  GtkWidget *window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  GtkWidget *player = mc_media_player_new (uri);

  gtk_container_add (GTK_CONTAINER (window), player);
  gtk_widget_show_all (window);
  mc_media_player_set_volume (player, 0.0);     /* not a sound from the test */
  g_free (uri);
  return player;
}

static void
close_player (GtkWidget *player)
{
  gtk_widget_destroy (gtk_widget_get_toplevel (player));
  wait_ms (50);
}

static void
test_format_time (void)
{
  gchar *t;

  t = mc_media_player_format_time (0);
  g_assert_cmpstr (t, ==, "0:00");
  g_free (t);
  t = mc_media_player_format_time (65 * GST_SECOND + 900 * GST_MSECOND);
  g_assert_cmpstr (t, ==, "1:05");
  g_free (t);
  t = mc_media_player_format_time ((gint64) 3725 * GST_SECOND);
  g_assert_cmpstr (t, ==, "1:02:05");
  g_free (t);
  t = mc_media_player_format_time (-1);
  g_assert_cmpstr (t, ==, "–:––");
  g_free (t);
}

static void
test_song (void)
{
  gchar     *path = make ("tone.ogg",
      "audiotestsrc num-buffers=20 samplesperbuffer=4410 ! audioconvert ! "
      "taginject tags=title=Tone,artist=Manzolo ! vorbisenc ! oggmux");
  GtkWidget *player = open_player (path);
  gint64     duration, at, later;

  g_assert_true (wait_for (mc_media_player_is_ready, player, 10000));
  g_assert_null (mc_media_player_get_error (player));
  g_assert_false (mc_media_player_has_video (player));
  duration = mc_media_player_get_duration (player);
  g_assert_cmpint (duration, >, 1800 * GST_MSECOND);
  g_assert_cmpint (duration, <, 2200 * GST_MSECOND);
  wait_ms (200);
  g_assert_cmpstr (mc_media_player_get_title (player), ==, "Tone — Manzolo");

  /* opened paused: nothing plays by itself */
  g_assert_false (mc_media_player_is_playing (player));
  wait_ms (300);
  g_assert_cmpint (mc_media_player_get_position (player), <, 100 * GST_MSECOND);

  mc_media_player_play (player);
  g_assert_true (mc_media_player_is_playing (player));
  wait_ms (700);
  at = mc_media_player_get_position (player);
  g_assert_cmpint (at, >, 300 * GST_MSECOND);

  mc_media_player_pause (player);
  g_assert_false (mc_media_player_is_playing (player));
  at = mc_media_player_get_position (player);
  wait_ms (400);
  later = mc_media_player_get_position (player);
  g_assert_cmpint (later - at, <, 50 * GST_MSECOND);

  /* to the end: back to the start, paused */
  mc_media_player_play (player);
  g_assert_true (wait_for (stopped, player, 5000));
  wait_ms (200);
  g_assert_cmpint (mc_media_player_get_position (player), <, 200 * GST_MSECOND);

  /* destroyed while playing: everything stops, nothing left behind */
  mc_media_player_play (player);
  wait_ms (200);
  close_player (player);
  g_free (path);
}

static void
test_video (void)
{
  gchar     *path = make ("bars.webm",
      "videotestsrc num-buffers=30 ! "
      "video/x-raw,width=160,height=90,framerate=15/1 ! vp8enc ! webmmux");
  GtkWidget *player = open_player (path);
  gint64     duration;

  g_assert_true (wait_for (mc_media_player_is_ready, player, 10000));
  g_assert_null (mc_media_player_get_error (player));
  g_assert_true (mc_media_player_has_video (player));
  duration = mc_media_player_get_duration (player);
  g_assert_cmpint (duration, >, 1800 * GST_MSECOND);
  g_assert_cmpint (duration, <, 2200 * GST_MSECOND);
  mc_media_player_play (player);
  wait_ms (500);
  g_assert_cmpint (mc_media_player_get_position (player), >, 200 * GST_MSECOND);
  close_player (player);
  g_free (path);
}

static void
test_not_media (void)
{
  gchar     *path = g_build_filename (dir, "fake.ogg", NULL);
  gchar     *missing = g_build_filename (dir, "missing.ogg", NULL);
  GtkWidget *player;

  g_assert_true (g_file_set_contents (path, "this is no song\n", -1, NULL));
  player = open_player (path);
  g_assert_true (wait_for (has_error, player, 10000));
  g_assert_false (mc_media_player_is_ready (player));
  mc_media_player_play (player);                 /* refused */
  g_assert_false (mc_media_player_is_playing (player));
  close_player (player);

  player = open_player (missing);
  g_assert_true (wait_for (has_error, player, 10000));
  close_player (player);
  g_free (path);
  g_free (missing);
}

int
main (int argc, char **argv)
{
  static const gchar *const needed[] = { "playbin", "gtksink", "audiotestsrc",
                                         "vorbisenc", "oggmux", "taginject",
                                         "videotestsrc", "vp8enc", "webmmux" };
  gsize i;
  int   status;

  if (!gtk_init_check (&argc, &argv))
    {
      g_printerr ("no display: skipped\n");
      return 77;
    }
  gst_init (&argc, &argv);
  for (i = 0; i < G_N_ELEMENTS (needed); i++)
    {
      GstElementFactory *f = gst_element_factory_find (needed[i]);

      if (f == NULL)
        {
          g_printerr ("GStreamer element %s missing: skipped\n", needed[i]);
          /* Where it must run (the CI container), missing is a failure. */
          return g_getenv ("MC_EXPECT_MEDIA") != NULL ? 1 : 77;
        }
      gst_object_unref (f);
    }
  g_test_init (&argc, &argv, NULL);
  dir = g_dir_make_tmp ("mc-media-XXXXXX", NULL);
  g_test_add_func ("/media-player/format-time", test_format_time);
  g_test_add_func ("/media-player/song", test_song);
  g_test_add_func ("/media-player/video", test_video);
  g_test_add_func ("/media-player/not-media", test_not_media);
  status = g_test_run ();
  {
    GDir        *d = g_dir_open (dir, 0, NULL);
    const gchar *name;

    while (d != NULL && (name = g_dir_read_name (d)) != NULL)
      {
        gchar *f = g_build_filename (dir, name, NULL);

        g_remove (f);
        g_free (f);
      }
    if (d != NULL)
      g_dir_close (d);
    g_rmdir (dir);
  }
  return status;
}
