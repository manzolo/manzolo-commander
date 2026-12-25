/* viewer.h - F3: a file looked at, as text or as bytes. */
#ifndef MANZOLO_COMMANDER_TUI_VIEWER_H
#define MANZOLO_COMMANDER_TUI_VIEWER_H

#include "vfs.h"

/* At most this much of a file is read. */
#define TUI_VIEW_LIMIT (4 * 1024 * 1024)

/* What was read of a file, ready to be shown. No curses in these. */
typedef struct {
  guint8    *bytes;
  gsize      length;
  gboolean   cut;           /* the file is longer than what was read */
  gboolean   binary;        /* shown as bytes from the start */
  GPtrArray *lines;         /* gchar*, UTF-8, tabs opened, no line ends */
} TuiDocument;

/* Reads the file through its provider. NULL with `error`. */
TuiDocument *tui_document_load (const McEntry *entry, GError **error);
/* At most `limit` bytes of it; from any thread. */
TuiDocument *tui_document_read (const McEntry *entry, gsize limit,
                                GCancellable *cancellable, GError **error);
/* The same, from bytes that are taken. */
TuiDocument *tui_document_new  (guint8 *bytes, gsize length, gboolean cut);
void         tui_document_free (TuiDocument *document);

/* One row of 16 bytes as "00000010  41 42 ...  |AB...|", to be freed. */
gchar *tui_document_hex_row (const TuiDocument *document, gsize offset);

/* The first line from `from` on that holds `text`, whatever the case; -1. */
gint tui_document_find (const TuiDocument *document, const gchar *text,
                        gint from);

/* Shows the file until the user leaves. */
void tui_view (const McEntry *entry);

#endif
