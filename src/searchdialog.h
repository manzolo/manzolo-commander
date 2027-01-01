/* searchdialog.h - the window that finds files (Alt+F7). */
#ifndef MANZOLO_COMMANDER_SEARCHDIALOG_H
#define MANZOLO_COMMANDER_SEARCHDIALOG_H

#include "mc-plugin.h"

typedef struct _McSearchDialog McSearchDialog;

typedef struct {
  /* The panel goes where the file is, with the cursor on it. */
  void (*go)   (const gchar *uri, gpointer data);
  /* As Enter would do in a panel. */
  void (*open) (const McEntry *entry, gpointer data);
} McSearchActions;

McSearchDialog *mc_search_dialog_new  (GtkWindow *parent,
                                       const McSearchActions *actions,
                                       gpointer data);
void            mc_search_dialog_free (McSearchDialog *dialog);

/* Shows it, to look under `folder_uri`. Closing it only hides it: from a
 * folder inside the one searched before, what it found is still there. */
void mc_search_dialog_show (McSearchDialog *dialog, const gchar *folder_uri,
                            gboolean hidden);

/* For the tests. */
GtkWidget *mc_search_dialog_get_window (McSearchDialog *dialog);
void       mc_search_dialog_start      (McSearchDialog *dialog,
                                        const gchar *names, const gchar *text);
gboolean   mc_search_dialog_is_running (McSearchDialog *dialog);
guint      mc_search_dialog_n_found    (McSearchDialog *dialog);
void       mc_search_dialog_choose     (McSearchDialog *dialog, guint row);

#endif
