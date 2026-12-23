/* git-status.c - in a git repository, a sign beside what changed and the
 * branch in the status line. The work is in git-status-core.c. */
#include <mc-plugin.h>

#include "git-status-core.h"

#include "../plugin-i18n.h"

static McDecoration *
read_folder (const gchar *folder_uri, GCancellable *cancellable,
             gpointer user_data)
{
  gchar        *path = g_filename_from_uri (folder_uri, NULL, NULL);
  McDecoration *result = path != NULL ? git_read_status (path, cancellable)
                                      : NULL;

  g_free (path);
  return result;
}

static const McDecorator decorator = {
  "git-status.status", read_folder, NULL
};

MC_PLUGIN_DEFINE ("git-status", N_ ("The state of the files in a git repository"),
                  "1.0")
{
  plugin_translate = host_api->translate;
  host_api->register_decorator (&decorator);
  return TRUE;
}
