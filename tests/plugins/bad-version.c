/* A plugin built for an interface this program does not have. Its init
 * must never run: it would abort the test. */
#include <stdlib.h>

#include <mc-plugin.h>

G_MODULE_EXPORT const McPluginInfo mc_plugin_info = {
  MC_PLUGIN_API_VERSION + 41, "bad-version", "from the future", "9.9"
};

G_MODULE_EXPORT gboolean
mc_plugin_init (const McHostApi *host_api)
{
  abort ();
}
