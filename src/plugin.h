/* plugin.h - loading plugins, and what they registered. */
#ifndef MANZOLO_COMMANDER_PLUGIN_H
#define MANZOLO_COMMANDER_PLUGIN_H

#include "mc-plugin.h"

/* A plugin that was loaded. */
typedef struct {
  gchar *path;
  gchar *name;
  gchar *description;
  gchar *version;
} McPlugin;

/* Loads one shared library. Refuses, with a reason in `error`, a file that
 * is not a plugin, one built for another version of the interface, one
 * already loaded, and one whose mc_plugin_init() fails. */
gboolean mc_plugin_load (const gchar *path, GError **error);

/* Loads every *.so of a folder. Returns how many were loaded; the ones
 * that were refused are reported with g_warning(). A folder that does not
 * exist counts as empty. */
guint mc_plugins_load_dir (const gchar *dir);

/* Loads from the standard places, in this order:
 *   1. each folder of $MANZOLO_COMMANDER_PLUGIN_PATH (separated by ':')
 *   2. ~/.local/lib/manzolo-commander/plugins
 *   3. the system folder chosen at build time */
void mc_plugins_load_default (void);

/* The loaded plugins (McPlugin*) and the actions they registered
 * (const McAction*). Owned by this module. */
const GPtrArray *mc_plugins_get_all     (void);
const GPtrArray *mc_plugins_get_actions (void);

/* Those for the Go menu, and those for Tools. */
const GPtrArray *mc_plugins_get_menu_actions (void);
const GPtrArray *mc_plugins_get_tool_actions (void);

const McAction *mc_plugins_find_action (const gchar *id);

/* The decorators (const McDecorator*). */
const GPtrArray *mc_plugins_get_decorators (void);

/* What the "refresh_panels" function given to plugins calls. */
void mc_plugins_set_refresh_func (void (*func) (void));

/* The previewers, those of the plugins first; and how the program adds its
 * own, after the plugins have been loaded. */
const GPtrArray *mc_plugins_get_previewers     (void);
void             mc_plugins_register_previewer (const McPreviewer *previewer);

#endif
