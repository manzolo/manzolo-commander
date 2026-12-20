/* test-archive-list.c - archives made here, with known contents, read
 * back: counts, sizes, names, the limits, and what is not an archive. */
#include <archive.h>
#include <archive_entry.h>
#include <glib/gstdio.h>
#include <string.h>

#include "archive-preview/archive-list.h"

static gchar *dir;

static void
add (struct archive *a, const gchar *name, const gchar *data, gboolean is_dir)
{
  struct archive_entry *e = archive_entry_new ();

  archive_entry_set_pathname (e, name);
  archive_entry_set_filetype (e, is_dir ? AE_IFDIR : AE_IFREG);
  archive_entry_set_perm (e, is_dir ? 0755 : 0644);
  archive_entry_set_size (e, is_dir ? 0 : (la_int64_t) strlen (data));
  g_assert_cmpint (archive_write_header (a, e), ==, ARCHIVE_OK);
  if (!is_dir)
    archive_write_data (a, data, strlen (data));
  archive_entry_free (e);
}

/* docs/, docs/a.txt (5 bytes), b.txt (3 bytes), and a large c.bin. */
static gchar *
make (const gchar *name, gboolean zip, gsize large)
{
  gchar          *path = g_build_filename (dir, name, NULL);
  struct archive *a = archive_write_new ();
  gchar          *big = g_strnfill (large, 'x');

  if (zip)
    archive_write_set_format_zip (a);
  else
    {
      archive_write_set_format_pax_restricted (a);
      if (g_str_has_suffix (name, ".gz"))
        archive_write_add_filter_gzip (a);
    }
  g_assert_cmpint (archive_write_open_filename (a, path), ==, ARCHIVE_OK);
  add (a, "docs/", NULL, TRUE);
  add (a, "docs/a.txt", "alpha", FALSE);
  add (a, "b.txt", "bet", FALSE);
  if (large > 0)
    add (a, "c.bin", big, FALSE);
  archive_write_close (a);
  archive_write_free (a);
  g_free (big);
  return path;
}

static void
check_contents (ArchiveListing *l)
{
  const ArchiveItem *item;

  g_assert_nonnull (l);
  g_assert_cmpuint (l->files, ==, 2);
  g_assert_cmpuint (l->dirs, ==, 1);
  g_assert_cmpuint (l->size, ==, 8);
  g_assert_false (l->incomplete);
  g_assert_cmpuint (l->items->len, ==, 3);
  item = g_ptr_array_index (l->items, 0);
  g_assert_true (item->is_dir);
  g_assert_true (g_str_has_prefix (item->name, "docs"));
  item = g_ptr_array_index (l->items, 1);
  g_assert_cmpstr (item->name, ==, "docs/a.txt");
  g_assert_cmpuint (item->size, ==, 5);
  g_assert_false (item->is_dir);
  item = g_ptr_array_index (l->items, 2);
  g_assert_cmpstr (item->name, ==, "b.txt");
  g_assert_cmpuint (item->size, ==, 3);
  g_assert_nonnull (l->format);
}

static void
test_zip_and_tar_gz (void)
{
  gchar          *zip = make ("t.zip", TRUE, 0);
  gchar          *tgz = make ("t.tar.gz", FALSE, 0);
  ArchiveListing *l;

  l = archive_list (zip, 100, 1000, NULL, NULL);
  check_contents (l);
  g_assert_true (strstr (l->format, "ZIP") != NULL);
  archive_listing_free (l);
  l = archive_list (tgz, 100, 1000, NULL, NULL);
  check_contents (l);
  archive_listing_free (l);
  g_free (zip);
  g_free (tgz);
}

static void
test_limits (void)
{
  gchar          *tgz = make ("limits.tar.gz", FALSE, 0);
  ArchiveListing *l;

  /* One listed, all counted. */
  l = archive_list (tgz, 1, 1000, NULL, NULL);
  g_assert_cmpuint (l->items->len, ==, 1);
  g_assert_cmpuint (l->files, ==, 2);
  g_assert_cmpuint (l->dirs, ==, 1);
  g_assert_false (l->incomplete);
  archive_listing_free (l);
  /* Two counted, then it stops and says so. */
  l = archive_list (tgz, 100, 2, NULL, NULL);
  g_assert_cmpuint (l->files + l->dirs, ==, 2);
  g_assert_true (l->incomplete);
  archive_listing_free (l);
  g_free (tgz);
}

static void
test_not_an_archive (void)
{
  gchar          *path = g_build_filename (dir, "plain.txt", NULL);
  GError         *error = NULL;
  ArchiveListing *l;

  g_file_set_contents (path, "just some text\nand more\n", -1, NULL);
  l = archive_list (path, 100, 1000, NULL, &error);
  g_assert_null (l);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_clear_error (&error);
  l = archive_list ("/no/such/file.zip", 100, 1000, NULL, &error);
  g_assert_null (l);
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_free (path);
}

static void
test_damaged_end (void)
{
  /* A tar cut inside its large last file: the first three still show. */
  gchar          *tar = make ("cut.tar", FALSE, 200000);
  gchar          *data = NULL;
  gsize           length;
  ArchiveListing *l;

  g_assert_true (g_file_get_contents (tar, &data, &length, NULL));
  g_assert_true (g_file_set_contents (tar, data, length / 2, NULL));
  l = archive_list (tar, 100, 1000, NULL, NULL);
  g_assert_nonnull (l);
  g_assert_cmpuint (l->files + l->dirs, >=, 3);
  g_assert_true (l->incomplete);
  archive_listing_free (l);
  g_free (data);
  g_free (tar);
}

static void
test_cancelled (void)
{
  gchar          *tgz = make ("cancel.tar.gz", FALSE, 0);
  GCancellable   *cancellable = g_cancellable_new ();
  GError         *error = NULL;

  g_cancellable_cancel (cancellable);
  g_assert_null (archive_list (tgz, 100, 1000, cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_object_unref (cancellable);
  g_free (tgz);
}

int
main (int argc, char **argv)
{
  gint result;

  g_test_init (&argc, &argv, NULL);
  dir = g_dir_make_tmp ("archive-list-XXXXXX", NULL);
  g_test_add_func ("/archive-list/zip-and-tar-gz", test_zip_and_tar_gz);
  g_test_add_func ("/archive-list/limits", test_limits);
  g_test_add_func ("/archive-list/not-an-archive", test_not_an_archive);
  g_test_add_func ("/archive-list/damaged-end", test_damaged_end);
  g_test_add_func ("/archive-list/cancelled", test_cancelled);
  result = g_test_run ();
  {
    /* Only files in it. */
    GDir        *d = g_dir_open (dir, 0, NULL);
    const gchar *name;

    while ((name = g_dir_read_name (d)) != NULL)
      {
        gchar *path = g_build_filename (dir, name, NULL);

        g_unlink (path);
        g_free (path);
      }
    g_dir_close (d);
    g_rmdir (dir);
  }
  g_free (dir);
  return result;
}
