/* mc-plugin.h - the interface between Manzolo Commander and its plugins.
 *
 * A plugin is a shared library that exports two symbols:
 *
 *   const McPluginInfo mc_plugin_info;                  who it is
 *   gboolean mc_plugin_init (const McHostApi *host);    what it adds
 *
 * MC_PLUGIN_DEFINE() declares both: the block that follows it is the body of
 * mc_plugin_init(), which receives the program's functions as `host_api`,
 * registers what the plugin brings, and returns TRUE:
 *
 *   - a McVfs: a kind of location the panels can browse (a network
 *     protocol, the inside of an archive...);
 *   - a McVfsBatch: for such a location, many changes written at once;
 *   - a McAction: an entry of the context menu, for the selected files, or
 *     of the Go and Tools menus.
 *
 * Everything a plugin registers must stay valid until the program ends:
 * use static data. See plugins/example/ for a complete plugin.
 */
#ifndef MC_PLUGIN_H
#define MC_PLUGIN_H

#include <gio/gio.h>
/* The part of the program that has no window (the engine, and the terminal
 * one) is built with MC_NO_GTK: it only passes these two around. */
#ifdef MC_NO_GTK
typedef struct _GtkWindow GtkWindow;
typedef struct _GtkWidget GtkWidget;
#else
#include <gtk/gtk.h>
#endif

G_BEGIN_DECLS

/* Changes whenever a struct below changes. A plugin built for another
 * version is refused unless its structs are still compatible. */
#define MC_PLUGIN_API_VERSION 9

/* A plugin that works in the background for a window counts its jobs here,
 * in the data of the GtkWindow (GUINT_TO_POINTER): meanwhile the window is
 * not made again, as for another language. */
#define MC_WINDOW_JOBS_KEY "mc-plugin-jobs"

/* ---- entries ------------------------------------------------------------ */

/* One row of a panel. Allocate it with g_new0() and its strings with
 * g_strdup(): the program frees them. */
typedef struct {
  gchar   *name;        /* as stored, without the folder */
  gchar   *uri;         /* the full location */
  gboolean is_dir;      /* can be entered; TRUE also for a link to a folder */
  gboolean is_symlink;
  gboolean is_hidden;
  guint64  size;        /* bytes */
  gint64   mtime;       /* seconds since 1970, 0 if unknown */
  guint32  mode;        /* Unix permission bits, 0 if unknown */
  gchar   *content_type; /* e.g. "image/png", or NULL: then the program
                          * guesses it from the name */
} McEntry;

/* ---- virtual file systems ----------------------------------------------- */

/* A provider of locations, named by URI. The built-in one serves everything
 * GIO knows: local files and, where GVfs is installed, sftp://, ftp://,
 * smb://, dav://. Providers registered by plugins are asked first.
 *
 * Every function may be called from a worker thread, and must report
 * failures through `error`. The members after open_read may be NULL: a
 * provider without open_write is read-only. */
