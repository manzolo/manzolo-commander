/* panel.h - one of the two panels: a path bar, the list of a folder and a
 * status line. */
#ifndef MANZOLO_COMMANDER_PANEL_H
#define MANZOLO_COMMANDER_PANEL_H

#include "dirsize.h"
#include "vfs.h"

typedef struct _McPanel McPanel;

/* What the panel leaves to the window. Any member may be NULL. */
typedef struct {
  /* Enter or a double click on a file (folders are entered by the panel). */
  void (*file_activated) (McPanel *panel, const McEntry *entry,
                          gpointer user_data);
  /* The list got the keyboard focus: this is now the active panel. */
  void (*focused) (McPanel *panel, gpointer user_data);
  /* Right click, or the Menu key. `event` may be NULL. */
  void (*context_menu) (McPanel *panel, const GdkEvent *event,
                        gpointer user_data);
  /* A key the panel does not use itself. Return TRUE if it was handled. */
  gboolean (*key_pressed) (McPanel *panel, GdkEventKey *event,
                           gpointer user_data);
  /* The cursor moved to another row (or the folder changed). */
  void (*cursor_moved) (McPanel *panel, gpointer user_data);
  /* Rows were marked or unmarked (Insert, Ctrl+A, a click...): what the
   * commands work on changed, though the cursor did not move. */
  void (*marks_changed) (McPanel *panel, gpointer user_data);
  gpointer user_data;
} McPanelCallbacks;

McPanel *mc_panel_new  (const McPanelCallbacks *callbacks);
void     mc_panel_free (McPanel *panel);

GtkWidget *mc_panel_get_widget (McPanel *panel);

/* Shows a folder. If it cannot be listed the panel stays where it was and
 * says why in its status line; a network location that needs it is mounted
 * first, asking for a password if it takes one. */
void         mc_panel_set_location (McPanel *panel, const gchar *uri);
const gchar *mc_panel_get_location (McPanel *panel);

/* Lists the folder again, keeping the cursor on the same name. */
void mc_panel_reload (McPanel *panel);

/* Reads the folder again and, only if something in it changed, shows it
 * anew, keeping the cursor, the marks and the scroll where they were.
 * For a refresh nobody asked for: FALSE if nothing changed or the folder
 * could not be read (it is then left as it was). */
gboolean mc_panel_refresh (McPanel *panel);

/* Counts in the background what the marked folders hold or, with none
 * marked, the folder under the cursor; links to folders are left out.
 * The Size column says "…" meanwhile, then the size; the total of the
 * marked rows includes it. How many folders it started counting. */
guint mc_panel_measure_folders (McPanel *panel);

/* What mc_panel_measure_folders() found for the folder of this name in
 * the folder shown; FALSE if not measured (yet). */
gboolean mc_panel_get_folder_size (McPanel *panel, const gchar *name,
                                   McDirSize *size);
void mc_panel_go_up  (McPanel *panel);

/* The folders the panel has been in, as a browser does: Back returns to
 * the folder before, with the cursor on the row it was on, and Forward
 * undoes Back. Going somewhere new forgets the way forward. FALSE if there
 * is nowhere to go, or the folder cannot be listed any more (the panel
 * says why, and that step is dropped). */
gboolean mc_panel_go_back        (McPanel *panel);
gboolean mc_panel_go_forward     (McPanel *panel);
gboolean mc_panel_can_go_back    (McPanel *panel);
gboolean mc_panel_can_go_forward (McPanel *panel);

void mc_panel_set_show_hidden (McPanel *panel, gboolean show);

/* The entries to act on: the selected rows or, with none selected, the
 * row under the cursor; never "..". A GPtrArray of McEntry* that the
 * caller frees with g_ptr_array_unref(). */
GPtrArray *mc_panel_get_selection (McPanel *panel);

/* How many rows the panel shows, ".." excluded. */
guint mc_panel_get_n_entries (McPanel *panel);

/* Puts the cursor on the row of this name, if there is one. */
void mc_panel_select_name (McPanel *panel, const gchar *name);

void mc_panel_select_all (McPanel *panel);

void mc_panel_grab_focus (McPanel *panel);
void mc_panel_focus_path (McPanel *panel);

/* The active panel is drawn stronger. */
void mc_panel_set_active (McPanel *panel, gboolean active);

/* The entry under the cursor; NULL on ".." or in an empty folder. Owned by
 * the panel, valid until it reloads. */
const McEntry *mc_panel_get_cursor_entry (McPanel *panel);

#endif
