/* plugin.c - loading plugins, and what they registered. */
#include "plugin.h"
#include "i18n.h"

#include <gmodule.h>
#include <string.h>

#include "remote.h"
#include "sheet.h"
#include "vfs.h"
#include "window.h"

#ifndef PLUGIN_DIR
#define PLUGIN_DIR "/usr/local/lib/manzolo-commander/plugins"
#endif

static GPtrArray *plugins;      /* McPlugin* */
static GPtrArray *actions;      /* const McAction* */
static GPtrArray *menu_actions; /* const McAction* */
static GPtrArray *tool_actions; /* const McAction* */
static GPtrArray *previewers;   /* const McPreviewer* */
static GPtrArray *decorators;   /* const McDecorator* */
static void     (*refresh_func) (void);

static void
ensure_lists (void)
{
  if (plugins == NULL)
    {
      plugins = g_ptr_array_new ();
      actions = g_ptr_array_new ();
      menu_actions = g_ptr_array_new ();
      tool_actions = g_ptr_array_new ();
      previewers = g_ptr_array_new ();
      decorators = g_ptr_array_new ();
    }
}

/* ---- what a plugin can call --------------------------------------------- */

static void
host_register_vfs (const McVfs *vfs)
{
  mc_vfs_register (vfs);
}

static void
host_register_vfs_batch (const McVfs *vfs, const McVfsBatch *batch)
{
  mc_vfs_register_batch (vfs, batch);
}

static void
register_action (GPtrArray *list, const McAction *action)
{
  g_return_if_fail (action != NULL && action->id != NULL &&
                    action->label != NULL && action->activate != NULL);

  if (mc_plugins_find_action (action->id) != NULL)
    {
      g_warning ("action “%s” already registered: ignored", action->id);
      return;
    }
  g_ptr_array_add (list, (gpointer) action);
}

static void
host_register_action (const McAction *action)
{
  ensure_lists ();
  register_action (actions, action);
}

static void
host_register_menu_action (const McAction *action)
{
  ensure_lists ();
  register_action (menu_actions, action);
}

static void
host_register_tool_action (const McAction *action)
{
  ensure_lists ();
  register_action (tool_actions, action);
}

static void
host_open_location (GtkWindow *window, const gchar *uri)
{
  mc_window_show_location (GTK_WIDGET (window), -1, uri, FALSE, FALSE);
}

static void
host_show_item (GtkWindow *window, const gchar *uri)
{
  mc_window_show_location (GTK_WIDGET (window), -1, uri, TRUE, FALSE);
}

static gboolean
host_leave_location (GtkWindow *window, const gchar *uri)
{
  return mc_window_leave_location (GTK_WIDGET (window), uri);
}

static void
host_register_previewer (const McPreviewer *previewer)
{
  guint i;

  g_return_if_fail (previewer != NULL && previewer->id != NULL &&
                    previewer->applies != NULL && previewer->create != NULL);

  ensure_lists ();
  for (i = 0; i < previewers->len; i++)
    if (g_str_equal (((const McPreviewer *) previewers->pdata[i])->id,
                     previewer->id))
      {
        g_warning ("previewer “%s” already registered: ignored",
                   previewer->id);
        return;
      }
  g_ptr_array_add (previewers, (gpointer) previewer);
}

static void
host_register_decorator (const McDecorator *decorator)
{
  g_return_if_fail (decorator != NULL && decorator->id != NULL &&
                    decorator->read != NULL);
  ensure_lists ();
  g_ptr_array_add (decorators, (gpointer) decorator);
}

static void
host_show_message (GtkWindow *parent, const gchar *title, const gchar *text)
{
  GtkWidget *dialog = gtk_message_dialog_new (
      parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "%s", title);

  gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog),
                                            "%s", text);
  gtk_dialog_run (GTK_DIALOG (dialog));
  gtk_widget_destroy (dialog);
}

static void
host_refresh_panels (void)
{
  if (refresh_func != NULL)
    refresh_func ();
}

static void
host_log_activity (GtkWindow *parent, const gchar *message)
{
  if (parent != NULL)
    mc_window_log_activity (GTK_WIDGET (parent), message);
}

static void
host_register_vfs_lock (const McVfs *vfs, const McVfsLock *lock)
{
  mc_vfs_register_lock (vfs, lock);
}

static gboolean
host_unlock (GtkWindow *window, const gchar *uri)
{
  return mc_window_unlock (GTK_WIDGET (window), uri, TRUE);
}

