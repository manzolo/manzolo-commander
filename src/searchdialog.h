/* searchdialog.h - the window that finds files (Alt+F7). */
#ifndef MANZOLO_COMMANDER_SEARCHDIALOG_H
#define MANZOLO_COMMANDER_SEARCHDIALOG_H

#include <gtk/gtk.h>

typedef struct _McSearchDialog McSearchDialog;

/* `go` is called with the location of the result chosen. */
McSearchDialog *mc_search_dialog_new  (GtkWindow *parent,
                                       void (*go) (const gchar *uri,
                                                   gpointer data),
                                       gpointer data);
void            mc_search_dialog_free (McSearchDialog *dialog);

/* Shows it, to look under `folder_uri`. What it found before is still
 * there: closing it only hides it. */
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
