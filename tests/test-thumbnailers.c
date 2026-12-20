/* test-thumbnailers.c - thumbnailer files made here: which are read,
 * which wins, which type finds which, the command line, the caches. */
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <string.h>

#include "thumbnail-preview/thumbnailers.h"

static gchar *root;

static void
write_file (const gchar *dir, const gchar *name, const gchar *text)
{
  gchar *folder = g_build_filename (root, dir, "thumbnailers", NULL);
  gchar *path = g_build_filename (folder, name, NULL);

  g_mkdir_with_parents (folder, 0700);
  g_assert_true (g_file_set_contents (path, text, -1, NULL));
  g_free (path);
  g_free (folder);
}

static GPtrArray *
load (void)
{
  gchar     *first = g_build_filename (root, "first", NULL);
  gchar     *second = g_build_filename (root, "second", NULL);
  const gchar *dirs[] = { first, second, NULL };
  GPtrArray *all = thumbnailers_load (dirs);

  g_free (first);
  g_free (second);
  return all;
}

static void
setup_files (void)
{
  /* "video" twice: the first directory wins. */
  write_file ("first", "video.thumbnailer",
              "[Thumbnailer Entry]\nTryExec=sh\n"
              "Exec=first-video -s %s %u %o\nMimeType=video/mp4;\n");
  write_file ("second", "video.thumbnailer",
              "[Thumbnailer Entry]\nTryExec=sh\n"
              "Exec=second-video %u %o\nMimeType=video/mp4;video/webm;\n");
  /* A program not installed: left out. */
  write_file ("second", "absent.thumbnailer",
              "[Thumbnailer Entry]\nTryExec=/no/such/program\n"
              "Exec=absent %u %o\nMimeType=font/ttf;\n");
  /* XML, for a type that is a kind of it. */
  write_file ("second", "xml.thumbnailer",
              "[Thumbnailer Entry]\n"
              "Exec=xml-thumb --size %s --in %i --uri %u --out %o 100%%\n"
              "MimeType=application/xml;\n");
  /* Not a thumbnailer file; and one without Exec. */
  write_file ("second", "notes.txt", "[Thumbnailer Entry]\nExec=x\n");
  write_file ("second", "broken.thumbnailer",
              "[Thumbnailer Entry]\nMimeType=text/plain;\n");
}

static void
test_load_and_find (void)
{
  GPtrArray         *all = load ();
  const Thumbnailer *t;

  /* video (from first), xml: absent, notes and broken left out. */
  g_assert_cmpuint (all->len, ==, 2);
  t = thumbnailers_find (all, "video/mp4");
  g_assert_nonnull (t);
  g_assert_cmpstr (t->exec, ==, "first-video -s %s %u %o");
  /* webm was only in the second, overridden file. */
  g_assert_null (thumbnailers_find (all, "video/webm"));
  g_assert_null (thumbnailers_find (all, "font/ttf"));
  /* SVG is a kind of XML. */
  t = thumbnailers_find (all, "image/svg+xml");
  g_assert_nonnull (t);
  g_assert_cmpstr (t->name, ==, "xml.thumbnailer");
  g_assert_null (thumbnailers_find (all, "text/plain"));
  g_ptr_array_unref (all);
}

static void
test_argv (void)
{
  GPtrArray         *all = load ();
  const Thumbnailer *t = thumbnailers_find (all, "image/svg+xml");
  gchar            **argv = thumbnailer_argv (t, "file:///tmp/a%20b.svg",
                                              "/tmp/out.png", 512);
  const gchar *const expected[] = { "xml-thumb", "--size", "512", "--in",
                                    "/tmp/a b.svg", "--uri",
                                    "file:///tmp/a%20b.svg", "--out",
                                    "/tmp/out.png", "100%", NULL };

  g_assert_cmpstrv (argv, expected);
  g_strfreev (argv);
  g_ptr_array_unref (all);
}

static void
test_caches (void)
{
  const gchar *uri = "file:///home/x/film.mp4";
  gchar       *md5 = g_compute_checksum_for_string (G_CHECKSUM_MD5, uri, -1);
  gchar       *name = g_strconcat (md5, ".png", NULL);
  gchar       *folder = g_build_filename (g_get_user_cache_dir (),
                                          "thumbnails", "large", NULL);
  gchar       *path = g_build_filename (folder, name, NULL);
  GdkPixbuf   *pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 4, 4);
  gchar       *found, *own, *own_changed, *own_again;

  /* The cache is the test's own: XDG_CACHE_HOME was set in main(). */
  g_assert_true (g_str_has_prefix (folder, root));
  g_assert_null (thumbnail_desktop_cached (uri, 123));
  g_mkdir_with_parents (folder, 0700);
  gdk_pixbuf_fill (pixbuf, 0);
  g_assert_true (gdk_pixbuf_save (pixbuf, path, "png", NULL,
                                  "tEXt::Thumb::MTime", "123", NULL));
  found = thumbnail_desktop_cached (uri, 123);
  g_assert_cmpstr (found, ==, path);
  g_free (found);
  /* The file changed since: that picture is no use. */
  g_assert_null (thumbnail_desktop_cached (uri, 124));

  own = thumbnail_own_path (uri, 123, 10);
  own_again = thumbnail_own_path (uri, 123, 10);
  own_changed = thumbnail_own_path (uri, 124, 10);
  g_assert_cmpstr (own, ==, own_again);
  g_assert_cmpstr (own, !=, own_changed);
  g_assert_true (g_str_has_prefix (own, g_get_user_cache_dir ()));
  g_assert_true (strstr (own, "manzolo-commander") != NULL);

  g_free (own);
  g_free (own_again);
  g_free (own_changed);
  g_object_unref (pixbuf);
  g_free (path);
  g_free (folder);
  g_free (name);
  g_free (md5);
}

int
main (int argc, char **argv)
{
  gchar *cache;

  root = g_dir_make_tmp ("thumbnailers-XXXXXX", NULL);
  /* Before GLib reads it once and for all. */
  cache = g_build_filename (root, "cache", NULL);
  g_setenv ("XDG_CACHE_HOME", cache, TRUE);
  g_free (cache);
  g_test_init (&argc, &argv, NULL);
  setup_files ();
  g_test_add_func ("/thumbnailers/load-and-find", test_load_and_find);
  g_test_add_func ("/thumbnailers/argv", test_argv);
  g_test_add_func ("/thumbnailers/caches", test_caches);
  return g_test_run ();
}
