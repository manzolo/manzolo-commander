/* media-player.c - see media-player.h. */
#include "media-player.h"

#include <gst/gst.h>

#include "../plugin-i18n.h"

#define PLAYER_KEY "mc-media-player"

typedef struct {
  GtkWidget  *box;
  GtkWidget  *picture;     /* gtksink's widget, or the cover / an icon */
  GtkWidget  *stack;
  GtkWidget  *title;
  GtkWidget  *play;
  GtkWidget  *scale;
  GtkWidget  *time;
  GtkWidget  *volume;
  GtkWidget  *message;

  GstElement *playbin;
  guint       bus_watch;
  guint       tick;
  gulong      scale_handler;

  gboolean    ready;
  gboolean    playing;
  gboolean    has_video;
  gint64      duration;
  gchar      *title_text;
  gchar      *error;
} Player;

static Player *
player_of (GtkWidget *widget)
{
  return widget != NULL ? g_object_get_data (G_OBJECT (widget), PLAYER_KEY)
                        : NULL;
}

gboolean
mc_media_player_available (void)
{
  GstElementFactory *sink, *bin;
  gboolean           ok;

  if (!gst_is_initialized () && !gst_init_check (NULL, NULL, NULL))
    return FALSE;
  sink = gst_element_factory_find ("gtksink");
  bin = gst_element_factory_find ("playbin");
  ok = sink != NULL && bin != NULL;
  if (sink != NULL)
    gst_object_unref (sink);
  if (bin != NULL)
    gst_object_unref (bin);
  return ok;
}

gchar *
mc_media_player_format_time (gint64 ns)
{
  gint64 s;

  if (ns < 0)
    return g_strdup ("–:––");
  s = ns / GST_SECOND;
  if (s >= 3600)
    return g_strdup_printf ("%" G_GINT64_FORMAT ":%02d:%02d", s / 3600,
                            (gint) (s / 60 % 60), (gint) (s % 60));
  return g_strdup_printf ("%d:%02d", (gint) (s / 60), (gint) (s % 60));
}

/* ---- what is shown ------------------------------------------------------- */

static void
show_time (Player *p, gint64 position)
{
  gchar *now = mc_media_player_format_time (position);
  gchar *all = mc_media_player_format_time (p->duration);
  gchar *text = g_strdup_printf ("%s / %s", now, all);

  gtk_label_set_text (GTK_LABEL (p->time), text);
  g_free (text);
  g_free (all);
  g_free (now);
  if (p->duration > 0 && position >= 0)
    {
      g_signal_handler_block (p->scale, p->scale_handler);
      gtk_range_set_value (GTK_RANGE (p->scale),
                           (gdouble) position / (gdouble) p->duration);
      g_signal_handler_unblock (p->scale, p->scale_handler);
    }
}

static void
show_play_state (Player *p)
{
  gtk_button_set_image (GTK_BUTTON (p->play),
                        gtk_image_new_from_icon_name (
                            p->playing ? "media-playback-pause-symbolic"
                                       : "media-playback-start-symbolic",
                            GTK_ICON_SIZE_BUTTON));
  gtk_widget_set_tooltip_text (p->play, p->playing ? _("Pause") : _("Play"));
}

static void
show_error (Player *p, const gchar *text)
{
  g_free (p->error);
  p->error = g_strdup (text);
  gtk_label_set_text (GTK_LABEL (p->message), text);
  gtk_widget_show (p->message);
  gtk_widget_set_sensitive (p->play, FALSE);
  gtk_widget_set_sensitive (p->scale, FALSE);
}

static gint64
position_of (Player *p)
{
  gint64 position = -1;

  if (p->playbin == NULL ||
      !gst_element_query_position (p->playbin, GST_FORMAT_TIME, &position))
    return -1;
  return position;
}

static gboolean
on_tick (gpointer data)
{
  Player *p = data;

  show_time (p, position_of (p));
  return G_SOURCE_CONTINUE;
}

