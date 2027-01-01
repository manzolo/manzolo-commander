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
  /* Files were dropped on the panel (from the other one, or from another
   * program): `uris` to copy, or with `move` to move, into `dest_uri`, the
   * panel's folder or the folder they were dropped on. */
  void (*dropped) (McPanel *panel, const gchar *const *uris,
                   const gchar *dest_uri, gboolean move, gpointer user_data);
  /* Something worth keeping in the activity log: a folder opened in the
   * background (mc_panel_open_in_background) that could not be. */
  void (*note) (McPanel *panel, const gchar *message, gpointer user_data);
  /* The bookmarks to list with the recent folders: McBookmark*. */
  const GPtrArray *(*bookmarks) (McPanel *panel, gpointer user_data);
  /* The place asks for a password: TRUE if it was given, and `uri` can be
   * listed now. The panel may be gone when it returns. */
  gboolean (*unlock) (McPanel *panel, const gchar *uri, gpointer user_data);
  /* The button to leave the server the panel is on. */
  void (*disconnect) (McPanel *panel, gpointer user_data);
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

/* The same, the folder read in a worker thread: the window does not wait
 * for a slow disk or a network place. What is shown changes when it is
 * read, if the panel is still there. */
void mc_panel_refresh_in_background (McPanel *panel);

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

/* The rows as large icons, the pictures as themselves, in place of the
 * list: the same cursor, marks and keys. */
void     mc_panel_set_icons (McPanel *panel, gboolean icons);
gboolean mc_panel_get_icons (McPanel *panel);
/* How large the icons of the grid are: 48, 64, 96 or 128 pixels; a picture
 * gets half as much again. Anything else is taken to the nearest. */
void     mc_panel_set_icon_size (McPanel *panel, gint size);
gint     mc_panel_get_icon_size (McPanel *panel);
/* How many pictures of the folder have been drawn small so far. */
guint    mc_panel_get_n_thumbnails (McPanel *panel);

/* Opens `uri` from a worker thread, the panel staying where it is and
 * saying "Connecting…" meanwhile: for a place that may not answer. If the
 * panel goes elsewhere first, the answer is ignored. */
void mc_panel_open_in_background (McPanel *panel, const gchar *uri);

/* TRUE when reading `uri` may wait on the network (another protocol, or a
 * network or FUSE file system); decided without touching it. */
gboolean mc_panel_location_may_wait (const gchar *uri);

/* Which columns besides the name are shown. */
void mc_panel_set_columns (McPanel *panel, gboolean ext, gboolean size,
                           gboolean date, gboolean mode);
gboolean mc_panel_column_shown (McPanel *panel, const gchar *title);

/* How the Modified column is written: the id of one of mc_date_styles
 * (dates.h). The rows shown are written again. */
void mc_panel_set_dates (McPanel *panel, const gchar *style);

/* Makes the column of this title as wide as the widest thing in it: what
 * a double click on the right edge of its title does. */
void mc_panel_fit_column (McPanel *panel, const gchar *title);

/* View > Columns, also on a right click on the headers: toggles of the
 * application's actions column-ext, column-size, column-modified, column-permissions. */
GMenuModel *mc_panel_columns_menu (void);

/* The menu a right click on the headers brings up, not shown yet; it
 * destroys itself once a choice is made, or none. */
GtkWidget *mc_panel_columns_popup (McPanel *panel);

/* The entries to act on: the selected rows or, with none selected, the
 * row under the cursor; never "..". A GPtrArray of McEntry* that the
 * caller frees with g_ptr_array_unref(). */
GPtrArray *mc_panel_get_selection (McPanel *panel);

/* Everything in the folder shown, hidden files too: McEntry*, the panel's
 * own, until it reloads. */
const GPtrArray *mc_panel_get_entries (McPanel *panel);

/* How many rows the panel shows, ".." excluded. */
guint mc_panel_get_n_entries (McPanel *panel);

/* Puts the cursor on the row of this name, if there is one. */
void mc_panel_select_name (McPanel *panel, const gchar *name);

/* The cursor on the next file, or the one before; folders are skipped. FALSE
 * if there is none. */
gboolean mc_panel_step_file (McPanel *panel, gboolean forward);

void mc_panel_select_all (McPanel *panel);

/* What Shift+click on the row of this name does: marks every row from the
 * cursor to it, both included, and takes the cursor there. */
void mc_panel_mark_through (McPanel *panel, const gchar *name);

/* Drag and drop, without the mouse (the tests; the handlers use them too).
 * What a drag from the panel carries: the locations of the selection, as a
 * NULL-terminated list to free with g_strfreev(). And a drop: on the row
 * called `on_name` if it is a folder, otherwise on the panel's folder. */
gchar **mc_panel_get_drag_uris (McPanel *panel);
void    mc_panel_drop_uris     (McPanel *panel, const gchar *const *uris,
                                const gchar *on_name, gboolean move);

/* Tabs: each is a folder with its own way back; one is in front. The strip
 * over the panel is there only when they are more than one. */
guint mc_panel_get_n_tabs (McPanel *panel);
guint mc_panel_get_tab    (McPanel *panel);
/* Another one after this, on `uri` or, with NULL, on the same folder, and
 * then in front. In the background it is only added. */
void  mc_panel_add_tab    (McPanel *panel, const gchar *uri,
                           gboolean background);
/* Brings one in front. A folder that cannot be opened leaves the panel on
 * the tab it was, saying why. */
void  mc_panel_select_tab (McPanel *panel, guint n);
/* The last one stays. */
void  mc_panel_close_tab  (McPanel *panel, guint n);
/* The folders of all of them (g_strfreev), and those of last time: they are
 * not opened, the one in front is what the panel opens next. */
gchar **mc_panel_get_tabs (McPanel *panel);
void    mc_panel_set_tabs (McPanel *panel, const gchar *const *uris,
                           guint current);

/* Ctrl+F: a field under the list; only the rows whose name matches what is
 * typed there are shown (as in namematch.h), marks included. Going to
 * another folder ends it. mc_panel_set_filter() does the same without the
 * keyboard; NULL ends it. */
void         mc_panel_edit_filter (McPanel *panel);
void         mc_panel_set_filter  (McPanel *panel, const gchar *text);
const gchar *mc_panel_get_filter  (McPanel *panel);

void mc_panel_grab_focus (McPanel *panel);
/* The path as a field to type in; the list of recent folders. */
void mc_panel_focus_path  (McPanel *panel);
void mc_panel_show_recent (McPanel *panel);
void mc_panel_browse      (McPanel *panel);

/* The active panel is drawn stronger. */
void mc_panel_set_active (McPanel *panel, gboolean active);

/* The entry under the cursor; NULL on ".." or in an empty folder. Owned by
 * the panel, valid until it reloads. */
const McEntry *mc_panel_get_cursor_entry (McPanel *panel);
/* Where the row at the cursor is, in the widget returned (the list, or the
 * icons); brought in sight if it was not. */
GtkWidget *mc_panel_get_cursor_place (McPanel *panel, GdkRectangle *place);

#endif
