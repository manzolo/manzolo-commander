/* test-sftp.c - the plugin's own SFTP against a real server, which
 * tests/sftp.sh starts on this computer; and the list of the known ones,
 * which needs none. */
#include <glib/gstdio.h>
#include <string.h>
#ifdef G_OS_UNIX
#include <unistd.h>
#else
#define symlink(target, path) (-1)      /* the server is only on Unix */
#endif

#include "known-hosts.h"
#include "operations.h"
#include "sftp-core.h"
#include "vfs.h"

static gchar *scratch;

/* ---- known servers ------------------------------------------------------ */

static KnownHost
ask (const gchar *text, const gchar *host, guint port, const gchar *kind,
     const gchar *key)
{
  gchar    *path = g_build_filename (scratch, "asked", NULL);
  gsize     n;
  guchar   *blob = g_base64_decode (key, &n);
  KnownHost answer;

  if (text == NULL)
    g_unlink (path);
  else
    g_assert_true (g_file_set_contents (path, text, -1, NULL));
  answer = known_hosts_check (path, host, port, kind, blob, n);
  g_free (blob);
  g_free (path);
  return answer;
}

#define ED "ssh-ed25519"
#define RSA "ssh-rsa"
#define K1 "QUFBQQ=="
#define K2 "QkJCQg=="

static void
test_known (void)
{
  static const gchar *const hashed =
      "|1|MDEyMzQ1Njc4OTAxMjM0NTY3ODk=|%s " ED " " K1 "\n";
  gchar *digest, *text;

  g_assert_cmpint (ask (NULL, "a.it", 22, ED, K1), ==, KNOWN_HOST_NEW);
  g_assert_cmpint (ask ("", "a.it", 22, ED, K1), ==, KNOWN_HOST_NEW);
  g_assert_cmpint (ask ("a.it " ED " " K1 "\n", "a.it", 22, ED, K1), ==,
                   KNOWN_HOST_OK);
  g_assert_cmpint (ask ("A.it " ED " " K1 " note\r\n", "a.IT", 22, ED, K1),
                   ==, KNOWN_HOST_OK);
  g_assert_cmpint (ask ("a.it " ED " " K1 "\n", "a.it", 22, ED, K2), ==,
                   KNOWN_HOST_CHANGED);
  /* By another kind of key: not the one that was known. */
  g_assert_cmpint (ask ("a.it " RSA " " K1 "\n", "a.it", 22, ED, K1), ==,
                   KNOWN_HOST_CHANGED);
  g_assert_cmpint (ask ("a.it " RSA " " K2 "\na.it " ED " " K1, "a.it", 22, ED,
                        K1), ==, KNOWN_HOST_OK);
  /* Another port is another server. */
  g_assert_cmpint (ask ("a.it " ED " " K1 "\n", "a.it", 2222, ED, K1), ==,
                   KNOWN_HOST_NEW);
  g_assert_cmpint (ask ("[a.it]:2222 " ED " " K1 "\n", "a.it", 2222, ED, K1),
                   ==, KNOWN_HOST_OK);
  g_assert_cmpint (ask ("b.it,a.it,10.0.0.1 " ED " " K1 "\n", "a.it", 22, ED,
                        K1), ==, KNOWN_HOST_OK);
  g_assert_cmpint (ask ("*.it,!a.it " ED " " K1 "\n", "a.it", 22, ED, K1), ==,
                   KNOWN_HOST_NEW);
  g_assert_cmpint (ask ("*.it,!a.it " ED " " K1 "\n", "b.it", 22, ED, K1), ==,
                   KNOWN_HOST_OK);
  g_assert_cmpint (ask ("#a.it " ED " " K1 "\n", "a.it", 22, ED, K1), ==,
                   KNOWN_HOST_NEW);
  g_assert_cmpint (ask ("a.it " ED " " K1 "\n@revoked * " ED " " K1 "\n",
                        "a.it", 22, ED, K1), ==, KNOWN_HOST_CHANGED);
  g_assert_cmpint (ask ("@cert-authority *.it " ED " " K1 "\n", "a.it", 22, ED,
                        K1), ==, KNOWN_HOST_NEW);

  digest = g_compute_hmac_for_string (G_CHECKSUM_SHA1,
                                      (const guchar *) "01234567890123456789",
                                      20, "example.com", -1);
  {
    guchar raw[20];
    guint  i;
    gchar *base64;

    for (i = 0; i < 20; i++)
      raw[i] = (guchar) (g_ascii_xdigit_value (digest[2 * i]) * 16 +
                         g_ascii_xdigit_value (digest[2 * i + 1]));
    base64 = g_base64_encode (raw, 20);
    text = g_strdup_printf (hashed, base64);
    g_free (base64);
  }
  g_assert_cmpint (ask (text, "example.com", 22, ED, K1), ==, KNOWN_HOST_OK);
  g_assert_cmpint (ask (text, "example.com", 22, ED, K2), ==,
                   KNOWN_HOST_CHANGED);
  g_assert_cmpint (ask (text, "example.org", 22, ED, K1), ==, KNOWN_HOST_NEW);
  g_free (text);
  g_free (digest);
}

