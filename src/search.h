/* search.h - finding files under a folder, by name and by what is written in
 * them. No GTK here: it runs in a worker thread. */
#ifndef MANZOLO_COMMANDER_SEARCH_H
#define MANZOLO_COMMANDER_SEARCH_H

#include "vfs.h"

/* What a file is, from its content type: what one chooses a search by. */
typedef enum {
  MC_KIND_ANY,
  MC_KIND_FOLDER,
  MC_KIND_DOCUMENT,             /* texts, PDF, sheets, slides, books */
  MC_KIND_IMAGE,
  MC_KIND_AUDIO,
  MC_KIND_VIDEO,
  MC_KIND_ARCHIVE
} McKind;

typedef struct {
  const gchar *names;           /* as in namematch.h; empty: every name */
  const gchar *text;            /* written in the file; NULL or empty: any */
  gboolean     match_case;      /* of the text, not of the names */
  gboolean     hidden;          /* hidden files and folders too */
  McKind       kind;
  gint64       since;           /* changed from then on; 0: whenever */
  guint64      min_size;        /* bytes; with one of the two, only files */
  guint64      max_size;        /* 0: no limit */
} McSearchOptions;

typedef struct {
  guint folders;                /* looked into */
  guint unreadable;             /* folders and files that could not be read */
} McSearchCount;

gboolean mc_entry_is_kind (const McEntry *entry, McKind kind);

/* The line the text was found in, for the thread that is in `found`: made
 * short around the text, valid UTF-8, NULL if no text was sought. Free with
 * g_free(). */
gchar *mc_search_get_line (void);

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
