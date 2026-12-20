/* thumbnailers.h - the freedesktop thumbnailers: which program draws a
 * picture of which content types, how to call it, and where pictures are
 * kept. No display needed: tested in tests/test-thumbnailers.c. */
#ifndef MANZOLO_COMMANDER_THUMBNAILERS_H
#define MANZOLO_COMMANDER_THUMBNAILERS_H

#include <gio/gio.h>

typedef struct {
  gchar  *name;         /* the file's name, e.g. "totem.thumbnailer" */
  gchar  *exec;         /* the command line, with %u %i %o %s */
  gchar **mime_types;
} Thumbnailer;

/* The thumbnailers in `<dir>/thumbnailers` of each of `data_dirs`, in
 * order: a file name met again later is skipped, so the first directory
 * wins. Those whose TryExec program is not installed are left out.
 * Free with g_ptr_array_unref(). */
GPtrArray *thumbnailers_load (const gchar *const *data_dirs);

/* The same, from the user's data directory and then the system's. */
GPtrArray *thumbnailers_load_default (void);

/* The thumbnailer for `content_type`: one that names it exactly, else one
 * that names a type it is a kind of. NULL if none. */
const Thumbnailer *thumbnailers_find (GPtrArray *thumbnailers,
                                      const gchar *content_type);

/* The command to run: %u the URI, %i the local path, %o `output`, %s
 * `size`, %% a "%". NULL if the line cannot be parsed. g_strfreev(). */
gchar **thumbnailer_argv (const Thumbnailer *thumbnailer, const gchar *uri,
                          const gchar *output, gint size);

/* A picture the desktop already made of `uri` (large, x-large or
 * normal), if it still matches `mtime`; NULL otherwise. g_free(). */
gchar *thumbnail_desktop_cached (const gchar *uri, gint64 mtime);

/* Where this program keeps its own picture of `uri` as it is now: a
 * changed file gets another name. g_free(). */
gchar *thumbnail_own_path (const gchar *uri, gint64 mtime, guint64 size);

#endif