static void
test_add (void)
{
  gchar  *path = g_build_filename (scratch, "new", "folder", "known", NULL);
  gchar  *text;
  GError *error = NULL;

  g_assert_true (known_hosts_add (path, "A.it", 22, ED, (guchar *) "AAAA", 4,
                                  &error));
  g_assert_no_error (error);
  g_assert_true (known_hosts_add (path, "b.it", 2200, ED, (guchar *) "BBBB", 4,
                                  &error));
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  g_assert_cmpstr (text, ==, "a.it " ED " " K1 "\n[b.it]:2200 " ED " " K2 "\n");
  g_free (text);
  /* A last line without its end stays a line of its own. */
  g_assert_true (g_file_set_contents (path, "x " ED " " K1, -1, NULL));
  g_assert_true (known_hosts_add (path, "a.it", 22, ED, (guchar *) "AAAA", 4,
                                  &error));
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  g_assert_cmpstr (text, ==, "x " ED " " K1 "\na.it " ED " " K1 "\n");
  g_free (text);
  g_free (path);
}

static void
test_addresses (void)
{
  const McVfs *vfs = sftp_vfs ();
  SftpAddress *a = sftp_address_new ("sftp://me%40work@Host.IT:2222/a%20b/%23c");
  gchar       *text;

  g_assert_cmpstr (a->user, ==, "me@work");
  g_assert_cmpstr (a->host, ==, "host.it");
  g_assert_cmpuint (a->port, ==, 2222);
  g_assert_cmpstr (a->path, ==, "/a b/#c");
  sftp_address_free (a);
  a = sftp_address_new ("sftp://u@h");
  g_assert_cmpuint (a->port, ==, 22);
  g_assert_cmpstr (a->path, ==, "/");
  sftp_address_free (a);
  a = sftp_address_new ("sftp://u@[::1]:22/x");
  g_assert_cmpstr (a->host, ==, "::1");
  sftp_address_free (a);
  g_assert_null (sftp_address_new ("file:///x"));
  g_assert_null (sftp_address_new ("sftp:///x"));

  text = vfs->get_child ("sftp://u@h/", "a #\xc3\xa8%");
  g_assert_cmpstr (text, ==, "sftp://u@h/a%20%23%C3%A8%25");
  g_free (text);
#define PARENT(of, is) \
  text = vfs->get_parent (of); g_assert_cmpstr (text, ==, is); g_free (text)
  PARENT ("sftp://u@h/a/b", "sftp://u@h/a");
  PARENT ("sftp://u@h/a/b/", "sftp://u@h/a");
  PARENT ("sftp://u@h/a", "sftp://u@h/");
  PARENT ("sftp://u@h/", NULL);
  PARENT ("sftp://u@h", NULL);
}

/* ---- a server ----------------------------------------------------------- */

static const gchar *base;       /* sftp://user@127.0.0.1:PORT */
static const gchar *root;       /* the folder it may write in, on this disk */

static gchar *
remote (const gchar *name)
{
  gchar *path = g_build_filename (root, name, NULL);
  gchar *escaped = g_uri_escape_string (path, "/", FALSE);
  gchar *uri = g_strconcat (base, escaped, NULL);

  g_free (escaped);
  g_free (path);
  return uri;
}

static gchar *
local (const gchar *name)
{
  return g_build_filename (root, name, NULL);
}

static void
check_file (const gchar *name, const gchar *text)
{
  gchar *path = local (name), *there = NULL;

  g_assert_true (g_file_get_contents (path, &there, NULL, NULL));
  g_assert_cmpstr (there, ==, text);
  g_free (there);
  g_free (path);
}