typedef struct {
  const gchar *id;
  const gchar *description;

  /* TRUE if this provider serves the location. */
  gboolean (*handles) (const gchar *uri);

  /* The contents of a folder: a GPtrArray of McEntry*, whose free function
   * is set (g_ptr_array_new_with_free_func). NULL on error. */
  GPtrArray *(*list) (const gchar *uri, GCancellable *cancellable,
                      GError **error);

  /* One location, or NULL if it does not exist. */
  McEntry *(*stat) (const gchar *uri, GCancellable *cancellable,
                    GError **error);

  /* Moving around: the folder above (NULL at the top) and an item inside.
   * Strings to be freed with g_free(). */
  gchar *(*get_parent) (const gchar *uri);
  gchar *(*get_child)  (const gchar *uri, const gchar *name);

  /* What to show in the path bar for this location. */
  gchar *(*display_name) (const gchar *uri);

  GInputStream *(*open_read) (const gchar *uri, GCancellable *cancellable,
                              GError **error);

  /* Creates the file, or replaces it when `overwrite` is set. Without
   * `overwrite`, a file that is already there is an error
   * (G_IO_ERROR_EXISTS), never replaced: the program relies on it. */
  GOutputStream *(*open_write) (const gchar *uri, gboolean overwrite,
                                GCancellable *cancellable, GError **error);

  gboolean (*make_directory) (const gchar *uri, GCancellable *cancellable,
                              GError **error);

  /* Removes a file or an empty folder. */
  gboolean (*remove) (const gchar *uri, GCancellable *cancellable,
                      GError **error);

  gboolean (*rename) (const gchar *uri, const gchar *new_name,
                      GCancellable *cancellable, GError **error);

  /* Optional short cuts between two locations of this same provider. Without
   * them the program copies through open_read and open_write. move may fail
   * with G_IO_ERROR_NOT_SUPPORTED, G_IO_ERROR_WOULD_RECURSE or
   * G_IO_ERROR_WOULD_MERGE to ask for the long way. */
  gboolean (*copy_file) (const gchar *src, const gchar *dst,
                         gboolean overwrite, GCancellable *cancellable,
                         GError **error);
  gboolean (*move) (const gchar *src, const gchar *dst, gboolean overwrite,
                    GCancellable *cancellable, GError **error);

  /* Optional: a file that can be opened like a folder (an archive). Returns
   * the location to browse, or NULL if the file is not one of them. */
  gchar *(*enter) (const McEntry *entry);
} McVfs;

/* ---- many changes at once (API 5) ---------------------------------------- */

/* For a provider where every change costs much, such as an archive, which is
 * written again whole. Between begin() and end() the changes are only kept
 * aside, for the calling thread, which sees them as if they were made;
 * end() makes them all, or none.
 *
 * The program calls it around each copy, move or delete. A file moved into
 * such a location is removed from where it was only after end() has said
 * that all went well. */
typedef struct {
  void (*begin) (void);
  /* Is there anything for end() to write? */
  gboolean (*changed) (void);
  /* The date and the rights (0: not known) of a file just written there. */
  void (*set_details) (const gchar *uri, gint64 mtime, guint32 mode);
  /* FALSE, with `error`, if nothing was changed though it was to be. */
  gboolean (*end) (gboolean commit, GCancellable *cancellable,
                   GError **error);
} McVfsBatch;

/* ---- places closed by a password (API 6) --------------------------------- */

typedef enum {
  MC_LOCK_NONE,
  MC_LOCK_CONTENTS,             /* what is there can be seen, not read */
  MC_LOCK_ALL
} McLockState;

/* For a provider with places that ask for a password. When its list() fails
 * in a place that is locked, the program asks for the password in the window
 * and lists again; so list() of a place where only the contents are locked
 * is to fail too, until unlock() was called. The provider remembers the
 * password, in memory only. */
typedef struct {
  /* Main thread, and at once: what the last attempt to read found. */
  McLockState (*state) (const gchar *uri);
  /* In a worker thread. FALSE, with `error`, if it is not the right one.
   * NULL: go in without, only to see what is there. */
  gboolean (*unlock) (const gchar *uri, const gchar *password,
                      GCancellable *cancellable, GError **error);
} McVfsLock;

/* ---- questions in the window (API 6) -------------------------------------- */

/* A sheet that comes down over the panels, as for Copy and Move. */
typedef struct _McSheet McSheet;
/* Called before an answer other than Cancel closes the sheet: FALSE keeps
 * it open, the reason having been told with sheet_set_note(). */
typedef gboolean (*McSheetCheck) (McSheet *sheet, gpointer user_data);

/* ---- actions ------------------------------------------------------------ */

/* What an action works on: the selected rows of the active panel. */
typedef struct {
  const gchar          *directory_uri;
  const McEntry *const *entries;
  guint                 n_entries;
  GtkWindow            *window;       /* the parent for dialogs */
} McSelection;

