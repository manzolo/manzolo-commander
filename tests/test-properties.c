/* test-properties.c - the rows of the Properties window for known entries
 * and known file details. */
#include <string.h>

#include "properties.h"

/* 2026-12-20 10:19:33, 2026-01-02 03:04:05 and 2025-06-30 23:59:59, UTC. */
#define T_MODIFIED 1797761973
#define T_ACCESSED 1767323045
#define T_CHANGED  1751327999

typedef struct {
  const gchar *key;
  const gchar *label;
  const gchar *value;
} Expected;

static void
check_rows (GPtrArray *rows, const Expected *expected, gsize n)
{
  gsize i;

  for (i = 0; i < MIN (n, rows->len); i++)
    {
      const McPropertyRow *row = g_ptr_array_index (rows, i);

      g_assert_cmpstr (row->key, ==, expected[i].key);
      g_assert_cmpstr (row->label, ==, expected[i].label);
      g_assert_cmpstr (row->value, ==, expected[i].value);
    }
  g_assert_cmpuint (rows->len, ==, n);
}

static McEntry *
entry_new (const gchar *uri, gboolean is_dir, gboolean is_symlink,
           guint64 size, gint64 mtime, guint32 mode, const gchar *type)
{
  McEntry *entry = g_new0 (McEntry, 1);

  entry->uri = g_strdup (uri);
  entry->name = g_path_get_basename (uri);
  entry->is_dir = is_dir;
  entry->is_symlink = is_symlink;
  entry->size = size;
  entry->mtime = mtime;
  entry->mode = mode;
  entry->content_type = g_strdup (type);
  return entry;
}

static GFileInfo *
info_new (guint32 mode, gboolean with_created)
{
  GFileInfo *info = g_file_info_new ();

  g_file_info_set_attribute_uint64 (info, "time::modified", T_MODIFIED);
  g_file_info_set_attribute_uint64 (info, "time::access", T_ACCESSED);
  if (with_created)
    g_file_info_set_attribute_uint64 (info, "time::created", T_ACCESSED);
  g_file_info_set_attribute_uint64 (info, "time::changed", T_CHANGED);
  g_file_info_set_attribute_uint32 (info, "unix::mode", mode);
  g_file_info_set_attribute_string (info, "owner::user", "andrea");
  g_file_info_set_attribute_string (info, "owner::group", "staff");
  return info;
}

/* The folder of file:///srv/data as the system writes it. */
#ifdef G_OS_WIN32
#define SRV      "\\srv"
#define SRV_DATA "\\srv\\data"
#else
#define SRV      "/srv"
#define SRV_DATA "/srv/data"
#endif

static void
test_file (void)
{
  McEntry   *entry = entry_new ("file:///srv/data/report.txt", FALSE, FALSE,
                                1412345, T_MODIFIED, 0100644, "text/plain");
  GFileInfo *info = info_new (0100644, TRUE);
  GPtrArray *rows = mc_properties_rows (entry, info);
  gchar     *description = g_content_type_get_description ("text/plain");
  gchar     *kind = g_strdup_printf ("%s (text/plain)", description);
  Expected   expected[] = {
    { "name", "Name", "report.txt" },
    { "kind", "Kind", kind },
    { "location", "Location", SRV_DATA },
    { "size", "Size", "1.4\u00a0MB (1412345 bytes)" },
    { "modified", "Modified", "2026-12-20 10:19:33" },
    { "accessed", "Accessed", "2026-01-02 03:04:05" },
    { "created", "Created", "2026-01-02 03:04:05" },
    { "changed", "Details changed", "2025-06-30 23:59:59" },
    { "permissions", "Permissions", "rw-r--r-- (644)" },
    { "owner", "Owner", "andrea" },
    { "group", "Group", "staff" },
  };

  check_rows (rows, expected, G_N_ELEMENTS (expected));
  g_ptr_array_unref (rows);
  g_object_unref (info);
  mc_entry_free (entry);
  g_free (kind);
  g_free (description);
}

/* A folder: its size is counted by the window; a file system that does
 * not record when a file was made says so. */
