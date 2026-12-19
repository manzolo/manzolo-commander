/* A plugin that gives up while starting. */
#include <mc-plugin.h>

MC_PLUGIN_DEFINE ("failing-init", "cannot start", "1.0")
{
  return FALSE;
}
