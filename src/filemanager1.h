/* filemanager1.h - org.freedesktop.FileManager1 on the session bus: how
 * other programs ask a file manager to show a folder or a file ("Show in
 * Folder" of a browser's downloads, a desktop's "Open containing folder").
 *
 * The name is taken only while the program runs, and only if no other file
 * manager has it: installing this program does not take the place of the
 * desktop's own. A system that makes it the default starts it for the name
 * with a D-Bus service file of its own (see README).
 */
#ifndef MANZOLO_COMMANDER_FILEMANAGER1_H
#define MANZOLO_COMMANDER_FILEMANAGER1_H

#include <gio/gio.h>

/* What was asked: the locations, and whether they are items to point at in
 * their folder (ShowItems), or to show the Properties of. Folders to open
 * (ShowFolders) have both FALSE. */
typedef void (*McShowFunc) (const gchar *const *uris, gboolean items,
                            gboolean properties, gpointer user_data);

/* Asks for the name; returns the id for mc_filemanager1_unown(). */
guint mc_filemanager1_own   (McShowFunc show, gpointer user_data);
void  mc_filemanager1_unown (guint owner_id);

/* TRUE once the name is ours (for the tests). */
gboolean mc_filemanager1_is_owner (void);

#endif
