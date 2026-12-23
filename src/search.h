/* search.h - finding files under a folder, by name and by what is written in
 * them. No GTK here: it runs in a worker thread. */
#ifndef MANZOLO_COMMANDER_SEARCH_H
#define MANZOLO_COMMANDER_SEARCH_H

#include "vfs.h"

typedef struct {
  const gchar *names;           /* as in namematch.h; empty: every name */
  const gchar *text;            /* written in the file; NULL or empty: any */
  gboolean     match_case;      /* of the text, not of the names */
  gboolean     hidden;          /* hidden files and folders too */
} McSearchOptions;

typedef struct {
  guint folders;                /* looked into */
  guint unreadable;             /* folders and files that could not be read */
} McSearchCount;

/* Looks under `folder_uri`, calling `found` for each file or folder (the
 * entry is the caller's to copy) and `entering` for each folder looked into;
 * both in this thread, and `entering` may be NULL. `found` returns FALSE to
 * stop there. Links to folders are not followed. With a text only files
 * are found. FALSE with an error if the folder itself cannot be read, or if
 * cancelled. */
gboolean mc_search (const gchar *folder_uri, const McSearchOptions *options,
                    gboolean (*found) (const McEntry *entry, gpointer data),
                    void (*entering) (const gchar *folder_uri, gpointer data),
                    gpointer data, McSearchCount *count,
                    GCancellable *cancellable, GError **error);

#endif
