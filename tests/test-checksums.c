/* test-checksums.c - known inputs and the checksums md5sum, sha1sum,
 * sha256sum and sha512sum give for them; matching what is pasted. */
#include <glib/gstdio.h>
#include <string.h>

#include "checksums.h"
#include "vfs.h"

typedef struct {
  const gchar *name;
  const gchar *sums[MC_N_CHECKSUMS];
} Known;

/* Written down from the coreutils tools, not from this program. */
static const Known empty = { "empty", {
  "d41d8cd98f00b204e9800998ecf8427e",
  "da39a3ee5e6b4b0d3255bfef95601890afd80709",
  "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
  "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce"
  "47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e" } };
static const Known abc = { "abc", {
  "900150983cd24fb0d6963f7d28e17f72",
  "a9993e364706816aba3e25717850c26c9cd0d89d",
  "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
  "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
  "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f" } };
/* 3 MiB and 5 bytes of "a": more than one chunk of reading. */
static const Known big = { "big", {
  "902bc2de25c939532f3ac35ac514222a",
  "33a0516d6d0d05685d894c3fa78542ddee5aa522",
  "aff2c7498aae939dfb2fb1dc6c0c83fa3708b069428e51338801af7f5dc2bf0f",
  "4e369c628c6e1a55ddc090f6d2e8d6f55f54b9fe4ee05cdd9208791bba08cc34"
  "71d49fcf8e992ac4e82a5dd38caa2c8da75b2a3be87957a1f1df48a258f0fc47" } };

#define BIG_SIZE (3 * 1024 * 1024 + 5)

static void
check (gchar **values, const Known *known)
{
  gint i;

  g_assert_nonnull (values);
  g_assert_cmpuint (g_strv_length (values), ==, MC_N_CHECKSUMS);
  for (i = 0; i < MC_N_CHECKSUMS; i++)
    g_assert_cmpstr (values[i], ==, known->sums[i]);
}

static gchar **
of_memory (const gchar *data, gsize length, gint *permille)
{
  GInputStream *in = g_memory_input_stream_new_from_data (data, length,
                                                          NULL);
  gchar       **values = mc_checksums_compute (in, length, permille, NULL,
                                               NULL);

  g_object_unref (in);
  return values;
}

static void
test_known (void)
{
  gchar  *data = g_malloc (BIG_SIZE);
  gchar **values;
  gint    permille = -1;

  /* Nothing to read, or a size not known: done is still 1000. */
  values = of_memory ("", 0, &permille);
  check (values, &empty);
  g_assert_cmpint (permille, ==, 1000);
  permille = -1;
  g_strfreev (values);
  values = of_memory ("abc", 3, NULL);
  check (values, &abc);
  g_strfreev (values);
  memset (data, 'a', BIG_SIZE);
  values = of_memory (data, BIG_SIZE, &permille);
  check (values, &big);
  g_assert_cmpint (permille, ==, 1000);
  g_strfreev (values);
  g_free (data);
  g_assert_cmpstr (mc_checksum_names[2], ==, "SHA-256");
}

static void
test_cancelled (void)
{
  GInputStream *in = g_memory_input_stream_new_from_data ("abc", 3, NULL);
  GCancellable *cancellable = g_cancellable_new ();
  GError       *error = NULL;

  g_cancellable_cancel (cancellable);
  g_assert_null (mc_checksums_compute (in, 3, NULL, cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_object_unref (cancellable);
  g_object_unref (in);
}

typedef struct {
  GMainLoop *loop;
  gchar    **values;
  GError    *error;
} Result;

static void
on_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Result *r = user_data;

  r->values = mc_checksums_finish (result, &r->error);
  g_main_loop_quit (r->loop);
}

/* A real file through its provider, in a worker thread; a missing one is
 * an error. */
static void
test_file (void)
{
  gchar *dir = g_dir_make_tmp ("commander-checksums-XXXXXX", NULL);
  gchar *path = g_build_filename (dir, "abc.txt", NULL);
  gchar *uri = g_filename_to_uri (path, NULL, NULL);
  gchar *missing = g_strconcat (uri, ".gone", NULL);
  Result r = { g_main_loop_new (NULL, FALSE) };
  gint   permille = 0;

  g_assert_true (g_file_set_contents (path, "abc", 3, NULL));
  mc_checksums_async (uri, 3, &permille, NULL, on_done, &r);
  g_main_loop_run (r.loop);
  g_assert_no_error (r.error);
  check (r.values, &abc);
  g_assert_cmpint (permille, ==, 1000);
  g_strfreev (r.values);

  mc_checksums_async (missing, 3, NULL, NULL, on_done, &r);
  g_main_loop_run (r.loop);
  g_assert_null (r.values);
  g_assert_nonnull (r.error);
  g_clear_error (&r.error);

  g_unlink (path);
  g_rmdir (dir);
  g_main_loop_unref (r.loop);
  g_free (missing);
  g_free (uri);
  g_free (path);
  g_free (dir);
}

static void
test_match (void)
{
  gchar *values[] = { (gchar *) abc.sums[0], (gchar *) abc.sums[1],
                      (gchar *) abc.sums[2], (gchar *) abc.sums[3], NULL };
  gchar *upper = g_ascii_strup (abc.sums[2], -1);
  gchar *line = g_strdup_printf ("%s  abc.txt\n", abc.sums[2]);
  gchar *binary = g_strdup_printf ("%s *abc.txt", abc.sums[0]);
  gchar *spaced = g_strdup_printf ("  \t%s \n", abc.sums[3]);
  gchar *wrong = g_strdup (abc.sums[2]);

  wrong[0] = wrong[0] == '0' ? '1' : '0';
  g_assert_cmpint (mc_checksum_match (abc.sums[0], values), ==, 0);
  g_assert_cmpint (mc_checksum_match (abc.sums[1], values), ==, 1);
  g_assert_cmpint (mc_checksum_match (upper, values), ==, 2);
  g_assert_cmpint (mc_checksum_match (line, values), ==, 2);
  g_assert_cmpint (mc_checksum_match (binary, values), ==, 0);
  g_assert_cmpint (mc_checksum_match (spaced, values), ==, 3);
  g_assert_cmpint (mc_checksum_match (wrong, values), ==, -1);
  g_assert_cmpint (mc_checksum_match ("", values), ==, -1);
  g_assert_cmpint (mc_checksum_match ("   ", values), ==, -1);
  g_assert_cmpint (mc_checksum_match (NULL, values), ==, -1);
  g_assert_cmpint (mc_checksum_match (abc.sums[2], NULL), ==, -1);
  g_free (upper);
  g_free (line);
  g_free (binary);
  g_free (spaced);
  g_free (wrong);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  mc_vfs_init ();
  g_test_add_func ("/checksums/known", test_known);
  g_test_add_func ("/checksums/cancelled", test_cancelled);
  g_test_add_func ("/checksums/file", test_file);
  g_test_add_func ("/checksums/match", test_match);
  return g_test_run ();
}