/* An entry of the context menu. */
typedef struct {
  const gchar *id;        /* unique: "plugin-name.action" */
  const gchar *label;     /* shown in the menu */

  /* Optional: FALSE hides the entry for this selection. */
  gboolean (*applies) (const McSelection *selection, gpointer user_data);

  void (*activate) (const McSelection *selection, gpointer user_data);

  gpointer user_data;
} McAction;

/* ---- the program, seen from a plugin ------------------------------------ */

/* A previewer: shows a file in the preview pane (F9). The program asks the
 * previewers in the order they were registered, those of plugins before its
 * own (images and text), and uses the first that applies. */
typedef struct {
  const gchar *id;        /* unique: "plugin-name.previewer" */
  /* TRUE if it can show this file. `content_type` is never NULL: a MIME
   * type ("application/pdf") on every system, also on Windows where GIO
   * names the kinds of file by their extension; there text of any dialect
   * comes as "text/plain". What could not be told is the unknown type of
   * the system (g_content_type_is_unknown()). */
  gboolean (*applies) (const McEntry *entry, const gchar *content_type,
                       gpointer user_data);
  /* The widget that shows the file, or NULL with `error` set. Called in the
   * main thread whenever the cursor rests on a file: it should be quick,
   * and read only what it shows (the first page, the first lines). The
   * room can change later, also to the whole screen; there the widget gets
   * the keys pressed, as its "key-press-event", before the program does. */
  GtkWidget *(*create) (const McEntry *entry, const gchar *content_type,
                        gint width, gint height, GError **error,
                        gpointer user_data);
  gpointer user_data;
} McPreviewer;

/* ---- signs beside the files (API 5) -------------------------------------- */

/* What a sign means, from the least to the most serious: it gives the
 * colour. */
typedef enum {
  MC_MARK_NEW,
  MC_MARK_READY,
  MC_MARK_CHANGED,
  MC_MARK_WARNING
} McMarkKind;

typedef struct {
  McMarkKind kind;
  gchar      text[8];           /* a letter, or two: UTF-8 */
} McMark;

/* What a decorator says of a folder. The program frees all of it: allocate
 * with g_new0() and g_strdup(), and give the table its free functions
 * (g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free)). */
typedef struct {
  GHashTable *marks;            /* name (gchar*) -> McMark* */
  gchar      *summary;          /* for the status line, or NULL */
} McDecoration;

/* Puts signs beside the files of a folder: the state of a repository, what
 * is synchronized... */
typedef struct {
  const gchar *id;              /* unique: "plugin-name.decorator" */
  /* Called in a worker thread each time a folder of a local disk is shown
   * or read again. NULL if there is nothing to say of it. */
  McDecoration *(*read) (const gchar *folder_uri, GCancellable *cancellable,
                         gpointer user_data);
  gpointer user_data;
} McDecorator;