static void
test_folder (void)
{
  McEntry   *entry = entry_new ("file:///srv/data", TRUE, FALSE, 4096,
                                T_MODIFIED, 040755, NULL);
  GFileInfo *info = info_new (040755, FALSE);
  GPtrArray *rows = mc_properties_rows (entry, info);
  Expected   expected[] = {
    { "name", "Name", "data" },
    { "kind", "Kind", "Folder" },
    { "location", "Location", SRV },
    { "size", "Size", "Counting…" },
    { "modified", "Modified", "2026-12-20 10:19:33" },
    { "accessed", "Accessed", "2026-01-02 03:04:05" },
    { "created", "Created", "Not recorded by the file system" },
    { "changed", "Details changed", "2025-06-30 23:59:59" },
    { "permissions", "Permissions", "rwxr-xr-x (755)" },
    { "owner", "Owner", "andrea" },
    { "group", "Group", "staff" },
  };

  check_rows (rows, expected, G_N_ELEMENTS (expected));
  g_ptr_array_unref (rows);
  g_object_unref (info);
  mc_entry_free (entry);
}

/* A link: where it points, its own size, never counted as a folder even
 * when it leads to one; a sticky, set-user bit shows in the number. */
static void
test_link (void)
{
  McEntry   *entry = entry_new ("file:///srv/data/latest", TRUE, TRUE, 9,
                                T_MODIFIED, 0120777, NULL);
  GFileInfo *info = info_new (0124777, TRUE);
  GPtrArray *rows;
  Expected   expected[] = {
    { "name", "Name", "latest" },
    { "kind", "Kind", "Link to a folder" },
    { "location", "Location", SRV_DATA },
    { "target", "Points to", "../2026/run" },
    { "size", "Size", "9 bytes" },
    { "modified", "Modified", "2026-12-20 10:19:33" },
    { "accessed", "Accessed", "2026-01-02 03:04:05" },
    { "created", "Created", "2026-01-02 03:04:05" },
    { "changed", "Details changed", "2025-06-30 23:59:59" },
    { "permissions", "Permissions", "rwxrwxrwx (4777)" },
    { "owner", "Owner", "andrea" },
    { "group", "Group", "staff" },
  };

  g_file_info_set_symlink_target (info, "../2026/run");
  rows = mc_properties_rows (entry, info);
  check_rows (rows, expected, G_N_ELEMENTS (expected));
  g_ptr_array_unref (rows);
  g_object_unref (info);
  mc_entry_free (entry);
}

/* No details from GIO (another provider): only what the entry knows. */
static void
test_without_info (void)
{
  McEntry   *entry = entry_new ("file:///srv/data/old.bin", FALSE, FALSE,
                                1, T_CHANGED, 0100600,
                                "application/octet-stream");
  McEntry   *bare = entry_new ("file:///srv/data/bare", FALSE, FALSE, 0, 0,
                               0, "application/octet-stream");
  gchar     *description =
      g_content_type_get_description ("application/octet-stream");
  gchar     *kind = g_strdup_printf ("%s (application/octet-stream)",
                                     description);
  Expected   expected[] = {
    { "name", "Name", "old.bin" },
    { "kind", "Kind", kind },
    { "location", "Location", SRV_DATA },
    { "size", "Size", "1 byte" },
    { "modified", "Modified", "2025-06-30 23:59:59" },
    { "permissions", "Permissions", "rw------- (600)" },
  };
  Expected   expected_bare[] = {
    { "name", "Name", "bare" },
    { "kind", "Kind", kind },
    { "location", "Location", SRV_DATA },
    { "size", "Size", "0 bytes" },
    { "modified", "Modified", "Not known" },
  };
  GPtrArray *rows = mc_properties_rows (entry, NULL);

  check_rows (rows, expected, G_N_ELEMENTS (expected));
  g_ptr_array_unref (rows);
  rows = mc_properties_rows (bare, NULL);
  check_rows (rows, expected_bare, G_N_ELEMENTS (expected_bare));
  g_ptr_array_unref (rows);
  mc_entry_free (entry);
  mc_entry_free (bare);
  g_free (kind);
  g_free (description);
}

int
main (int argc, char **argv)
{
  /* Known times in a known zone, English words. */
  g_setenv ("TZ", "UTC", TRUE);
  g_setenv ("LANGUAGE", "C", TRUE);
  g_setenv ("LC_ALL", "C.UTF-8", TRUE);
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();

  g_test_add_func ("/properties/file", test_file);
  g_test_add_func ("/properties/folder", test_folder);
  g_test_add_func ("/properties/link", test_link);
  g_test_add_func ("/properties/without-info", test_without_info);
  return g_test_run ();
}