/* Never seen, trusted, known; and then with another key. */
static void
test_server_key (void)
{
  gchar  *uri = remote (""), *print = NULL, *again = NULL, *path, *text;
  gchar  *wrong;
  GError *error = NULL;

  /* Not even its password is asked for before. */
  g_assert_null (sftp_vfs ()->list (uri, NULL, &error));
  g_assert_nonnull (strstr (error->message, "SSH Places"));
  g_clear_error (&error);
  g_assert_cmpint (sftp_lock ()->state (uri), ==, MC_LOCK_NONE);
  g_assert_cmpint (sftp_connect (uri, NULL, &print, NULL, &error), ==,
                   SFTP_NEW_SERVER);
  g_clear_error (&error);
  g_assert_cmpstr (print, ==, g_getenv ("MC_TEST_SFTP_FINGERPRINT"));
  g_assert_false (sftp_trust (uri, "SHA256:another", &error));
  g_clear_error (&error);
  g_assert_true (sftp_trust (uri, print, &error));
  g_assert_no_error (error);
  g_assert_cmpint (sftp_connect (uri, NULL, &again, NULL, &error), ==,
                   SFTP_CONNECTED);
  g_assert_no_error (error);
  g_assert_null (again);
  g_assert_true (sftp_is_connected (uri));
  sftp_disconnect (uri);
  g_assert_false (sftp_is_connected (uri));

  path = known_hosts_path ();
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  wrong = g_strdup (text);
  {
    gchar *end = strrchr (wrong, '\n');

    end[-6] = end[-6] == 'A' ? 'B' : 'A';
  }
  g_assert_true (g_file_set_contents (path, wrong, -1, NULL));
  g_assert_cmpint (sftp_connect (uri, NULL, &again, NULL, &error), ==,
                   SFTP_FAILED);
  g_assert_nonnull (strstr (error->message, "NOT the one known"));
  g_clear_error (&error);
  g_assert_null (again);
  g_assert_true (g_file_set_contents (path, text, -1, NULL));
  g_free (wrong);
  g_free (text);
  g_free (path);
  g_free (print);
  g_free (uri);
}

static gint
by_name (gconstpointer a, gconstpointer b)
{
  return strcmp ((*(McEntry *const *) a)->name, (*(McEntry *const *) b)->name);
}