/* A song: its cover if it has one, otherwise the icon of music. */
static void
show_cover (Player *p, GstSample *sample)
{
  GdkPixbuf *pixbuf = NULL;

  if (sample != NULL)
    {
      GstBuffer      *buffer = gst_sample_get_buffer (sample);
      GstMapInfo      map;
      GdkPixbufLoader *loader = gdk_pixbuf_loader_new ();

      if (buffer != NULL && gst_buffer_map (buffer, &map, GST_MAP_READ))
        {
          if (gdk_pixbuf_loader_write (loader, map.data, map.size, NULL) &&
              gdk_pixbuf_loader_close (loader, NULL))
            pixbuf = gdk_pixbuf_loader_get_pixbuf (loader);
          if (pixbuf != NULL)
            pixbuf = gdk_pixbuf_scale_simple (
                pixbuf, 160,
                160 * gdk_pixbuf_get_height (pixbuf) /
                    MAX (1, gdk_pixbuf_get_width (pixbuf)),
                GDK_INTERP_BILINEAR);
          gst_buffer_unmap (buffer, &map);
        }
      gdk_pixbuf_loader_close (loader, NULL);
      g_object_unref (loader);
    }
  if (pixbuf != NULL)
    {
      gtk_image_set_from_pixbuf (GTK_IMAGE (p->picture), pixbuf);
      g_object_unref (pixbuf);
    }
}

/* ---- GStreamer's messages ------------------------------------------------- */

static void
on_tags (Player *p, GstTagList *tags)
{
  gchar     *title = NULL, *artist = NULL;
  GstSample *image = NULL;

  gst_tag_list_get_string (tags, GST_TAG_TITLE, &title);
  gst_tag_list_get_string (tags, GST_TAG_ARTIST, &artist);
  if (title != NULL)
    {
      gchar *line = artist != NULL ? g_strdup_printf ("%s — %s", title, artist)
                                   : g_strdup (title);

      g_free (p->title_text);
      p->title_text = line;
      gtk_label_set_text (GTK_LABEL (p->title), line);
      gtk_widget_show (p->title);
    }
  if (!p->has_video && gst_tag_list_get_sample (tags, GST_TAG_IMAGE, &image))
    {
      show_cover (p, image);
      gst_sample_unref (image);
    }
  g_free (title);
  g_free (artist);
}

static gboolean
on_bus (GstBus *bus, GstMessage *message, gpointer data)
{
  Player *p = data;

  switch (GST_MESSAGE_TYPE (message))
    {
    case GST_MESSAGE_ERROR:
      {
        GError *error = NULL;

        gst_message_parse_error (message, &error, NULL);
        show_error (p, error != NULL ? error->message : _("It cannot be played"));
        g_clear_error (&error);
        p->playing = FALSE;
        show_play_state (p);
        gst_element_set_state (p->playbin, GST_STATE_NULL);
      }
      break;
    case GST_MESSAGE_EOS:
      /* At the end: back to the start, paused, ready to play again. */
      p->playing = FALSE;
      gst_element_set_state (p->playbin, GST_STATE_PAUSED);
      gst_element_seek_simple (p->playbin, GST_FORMAT_TIME,
                               GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT, 0);
      show_play_state (p);
      show_time (p, 0);
      break;
    case GST_MESSAGE_TAG:
      {
        GstTagList *tags = NULL;

        gst_message_parse_tag (message, &tags);
        on_tags (p, tags);
        gst_tag_list_unref (tags);
      }
      break;
    case GST_MESSAGE_ASYNC_DONE:
      if (!p->ready)
        {
          gint n_video = 0;

          p->ready = TRUE;
          g_object_get (p->playbin, "n-video", &n_video, NULL);
          p->has_video = n_video > 0;
          gtk_stack_set_visible_child_name (GTK_STACK (p->stack),
                                            p->has_video ? "video" : "cover");
          if (!gst_element_query_duration (p->playbin, GST_FORMAT_TIME,
                                           &p->duration))
            p->duration = -1;
          /* The tags of the streams themselves: not every element posts
           * them on the bus. */
          {
            const gchar *const kinds[] = { "get-audio-tags", "get-video-tags" };
            gsize              k;

            for (k = 0; k < G_N_ELEMENTS (kinds); k++)
              {
                GstTagList *tags = NULL;

                g_signal_emit_by_name (p->playbin, kinds[k], 0, &tags);
                if (tags != NULL)
                  {
                    on_tags (p, tags);
                    gst_tag_list_unref (tags);
                  }
              }
          }
          gtk_widget_set_sensitive (p->play, TRUE);
          gtk_widget_set_sensitive (p->scale, p->duration > 0);
          show_time (p, 0);
        }
      break;
    default:
      break;
    }
  return G_SOURCE_CONTINUE;
}

/* ---- the controls ---------------------------------------------------------- */

void
mc_media_player_play (GtkWidget *widget)
{
  Player *p = player_of (widget);

  if (p == NULL || p->error != NULL || p->playbin == NULL)
    return;
  gst_element_set_state (p->playbin, GST_STATE_PLAYING);
  p->playing = TRUE;
  if (p->tick == 0)
    p->tick = g_timeout_add (250, on_tick, p);
  show_play_state (p);
}

