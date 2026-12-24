/* pathbar.h - the strip with the path of a panel. Every folder of the path is
 * a button; a click beside them, or Ctrl+L, turns the strip into a field to
 * type in, with hints; at the end a button opens the dialog to choose a
 * folder, and an arrow lists the folders seen lately and the bookmarks. */
#ifndef MANZOLO_COMMANDER_PATHBAR_H
#define MANZOLO_COMMANDER_PATHBAR_H

#include <gtk/gtk.h>

typedef struct _McPathBar McPathBar;

typedef struct {
  /* A folder was chosen; the cursor goes on `select_uri`, if not NULL. */
  void (*go) (const gchar *uri, const gchar *select_uri, gpointer user_data);
  /* The strip was clicked, or got the keyboard. */
  void (*focused) (gpointer user_data);
  /* Done with typing or choosing: the keyboard goes back to the list. */
  void (*leave) (gpointer user_data);
  /* McBookmark*, or NULL; stays of who answers. */
  const GPtrArray *(*bookmarks) (gpointer user_data);
  /* The button to leave a server, there only on one; NULL in a question. */
  void (*disconnect) (gpointer user_data);
  gpointer user_data;
} McPathBarCallbacks;

McPathBar *mc_path_bar_new  (const McPathBarCallbacks *callbacks);
/* The same, always a field to type in, as in a question: the folders chosen
 * from its lists are told with go(), and Enter is left to who listens to the
 * "activate" of its entry. */
McPathBar *mc_path_bar_new_field (const McPathBarCallbacks *callbacks);
GtkWidget *mc_path_bar_get_entry (McPathBar *bar);
/* The text of a field, for this folder. */
void       mc_path_bar_set_text  (McPathBar *bar, const gchar *uri);
void       mc_path_bar_free (McPathBar *bar);

GtkWidget *mc_path_bar_get_widget (McPathBar *bar);

/* The folder to show; what was being typed is dropped. */
void mc_path_bar_set_location (McPathBar *bar, const gchar *uri);

/* Whether hidden folders are among the hints. */
void mc_path_bar_set_show_hidden (McPathBar *bar, gboolean show);

/* The field to type in, with the path selected. */
void mc_path_bar_edit (McPathBar *bar);

/* The system's dialog to choose a folder, starting from the one shown. */
void mc_path_bar_browse (McPathBar *bar);

/* The list of the arrow. */
void mc_path_bar_show_recent (McPathBar *bar);

#endif
