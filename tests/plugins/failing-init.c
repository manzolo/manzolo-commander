/* A plugin that gives up while starting, after it has registered an action
 * and a kind of location: neither must be there afterwards. */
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

MC_PLUGIN_DEFINE ("failing-init", "cannot start", "1.0")
{
  host_api->register_vfs (&failing_vfs);
  host_api->register_action (&failing_action);
  return FALSE;
}