static gchar *
host_other_location (GtkWindow *window)
{
  return mc_window_other_location (GTK_WIDGET (window));
}

static McSheet *
host_sheet_new (GtkWindow *window, const gchar *icon, const gchar *title)
{
  return mc_window_sheet_new (GTK_WIDGET (window), icon, title);
}

static void
host_register_vfs_disconnect (const McVfs *vfs,
                              void (*disconnect) (const gchar *uri))
{
  mc_vfs_register_disconnect (vfs, disconnect);
}

static const McHostApi host_api = {
  MC_PLUGIN_API_VERSION,
  host_register_vfs,
  host_register_action,
  host_show_message,
  host_refresh_panels,
  host_register_previewer,
  host_log_activity,
  host_register_menu_action,
  host_open_location,
  host_leave_location,
  host_register_decorator,
  host_register_vfs_batch,
  mc_tr,
  host_register_vfs_lock,
  host_unlock,
  host_other_location,
  host_sheet_new,
  mc_window_describe,
  mc_sheet_get_body,
  mc_sheet_add_field,
  mc_sheet_add_entry,
  mc_sheet_password_new,
  mc_sheet_set_note,
  mc_sheet_add_answer,
  mc_sheet_set_check,
  mc_sheet_run,
  mc_sheet_free,
  host_register_vfs_disconnect,
  mc_remote_opened,
  host_register_tool_action,
  host_show_item,
};

/* ---- loading ------------------------------------------------------------ */

static gint
compare_names (gconstpointer a, gconstpointer b)
{
  return strcmp (*(const gchar *const *) a, *(const gchar *const *) b);
}

gboolean
mc_plugin_load (const gchar *path, GError **error)
{
  GModule            *module;
  const McPluginInfo *info = NULL;
  McPluginInitFunc    init = NULL;
  gpointer            symbol = NULL;
  McPlugin           *plugin;
  static McHostApi    legacy_host[MC_PLUGIN_API_VERSION + 1];
  guint               i, n_actions, n_previewers, n_providers, n_menu;
  guint               n_decorators, n_tools;

  ensure_lists ();

  module = g_module_open (path, G_MODULE_BIND_LOCAL);
  if (module == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                   "%s: not a loadable library (%s)", path,
                   g_module_error ());
      return FALSE;
    }

  if (g_module_symbol (module, MC_PLUGIN_INFO_SYMBOL, &symbol))
    info = symbol;
  if (g_module_symbol (module, MC_PLUGIN_INIT_SYMBOL, &symbol))
    init = (McPluginInitFunc) symbol;

  if (info == NULL || init == NULL || info->name == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                   "%s: not a Manzolo Commander plugin", path);
      g_module_close (module);
      return FALSE;
    }

  /* Checked before running any of its code: a plugin built against other
   * structs would read ours wrongly. */
  if (info->api_version < 3 || info->api_version > MC_PLUGIN_API_VERSION)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   "%s: made for version %u of the plugin interface, "
                   "this program has %u", path,
                   info->api_version, MC_PLUGIN_API_VERSION);
      g_module_close (module);
      return FALSE;
    }

  for (i = 0; i < plugins->len; i++)
    {
      const McPlugin *loaded = g_ptr_array_index (plugins, i);

      if (g_str_equal (loaded->name, info->name))
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                       "%s: the plugin “%s” is already loaded from %s", path,
                       info->name, loaded->path);
          g_module_close (module);
          return FALSE;
        }
    }

  n_menu = menu_actions->len;
  n_tools = tool_actions->len;
  n_actions = actions->len;
  n_previewers = previewers->len;
  n_decorators = decorators->len;
  n_providers = mc_vfs_get_n_providers ();
  /* Versions 4 to 8 only append host callbacks: a plugin made for one
   * before finds the part it knows, exactly as it was. */
  legacy_host[info->api_version] = host_api;
  legacy_host[info->api_version].api_version = info->api_version;
  if (!init (&legacy_host[info->api_version]))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   "%s: the plugin “%s” did not start", path, info->name);
      /* A plugin that did not start leaves nothing behind: what it
       * registered before giving up is taken back. The library itself is
       * not closed, in case it left something else pointing into it. */
      g_ptr_array_set_size (menu_actions, n_menu);
      g_ptr_array_set_size (tool_actions, n_tools);
      g_ptr_array_set_size (actions, n_actions);
      g_ptr_array_set_size (previewers, n_previewers);
      g_ptr_array_set_size (decorators, n_decorators);
      mc_vfs_forget_providers_after (n_providers);
      g_module_make_resident (module);
      return FALSE;
    }

  /* What it registered points into the library: it stays for good. */
  g_module_make_resident (module);

  plugin = g_new0 (McPlugin, 1);
  plugin->path = g_strdup (path);
  plugin->name = g_strdup (info->name);
  plugin->description = g_strdup (info->description != NULL
                                      ? info->description : "");
  plugin->version = g_strdup (info->version != NULL ? info->version : "");
  g_ptr_array_add (plugins, plugin);
  return TRUE;
}

