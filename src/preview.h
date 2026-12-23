/* preview.h - the preview pane: the file under the cursor, shown by the
 * first previewer that applies, or a card with its icon and details. */
#ifndef MANZOLO_COMMANDER_PREVIEW_H
#define MANZOLO_COMMANDER_PREVIEW_H

#include "mc-plugin.h"

typedef struct _McPreview McPreview;

McPreview *mc_preview_new  (void);
void       mc_preview_free (McPreview *preview);
GtkWidget *mc_preview_get_widget (McPreview *preview);

/* Keeps keyboard focus in the panels, including when a plugin supplies
 * focusable content. Set before showing entries in the preview box. */
void mc_preview_set_passive (McPreview *preview);

/* Shows `entry` (NULL: nothing) a moment later, so that moving the cursor
 * quickly over many files does not load each of them. */
void mc_preview_show     (McPreview *preview, const McEntry *entry);
/* The same, at once: for the tests. */
void mc_preview_show_now (McPreview *preview, const McEntry *entry);

/* A key pressed while the preview has the whole screen: what shows the file
 * gets it first (pages, a player), then it zooms a picture or scrolls. TRUE
 * if it did something. A double click on the preview asks for that, with the
 * action "full-preview" of the window. */
gboolean mc_preview_key (McPreview *preview, GdkEventKey *event);

/* The previewer that would show `entry`, NULL for the card. */
const McPreviewer *mc_preview_choose (const McEntry *entry);

/* Adds the program's own previewers (images, text), after those of the
 * plugins. */
void mc_preview_register_builtin (void);

/* The bytes the text previewer reads, at most. */
#define MC_PREVIEW_TEXT_BYTES (64 * 1024)
/* The largest image the image previewer opens. */
#define MC_PREVIEW_IMAGE_BYTES (64 * 1024 * 1024)

/* The largest file taken out of an archive to be shown. */
#define MC_PREVIEW_COPY_BYTES (32 * 1024 * 1024)

/* How much of a file of unknown kind is read to tell whether it is text. */
#define MC_PREVIEW_SNIFF_BYTES 4096

/* Whether these first bytes of a file look like text: no zero byte, and
 * hardly any control character but tabs, line breaks, form feeds and
 * escapes. UTF-8 is not required: an old Latin-1 file is text too. */
gboolean mc_preview_looks_like_text (const guchar *data, gsize length);

#endif
