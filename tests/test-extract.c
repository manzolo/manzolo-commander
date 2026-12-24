/* test-extract.c - archives taken out whole, read to the end to see that they
 * are good, and those with a password. */
#include <archive.h>
#include <archive_entry.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <string.h>

#ifdef G_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "archive-extract.h"
#include "seven-zip.h"

static gchar *root;

static gchar *
path_of (const gchar *name)
{
  return g_build_filename (root, name, NULL);
}

static void
remove_tree (const gchar *path)
{
  GDir        *dir = g_file_test (path, G_FILE_TEST_IS_SYMLINK)
      ? NULL : g_dir_open (path, 0, NULL);
  const gchar *name;

  while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
      gchar *child = g_build_filename (path, name, NULL);

      remove_tree (child);
      g_free (child);
    }
  if (dir != NULL)
    g_dir_close (dir);
  g_remove (path);
}

typedef struct {
  const gchar *path;            /* "/" at the end: a folder */
  const gchar *content;         /* "-> target": a link; "=> first": the same
                                 * contents as that one */
} Item;

/* By the end of the name: zip, 7z, tar.gz or tar. */
static gchar *
make (const gchar *name, const Item *items, const gchar *password)
{
  gchar          *path = path_of (name);
  struct archive *a = archive_write_new ();

  if (g_str_has_suffix (name, ".zip"))
    archive_write_set_format_zip (a);
  else if (g_str_has_suffix (name, ".7z"))
    archive_write_set_format_7zip (a);
  else
    archive_write_set_format_pax_restricted (a);
  if (g_str_has_suffix (name, ".gz"))
    archive_write_add_filter_gzip (a);
  if (password != NULL)
    {
      g_assert_cmpint (archive_write_set_options (a, "zip:encryption=aes256"),
                       ==, ARCHIVE_OK);
      archive_write_set_passphrase (a, password);
    }
  g_assert_cmpint (archive_write_open_filename (a, path), ==, ARCHIVE_OK);
  for (; items->path != NULL; items++)
    {
      struct archive_entry *e = archive_entry_new ();
      gsize                 n = 0;

      archive_entry_set_pathname_utf8 (e, items->path);
      archive_entry_set_mtime (e, 1600000000, 0);
      archive_entry_set_perm (e, 0755);
      archive_entry_set_filetype (e, AE_IFREG);
      if (g_str_has_suffix (items->path, "/"))
        archive_entry_set_filetype (e, AE_IFDIR);
      else if (g_str_has_prefix (items->content, "-> "))
        {
          archive_entry_set_filetype (e, AE_IFLNK);
          archive_entry_set_symlink_utf8 (e, items->content + 3);
        }
      else if (g_str_has_prefix (items->content, "=> "))
        archive_entry_set_hardlink_utf8 (e, items->content + 3);
      else
        n = strlen (items->content);
      archive_entry_set_size (e, n);
      g_assert_cmpint (archive_write_header (a, e), ==, ARCHIVE_OK);
      if (n > 0)
        g_assert_cmpint (archive_write_data (a, items->content, n), ==, n);
      archive_entry_free (e);
    }
  g_assert_cmpint (archive_write_close (a), ==, ARCHIVE_OK);
  archive_write_free (a);
  return path;
}

static gint
by_text (gconstpointer a, gconstpointer b)
{
  return strcmp (*(gchar *const *) a, *(gchar *const *) b);
}

static void
walk (const gchar *path, const gchar *before, GPtrArray *all)
{
  GDir        *dir = g_dir_open (path, 0, NULL);
  const gchar *name;

  g_assert_nonnull (dir);
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      gchar *child = g_build_filename (path, name, NULL);
      gchar *shown = g_strconcat (before, name, NULL), *content = NULL;

      if (g_file_test (child, G_FILE_TEST_IS_SYMLINK))
        {
          content = g_file_read_link (child, NULL);
          g_ptr_array_add (all, g_strdup_printf ("%s->%s", shown, content));
        }
      else if (g_file_test (child, G_FILE_TEST_IS_DIR))
        {
          gchar *inner = g_strconcat (shown, "/", NULL);

          g_ptr_array_add (all, g_strdup (inner));
          walk (child, inner, all);
          g_free (inner);
        }
      else
        {
          g_assert_true (g_file_get_contents (child, &content, NULL, NULL));
          g_ptr_array_add (all, g_strdup_printf ("%s=%s", shown, content));
        }
      g_free (content);
      g_free (shown);
      g_free (child);
    }
  g_dir_close (dir);
}