guint
mc_plugins_load_dir (const gchar *dir_path)
{
  GDir        *dir = g_dir_open (dir_path, 0, NULL);
  GPtrArray   *names;
  const gchar *name;
  guint        loaded = 0;
  guint        i;

  if (dir == NULL)
    return 0;

  /* In alphabetical order, so that the result does not depend on how the
   * file system happens to list the folder. */
  names = g_ptr_array_new_with_free_func (g_free);
  while ((name = g_dir_read_name (dir)) != NULL)
    if (g_str_has_suffix (name, "." G_MODULE_SUFFIX))
      g_ptr_array_add (names, g_strdup (name));
  g_dir_close (dir);
  g_ptr_array_sort (names, compare_names);

  for (i = 0; i < names->len; i++)
    {
      gchar  *path = g_build_filename (dir_path, g_ptr_array_index (names, i),
                                       NULL);
      GError *error = NULL;

      if (mc_plugin_load (path, &error))
        loaded++;
      else
        {
          g_warning ("%s", error->message);
          g_error_free (error);
        }
      g_free (path);
    }
  g_ptr_array_unref (names);
  return loaded;
}

void
mc_plugins_load_default (void)
{
  const gchar *env = g_getenv ("MANZOLO_COMMANDER_PLUGIN_PATH");
  gchar       *user_dir;

  if (env != NULL)
    {
      gchar **dirs = g_strsplit (env, G_SEARCHPATH_SEPARATOR_S, -1);
      guint   i;

      for (i = 0; dirs[i] != NULL; i++)
        if (*dirs[i] != '\0')
          mc_plugins_load_dir (dirs[i]);
      g_strfreev (dirs);
    }

  user_dir = g_build_filename (g_get_home_dir (), ".local", "lib",
                               "manzolo-commander", "plugins", NULL);
  mc_plugins_load_dir (user_dir);
  g_free (user_dir);

  {
    gchar *dir = mc_installed_path (PLUGIN_DIR,
                                    "lib/manzolo-commander/plugins");

    mc_plugins_load_dir (dir);
    g_free (dir);
  }
}

const GPtrArray *
mc_plugins_get_all (void)
{
  ensure_lists ();
  return plugins;
}

const GPtrArray *
mc_plugins_get_actions (void)
{
  ensure_lists ();
  return actions;
}

const McAction *
mc_plugins_find_action (const gchar *id)
{
  guint i;

  ensure_lists ();
  for (i = 0; i < actions->len; i++)
    {
      const McAction *action = g_ptr_array_index (actions, i);

      if (g_str_equal (action->id, id))
        return action;
    }
  for (i = 0; i < menu_actions->len; i++)
    {
      const McAction *action = menu_actions->pdata[i];

      if (g_str_equal (action->id, id))
        return action;
    }
  for (i = 0; i < tool_actions->len; i++)
    {
      const McAction *action = tool_actions->pdata[i];

      if (g_str_equal (action->id, id))
        return action;
    }
  return NULL;
}

const GPtrArray *
mc_plugins_get_tool_actions (void)
{
  ensure_lists ();
  return tool_actions;
}

const GPtrArray *
mc_plugins_get_menu_actions (void)
{
  ensure_lists ();
  return menu_actions;
}

const GPtrArray *
mc_plugins_get_decorators (void)
{
  ensure_lists ();
  return decorators;
}

void
mc_plugins_set_refresh_func (void (*func) (void))
{
  refresh_func = func;
}

const GPtrArray *
mc_plugins_get_previewers (void)
{
  ensure_lists ();
  return previewers;
}

void
mc_plugins_register_previewer (const McPreviewer *previewer)
{
  host_register_previewer (previewer);
}