typedef struct {
  guint api_version;

  void (*register_vfs)    (const McVfs *vfs);
  void (*register_action) (const McAction *action);

  /* A plain message box. */
  void (*show_message) (GtkWindow *parent, const gchar *title,
                        const gchar *text);

  /* Reloads both panels, after an action that changed the files. */
  void (*refresh_panels) (void);
  void (*register_previewer) (const McPreviewer *previewer);

  /* One completed result or failure, on the main thread. In memory only. */
  void (*log_activity) (GtkWindow *parent, const gchar *message);

  /* API 4: a command in Go, independent of the selected files. Registered
   * during init; uses McAction and the same lifetime rules as context actions. */
  void (*register_menu_action) (const McAction *action);

  /* Main thread only, for the window supplied to activate(). */
  void (*open_location) (GtkWindow *window, const gchar *uri);
  /* Moves both panels out of this location and its children before unmount.
   * FALSE if a file operation is running or a panel cannot leave; do not unmount. */
  gboolean (*leave_location) (GtkWindow *window, const gchar *uri);

  /* API 5. */
  void (*register_decorator) (const McDecorator *decorator);
  /* `vfs` is one that was registered. */
  void (*register_vfs_batch) (const McVfs *vfs, const McVfsBatch *batch);
  /* A text in the language of the interface, if the program knows it; or
   * itself. Not to be freed. From any thread. The labels of the actions and
   * the description of the plugin go through it by themselves. */
  const gchar *(*translate) (const gchar *text) G_GNUC_FORMAT (1);

  /* API 6: all on the main thread. */
  void (*register_vfs_lock) (const McVfs *vfs, const McVfsLock *lock);
  /* Asks for the password of a locked place, to read its contents. TRUE if
   * it was given and is right, or if nothing is locked. */
  gboolean (*unlock) (GtkWindow *window, const gchar *uri);
  /* The folder in the panel that is not active. To be freed. */
  gchar *(*other_location) (GtkWindow *window);

  /* A question in the window; NULL if one is being asked already. `icon` is
   * one of the program's drawings ("compress", "lock", "extract", "copy"...),
   * or NULL. To be freed with sheet_free(). */
  McSheet *(*sheet_new) (GtkWindow *window, const gchar *icon,
                         const gchar *title);
  /* Says under the title how many and how large the selected items are,
   * counting in the background what is in the folders. */
  void (*sheet_describe) (McSheet *sheet, const McSelection *selection);
  /* The box for anything else there is to fill in. */
  GtkWidget *(*sheet_get_body) (McSheet *sheet);
  /* `field` under a label. */
  void (*sheet_add_field) (McSheet *sheet, const gchar *label,
                           GtkWidget *field);
  GtkWidget *(*sheet_add_entry) (McSheet *sheet, const gchar *label,
                                 const gchar *text);
  /* A GtkEntry for a password, with its "Show" when `box` is not NULL: that
   * is then what to put in the sheet, not the entry. */
  GtkWidget *(*password_entry_new) (McSheet *sheet, GtkWidget **box);
  /* The line beside the answers. */
  void (*sheet_set_note) (McSheet *sheet, const gchar *text, gboolean problem);
  /* The last one added is the default, given by Enter. */
  void (*sheet_add_answer) (McSheet *sheet, const gchar *label, gint response);
  void (*sheet_set_check) (McSheet *sheet, McSheetCheck check,
                           gpointer user_data);
  /* Waits for the answer: GTK_RESPONSE_CANCEL also if the window went. */
  gint (*sheet_run)  (McSheet *sheet, GtkWidget *focus);
  void (*sheet_free) (McSheet *sheet);

  /* API 7. For a provider with connections: what closes the one that `uri`
   * is on. Called in a worker thread, once the panels have left it. */
  void (*register_vfs_disconnect) (const McVfs *vfs,
                                   void (*disconnect) (const gchar *uri));
  /* The plugin has just connected to where `uri` is: at its end the program
   * takes the connection down, if nothing is in use there. Main thread. */
  void (*connection_opened) (const gchar *uri);

  /* API 8: a command in Tools, as register_menu_action() adds one to Go. It
   * is given the selection of the active panel, which may be empty. */
  void (*register_tool_action) (const McAction *action);

  /* API 9: the active panel shows the folder `uri` is in, with the cursor
   * on it; open_location() goes into a folder and leaves the cursor at the
   * top. */
  void (*show_item) (GtkWindow *window, const gchar *uri);
} McHostApi;

/* ---- the plugin, seen from the program ---------------------------------- */

typedef struct {
  guint        api_version;     /* MC_PLUGIN_API_VERSION */
  const gchar *name;
  const gchar *description;
  const gchar *version;
} McPluginInfo;

#define MC_PLUGIN_INFO_SYMBOL "mc_plugin_info"
#define MC_PLUGIN_INIT_SYMBOL "mc_plugin_init"

typedef gboolean (*McPluginInitFunc) (const McHostApi *host);

#define MC_PLUGIN_DEFINE(plugin_name, plugin_description, plugin_version) \
  G_MODULE_EXPORT const McPluginInfo mc_plugin_info = { \
    MC_PLUGIN_API_VERSION, plugin_name, plugin_description, plugin_version \
  }; \
  G_MODULE_EXPORT gboolean mc_plugin_init (const McHostApi *host_api)

G_END_DECLS

#endif
