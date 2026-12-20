/* filemanager1.c - org.freedesktop.FileManager1 on the session bus. */
#include "filemanager1.h"

static const gchar INTERFACE[] =
    "<node>"
    "  <interface name='org.freedesktop.FileManager1'>"
    "    <method name='ShowFolders'>"
    "      <arg type='as' name='URIs' direction='in'/>"
    "      <arg type='s' name='StartupId' direction='in'/>"
    "    </method>"
    "    <method name='ShowItems'>"
    "      <arg type='as' name='URIs' direction='in'/>"
    "      <arg type='s' name='StartupId' direction='in'/>"
    "    </method>"
    "    <method name='ShowItemProperties'>"
    "      <arg type='as' name='URIs' direction='in'/>"
    "      <arg type='s' name='StartupId' direction='in'/>"
    "    </method>"
    "  </interface>"
    "</node>";

typedef struct {
  McShowFunc    show;
  gpointer      user_data;
  GDBusNodeInfo *info;
  GDBusConnection *connection;
  guint         registration;
} Service;

static Service  service;
static gboolean owner;

static void
on_method (GDBusConnection *connection, const gchar *sender,
           const gchar *path, const gchar *interface, const gchar *method,
           GVariant *parameters, GDBusMethodInvocation *invocation,
           gpointer user_data)
{
  const gchar **uris = NULL;
  const gchar  *startup = NULL;

  g_variant_get (parameters, "(^a&s&s)", &uris, &startup);
  if (uris == NULL || uris[0] == NULL)
    {
      g_free (uris);
      g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR,
                                             G_DBUS_ERROR_INVALID_ARGS,
                                             "No location given");
      return;
    }
  service.show ((const gchar *const *) uris,
                g_str_equal (method, "ShowItems") ||
                    g_str_equal (method, "ShowItemProperties"),
                g_str_equal (method, "ShowItemProperties"),
                service.user_data);
  g_free (uris);
  g_dbus_method_invocation_return_value (invocation, NULL);
}

static const GDBusInterfaceVTable vtable = { on_method, NULL, NULL, { 0 } };

static void
on_bus (GDBusConnection *connection, const gchar *name, gpointer user_data)
{
  GError *error = NULL;

  service.connection = g_object_ref (connection);
  service.registration = g_dbus_connection_register_object (
      connection, "/org/freedesktop/FileManager1",
      service.info->interfaces[0], &vtable, NULL, NULL, &error);
  if (service.registration == 0)
    {
      g_warning ("FileManager1: %s", error->message);
      g_error_free (error);
    }
}

static void
on_name (GDBusConnection *connection, const gchar *name, gpointer user_data)
{
  owner = TRUE;
}

static void
on_name_lost (GDBusConnection *connection, const gchar *name,
              gpointer user_data)
{
  owner = FALSE;       /* another file manager has it, or there is no bus */
}

guint
mc_filemanager1_own (McShowFunc show, gpointer user_data)
{
  service.show = show;
  service.user_data = user_data;
  if (service.info == NULL)
    service.info = g_dbus_node_info_new_for_xml (INTERFACE, NULL);
  return g_bus_own_name (G_BUS_TYPE_SESSION, "org.freedesktop.FileManager1",
                         G_BUS_NAME_OWNER_FLAGS_NONE, on_bus, on_name,
                         on_name_lost, NULL, NULL);
}

void
mc_filemanager1_unown (guint owner_id)
{
  if (owner_id != 0)
    g_bus_unown_name (owner_id);
  if (service.registration != 0)
    g_dbus_connection_unregister_object (service.connection,
                                         service.registration);
  service.registration = 0;
  g_clear_object (&service.connection);
  owner = FALSE;
}

gboolean
mc_filemanager1_is_owner (void)
{
  return owner;
}
