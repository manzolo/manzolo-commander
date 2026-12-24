/* test-archive-store.c - archives changed, and read back by the system's own
 * library: what stays is as it was, what fails changes nothing. */
#include <archive.h>
#include <archive_entry.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <string.h>

#include "archive-store.h"

static gchar *root;

static gchar *
path_of (const gchar *name)
{
  return g_build_filename (root, name, NULL);
}

/* ---- made and read here, not with what is tried ------------------------------- */

typedef struct {
  const gchar *path;            /* a "/" at the end: a folder */
  const gchar *content;         /* of a link: "-> target"; "=> first": shares
                                 * the contents of that one */
} Item;

static const Item usual[] = {
  { "a.txt", "alpha" }, { "dir/", NULL }, { "dir/b.txt", "beta" },
  { "dir/perché.txt", "gamma" }, { "implied/deep/c.txt", "delta" },
  { "link", "-> dir/b.txt" }, { NULL }
};

static struct archive *
writer_for (const gchar *name)
{
  struct archive *a = archive_write_new ();

  if (g_str_has_suffix (name, ".7z"))
    archive_write_set_format_7zip (a);
  else if (strstr (name, ".tar") != NULL)
    {
      archive_write_set_format_pax_restricted (a);
      if (g_str_has_suffix (name, ".gz"))
        archive_write_add_filter_gzip (a);
      if (g_str_has_suffix (name, ".xz"))
        archive_write_add_filter_xz (a);
      if (g_str_has_suffix (name, ".bz2"))
        archive_write_add_filter_bzip2 (a);
      if (g_str_has_suffix (name, ".zst"))
        archive_write_add_filter_zstd (a);
      if (g_str_has_suffix (name, ".lz4"))
        archive_write_add_filter_lz4 (a);
    }
  else if (g_str_has_suffix (name, ".cpio"))
    archive_write_set_format_cpio_newc (a);
  else
    {
      archive_write_set_format_zip (a);
      archive_write_set_options (a, "zip:hdrcharset=UTF-8");
    }
  return a;
}

static void
make (const gchar *name, const Item *items)
{
  gchar          *path = path_of (name);
  struct archive *a = writer_for (name);
  int             fd = g_open (path, O_CREAT | O_TRUNC | O_RDWR
#ifdef O_BINARY
                                         | O_BINARY
#endif
                               , 0640);

  g_assert_cmpint (archive_write_open_fd (a, fd), ==, ARCHIVE_OK);
  for (; items->path != NULL; items++)
    {
      struct archive_entry *e = archive_entry_new ();
      gsize                 n = 0;

      archive_entry_set_pathname_utf8 (e, items->path);
      archive_entry_set_mtime (e, 1600000000, 0);
      archive_entry_set_perm (e, 0750);
      if (g_str_has_suffix (items->path, "/"))
        archive_entry_set_filetype (e, AE_IFDIR);
      else if (g_str_has_prefix (items->content, "-> "))
        {
          archive_entry_set_filetype (e, AE_IFLNK);
          archive_entry_set_symlink_utf8 (e, items->content + 3);
        }
      else
        {
          archive_entry_set_filetype (e, AE_IFREG);
          if (g_str_has_prefix (items->content, "=> "))
            archive_entry_set_hardlink_utf8 (e, items->content + 3);
          else
            n = strlen (items->content);
        }
      archive_entry_set_size (e, n);
      g_assert_cmpint (archive_write_header (a, e), ==, ARCHIVE_OK);
      if (n > 0)
        g_assert_cmpint (archive_write_data (a, items->content, n), ==, n);
      archive_entry_free (e);
    }
  g_assert_cmpint (archive_write_close (a), ==, ARCHIVE_OK);
  archive_write_free (a);
  g_close (fd, NULL);
  g_free (path);
}

static gint
by_text (gconstpointer a, gconstpointer b)
{
  return strcmp (*(gchar *const *) a, *(gchar *const *) b);
}

/* "path=content" of each, sorted, on one line; dates and rights that are
 * not those of make() are said. */
