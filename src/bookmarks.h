/* bookmarks.h - the user's shortcuts to folders: a name, a location and an
 * icon each, in the order they are shown, kept in bookmarks.ini. */
#ifndef MANZOLO_COMMANDER_BOOKMARKS_H
#define MANZOLO_COMMANDER_BOOKMARKS_H

#include <glib.h>

typedef struct {
  gchar *name;
  gchar *uri;
  gchar *icon;      /* an icon name of the theme */
} McBookmark;

McBookmark *mc_bookmark_new  (const gchar *name, const gchar *uri,
                              const gchar *icon);
void        mc_bookmark_free (McBookmark *bookmark);

/* A GPtrArray of McBookmark*, which frees them. */
GPtrArray *mc_bookmarks_new (void);

/* The first set: home, then the desktop's own folders that exist
 * (Desktop, Downloads, Documents, Pictures, Music, Videos). */
GPtrArray *mc_bookmarks_defaults (void);

/* NULL if the file is not there (then the defaults are used); a damaged
 * entry is skipped, not fatal. */
GPtrArray *mc_bookmarks_load (const gchar *path);
gboolean   mc_bookmarks_save (GPtrArray *bookmarks, const gchar *path,
                              GError **error);

/* Moves the bookmark at `from` to `to`, the others shifting. */
void mc_bookmarks_move (GPtrArray *bookmarks, guint from, guint to);

/* The icons offered when making a bookmark, NULL-terminated. */
const gchar *const *mc_bookmarks_icon_choices (void);

/* ~/.config/manzolo-commander/bookmarks.ini; free with g_free(). */
gchar *mc_bookmarks_default_path (void);

#endif