/* Everything in a folder, hidden files too, sorted. */
static gchar *
tree (const gchar *folder)
{
  GPtrArray *all = g_ptr_array_new_with_free_func (g_free);
  gchar     *path = path_of (folder), *text;

  walk (path, "", all);
  g_ptr_array_sort (all, by_text);
  g_ptr_array_add (all, NULL);
  text = g_strjoinv (" ", (gchar **) all->pdata);
  g_ptr_array_unref (all);
  g_free (path);
  return text;
}

#define TREE_IS(folder, expected) \
  G_STMT_START { \
    gchar *tree_ = tree (folder); \
    g_assert_cmpstr (tree_, ==, expected); \
    g_free (tree_); \
  } G_STMT_END

static gchar *
new_folder (const gchar *name)
{
  gchar *path = path_of (name);

  g_assert_cmpint (g_mkdir (path, 0755), ==, 0);
  return path;
}

static gchar *
out_of (const gchar *archive, const gchar *password, const gchar *folder,
        GError **error)
{
  Store *store = store_open_with (archive, password, NULL, NULL, error);
  gchar *made = store != NULL
      ? extract_archive (store, folder, NULL, NULL, error) : NULL;

  store_free (store);
  return made;
}

/* ---- out ----------------------------------------------------------------------- */

static const Item many[] = {
  { "a.txt", "alpha" }, { "dir/", NULL }, { "dir/perch\xc3\xa9", "beta" },
  { "dir/empty/", NULL }, { NULL }
};
static const Item single[] = {
  { "top/", NULL }, { "top/a", "alpha" }, { NULL }
};
static const Item alone[] = { { "note.txt", "alpha" }, { NULL } };

/* Several things: in a folder with the name of the archive. One: itself.
 * What is there already is not touched. */
static void
test_places (void)
{
  static const gchar *const kinds[] = { "many.zip", "many.tar.gz", "many.7z" };
  gchar  *folder = new_folder ("places"), *archive, *made, *expected;
  GError *error = NULL;
  guint   i;

  for (i = 0; i < G_N_ELEMENTS (kinds); i++)
    {
      archive = make (kinds[i], many, NULL);
      made = out_of (archive, NULL, folder, &error);
      g_assert_no_error (error);
      expected = g_build_filename (folder, "many", NULL);
      g_assert_true (g_str_has_suffix (made, "many"));
      TREE_IS ("places", "many/ many/a.txt=alpha many/dir/ many/dir/empty/ "
                         "many/dir/perch\xc3\xa9=beta");
      remove_tree (expected);
      g_free (expected);
      g_free (made);
      g_free (archive);
    }

  archive = make ("single.zip", single, NULL);
  for (i = 0; i < 3; i++)
    {
      made = out_of (archive, NULL, folder, &error);
      g_assert_no_error (error);
      g_free (made);
    }
  TREE_IS ("places", "top (2)/ top (2)/a=alpha top (3)/ top (3)/a=alpha top/ "
                     "top/a=alpha");
  g_free (archive);
  remove_tree (folder);
  g_free (folder);

  folder = new_folder ("places");
  archive = make ("alone.zip", alone, NULL);
  expected = g_build_filename (folder, "note.txt", NULL);
  g_assert_true (g_file_set_contents (expected, "mine", -1, NULL));
  made = out_of (archive, NULL, folder, &error);
  g_assert_no_error (error);
  TREE_IS ("places", "note (2).txt=alpha note.txt=mine");
  g_free (made);
  g_free (expected);
  g_free (archive);
  remove_tree (folder);
  g_free (folder);
}

static void
test_stems (void)
{
  static const gchar *const pairs[][2] = {
    { "a.zip", "a" }, { "a.b.tar.gz", "a.b" }, { "a.TAR.XZ", "a" },
    { "a.tgz", "a" }, { ".tar", ".tar" }, { "a", "a" },
  };
  guint i;

  for (i = 0; i < G_N_ELEMENTS (pairs); i++)
    {
      gchar *stem = archive_stem (pairs[i][0]);

      g_assert_cmpstr (stem, ==, pairs[i][1]);
      g_free (stem);
    }
}