void
mc_media_player_pause (GtkWidget *widget)
{
  Player *p = player_of (widget);

  if (p == NULL || p->playbin == NULL)
    return;
  gst_element_set_state (p->playbin, GST_STATE_PAUSED);
  p->playing = FALSE;
  if (p->tick != 0)
    g_source_remove (p->tick);
  p->tick = 0;
  show_play_state (p);
  show_time (p, position_of (p));
}

static void
on_play_clicked (GtkButton *button, gpointer data)
{
  Player *p = data;

  if (p->playing)
    mc_media_player_pause (p->box);
  else
    mc_media_player_play (p->box);
}

static void
on_scale_moved (GtkRange *range, gpointer data)
{
  Player *p = data;

  if (p->duration <= 0)
    return;
  gst_element_seek_simple (p->playbin, GST_FORMAT_TIME,
                           GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT,
                           (gint64) (gtk_range_get_value (range) * p->duration));
}

static void
on_volume_changed (GtkScaleButton *button, gdouble value, gpointer data)
{
  Player *p = data;

  g_object_set (p->playbin, "volume", value, NULL);
}

/* Five seconds on or back; at the ends it stays inside. */
static void
skip (Player *p, gint seconds)
{
  gint64 to = position_of (p);

  if (to < 0 || p->duration <= 0)
    return;
  to = CLAMP (to + seconds * GST_SECOND, 0, p->duration - GST_MSECOND);
  gst_element_seek_simple (p->playbin, GST_FORMAT_TIME,
                           GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE, to);
  show_time (p, to);
}

/* With the whole screen the keys come here. */
static gboolean
on_key_press (GtkWidget *box, GdkEventKey *event, gpointer data)
{
  Player *p = data;
  gdouble volume = gtk_scale_button_get_value (GTK_SCALE_BUTTON (p->volume));

  if (p->error != NULL || !p->ready)
    return FALSE;
  switch (event->keyval)
    {
    case GDK_KEY_space:
      on_play_clicked (NULL, p);
      return TRUE;
    case GDK_KEY_Right:
      skip (p, 5);
      return TRUE;
    case GDK_KEY_Left:
      skip (p, -5);
      return TRUE;
    case GDK_KEY_Up:
      gtk_scale_button_set_value (GTK_SCALE_BUTTON (p->volume),
                                  MIN (volume + 0.1, 1));
      return TRUE;
    case GDK_KEY_Down:
      gtk_scale_button_set_value (GTK_SCALE_BUTTON (p->volume),
                                  MAX (volume - 0.1, 0));
      return TRUE;
    default:
      return FALSE;
    }
}

/* On screen: paused on the first frame, with the length and the tags;
 * nothing heard. */
static void
on_map (GtkWidget *box, gpointer data)
{
  Player *p = data;

  g_signal_handlers_disconnect_by_func (box, on_map, data);
  if (p->playbin != NULL && p->error == NULL)
    gst_element_set_state (p->playbin, GST_STATE_PAUSED);
}

static void
player_free (gpointer data)
{
  Player *p = data;

  if (p->tick != 0)
    g_source_remove (p->tick);
  if (p->bus_watch != 0)
    g_source_remove (p->bus_watch);
  if (p->playbin != NULL)
    {
      gst_element_set_state (p->playbin, GST_STATE_NULL);
      gst_object_unref (p->playbin);
    }
  g_free (p->title_text);
  g_free (p->error);
  g_free (p);
}

/* ---- the widget ------------------------------------------------------------ */