static gchar *
read_back (const gchar *name)
{
  gchar                *path = path_of (name);
  struct archive       *a = archive_read_new ();
  struct archive_entry *e;
  GPtrArray            *all = g_ptr_array_new_with_free_func (g_free);
  gchar                *text;
  int                   fd = g_open (path, O_RDONLY
#ifdef O_BINARY
                                         | O_BINARY
#endif
                                     , 0);
  int                   r;

  archive_read_support_filter_all (a);
  archive_read_support_format_all (a);
  g_assert_cmpint (archive_read_open_fd (a, fd, 4096), ==, ARCHIVE_OK);
  while ((r = archive_read_next_header (a, &e)) == ARCHIVE_OK)
    {
      gchar    content[64] = "";
      gboolean old = archive_entry_mtime (e) == 1600000000;

      if (archive_entry_filetype (e) == AE_IFLNK)
        g_snprintf (content, sizeof content, "-> %s",
                    archive_entry_symlink_utf8 (e));
      else
        archive_read_data (a, content, sizeof content - 1);
      g_ptr_array_add (all, g_strdup_printf (
          "%s=%s%s", archive_entry_pathname_utf8 (e), content,
          old ? "" : " (new)"));
    }
  g_assert_cmpint (r, ==, ARCHIVE_EOF);
  archive_read_free (a);
  g_close (fd, NULL);
  g_ptr_array_sort (all, by_text);
  g_ptr_array_add (all, NULL);
  text = g_strjoinv (" ", (gchar **) all->pdata);
  g_ptr_array_unref (all);
  g_free (path);
  return text;
}

#define HAS(name, expected) \
  G_STMT_START { \
    gchar *has_ = read_back (name); \
    g_assert_cmpstr (has_, ==, expected); \
    g_free (has_); \
  } G_STMT_END

static Store *
open_store (const gchar *name)
{
  gchar  *path = path_of (name);
  GError *error = NULL;
  Store  *store = store_open (path, NULL, &error);

  g_assert_no_error (error);
  g_free (path);
  return store;
}

/* A file outside, to be put in. */
static gchar *
spool (const gchar *content)
{
  static guint n;
  gchar       *name = g_strdup_printf ("spool-%u", n++);
  gchar       *path = path_of (name);

  g_assert_true (g_file_set_contents (path, content, -1, NULL));
  g_free (name);
  return path;
}

static void
put (Store *store, const gchar *path, const gchar *content, gboolean overwrite)
{
  gchar  *file = spool (content);
  GError *error = NULL;

  store_put_file (store, path, file, overwrite, &error);
  g_assert_no_error (error);
  g_free (file);
}

static gchar *
content_of (Store *store, const gchar *path, Reader **kept)
{
  GError       *error = NULL;
  Node         *node = store_follow (store, store_find (store, path));
  GInputStream *in = store_read (store, node, kept, NULL, &error);
  gchar         buffer[64] = "";
  gsize         n;

  g_assert_no_error (error);
  g_assert_true (g_input_stream_read_all (in, buffer, sizeof buffer - 1, &n,
                                          NULL, &error));
  g_input_stream_close (in, NULL, NULL);
  g_object_unref (in);
  return g_strdup (buffer);
}

#define CONTAINS(store, path, expected, kept) \
  G_STMT_START { \
    gchar *content_ = content_of (store, path, kept); \
    g_assert_cmpstr (content_, ==, expected); \
    g_free (content_); \
  } G_STMT_END

/* Nothing but the archives is left in the folder. */
static void
no_leftovers (void)
{
  GDir        *dir = g_dir_open (root, 0, NULL);
  const gchar *name;

  while ((name = g_dir_read_name (dir)) != NULL)
    if (g_str_has_prefix (name, ".mc-part") || g_str_has_prefix (name, "spool"))
      g_error ("left behind: %s", name);
  g_dir_close (dir);
}

/* ---- the tests ------------------------------------------------------------------ */

static void
test_read (void)
{
  Store  *store;
  Node   *node;
  Reader *kept = NULL;

  make ("read.tar.gz", usual);
  store = open_store ("read.tar.gz");
  g_assert_null (store_read_only (store));
  node = store_find (store, "dir/b.txt");
  g_assert_cmpuint (node->size, ==, 4);
  g_assert_cmpint (node->mtime, ==, 1600000000);
  g_assert_cmpuint (node->mode, ==, 0750);
  g_assert_nonnull (store_find (store, "implied/deep")->children);
  g_assert_null (store_find (store, "nothing"));
  g_assert_null (store_find (store, "a.txt/x"));
  g_assert_true (store_find (store, "") == store_find (store, "/"));
  CONTAINS (store, "a.txt", "alpha", NULL);
  CONTAINS (store, "link", "beta", NULL);
  /* forwards with one reader, and backwards with another */
  CONTAINS (store, "a.txt", "alpha", &kept);
  g_assert_nonnull (kept);
  CONTAINS (store, "dir/perché.txt", "gamma", &kept);
  CONTAINS (store, "implied/deep/c.txt", "delta", &kept);
  CONTAINS (store, "dir/b.txt", "beta", &kept);
  CONTAINS (store, "dir/b.txt", "beta", &kept);
  reader_free (kept);
  store_free (store);
}