static void
test_list (void)
{
  const McVfs *vfs = sftp_vfs ();
  gchar     *uri = remote ("tree"), *path = local ("tree"), *to;
  GPtrArray *found;
  McEntry   *entry;
  GError    *error = NULL;
  guint      i;

  g_assert_cmpint (g_mkdir (path, 0755), ==, 0);
  to = g_build_filename (path, "folder", NULL);
  g_assert_cmpint (g_mkdir (to, 0755), ==, 0);
  g_free (to);
  to = g_build_filename (path, "\xc3\xa8 #%.txt", NULL);
  g_assert_true (g_file_set_contents (to, "12345", -1, NULL));
  g_free (to);
  to = g_build_filename (path, ".hidden", NULL);
  g_assert_true (g_file_set_contents (to, "", -1, NULL));
  g_free (to);
  to = g_build_filename (path, "way", NULL);
  g_assert_cmpint (symlink ("folder", to), ==, 0);
  g_free (to);
  to = g_build_filename (path, "lost", NULL);
  g_assert_cmpint (symlink ("nowhere", to), ==, 0);
  g_free (to);

  found = vfs->list (uri, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (found->len, ==, 5);
  g_ptr_array_sort (found, by_name);
#define AT(n) ((McEntry *) found->pdata[n])
  g_assert_cmpstr (AT (0)->name, ==, ".hidden");
  g_assert_true (AT (0)->is_hidden);
  g_assert_true (AT (1)->is_dir && !AT (1)->is_symlink);
  g_assert_true (!AT (2)->is_dir && AT (2)->is_symlink);
  g_assert_true (AT (3)->is_dir && AT (3)->is_symlink);
  g_assert_cmpuint (AT (4)->size, ==, 5);
  g_assert_cmpint (AT (4)->mtime, >, 1700000000);
  g_assert_cmpuint (AT (4)->mode & 0600, ==, 0600);
  /* The URI of each leads to it. */
  for (i = 0; i < found->len; i++)
    {
      entry = vfs->stat (AT (i)->uri, NULL, &error);
      g_assert_no_error (error);
      g_assert_cmpstr (entry->name, ==, AT (i)->name);
      g_assert_cmpint (entry->is_dir, ==, AT (i)->is_dir);
      mc_entry_free (entry);
    }
  g_ptr_array_unref (found);
  g_free (uri);
  uri = remote ("missing");
  g_assert_null (vfs->list (uri, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  g_assert_null (vfs->stat (uri, NULL, NULL));
  g_free (path);
  g_free (uri);
}

/* A few megabytes there and back through the program's own copy, with their
 * date; never over a file unasked; and in its place when asked. */
static void
test_copy (void)
{
  McOpContext ctx = { 0 };
  gsize       size = 5 * 1024 * 1024 + 77, i, n;
  guchar     *data = g_malloc (size);
  gchar      *here = g_build_filename (scratch, "big.bin", NULL), *back;
  gchar      *here_uri = g_filename_to_uri (here, NULL, NULL);
  gchar      *there = remote (""), *path = local ("big.bin"), *text;
  gchar      *back_dir = g_build_filename (scratch, "back", NULL), *back_uri;
  gchar      *there_file = remote ("big.bin");
  GFile      *file = g_file_new_for_path (here);
  GStatBuf    st;
  GError     *error = NULL;

  for (i = 0; i < size; i++)
    data[i] = (guchar) ((i * 2654435761u) >> 13);
  g_assert_true (g_file_set_contents (here, (gchar *) data, (gssize) size,
                                      NULL));
  g_file_set_attribute_uint64 (file, "time::modified", 1600000000, 0, NULL,
                               NULL);
  g_object_unref (file);
  g_assert_true (mc_op_copy (here_uri, there, NULL, &ctx, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_get_contents (path, &text, &n, NULL));
  g_assert_cmpmem (text, n, data, size);
  g_free (text);
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mtime, ==, 1600000000);

  g_mkdir (back_dir, 0755);
  back_uri = g_filename_to_uri (back_dir, NULL, NULL);
  g_assert_true (mc_op_copy (there_file, back_uri, NULL, &ctx, &error));
  g_assert_no_error (error);
  back = g_build_filename (back_dir, "big.bin", NULL);
  g_assert_true (g_file_get_contents (back, &text, &n, NULL));
  g_assert_cmpmem (text, n, data, size);
  g_free (text);
  g_assert_cmpint (g_stat (back, &st), ==, 0);
  g_assert_cmpint (st.st_mtime, ==, 1600000000);

  /* Asked to replace it: whole, with the rights it had. */
  g_assert_cmpint (g_chmod (path, 0600), ==, 0);
  g_assert_true (g_file_set_contents (here, "short", -1, NULL));
  ctx.overwrite = TRUE;
  g_assert_true (mc_op_copy (here_uri, there, NULL, &ctx, &error));
  g_assert_no_error (error);
  check_file ("big.bin", "short");
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);
  /* Not asked: as it was. */
  g_assert_null (sftp_vfs ()->open_write (there_file, FALSE, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  check_file ("big.bin", "short");
  g_free (back);
  g_free (back_uri);
  g_free (back_dir);
  g_free (there_file);
  g_free (path);
  g_free (there);
  g_free (here_uri);
  g_free (here);
  g_free (data);
}

static void
test_changes (void)
{
  const McVfs *vfs = sftp_vfs ();
  gchar  *folder = remote ("new"), *inside = remote ("new/one");
  gchar  *other = remote ("other"), *path = local ("new/one"), *gone;
  GError *error = NULL;

  g_assert_true (vfs->make_directory (folder, NULL, &error));
  g_assert_no_error (error);
  g_assert_false (vfs->make_directory (folder, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_true (g_file_set_contents (path, "1", -1, NULL));
  g_assert_false (vfs->remove (folder, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY);
  g_clear_error (&error);
  g_assert_true (vfs->rename (inside, "two \xc3\xa8", NULL, &error));
  g_assert_no_error (error);
  check_file ("new/two \xc3\xa8", "1");
  g_free (inside);
  inside = remote ("new/two \xc3\xa8");
  g_free (path);
  path = local ("other");
  g_assert_true (g_file_set_contents (path, "2", -1, NULL));
  g_assert_false (vfs->move (inside, other, FALSE, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  check_file ("other", "2");
  g_assert_true (vfs->move (inside, other, TRUE, NULL, &error));
  g_assert_no_error (error);
  check_file ("other", "1");
  g_assert_true (vfs->remove (other, NULL, &error));
  g_assert_true (vfs->remove (folder, NULL, &error));
  g_assert_no_error (error);
  gone = local ("new");
  g_assert_false (g_file_test (gone, G_FILE_TEST_EXISTS));
  g_free (gone);
  /* The link, and not the folder it leads to. */
  gone = local ("link");
  g_assert_cmpint (symlink ("tree", gone), ==, 0);
  g_free (other);
  other = remote ("link");
  g_assert_true (vfs->remove (other, NULL, &error));
  g_free (gone);
  gone = local ("tree");
  g_assert_true (g_file_test (gone, G_FILE_TEST_IS_DIR));
  g_free (gone);
  g_free (path);
  g_free (other);
  g_free (inside);
  g_free (folder);
}

static gpointer
read_all (gpointer uri)
{
  GInputStream *in = sftp_vfs ()->open_read (uri, NULL, NULL);
  GChecksum    *sum = g_checksum_new (G_CHECKSUM_SHA1);
  gchar         block[30000], *text;
  gssize        n;

  g_assert_nonnull (in);
  while ((n = g_input_stream_read (in, block, sizeof block, NULL, NULL)) > 0)
    g_checksum_update (sum, (guchar *) block, n);
  g_assert_cmpint (n, ==, 0);
  g_object_unref (in);
  text = g_strdup (g_checksum_get_string (sum));
  g_checksum_free (sum);
  return text;
}

/* Many at once on the same connection. */
static void
test_together (void)
{
  gchar   *path = local ("shared"), *uri = remote ("shared");
  gchar   *folder = remote ("tree"), *data = g_malloc (3000000), *expected;
  GThread *threads[4];
  gint     i;

  for (i = 0; i < 3000000; i++)
    data[i] = (gchar) (i * 31 >> 3);
  g_assert_true (g_file_set_contents (path, data, 3000000, NULL));
  expected = g_compute_checksum_for_data (G_CHECKSUM_SHA1, (guchar *) data,
                                          3000000);
  for (i = 0; i < 4; i++)
    threads[i] = g_thread_new ("read", read_all, uri);
  for (i = 0; i < 20; i++)
    {
      GPtrArray *found = sftp_vfs ()->list (folder, NULL, NULL);

      g_assert_nonnull (found);
      g_assert_cmpuint (found->len, ==, 5);
      g_ptr_array_unref (found);
    }
  for (i = 0; i < 4; i++)
    {
      gchar *sum = g_thread_join (threads[i]);

      g_assert_cmpstr (sum, ==, expected);
      g_free (sum);
    }
  g_free (expected);
  g_free (data);
  g_free (folder);
  g_free (uri);
  g_free (path);
}

static gboolean
stop_it (gpointer cancellable)
{
  g_cancellable_cancel (cancellable);
  return G_SOURCE_REMOVE;
}

static gpointer
stop_soon (gpointer cancellable)
{
  g_usleep (300000);
  stop_it (cancellable);
  return NULL;
}

/* The server is stopped with SIGSTOP by the script: Cancel gets out of it,
 * and when it is back all works again. */
static void
test_silent (void)
{
  gchar        *uri = remote ("tree");
  GCancellable *cancellable = g_cancellable_new ();
  GThread      *thread;
  GPtrArray    *found;
  GError       *error = NULL;
  gint64        began = g_get_monotonic_time ();
  gint          status = 1;

  g_assert_true (g_spawn_command_line_sync (g_getenv ("MC_TEST_SFTP_FREEZE"),
                                            NULL, NULL, &status, NULL));
  g_assert_cmpint (status, ==, 0);
  thread = g_thread_new ("stop", stop_soon, cancellable);
  g_assert_null (sftp_vfs ()->list (uri, cancellable, &error));
  g_thread_join (thread);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_assert_cmpint (g_get_monotonic_time () - began, <, 8 * G_USEC_PER_SEC);
  g_assert_true (g_spawn_command_line_sync (g_getenv ("MC_TEST_SFTP_THAW"),
                                            NULL, NULL, &status, NULL));
  found = sftp_vfs ()->list (uri, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (found->len, ==, 5);
  g_ptr_array_unref (found);
  g_object_unref (cancellable);
  g_free (uri);
}

/* The connection falls between one command and another: made again. */
static void
test_lost (void)
{
  gchar     *uri = remote ("tree"), *path = remote ("shared");
  GPtrArray *found;
  GInputStream *in = sftp_vfs ()->open_read (path, NULL, NULL);
  gchar      block[100];
  GError    *error = NULL;
  gint       status = 1;

  g_assert_nonnull (in);
  g_assert_true (g_spawn_command_line_sync (g_getenv ("MC_TEST_SFTP_CUT"),
                                            NULL, NULL, &status, NULL));
  g_assert_cmpint (status, ==, 0);
  g_usleep (200000);
  /* The file that was open is lost, and says so. */
  while (g_input_stream_read (in, block, sizeof block, NULL, &error) > 0)
    ;
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_object_unref (in);
  found = sftp_vfs ()->list (uri, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (found->len, ==, 5);
  g_ptr_array_unref (found);
  g_free (path);
  g_free (uri);
}

static SftpAnswer
with_key (const gchar *uri, const gchar *name, const gchar *password,
          GError **error)
{
  gchar     *path = g_build_filename (g_getenv ("MC_TEST_SFTP_KEYS"), name,
                                      NULL);
  SftpAnswer answer;

  g_clear_error (error);
  sftp_disconnect (uri);
  sftp_set_key (uri, path);
  answer = sftp_connect (uri, password, NULL, NULL, error);
  g_free (path);
  return answer;
}

/* No key chosen and no agent, and the key of ~/.ssh is closed by a password:
 * that is the password asked for, and it gets in. */
static void
test_locked_usual_key (void)
{
  gchar  *uri = remote ("tree");
  gchar  *usual = g_build_filename (g_getenv ("MC_TEST_SSH_DIR"), "id_ed25519",
                                    NULL);
  gchar  *aside = g_strconcat (usual, ".aside", NULL);
  gchar  *locked = g_build_filename (g_getenv ("MC_TEST_SFTP_KEYS"), "locked",
                                     NULL);
  gchar  *text = NULL;
  GError *error = NULL;

  sftp_disconnect (uri);
  sftp_set_key (uri, "");
  g_assert_cmpint (g_rename (usual, aside), ==, 0);
  g_assert_true (g_file_get_contents (locked, &text, NULL, NULL));
  g_assert_true (g_file_set_contents (usual, text, -1, NULL));
  g_free (text);

  /* As it always was, for who did not ask: the key is not tried. */
  g_assert_cmpint (sftp_connect (uri, NULL, NULL, NULL, &error), ==,
                   SFTP_FAILED);
  g_clear_error (&error);
  sftp_use_locked_keys (TRUE);
  g_assert_cmpint (sftp_connect (uri, NULL, NULL, NULL, &error), ==,
                   SFTP_ASKS_PASSWORD);
  g_assert_cmpstr (error->message, ==,
                   "The key “id_ed25519” asks for its password");
  g_clear_error (&error);
  g_assert_cmpint (sftp_connect (uri, "not this", NULL, NULL, &error), ==,
                   SFTP_ASKS_PASSWORD);
  g_assert_nonnull (strstr (error->message,
                            "That is not the password of the key “id_ed25519”"));
  g_clear_error (&error);
  /* Nothing typed: not the key. This server takes no passwords. */
  g_assert_cmpint (sftp_connect (uri, "", NULL, NULL, &error), ==, SFTP_FAILED);
  g_assert_cmpstr (error->message, ==, "The server does not take passwords");
  g_clear_error (&error);
  /* Given up: the key is offered again. */
  sftp_disconnect (uri);
  g_assert_cmpint (sftp_connect (uri, NULL, NULL, NULL, &error), ==,
                   SFTP_ASKS_PASSWORD);
  g_clear_error (&error);
  g_assert_false (sftp_is_connected (uri));
  g_assert_cmpint (sftp_connect (uri, "made up", NULL, NULL, &error), ==,
                   SFTP_CONNECTED);
  g_assert_no_error (error);
  g_assert_true (sftp_is_connected (uri));

  sftp_disconnect (uri);
  sftp_use_locked_keys (FALSE);
  g_assert_cmpint (g_rename (aside, usual), ==, 0);
  g_assert_cmpint (sftp_connect (uri, NULL, NULL, NULL, &error), ==,
                   SFTP_CONNECTED);
  g_free (locked);
  g_free (aside);
  g_free (usual);
  g_free (uri);
}

/* A key that was chosen: that one, though those of ~/.ssh would do. */
static void
test_chosen_key (void)
{
  gchar     *uri = remote ("tree"), *path;
  GPtrArray *found;
  GError    *error = NULL;
  static const gchar *const locked[] = { "locked", "locked-pem" };
  guint      i;

  g_assert_cmpint (with_key (uri, "open key", NULL, &error), ==,
                   SFTP_CONNECTED);
  g_assert_cmpint (with_key (uri, "stranger", NULL, &error), ==, SFTP_FAILED);
  g_assert_cmpstr (error->message, ==,
                   "The server does not accept the key “stranger”");
  g_assert_cmpint (sftp_lock ()->state (uri), ==, MC_LOCK_NONE);
  g_assert_cmpint (with_key (uri, "locked.pub", NULL, &error), ==, SFTP_FAILED);
  g_assert_nonnull (strstr (error->message, "public half"));
  g_assert_cmpint (with_key (uri, "missing", NULL, &error), ==, SFTP_FAILED);
  g_assert_error (error, G_FILE_ERROR, G_FILE_ERROR_NOENT);
  path = g_build_filename (g_getenv ("MC_TEST_SFTP_KEYS"), "putty.ppk", NULL);
  g_assert_true (g_file_set_contents (path, "PuTTY-User-Key-File-3: x\n", -1,
                                      NULL));
  g_assert_cmpint (with_key (uri, "putty.ppk", NULL, &error), ==, SFTP_FAILED);
  g_assert_nonnull (strstr (error->message, "PuTTYgen"));
  g_assert_true (g_file_set_contents (path, "a letter\n", -1, NULL));
  g_assert_cmpint (with_key (uri, "putty.ppk", NULL, &error), ==, SFTP_FAILED);
  g_assert_nonnull (strstr (error->message, "not a private key"));
  g_free (path);

  for (i = 0; i < G_N_ELEMENTS (locked); i++)
    {
      g_assert_cmpint (with_key (uri, locked[i], NULL, &error), ==,
                       SFTP_ASKS_PASSWORD);
      g_assert_nonnull (strstr (error->message, "asks for its password"));
      g_clear_error (&error);
      g_assert_cmpint (sftp_lock ()->state (uri), ==, MC_LOCK_ALL);
      g_assert_false (sftp_lock ()->unlock (uri, "not this", NULL, &error));
      g_assert_cmpstr (error->message, ==, "The password is not right");
      g_clear_error (&error);
      g_assert_cmpint (sftp_lock ()->state (uri), ==, MC_LOCK_ALL);
      sftp_lock ()->unlock (uri, "made up", NULL, &error);
      g_assert_no_error (error);
      found = sftp_vfs ()->list (uri, NULL, &error);
      g_assert_no_error (error);
      g_assert_cmpuint (found->len, ==, 5);
      g_ptr_array_unref (found);
    }
  /* None chosen: as before. */
  sftp_disconnect (uri);
  sftp_set_key (uri, "");
  g_assert_cmpint (sftp_connect (uri, NULL, NULL, NULL, &error), ==,
                   SFTP_CONNECTED);
  g_free (uri);
}

/* A server where the keys here are not good. */
static void
test_password (void)
{
  const gchar *uri = g_getenv ("MC_TEST_SFTP_PASSWORD_URI");
  GPtrArray   *found;
  GCancellable *stopped = g_cancellable_new ();
  gchar       *print = NULL;
  GError      *error = NULL;

  g_assert_cmpint (sftp_connect (uri, NULL, &print, NULL, &error), ==,
                   SFTP_NEW_SERVER);
  g_clear_error (&error);
  g_assert_true (sftp_trust (uri, print, &error));
  g_assert_null (sftp_vfs ()->list (uri, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
  g_clear_error (&error);
  g_assert_cmpint (sftp_lock ()->state (uri), ==, MC_LOCK_ALL);
  /* Known by now: the server is not even asked, or this would be stopped. */
  g_cancellable_cancel (stopped);
  g_assert_null (sftp_vfs ()->list (uri, stopped, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
  g_clear_error (&error);
  g_assert_false (sftp_lock ()->unlock (uri, "not this", stopped, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_assert_cmpint (sftp_lock ()->state (uri), ==, MC_LOCK_ALL);
  g_object_unref (stopped);
  g_assert_false (sftp_lock ()->unlock (uri, "not this", NULL, &error));
  g_assert_cmpstr (error->message, ==, "The password is not right");
  g_clear_error (&error);
  g_assert_cmpint (sftp_lock ()->state (uri), ==, MC_LOCK_ALL);
  sftp_lock ()->unlock (uri, g_getenv ("MC_TEST_SFTP_PASSWORD"), NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpint (sftp_lock ()->state (uri), ==, MC_LOCK_NONE);
  found = sftp_vfs ()->list (uri, NULL, &error);
  g_assert_no_error (error);
  g_ptr_array_unref (found);
  /* Forgotten with the connection. */
  sftp_disconnect (uri);
  g_assert_null (sftp_vfs ()->list (uri, NULL, &error));
  g_assert_cmpint (sftp_lock ()->state (uri), ==, MC_LOCK_ALL);
  g_clear_error (&error);
  g_free (print);
}

/* As OpenSSH does to who has failed too many times. */
static gpointer
turn_away (gpointer listener)
{
  static const gchar word[] = "Not allowed at this time\r\n";
  GSocketConnection *conn = g_socket_listener_accept (listener, NULL, NULL,
                                                      NULL);

  g_output_stream_write_all (g_io_stream_get_output_stream (G_IO_STREAM (conn)),
                             word, strlen (word), NULL, NULL, NULL);
  /* What the other says is read, or closing would throw the word away. */
  g_socket_shutdown (g_socket_connection_get_socket (conn), FALSE, TRUE, NULL);
  {
    gchar said[256];

    while (g_input_stream_read (g_io_stream_get_input_stream (
                                    G_IO_STREAM (conn)),
                                said, sizeof said, NULL, NULL) > 0)
      ;
  }
  g_object_unref (conn);
  return NULL;
}

static void
test_turned_away (void)
{
  GSocketListener *listener = g_socket_listener_new ();
  guint16          port = g_socket_listener_add_any_inet_port (listener, NULL,
                                                               NULL);
  GThread         *thread = g_thread_new ("door", turn_away, listener);
  gchar           *uri = g_strdup_printf ("sftp://u@127.0.0.1:%u/", port);
  GError          *error = NULL;

  g_assert_cmpint (sftp_connect (uri, NULL, NULL, NULL, &error), ==,
                   SFTP_FAILED);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CONNECTION_REFUSED);
  g_clear_error (&error);
  g_thread_join (thread);
  g_object_unref (listener);
  g_free (uri);
}

/* Nobody answers there. */
static void
test_nobody (void)
{
  GError *error = NULL;

  g_assert_cmpint (sftp_connect ("sftp://u@127.0.0.1:1/", NULL, NULL, NULL,
                                 &error), ==, SFTP_FAILED);
  g_assert_nonnull (error);
  g_clear_error (&error);
}

int
main (int argc, char **argv)
{
  gint status;

  g_test_init (&argc, &argv, NULL);
  scratch = g_dir_make_tmp ("mc-sftp-XXXXXX", NULL);
  base = g_getenv ("MC_TEST_SFTP");
  root = g_getenv ("MC_TEST_SFTP_ROOT");
  mc_vfs_register (sftp_vfs ());
  mc_vfs_register_lock (sftp_vfs (), sftp_lock ());
  mc_vfs_register_batch (sftp_vfs (), sftp_batch ());
  g_test_add_func ("/sftp/known-servers", test_known);
  g_test_add_func ("/sftp/add-known", test_add);
  g_test_add_func ("/sftp/addresses", test_addresses);
  g_test_add_func ("/sftp/nobody", test_nobody);
  g_test_add_func ("/sftp/turned-away", test_turned_away);
  if (base != NULL)
    {
      g_test_add_func ("/sftp/server-key", test_server_key);
      g_test_add_func ("/sftp/list", test_list);
      g_test_add_func ("/sftp/copy", test_copy);
      g_test_add_func ("/sftp/changes", test_changes);
      g_test_add_func ("/sftp/together", test_together);
      g_test_add_func ("/sftp/silent", test_silent);
      g_test_add_func ("/sftp/lost", test_lost);
      g_test_add_func ("/sftp/chosen-key", test_chosen_key);
      g_test_add_func ("/sftp/locked-usual-key", test_locked_usual_key);
    }
  if (g_getenv ("MC_TEST_SFTP_PASSWORD_URI") != NULL)
    g_test_add_func ("/sftp/password", test_password);
  status = g_test_run ();
#ifdef G_OS_UNIX
  {
    const gchar *away[] = { "rm", "-rf", "--", scratch, NULL };

    g_spawn_sync (NULL, (gchar **) away, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                  NULL, NULL, NULL, NULL);
  }
#endif
  g_free (scratch);
  return status;
}
