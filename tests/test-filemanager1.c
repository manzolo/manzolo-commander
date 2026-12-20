/* test-filemanager1.c - org.freedesktop.FileManager1 on a bus of the test's
 * own (GTestDBus): what each method passes on, a call without locations
 * refused, and the name left to a file manager that has it already. */
#include "filemanager1.h"

typedef struct {
  gchar  **uris;
  gboolean items, properties;
  guint    calls;
} Seen;

static Seen seen;

static void
record (const gchar *const *uris, gboolean items, gboolean properties,
        gpointer user_data)
{
  g_assert_true (user_data == &seen);
  g_strfreev (seen.uris);
  seen.uris = g_strdupv ((gchar **) uris);
  seen.items = items;
  seen.properties = properties;
  seen.calls++;
}

static void
spin_until (gboolean (*done) (void))
{
  gint64 end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;

  while (!done () && g_get_monotonic_time () < end)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (2000);
}

static gboolean is_owner (void) { return mc_filemanager1_is_owner (); }

static GVariant *
call (GDBusConnection *bus, const gchar *method, const gchar *const *uris,
      GError **error)
{
  return g_dbus_connection_call_sync (
      bus, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
      "org.freedesktop.FileManager1", method,
      g_variant_new ("(^ass)", uris, ""), NULL, G_DBUS_CALL_FLAGS_NONE, 5000,
      NULL, error);
}

/* The call is answered in this thread's main loop: it runs while waiting. */
typedef struct {
  const gchar        *method;
  const gchar *const *uris;
  GError             *error;
  gboolean            done;
} Call;

static gpointer
call_thread (gpointer data)
{
  Call            *c = data;
  GDBusConnection *bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  GVariant        *r = call (bus, c->method, c->uris, &c->error);

  if (r != NULL)
    g_variant_unref (r);
  g_object_unref (bus);
  g_atomic_int_set (&c->done, TRUE);
  return NULL;
}

static Call *current;
static gboolean call_done (void) { return g_atomic_int_get (&current->done); }

static GError *
run (const gchar *method, const gchar *const *uris)
{
  Call     c = { method, uris, NULL, FALSE };
  GThread *t;

  current = &c;
  t = g_thread_new ("caller", call_thread, &c);
  spin_until (call_done);
  g_thread_join (t);
  return c.error;
}

static void
test_methods (void)
{
  const gchar *two[] = { "file:///tmp/a", "file:///tmp/b c", NULL };
  const gchar *one[] = { "file:///etc/fstab", NULL };
  const gchar *none[] = { NULL };
  guint        id = mc_filemanager1_own (record, &seen);
  GError      *error;

  spin_until (is_owner);
  g_assert_true (mc_filemanager1_is_owner ());

  error = run ("ShowFolders", two);
  g_assert_no_error (error);
  g_assert_cmpuint (seen.calls, ==, 1);
  g_assert_cmpuint (g_strv_length (seen.uris), ==, 2);
  g_assert_cmpstr (seen.uris[1], ==, "file:///tmp/b c");
  g_assert_false (seen.items);
  g_assert_false (seen.properties);

  error = run ("ShowItems", one);
  g_assert_no_error (error);
  g_assert_cmpstr (seen.uris[0], ==, "file:///etc/fstab");
  g_assert_true (seen.items);
  g_assert_false (seen.properties);

  error = run ("ShowItemProperties", one);
  g_assert_no_error (error);
  g_assert_true (seen.items);
  g_assert_true (seen.properties);
  g_assert_cmpuint (seen.calls, ==, 3);

  /* nothing to show: refused, nothing done */
  error = run ("ShowFolders", none);
  g_assert_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS);
  g_clear_error (&error);
  g_assert_cmpuint (seen.calls, ==, 3);

  mc_filemanager1_unown (id);
  g_assert_false (mc_filemanager1_is_owner ());
}

/* Another file manager has the name: it keeps it. */
static void
test_taken (void)
{
  GDBusConnection *other = g_dbus_connection_new_for_address_sync (
      g_getenv ("DBUS_SESSION_BUS_ADDRESS"),
      G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
          G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
      NULL, NULL, NULL);
  GVariant *r;
  guint     id;
  guint32   reply;

  g_assert_nonnull (other);
  r = g_dbus_connection_call_sync (
      other, "org.freedesktop.DBus", "/org/freedesktop/DBus",
      "org.freedesktop.DBus", "RequestName",
      g_variant_new ("(su)", "org.freedesktop.FileManager1", 4 /* DO_NOT_QUEUE */),
      G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL);
  g_assert_nonnull (r);
  g_variant_get (r, "(u)", &reply);
  g_variant_unref (r);
  g_assert_cmpuint (reply, ==, 1);    /* PRIMARY_OWNER */

  id = mc_filemanager1_own (record, &seen);
  {
    gint64 end = g_get_monotonic_time () + G_USEC_PER_SEC;

    while (g_get_monotonic_time () < end)
      g_main_context_iteration (NULL, FALSE);
  }
  g_assert_false (mc_filemanager1_is_owner ());
  mc_filemanager1_unown (id);
  g_object_unref (other);
}

int
main (int argc, char **argv)
{
  GTestDBus *bus;
  int        status;

  g_test_init (&argc, &argv, NULL);
  if (g_find_program_in_path ("dbus-daemon") == NULL)
    {
      g_print ("1..0 # SKIP dbus-daemon is missing\n");
      return 0;
    }
  bus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (bus);
  g_test_add_func ("/filemanager1/methods", test_methods);
  g_test_add_func ("/filemanager1/taken", test_taken);
  status = g_test_run ();
  g_test_dbus_down (bus);
  g_object_unref (bus);
  g_strfreev (seen.uris);
  return status;
}
