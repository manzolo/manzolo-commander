/* Frozen API 3 host layout: an old binary must still register and run. */
#include <gtk/gtk.h>
#include <gmodule.h>

typedef struct {
  const gchar *directory_uri;
  const void *const *entries;
  guint n_entries;
  GtkWindow *window;
} Selection3;

typedef struct {
  const gchar *id, *label;
  gboolean (*applies) (const Selection3 *, gpointer);
  void (*activate) (const Selection3 *, gpointer);
  gpointer user_data;
} Action3;

typedef struct {
  guint api_version;
  void (*register_vfs) (const void *);
  void (*register_action) (const Action3 *);
  void (*show_message) (GtkWindow *, const gchar *, const gchar *);
  void (*refresh_panels) (void);
  void (*register_previewer) (const void *);
  void (*log_activity) (GtkWindow *, const gchar *);
} Host3;

G_MODULE_EXPORT const struct {
  guint api_version;
  const gchar *name, *description, *version;
} mc_plugin_info = { 3, "legacy-v3", "API 3 compatibility test", "1.0" };

static guint calls;
static const Host3 *host;

static void
activate (const Selection3 *selection, gpointer data)
{
  host->refresh_panels ();
  (*(guint *) data)++;
}

static const Action3 action = {
  "legacy.action", "Legacy action", NULL, activate, &calls
};

G_MODULE_EXPORT gboolean
mc_plugin_init (const Host3 *api)
{
  g_assert_cmpuint (api->api_version, ==, 3);
  g_assert_nonnull (api->log_activity);
  host = api;
  api->register_action (&action);
  return TRUE;
}
