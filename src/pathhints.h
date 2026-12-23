/* pathhints.h - what helps in reaching a folder without typing it whole: the
 * folders seen lately, kept between sessions, and those a half-typed path
 * may mean. */
#ifndef MANZOLO_COMMANDER_PATHHINTS_H
#define MANZOLO_COMMANDER_PATHHINTS_H

#include <glib.h>

#define MC_RECENT_MAX 40

/* The folders seen, the latest first, each once. A location with a password
 * in it, and the wastebasket, are never kept. */
void             mc_recent_add   (const gchar *uri);
const GPtrArray *mc_recent_list  (void);              /* gchar*, URIs */
void             mc_recent_clear (void);              /* the file too */

/* They are written a moment after a change; this writes them now. */
void mc_recent_flush (void);

/* Forgets what is in memory: the next use reads the file (the tests). */
void mc_recent_reload (void);

/* ~/.config/manzolo-commander/recent-folders, readable by its owner only;
 * free with g_free(). */
gchar *mc_recent_path (void);

/* "/home/me/Do" is the folder "/home/me/" and the beginning "Do"; "~/" is
 * home. FALSE if the text is not a path on this computer. Free both. */
gboolean mc_hint_split (const gchar *text, gchar **folder, gchar **beginning);

/* The names of the folders in `folder`, sorted; empty if unreadable. */
GPtrArray *mc_hint_folders (const gchar *folder);

/* Those of `names` that start so, whatever the case; the hidden ones only if
 * asked for, or if the beginning has the dot. The names stay of `names`. */
GPtrArray *mc_hint_match (const GPtrArray *names, const gchar *beginning,
                          gboolean hidden);

/* The longest beginning all of `names` share; NULL with none. */
gchar *mc_hint_common (const GPtrArray *names);

/* Whether `text` holds `part`, whatever the case. */
gboolean mc_hint_contains (const gchar *text, const gchar *part);

#endif