/* Archives made to write elsewhere: refused, and nothing is left. */
static void
test_escapes (void)
{
  static const Item up[] = {
    { "fine", "alpha" }, { "../../escaped", "beta" }, { NULL }
  };
  static const Item shares[] = {
    { "fine", "alpha" }, { "dir/x", "=> ../../victim" }, { NULL }
  };
#ifdef G_OS_UNIX
  static const Item through[] = {
    { "fine", "alpha" }, { "door", "-> .." }, { "door/escaped", "beta" },
    { NULL }
  };
#endif
  static const struct { const gchar *name; const Item *items; } bad[] = {
    { "up.tar", up }, { "shares.tar", shares },
#ifdef G_OS_UNIX
    { "through.tar", through },
#endif
  };
  static const Item absolute[] = { { "/abs/x", "alpha" }, { "b", "" }, { NULL } };
  gchar  *folder = new_folder ("escapes"), *archive, *made, *victim;
  GError *error = NULL;
  guint   i;

  victim = path_of ("victim");
  g_assert_true (g_file_set_contents (victim, "mine", -1, NULL));
  for (i = 0; i < G_N_ELEMENTS (bad); i++)
    {
      gchar *escaped = path_of ("escaped"), *inside;

      archive = make (bad[i].name, bad[i].items, NULL);
      made = out_of (archive, NULL, folder, &error);
      g_test_message ("%s: %s", bad[i].name,
                      error != NULL ? error->message : "taken out");
      g_assert_null (made);
      g_assert_nonnull (error);
      g_clear_error (&error);
      g_assert_false (g_file_test (escaped, G_FILE_TEST_EXISTS));
      inside = g_build_filename (folder, "escaped", NULL);
      g_assert_false (g_file_test (inside, G_FILE_TEST_EXISTS));
      TREE_IS ("escapes", "");
      g_free (inside);
      g_free (escaped);
      g_free (archive);
    }
  /* From the root: under the folder, as every other name. */
  archive = make ("absolute.tar", absolute, NULL);
  made = out_of (archive, NULL, folder, &error);
  g_assert_no_error (error);
  TREE_IS ("escapes", "absolute/ absolute/abs/ absolute/abs/x=alpha absolute/b=");
  g_free (made);
  g_free (archive);
  g_unlink (victim);
  g_free (victim);
  remove_tree (folder);
  g_free (folder);
}