GtkWidget *
mc_media_player_new (const gchar *uri)
{
  Player     *p = g_new0 (Player, 1);
  GtkWidget  *controls, *video = NULL;
  GstElement *sink = NULL;
  GstBus     *bus;

  p->duration = -1;
  p->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_name (p->box, "media-player");
  g_object_set_data_full (G_OBJECT (p->box), PLAYER_KEY, p, player_free);

  if (mc_media_player_available ())
    {
      p->playbin = gst_element_factory_make ("playbin", NULL);
      sink = gst_element_factory_make ("gtksink", NULL);
    }
  if (p->playbin != NULL)
    gst_object_ref_sink (p->playbin);

  p->stack = gtk_stack_new ();
  gtk_widget_set_vexpand (p->stack, TRUE);
  if (sink != NULL)
    {
      g_object_get (sink, "widget", &video, NULL);
      gtk_widget_set_size_request (video, 160, 90);
      gtk_stack_add_named (GTK_STACK (p->stack), video, "video");
      g_object_unref (video);
    }
  p->picture = gtk_image_new_from_icon_name ("audio-x-generic",
                                             GTK_ICON_SIZE_DIALOG);
  gtk_image_set_pixel_size (GTK_IMAGE (p->picture), 96);
  gtk_stack_add_named (GTK_STACK (p->stack), p->picture, "cover");
  gtk_stack_set_visible_child_name (GTK_STACK (p->stack), "cover");

  p->title = gtk_label_new (NULL);
  gtk_label_set_ellipsize (GTK_LABEL (p->title), PANGO_ELLIPSIZE_END);
  gtk_widget_set_no_show_all (p->title, TRUE);
  p->message = gtk_label_new (NULL);
  gtk_label_set_line_wrap (GTK_LABEL (p->message), TRUE);
  gtk_style_context_add_class (gtk_widget_get_style_context (p->message),
                               "mc-error");
  gtk_widget_set_no_show_all (p->message, TRUE);

  p->play = gtk_button_new ();
  gtk_widget_set_name (p->play, "media-play");
  gtk_button_set_relief (GTK_BUTTON (p->play), GTK_RELIEF_NONE);
  gtk_widget_set_sensitive (p->play, FALSE);
  show_play_state (p);
  p->scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 1, 0.01);
  gtk_scale_set_draw_value (GTK_SCALE (p->scale), FALSE);
  gtk_widget_set_hexpand (p->scale, TRUE);
  gtk_widget_set_sensitive (p->scale, FALSE);
  p->time = gtk_label_new (NULL);
  gtk_style_context_add_class (gtk_widget_get_style_context (p->time),
                               "dim-label");
  p->volume = gtk_volume_button_new ();
  gtk_scale_button_set_value (GTK_SCALE_BUTTON (p->volume), 1.0);

  controls = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_box_pack_start (GTK_BOX (controls), p->play, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (controls), p->scale, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (controls), p->time, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (controls), p->volume, FALSE, FALSE, 0);

  gtk_box_pack_start (GTK_BOX (p->box), p->stack, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (p->box), p->title, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (p->box), p->message, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (p->box), controls, FALSE, FALSE, 0);
  show_time (p, 0);

  g_signal_connect (p->play, "clicked", G_CALLBACK (on_play_clicked), p);
  p->scale_handler = g_signal_connect (p->scale, "value-changed",
                                       G_CALLBACK (on_scale_moved), p);

  if (p->playbin == NULL || sink == NULL)
    {
      if (sink != NULL)
        gst_object_unref (gst_object_ref_sink (sink));
      show_error (p, _("GStreamer, or its GTK video sink, is not installed"));
      return p->box;
    }
  g_signal_connect (p->volume, "value-changed",
                    G_CALLBACK (on_volume_changed), p);
  g_object_set (p->playbin, "uri", uri, "video-sink", sink, NULL);
  bus = gst_element_get_bus (p->playbin);
  p->bus_watch = gst_bus_add_watch (bus, on_bus, p);
  gst_object_unref (bus);
  /* Paused once it is on screen: gtksink opens a window of its own for a
   * picture that is not in one yet. */
  g_signal_connect (p->box, "map", G_CALLBACK (on_map), p);
  g_signal_connect (p->box, "key-press-event", G_CALLBACK (on_key_press), p);
  return p->box;
}

/* ---- for the tests --------------------------------------------------------- */

gboolean
mc_media_player_is_playing (GtkWidget *w)
{
  Player *p = player_of (w);

  return p != NULL && p->playing;
}

gboolean
mc_media_player_is_ready (GtkWidget *w)
{
  Player *p = player_of (w);

  return p != NULL && p->ready;
}

gboolean
mc_media_player_has_video (GtkWidget *w)
{
  Player *p = player_of (w);

  return p != NULL && p->has_video;
}

gint64
mc_media_player_get_duration (GtkWidget *w)
{
  Player *p = player_of (w);

  return p != NULL ? p->duration : -1;
}

gint64
mc_media_player_get_position (GtkWidget *w)
{
  Player *p = player_of (w);

  return p != NULL ? position_of (p) : -1;
}

const gchar *
mc_media_player_get_title (GtkWidget *w)
{
  Player *p = player_of (w);

  return p != NULL ? p->title_text : NULL;
}

const gchar *
mc_media_player_get_error (GtkWidget *w)
{
  Player *p = player_of (w);

  return p != NULL ? p->error : NULL;
}

void
mc_media_player_set_volume (GtkWidget *w, gdouble volume)
{
  Player *p = player_of (w);

  if (p != NULL)
    {
      gtk_scale_button_set_value (GTK_SCALE_BUTTON (p->volume), volume);
      if (p->playbin != NULL)
        g_object_set (p->playbin, "volume", volume, NULL);
    }
}
