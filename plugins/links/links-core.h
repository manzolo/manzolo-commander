/* links-core.h - symbolic links to some files, in another folder. */
#ifndef LINKS_CORE_H
#define LINKS_CORE_H

#include <gio/gio.h>

/* A name for a link that is free in `folder`: `name` itself, or
 * "Link to NAME", "Link to NAME (2)"... */
gchar *links_suggest_name (const gchar *folder, const gchar *name);

/* What a link in `folder` holds to lead to `name` in `dir`: the whole path
 * or, with `relative`, the way from one folder to the other ("../b/name"),
 * which stays good if both are moved together. */
gchar *links_target (const gchar *dir, const gchar *name, const gchar *folder,
                     gboolean relative, GError **error);

/* Makes in `folder` a link to each of the `names` of `dir`, called like it
 * or, when there is one only, `new_name` if not NULL. Nothing is replaced:
 * all the links are made, or none. */
gboolean links_make (const gchar *dir, const gchar *const *names,
                     const gchar *folder, const gchar *new_name,
                     gboolean relative, GError **error);

#endif
