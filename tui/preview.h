/* preview.h - what the file under the cursor holds, read in another thread
 * while one goes on moving: text, the names in a folder, or the facts of a
 * file that is no text. No curses here: main.c draws it. */
#ifndef MANZOLO_COMMANDER_TUI_PREVIEW_H
#define MANZOLO_COMMANDER_TUI_PREVIEW_H

#include "vfs.h"

/* At most this much of a file is read, and this many names of a folder. */
#define TUI_PREVIEW_LIMIT (256 * 1024)
#define TUI_PREVIEW_NAMES 2000

typedef enum {
  TUI_PREVIEW_NOTHING,        /* ".." or an empty list */
  TUI_PREVIEW_LOADING,
  TUI_PREVIEW_TEXT,
  TUI_PREVIEW_FOLDER,
  TUI_PREVIEW_FACTS,          /* bytes: no text to show */
  TUI_PREVIEW_SPECIAL,        /* a device, a pipe: never opened */
  TUI_PREVIEW_REMOTE,         /* on a server: not read unasked */
  TUI_PREVIEW_ERROR
} TuiPreviewKind;

typedef struct _TuiPreviewJob TuiPreviewJob;

typedef struct {
  TuiPreviewKind kind;
  McEntry       *entry;       /* what it is of; NULL for nothing */
  GPtrArray     *lines;       /* gchar*: the text, or the names; or NULL */
  gboolean       cut;         /* there is more than what was read */
  gchar         *error;
  gint           top;         /* the first line shown */
  gboolean       show_hidden;
  gint64         since;       /* when it was aimed here */
  TuiPreviewJob *job;         /* being read, or NULL */
} TuiPreview;

TuiPreview *tui_preview_new  (void);
void        tui_preview_free (TuiPreview *preview);

/* What to show: nothing changes if it is already this one, as it was. What
 * was being read is let go. */
void     tui_preview_aim  (TuiPreview *preview, const McEntry *entry,
                           gboolean show_hidden);
/* Starts reading once the cursor has rested a moment, and takes what was
 * read. TRUE while there is something to wait for: ask again soon. */
gboolean tui_preview_tick (TuiPreview *preview);
/* Moves in it, kept inside `rows` rows. */
void     tui_preview_move (TuiPreview *preview, gint lines, gint rows);

#endif
