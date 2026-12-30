/* A plugin that gives up while starting, after it has registered an action,
 * a previewer and a kind of location: none must be there afterwards. */
#include <mc-plugin.h>

static gboolean
failing_handles (const gchar *uri)
{
  return g_str_has_prefix (uri, "failing://");
}

static GPtrArray *
failing_list (const gchar *uri, GCancellable *cancellable, GError **error)
{
  return g_ptr_array_new ();
}

static void
failing_activate (const McSelection *selection, gpointer user_data)
{
}

static const McVfs failing_vfs = {
  .id = "failing",
  .description = "left behind by a plugin that did not start",
  .handles = failing_handles,
  .list = failing_list,
};

static const McAction failing_action = {
  .id = "failing.action",
  .label = "Left behind",
  .activate = failing_activate,
};

static gboolean
failing_applies (const McEntry *entry, const gchar *content_type,
                 gpointer user_data)
{
  return TRUE;
}

static GtkWidget *
failing_create (const McEntry *entry, const gchar *content_type, gint width,
                gint height, GError **error, gpointer user_data)
{
  return gtk_label_new ("left behind");
}

static const McPreviewer failing_previewer = {
  .id = "failing.previewer",
  .applies = failing_applies,
  .create = failing_create,
};

static const McAction failing_menu = {
  .id = "failing.menu",
  .label = "Failed menu",
  .activate = failing_activate,
};

static const McAction failing_tool = {
  .id = "failing.tool",
  .label = "Failed tool",
  .activate = failing_activate,
};

MC_PLUGIN_DEFINE ("failing-init", "cannot start", "1.0")
{
  host_api->register_vfs (&failing_vfs);
  host_api->register_action (&failing_action);
  host_api->register_previewer (&failing_previewer);
  host_api->register_menu_action (&failing_menu);
  host_api->register_tool_action (&failing_tool);
  return FALSE;
}