static void
test_change (gconstpointer data)
{
  const gchar *name = data;
  Store       *store;
  GError      *error = NULL;
  gchar       *path = path_of (name);
  GStatBuf     before, after;

  make (name, usual);
  g_stat (path, &before);
  store = open_store (name);
  g_assert_cmpstr (store_read_only (store), ==, NULL);
  put (store, "dir/new è 日本.txt", "omega", FALSE);
  put (store, "a.txt", "alpha two", TRUE);
  g_assert_true (store_make_folder (store, "made", &error));
  g_assert_true (store_make_folder (store, "made/in", &error));
  put (store, "made/in/x", "", FALSE);
  g_assert_true (store_remove (store, "dir/b.txt", &error));
  g_assert_true (store_move (store, "implied/deep", "dir/moved", FALSE,
                             &error));
  g_assert_true (store_is_changed (store));
  CONTAINS (store, "a.txt", "alpha two", NULL);
  CONTAINS (store, "dir/moved/c.txt", "delta", NULL);
  g_assert_true (store_commit (store, NULL, &error));
  g_assert_no_error (error);
  store_free (store);
  HAS (name, "a.txt=alpha two (new) dir/= dir/moved/c.txt=delta "
             "dir/new è 日本.txt=omega (new) dir/perché.txt=gamma "
             "implied/= (new) link=-> dir/b.txt made/= (new) "
             "made/in/= (new) made/in/x= (new)");
  g_stat (path, &after);
  g_assert_cmpuint (after.st_mode, ==, before.st_mode);
  /* and once more, on what was written here */
  store = open_store (name);
  g_assert_cmpstr (store_read_only (store), ==, NULL);
  CONTAINS (store, "dir/new è 日本.txt", "omega", NULL);
  CONTAINS (store, "dir/perché.txt", "gamma", NULL);
  store_free (store);
  no_leftovers ();
  g_free (path);
}

