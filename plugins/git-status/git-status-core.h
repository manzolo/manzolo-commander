/* git-status-core.h - what git says of a folder. No GTK in use here. */
#ifndef GIT_STATUS_CORE_H
#define GIT_STATUS_CORE_H

#include <mc-plugin.h>

/* The folder of the repository `path` is in (the one that holds ".git"),
 * looking upwards; NULL if it is in none. */
gchar *git_find_root (const gchar *path);

/* Reads the output of "git status --porcelain=v2 --branch -z". `prefix` is
 * the folder shown, under the root: "" or "src/deep/". Only what is in it
 * gets a sign; a subfolder the most serious among those inside it. */
McDecoration *git_parse_status (const gchar *output, gsize length,
                                const gchar *prefix);

/* Runs git for a folder of the disk; NULL when it is in no repository, or
 * git is not there or gives up. Blocks: for a thread. */
McDecoration *git_read_status (const gchar *path, GCancellable *cancellable);

void git_decoration_free (McDecoration *decoration);

#endif
