/* media-player.h - a small player for the preview pane: the picture of a
 * video (or the cover of a song), play and pause, a bar to move through it,
 * the time and the volume. GStreamer's playbin, drawn by gtksink.
 *
 * It opens paused on the first frame: moving the cursor over files plays
 * nothing by itself. Destroying the widget stops everything. */
#ifndef MANZOLO_COMMANDER_MEDIA_PLAYER_H
#define MANZOLO_COMMANDER_MEDIA_PLAYER_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* TRUE if GStreamer and its GTK sink are there to play anything at all. */
gboolean   mc_media_player_available (void);

/* The player for the file at `uri`. Never NULL: a file that cannot be
 * played says why in the player itself, once GStreamer has tried. */
GtkWidget *mc_media_player_new (const gchar *uri);

/* For the tests, and for whoever drives it without the mouse. */
void        mc_media_player_play       (GtkWidget *player);
void        mc_media_player_pause      (GtkWidget *player);
gboolean    mc_media_player_is_playing (GtkWidget *player);
gboolean    mc_media_player_is_ready   (GtkWidget *player);  /* prerolled */
gboolean    mc_media_player_has_video  (GtkWidget *player);
gint64      mc_media_player_get_duration (GtkWidget *player);  /* ns, -1 */
gint64      mc_media_player_get_position (GtkWidget *player);  /* ns, -1 */
const gchar *mc_media_player_get_title (GtkWidget *player);    /* or NULL */
const gchar *mc_media_player_get_error (GtkWidget *player);    /* or NULL */
gchar      *mc_media_player_format_time (gint64 nanoseconds);  /* "1:05" */
void        mc_media_player_set_volume (GtkWidget *player, gdouble volume); /* 0–1 */

G_END_DECLS

#endif