/* What is refused changes nothing, not even in the store. */
static void
test_refused (void)
{
  Store  *store;
  GError *error = NULL;
  gchar  *file;

  make ("refused.zip", usual);
  store = open_store ("refused.zip");
  file = spool ("x");
  g_assert_false (store_put_file (store, "a.txt", file, FALSE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_false (store_put_file (store, "dir", file, TRUE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_false (store_put_file (store, "no/such", file, TRUE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  g_assert_false (store_remove (store, "dir", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY);
  g_clear_error (&error);
  g_assert_false (store_remove (store, "", &error));
  g_clear_error (&error);
  g_assert_false (store_make_folder (store, "dir", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_false (store_move (store, "dir", "dir/in", FALSE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  g_assert_false (store_move (store, "a.txt", "dir/b.txt", FALSE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_assert_false (store_is_changed (store));
  g_unlink (file);
  g_free (file);
  store_free (store);
}

/* Those that could not be written again as they were are only read. */
static void
test_read_only (void)
{
  static const Item shares[] = {
    { "one", "alpha" }, { "two", "=> one" }, { NULL }
  };
  static const Item escapes[] = {
    { "../out", "alpha" }, { "in", "beta" }, { NULL }
  };
  static const Item again[] = {
    { "dir/", NULL }, { "a", "old" }, { "b", "beta" }, { "a", "new" }, { NULL }
  };
  static const Item both[] = {
    { "a", "a file" }, { "a/", NULL }, { "a/b", "beta" }, { NULL }
  };
  static const Item under[] = {
    { "a", "a file" }, { "a/b", "beta" }, { NULL }
  };
  static const Item twice[] = {
    { "dir/", NULL }, { "dir/a", "alpha" }, { "dir/", NULL }, { NULL }
  };
  static const Item one[] = { { "a", "alpha" }, { NULL } };
  static const struct { const gchar *name; const Item *items; } kinds[] = {
    { "shares.tar", shares }, { "escapes.tar", escapes }, { "a.cpio", one },
    { "document.odt", one }, { "a.tar.lz4", one },
    { "again.tar", again }, { "both.tar", both }, { "under.tar", under },
  };
  guint  i;
  Store *store;

  for (i = 0; i < G_N_ELEMENTS (kinds); i++)
    {
      GError *error = NULL;

      make (kinds[i].name, kinds[i].items);
      store = open_store (kinds[i].name);
      g_test_message ("%s: %s", kinds[i].name, store_read_only (store));
      g_assert_nonnull (store_read_only (store));
      g_assert_false (store_make_folder (store, "made", &error));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_READ_ONLY);
      g_clear_error (&error);
      store_free (store);
    }
  /* What is seen is the last one; a folder said twice is one folder. */
  store = open_store ("again.tar");
  CONTAINS (store, "a", "new", NULL);
  store_free (store);
  make ("twice.tar", twice);
  store = open_store ("twice.tar");
  g_assert_cmpstr (store_read_only (store), ==, NULL);
  store_free (store);
  store = open_store ("shares.tar");
  CONTAINS (store, "two", "alpha", NULL);
  store_free (store);
  store = open_store ("escapes.tar");
  g_assert_null (store_find (store, "out"));
  g_assert_cmpuint (g_hash_table_size (store_find (store, "")->children), ==,
                    1);
  store_free (store);
}

/* An archive cut short, one that is none, one that is not there. */
static void
test_damaged (void)
{
  gchar  *path = path_of ("cut.tar"), *bytes;
  gsize   n;
  GError *error = NULL;
  Store  *store;

  make ("cut.tar", usual);
  g_assert_true (g_file_get_contents (path, &bytes, &n, NULL));
  g_assert_true (g_file_set_contents (path, bytes, 512 * 5 + 100, NULL));
  store = store_open (path, NULL, &error);
  g_assert_nonnull (store);
  g_assert_nonnull (store_read_only (store));
  store_free (store);
  g_assert_true (g_file_set_contents (path, "just a text, no archive", -1,
                                      NULL));
  g_assert_null (store_open (path, NULL, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_unlink (path);
  g_assert_null (store_open (path, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);
  g_free (bytes);
  g_free (path);
}

/* Stopped, or changed by somebody else: the archive is as it was. */
static void
test_commit_fails (void)
{
  gchar        *path = path_of ("fails.zip"), *before, *after, *file;
  gsize         n_before, n_after;
  GCancellable *cancellable = g_cancellable_new ();
  GError       *error = NULL;
  Store        *store;

  make ("fails.zip", usual);
  g_assert_true (g_file_get_contents (path, &before, &n_before, NULL));
  store = open_store ("fails.zip");
  put (store, "new", "x", FALSE);
  g_cancellable_cancel (cancellable);
  g_assert_false (store_commit (store, cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  /* what was to go in is gone */
  file = g_strdup (store_find (store, "new")->file);
  g_unlink (file);
  g_free (file);
  g_assert_false (store_commit (store, NULL, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  store_free (store);
  g_assert_true (g_file_get_contents (path, &after, &n_after, NULL));
  g_assert_cmpmem (before, n_before, after, n_after);
  no_leftovers ();

  store = open_store ("fails.zip");
  g_assert_true (store_is_fresh (store));
  put (store, "new", "x", FALSE);
  g_assert_true (g_file_set_contents (path, "somebody else's", -1, NULL));
  g_assert_false (store_is_fresh (store));
  g_assert_false (store_commit (store, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG);
  g_clear_error (&error);
  store_free (store);
  g_free (after);
  g_assert_true (g_file_get_contents (path, &after, NULL, NULL));
  g_assert_cmpstr (after, ==, "somebody else's");
  no_leftovers ();
  g_free (before);
  g_free (after);
  g_free (path);
  g_object_unref (cancellable);
}

int
main (int argc, char **argv)
{
  static const gchar *const kinds[] = {
    "change.zip", "change.tar", "change.tar.gz", "change.tar.bz2",
    "change.tar.xz", "change.tar.zst", "change.7z"
  };
  int   status;
  guint i;
  GDir *dir;

  setlocale (LC_ALL, "");
  g_test_init (&argc, &argv, NULL);
  root = g_dir_make_tmp ("manzolo-commander-XXXXXX", NULL);
  g_test_add_func ("/archive-store/read", test_read);
  for (i = 0; i < G_N_ELEMENTS (kinds); i++)
    {
      gchar *name = g_strconcat ("/archive-store/", kinds[i], NULL);

      g_test_add_data_func (name, kinds[i], test_change);
      g_free (name);
    }
  g_test_add_func ("/archive-store/refused", test_refused);
  g_test_add_func ("/archive-store/read-only", test_read_only);
  g_test_add_func ("/archive-store/damaged", test_damaged);
  g_test_add_func ("/archive-store/commit-fails", test_commit_fails);
  status = g_test_run ();
  dir = g_dir_open (root, 0, NULL);
  for (const gchar *name; (name = g_dir_read_name (dir)) != NULL;)
    {
      gchar *path = path_of (name);

      g_unlink (path);
      g_free (path);
    }
  g_dir_close (dir);
  g_rmdir (root);
  g_free (root);
  return status;
}