/* Stopped, or damaged: nothing is left; and the check tells it. */
static void
test_damaged (void)
{
  static const Item stored[] = {
    { "good", "first" }, { "bad", "SECONDSECOND" }, { NULL }
  };
  gchar        *folder = new_folder ("damaged"), *archive, *bytes, *found;
  gsize         n;
  GError       *error = NULL;
  GCancellable *cancellable = g_cancellable_new ();
  guint64       files, size;
  Store        *store;

  archive = make ("damaged.7z", many, NULL);
  store = store_open (archive, NULL, &error);
  g_assert_no_error (error);
  g_assert_true (verify_archive (store, &files, &size, NULL, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (files, ==, 2);
  g_assert_cmpuint (size, ==, 9);
  g_cancellable_cancel (cancellable);
  g_assert_null (extract_archive (store, folder, NULL, cancellable, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  store_free (store);
  g_unlink (archive);
  g_free (archive);
  TREE_IS ("damaged", "");

  /* one byte of what is in there changed */
  archive = make ("damaged.zip", stored, NULL);
  g_assert_true (g_file_get_contents (archive, &bytes, &n, NULL));
  for (found = bytes + 4; memcmp (found, "PK\x03\x04", 4) != 0; found++)
    g_assert_cmpuint (found - bytes, <, n - 60);
  /* past the header, the name and what libarchive adds to them */
  found[30 + (guchar) found[26] + (guchar) found[28] + 3] ^= 0x55;
  g_assert_true (g_file_set_contents (archive, bytes, n, NULL));
  store = store_open (archive, NULL, &error);
  g_assert_no_error (error);
  g_assert_false (verify_archive (store, &files, &size, NULL, NULL, &error));
  g_assert_nonnull (error);
  g_test_message ("%s", error->message);
  g_clear_error (&error);
  g_assert_null (extract_archive (store, folder, NULL, NULL, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  store_free (store);
  TREE_IS ("damaged", "");
  g_free (bytes);
  g_free (archive);
  g_object_unref (cancellable);
  remove_tree (folder);
  g_free (folder);
}

/* ---- with a password ------------------------------------------------------------ */

static gchar *
content_of (Store *store, const gchar *path, Reader **kept, GError **error)
{
  Node         *node = store_find (store, path);
  GInputStream *in;
  gchar         buffer[100];
  gssize        n;

  g_assert_nonnull (node);
  node = store_follow (store, node);
  g_assert_nonnull (node);
  in = store_read (store, node, kept, NULL, error);
  if (in == NULL)
    return NULL;
  /* in small bites */
  {
    GString *all = g_string_new (NULL);

    while ((n = g_input_stream_read (in, buffer, 3, NULL, error)) > 0)
      g_string_append_len (all, buffer, n);
    g_input_stream_close (in, NULL, NULL);
    g_object_unref (in);
    return g_string_free (all, n < 0);
  }
}

#define CONTENT_IS(store, path, kept, expected) \
  G_STMT_START { \
    GError *error_ = NULL; \
    gchar  *content_ = content_of (store, path, kept, &error_); \
    g_assert_no_error (error_); \
    g_assert_cmpstr (content_, ==, expected); \
    g_free (content_); \
  } G_STMT_END

/* What is the same for every archive that is closed: `all` if the names are
 * hidden too. */
static void
check_closed (const gchar *archive, const gchar *password, gboolean all)
{
  GError   *error = NULL;
  StoreLock lock = STORE_OPEN;
  Store    *store = store_open_with (archive, NULL, &lock, NULL, &error);
  Reader   *kept = NULL;
  gchar    *folder, *made;
  guint64   files, bytes;

  g_assert_cmpint (lock, ==, all ? STORE_ALL_LOCKED : STORE_CONTENTS_LOCKED);
  if (all)
    {
      g_assert_null (store);
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
      g_clear_error (&error);
    }
  else
    {
      g_assert_no_error (error);
      g_assert_nonnull (store_find (store, "dir/b"));
      g_assert_null (content_of (store, "dir/b", NULL, &error));
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
      g_clear_error (&error);
      store_free (store);
    }

  g_assert_false (store_try_password (archive, "wrong", NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
  g_clear_error (&error);
  g_assert_true (store_try_password (archive, password, NULL, &error));
  g_assert_no_error (error);

  store = store_open_with (archive, password, &lock, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (store_read_only (store));
  CONTENT_IS (store, "a", NULL, "alpha");
  CONTENT_IS (store, "zero", NULL, "");
  /* forwards, and back: with the reader left where it is */
  CONTENT_IS (store, "a", &kept, "alpha");
  CONTENT_IS (store, "dir/b", &kept, "beta beta");
  CONTENT_IS (store, "z", &kept, "zeta");
  CONTENT_IS (store, "a", &kept, "alpha");
  reader_free (kept);
#ifdef G_OS_UNIX
  CONTENT_IS (store, "link", NULL, "beta beta");
#endif
  g_assert_true (verify_archive (store, &files, &bytes, NULL, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (files, >=, 4);
  folder = new_folder ("closed");
  made = extract_archive (store, folder, NULL, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (made);
#ifdef G_OS_UNIX
  TREE_IS ("closed", "x/ x/a=alpha x/dir/ x/dir/b=beta beta x/link->dir/b "
                     "x/z=zeta x/zero=");
#endif
  g_free (made);
  store_free (store);

  /* Another password: an error, nothing out, and no garbage given as good. */
  store = store_open_with (archive, "wrong", NULL, NULL, &error);
  if (store != NULL)
    {
      remove_tree (folder);
      g_free (folder);
      folder = new_folder ("closed");
      g_assert_null (content_of (store, "dir/b", NULL, &error));
      g_assert_nonnull (error);
      g_clear_error (&error);
      g_assert_false (verify_archive (store, &files, &bytes, NULL, NULL,
                                      &error));
      g_assert_nonnull (error);
      g_clear_error (&error);
      g_assert_null (extract_archive (store, folder, NULL, NULL, &error));
      g_assert_nonnull (error);
      TREE_IS ("closed", "");
      store_free (store);
    }
  g_clear_error (&error);
  remove_tree (folder);
  g_free (folder);
}

static const Item closed[] = {
  { "a", "alpha" }, { "dir/", NULL }, { "dir/b", "beta beta" },
#ifdef G_OS_UNIX
  { "link", "-> dir/b" },
#endif
  { "z", "zeta" }, { "zero", "" }, { NULL }
};

static void
test_zip_password (void)
{
  gchar *archive = make ("x.zip", closed, "perch\xc3\xa9 1");

  check_closed (archive, "perch\xc3\xa9 1", FALSE);
  g_free (archive);
}

/* Only an empty file in there: a password is still told from another. (Made
 * by 7z: libarchive does not encrypt what is empty.) */
static void
test_empty_password (void)
{
  static const gchar zip[] =
    "UEsDBDMAAQBjAOdYmF0AAAAAHAAAAAAAAAAFAAsAdnVvdG8BmQcAAgBBRQMAAJ5wilU2"
    "wJZBc9sBF048TfGnwewNl1Z4C4RCZuFQSwECPwMzAAEAYwDnWJhdAAAAABwAAAAAAAAA"
    "BQAvAAAAAAAAACCAtIEAAAAAdnVvdG8KACAAAAAAAAEAGAA/D86LjpPdAQAAAAAAAAAA"
    "AAAAAAAAAAABmQcAAgBBRQMAAFBLBQYAAAAAAQABAGIAAABKAAAAAAA=";
  gchar  *archive = path_of ("empty.zip");
  guchar *bytes;
  gsize   n;
  GError *error = NULL;

  bytes = g_base64_decode (zip, &n);
  g_assert_true (g_file_set_contents (archive, (gchar *) bytes, n, NULL));
  g_free (bytes);
  g_assert_true (store_try_password (archive, "giusta", NULL, &error));
  g_assert_no_error (error);
  g_assert_false (store_try_password (archive, "wrong", NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
  g_clear_error (&error);
  g_free (archive);
}

/* Two names that are one for some disks: both there, or refused, and never
 * one of them lost in silence. */
static void
test_same_for_the_disk (void)
{
  static const Item two[] = {
    { "d/Report.txt", "first" }, { "d/report.txt", "second" }, { NULL }
  };
  static const Item again[] = {
    { "d/a", "old" }, { "d/a", "new" }, { NULL }
  };
  gchar   *folder = new_folder ("same"), *archive, *made;
  gchar   *probe = path_of ("Probe"), *other = path_of ("pROBE");
  gboolean one;
  GError  *error = NULL;

  g_assert_true (g_file_set_contents (probe, "x", 1, NULL));
  one = g_file_test (other, G_FILE_TEST_EXISTS);
  g_test_message ("case counts here: %d", !one);
  archive = make ("two.zip", two, NULL);
  made = out_of (archive, NULL, folder, &error);
  if (one)
    {
      g_assert_null (made);
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
      TREE_IS ("same", "");
    }
  else
    {
      g_assert_no_error (error);
      TREE_IS ("same", "d/ d/Report.txt=first d/report.txt=second");
    }
  g_clear_error (&error);
  g_free (made);
  g_free (archive);
  remove_tree (folder);
  g_free (folder);
  /* The very same name: the last one, as ever. */
  folder = new_folder ("same");
  archive = make ("again.tar", again, NULL);
  made = out_of (archive, NULL, folder, &error);
  g_assert_no_error (error);
  TREE_IS ("same", "d/ d/a=new");
  g_free (made);
  g_free (archive);
  remove_tree (folder);
  g_free (folder);
  g_free (other);
  g_free (probe);
}

#ifdef G_OS_UNIX
/* The files of `from`, a folder of the test, into the 7z `name`. */
static gchar *
make_seven (const gchar *from, const gchar *name, const gchar *password,
            const gchar *const *names)
{
  GPtrArray *args = g_ptr_array_new ();
  gchar     *path = path_of (name), *dir = path_of (from);
  GError    *error = NULL;
  Seven     *seven;

  for (const gchar *const *a = (const gchar *const[]) {
           "a", "-snl", "-spd", "-p", "-mhe=on", "--", path, NULL };
       *a != NULL; a++)
    g_ptr_array_add (args, (gpointer) *a);
  for (; *names != NULL; names++)
    g_ptr_array_add (args, (gpointer) *names);
  g_ptr_array_add (args, NULL);
  seven = seven_start ((const gchar *const *) args->pdata, dir,
                       password, &error);
  g_assert_no_error (error);
  g_assert_true (seven_follow (seven, NULL, NULL, &error) &&
                 seven_finish (seven, &error));
  seven_free (seven);
  g_ptr_array_unref (args);
  g_free (dir);
  return path;
}

static void
write_in (const gchar *folder, const gchar *name, const gchar *content)
{
  gchar *path = g_build_filename (folder, name, NULL);

  g_assert_true (g_file_set_contents (path, content, -1, NULL));
  g_free (path);
}

static gboolean
no_seven (void)
{
  if (seven_available ())
    return FALSE;
  g_assert_null (g_getenv ("MC_EXPECT_SEVEN_ZIP"));
  g_test_skip ("no 7z here");
  return TRUE;
}

/* What 7z does with odd names: a "*" is no other archive (one with
 * another password, that would come first), and two files that
 * it tells by the same name are still two. */
static void
test_seven_names (void)
{
  static const gchar *const first[] = { "fa", NULL };
  static const gchar *const second[] = { "fb", NULL };
  static const gchar *const odd[] = { "a_b", "a\nb", NULL };
  gchar   *from, *folder, *star, *one, *archive, *made, *all;
  GError  *error = NULL;
  Store   *store;
  guint64  files, bytes;

  if (no_seven ())
    return;
  from = new_folder ("odd");
  folder = new_folder ("odd-out");
  write_in (from, "fa", "A");
  write_in (from, "fb", "B");
  write_in (from, "a_b", "under");
  write_in (from, "a\nb", "line");
  star = make_seven ("odd", "part*.7z", "p", first);
  one = make_seven ("odd", "part!.7z", "q", second);
  /* and with the same, before and after */
  g_free (make_seven ("odd", "part!!.7z", "p", second));
  g_free (make_seven ("odd", "part~.7z", "p", second));
  store = store_open_with (star, "p", NULL, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (store_find (store, "fa"));
  g_assert_null (store_find (store, "fb"));
  CONTENT_IS (store, "fa", NULL, "A");
  verify_archive (store, &files, &bytes, NULL, NULL, &error);
  g_assert_no_error (error);
  made = extract_archive (store, folder, NULL, NULL, &error);
  g_assert_no_error (error);
  TREE_IS ("odd-out", "fa=A");
  g_free (made);
  store_free (store);
  remove_tree (folder);
  g_free (folder);

  archive = make_seven ("odd", "names.7z", "p", odd);
  store = store_open_with (archive, "p", NULL, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (g_hash_table_size (store_find (store, "")->children), ==,
                    2);
  {
    gchar *x = content_of (store, "a_b", NULL, &error);
    gchar *y = content_of (store, "a_b (2)", NULL, &error);

    g_assert_no_error (error);
    all = g_strcmp0 (x, y) < 0 ? g_strconcat (x, "+", y, NULL)
                               : g_strconcat (y, "+", x, NULL);
    g_assert_cmpstr (all, ==, "line+under");
    g_free (all);
    g_free (x);
    g_free (y);
  }
  store_free (store);
  folder = new_folder ("odd-out");
  made = out_of (archive, "p", folder, &error);
  g_assert_no_error (error);
  TREE_IS ("odd-out", "names/ names/a\nb=line names/a_b=under");
  g_free (made);
  g_free (archive);
  g_free (star);
  g_free (one);
  remove_tree (folder);
  g_free (folder);
  remove_tree (from);
  g_free (from);
}

/* More links than are asked for at once. */
static void
test_seven_links (void)
{
  static const gchar *const all[] = { "many", NULL };
  gchar  *from, *many, *archive;
  GError *error = NULL;
  Store  *store;
  guint   i;

  if (no_seven ())
    return;
  from = new_folder ("links");
  many = new_folder ("links/many");
  for (i = 0; i < 1100; i++)
    {
      gchar *name = g_strdup_printf ("%s/l%u", many, i);
      gchar *file = g_strdup_printf ("f%u", i % 7);

      if (i < 7)
        write_in (many, file, file);
      g_assert_cmpint (symlink (file, name), ==, 0);
      g_free (file);
      g_free (name);
    }
  archive = make_seven ("links", "links.7z", "p", all);
  store = store_open_with (archive, "p", NULL, NULL, &error);
  g_assert_no_error (error);
  for (i = 0; i < 1100; i++)
    {
      gchar *path = g_strdup_printf ("many/l%u", i);
      gchar *file = g_strdup_printf ("f%u", i % 7);

      g_assert_cmpstr (store_find (store, path)->target, ==, file);
      g_free (file);
      g_free (path);
    }
  store_free (store);
  g_free (archive);
  remove_tree (from);
  g_free (many);
  g_free (from);
}

static void
test_seven_password (gconstpointer hidden)
{
  const gchar *names = hidden != NULL ? "-mhe=on" : "-mhe=off";
  const gchar *const args[] = { "a", "-snl", "-p", names, "--", "../x.7z", "a",
                                "dir", "link", "z", "zero", NULL };
  gchar  *plain, *from = new_folder ("from"), *archive = path_of ("x.7z");
  gchar  *inside;
  GError *error = NULL;
  Seven  *seven;

  if (!seven_available ())
    {
      /* Where it must be there, it is a failure. */
      g_assert_null (g_getenv ("MC_EXPECT_SEVEN_ZIP"));
      g_test_skip ("no 7z here");
      remove_tree (from);
      g_free (from);
      g_free (archive);
      return;
    }
  plain = make ("x.tar", closed, NULL);
  g_free (out_of (plain, NULL, from, &error));
  g_assert_no_error (error);
  inside = g_build_filename (from, "x", NULL);
  g_unlink (archive);
  /* its "../x.7z" is from/x.7z */
  seven = seven_start (args, inside, "perch\xc3\xa9 1", &error);
  g_assert_no_error (error);
  g_assert_true (seven_follow (seven, NULL, NULL, &error));
  g_assert_true (seven_finish (seven, &error));
  g_assert_no_error (error);
  seven_free (seven);
  g_free (archive);
  archive = g_build_filename (from, "x.7z", NULL);
  check_closed (archive, "perch\xc3\xa9 1", hidden != NULL);

  /* Without the program: it says what it takes. */
  g_setenv ("MC_TEST_SEVEN_ZIP", "", TRUE);
  g_assert_null (store_open (archive, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);
  g_unsetenv ("MC_TEST_SEVEN_ZIP");
  remove_tree (from);
  g_free (inside);
  g_free (plain);
  g_free (from);
  g_free (archive);
}
#endif

int
main (int argc, char **argv)
{
  int status;

  setlocale (LC_ALL, "");
  g_test_init (&argc, &argv, NULL);
  root = g_dir_make_tmp ("manzolo-commander-XXXXXX", NULL);
  g_test_add_func ("/extract/places", test_places);
  g_test_add_func ("/extract/stems", test_stems);
  g_test_add_func ("/extract/escapes", test_escapes);
  g_test_add_func ("/extract/damaged", test_damaged);
  g_test_add_func ("/extract/zip-password", test_zip_password);
  g_test_add_func ("/extract/empty-password", test_empty_password);
  g_test_add_func ("/extract/same-for-the-disk", test_same_for_the_disk);
#ifdef G_OS_UNIX
  g_test_add_func ("/extract/7z-names", test_seven_names);
  g_test_add_func ("/extract/7z-links", test_seven_links);
  g_test_add_data_func ("/extract/7z-password", NULL, test_seven_password);
  g_test_add_data_func ("/extract/7z-password-names", "yes",
                        test_seven_password);
#endif
  status = g_test_run ();
  remove_tree (root);
  g_free (root);
  return status;
}
