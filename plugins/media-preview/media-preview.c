/* media-preview - songs and videos in the preview pane (F9): a small player
 * (media-player.c), paused on the first frame until Play. Local files only,
 * and only where GStreamer and its GTK sink are installed; without them
 * videos keep the picture of the thumbnail-preview plugin. */
#include <mc-plugin.h>

#include "media-player.h"

static gboolean
media_applies (const McEntry *entry, const gchar *content_type,
               gpointer user_data)
{
  return (g_str_has_prefix (content_type, "audio/") ||
          g_str_has_prefix (content_type, "video/")) &&
         g_str_has_prefix (entry->uri, "file://") &&
         mc_media_player_available ();
}

static GtkWidget *
media_create (const McEntry *entry, const gchar *content_type, gint width,
              gint height, GError **error, gpointer user_data)
{
  GtkWidget *player = mc_media_player_new (entry->uri);

  gtk_widget_set_size_request (player, MIN (width, 480), -1);
  return player;
}

static const McPreviewer media_previewer = {
  .id = "media-preview.player",
  .applies = media_applies,
  .create = media_create,
};

MC_PLUGIN_DEFINE ("media-preview",
                  "Songs and videos in the preview, with a small player",
                  "1.0")
{
  host_api->register_previewer (&media_previewer);
  return TRUE;
}
