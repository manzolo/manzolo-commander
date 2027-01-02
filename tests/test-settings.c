/* test-settings.c - preferences: what is saved comes back, what is broken
 * falls back to something sane. */
#include <glib/gstdio.h>

#include <math.h>

#include "accents.h"
#include "settings.h"

static gchar *
temp_path (void)
{
  gchar *dir = g_dir_make_tmp ("manzolo-commander-XXXXXX", NULL);
  gchar *path;

  g_assert_nonnull (dir);
  /* A folder that does not exist yet: saving must create it. */
  path = g_build_filename (dir, "config", "settings.ini", NULL);
  g_free (dir);
  return path;
}

static void
remove_temp (gchar *path)
{
  gchar *config = g_path_get_dirname (path);
  gchar *dir = g_path_get_dirname (config);

  g_remove (path);
  g_rmdir (config);
  g_rmdir (dir);
  g_free (config);
  g_free (dir);
  g_free (path);
}

static void
test_defaults (void)
{
  Settings s;

  settings_set_defaults (&s);
  g_assert_false (s.show_hidden);
  g_assert_false (s.dark_theme);
  g_assert_false (s.preview);
  g_assert_false (s.activity_log);
  g_assert_false (s.preview_box);
  g_assert_cmpint (s.preview_box_height, ==, 0);
  g_assert_false (s.manzolo_icons);     /* the desktop's icons */
  g_assert_cmpstr (s.colours, ==, "indigo");
  g_assert_true (s.key_bar);
  g_assert_null (s.toolbar);            /* the usual buttons */
  g_assert_true (s.bookmark_bar);       /* both bars shown */
  g_assert_true (s.drive_bar);
  g_assert_true (s.column_ext);
  g_assert_true (s.column_size && s.column_date && s.column_mode);
  g_assert_cmpint (s.width, ==, 1100);
  g_assert_cmpint (s.height, ==, 650);
  g_assert_null (s.left);
  g_assert_null (s.right);
  g_assert_cmpstr (s.editor, ==, "manzolo-notepad");
  settings_clear (&s);
}

static void
test_round_trip (void)
{
  gchar   *path = temp_path ();
  Settings saved, loaded;

  settings_set_defaults (&saved);
  saved.language = g_strdup ("it");
  saved.show_hidden = TRUE;
  saved.dark_theme = TRUE;
  saved.preview = TRUE;
  saved.activity_log = TRUE;
  saved.preview_box = TRUE;
  saved.preview_box_height = 240;
  saved.manzolo_icons = TRUE;
  saved.colours = mc_accent_find ("sage")->id;
  saved.bookmark_bar = FALSE;
  saved.key_bar = FALSE;
  saved.drive_bar = FALSE;
  saved.column_date = FALSE;
  saved.column_ext = FALSE;
  saved.width = 1400;
  saved.height = 900;
  saved.left = g_strdup ("file:///tmp");
  saved.right = g_strdup ("sftp://utente@host/home/utente");
  saved.left_tabs = g_strsplit ("file:///tmp file:///a%3Bb", " ", -1);
  saved.left_tab = 1;
  saved.right_tabs = g_strsplit ("file:///alone", " ", -1);
  saved.toolbar = g_strsplit ("back|find", "|", -1);
  saved.closed_disks = g_strsplit ("Samsung PSSD T7|Other disk", "|", -1);
  g_free (saved.editor);
  saved.editor = g_strdup ("vim");
  saved.terminal = g_strdup ("kitty --single-instance");
  g_assert_true (settings_save_to (&saved, path));

  settings_set_defaults (&loaded);
  settings_load_from (&loaded, path);
  g_assert_cmpstr (loaded.language, ==, "it");
  g_assert_true (loaded.show_hidden);
  g_assert_true (loaded.dark_theme);
  g_assert_true (loaded.preview);
  g_assert_true (loaded.activity_log);
  g_assert_true (loaded.preview_box);
  g_assert_cmpint (loaded.preview_box_height, ==, 240);
  g_assert_true (loaded.manzolo_icons);
  g_assert_cmpstr (loaded.colours, ==, "sage");
  g_assert_false (loaded.bookmark_bar);
  g_assert_false (loaded.key_bar);
  g_assert_false (loaded.drive_bar);
  g_assert_false (loaded.column_date);
  g_assert_false (loaded.column_ext);
  g_assert_true (loaded.column_size && loaded.column_mode);
  g_assert_cmpint (loaded.width, ==, 1400);
  g_assert_cmpint (loaded.height, ==, 900);
  g_assert_cmpstr (loaded.left, ==, "file:///tmp");
  g_assert_cmpstr (loaded.right, ==, "sftp://utente@host/home/utente");
  g_assert_cmpstr (loaded.editor, ==, "vim");
  g_assert_cmpstr (loaded.terminal, ==, "kitty --single-instance");
  g_assert_cmpuint (g_strv_length (loaded.left_tabs), ==, 2);
  g_assert_cmpstr (loaded.left_tabs[1], ==, "file:///a%3Bb");
  g_assert_cmpint (loaded.left_tab, ==, 1);
  g_assert_null (loaded.right_tabs);            /* one is no list */
  g_assert_nonnull (loaded.toolbar);
  g_assert_cmpuint (g_strv_length (loaded.toolbar), ==, 2);
  g_assert_cmpstr (loaded.toolbar[1], ==, "find");
  g_assert_nonnull (loaded.closed_disks);
  g_assert_cmpuint (g_strv_length (loaded.closed_disks), ==, 2);
  g_assert_cmpstr (loaded.closed_disks[0], ==, "Samsung PSSD T7");

  settings_clear (&saved);
  settings_clear (&loaded);
  remove_temp (path);
}

static void
test_missing_file_keeps_defaults (void)
{
  Settings s;

  settings_set_defaults (&s);
  settings_load_from (&s, "/nonexistent/manzolo-commander/settings.ini");
  g_assert_false (s.activity_log);
  g_assert_false (s.preview_box);
  g_assert_cmpint (s.preview_box_height, ==, 0);
  g_assert_cmpint (s.width, ==, 1100);
  g_assert_cmpstr (s.editor, ==, "manzolo-notepad");
  settings_clear (&s);
}

/* A file edited by hand, badly: out of range, not a number, empty. */
static void
test_bad_values (void)
{
  gchar   *path = temp_path ();
  gchar   *dir = g_path_get_dirname (path);
  Settings s;

  g_mkdir_with_parents (dir, 0700);
  g_free (dir);
  g_assert_true (g_file_set_contents (path,
                                      "[view]\n"
                                      "show-hidden=forse\n"
                                      "dark-theme=true\n"
                                      "activity-log=perhaps\n"
                                      "preview-box=perhaps\n"
                                      "preview-box-size=small\n"
                                      "[window]\n"
                                      "width=5\n"
                                      "height=molto\n"
                                      "[tools]\n"
                                      "editor=\n",
                                      -1, NULL));

  settings_set_defaults (&s);
  settings_load_from (&s, path);
  g_assert_false (s.show_hidden);       /* unreadable: the default */
  g_assert_true (s.dark_theme);         /* the good key is still read */
  g_assert_false (s.activity_log);
  g_assert_false (s.preview_box);
  g_assert_cmpint (s.preview_box_height, ==, 0);
  g_assert_cmpint (s.width, ==, 500);   /* too small: the minimum */
  g_assert_cmpint (s.height, ==, 650);
  /* An empty editor would leave F4 with nothing to start. */
  g_assert_cmpstr (s.editor, ==, "manzolo-notepad");
  g_assert_null (s.left);

  settings_clear (&s);
  remove_temp (path);
}

static void
test_preview_box_values (void)
{
  static const struct {
    const gchar *text;
    gboolean     on;
    gint         height;
  } cases[] = {
    { "[view]\npreview=true\n", FALSE, 0 }, /* older settings */
    /* the height kept by the versions with a low box is not taken up */
    { "[view]\npreview-box=true\npreview-box-height=200\n", TRUE, 0 },
    { "[view]\npreview-box=true\npreview-box-size=-1\n", TRUE, 0 },
    { "[view]\npreview-box=false\npreview-box-size=99999\n", FALSE, 10000 },
  };
  gchar   *path = temp_path ();
  Settings s;
  guint    i;

  settings_set_defaults (&s);
  g_assert_true (settings_save_to (&s, path));
  settings_clear (&s);
  for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_assert_true (g_file_set_contents (path, cases[i].text, -1, NULL));
      settings_set_defaults (&s);
      settings_load_from (&s, path);
      g_assert_cmpint (s.preview_box, ==, cases[i].on);
      g_assert_cmpint (s.preview_box_height, ==, cases[i].height);
      settings_clear (&s);
    }
  remove_temp (path);
}

static void
test_unwritable_path (void)
{
  Settings s;
  gchar   *file = NULL, *path;
  gint     fd = g_file_open_tmp ("manzolo-commander-XXXXXX", &file, NULL);

  /* A folder cannot be made inside a file, on any system. */
  g_assert_cmpint (fd, >=, 0);
  g_close (fd, NULL);
  path = g_build_filename (file, "manzolo-commander", "settings.ini", NULL);
  settings_set_defaults (&s);
  g_assert_false (settings_save_to (&s, path));
  settings_clear (&s);
  g_remove (file);
  g_free (path);
  g_free (file);
}

/* The choice of the versions before, and one that is not there. */
static void
test_colours (void)
{
  static const struct { const gchar *text, *id; } files[] = {
    { "[view]\ntheme-colours=true\n", "desktop" },
    { "[view]\ntheme-colours=false\n", "indigo" },
    { "[view]\ntheme-colours=true\ncolours=rose\n", "rose" },
    { "[view]\ncolours=mauve\n", "indigo" },
  };
  gchar *path = temp_path (), *folder = g_path_get_dirname (path);
  gsize  i;

  g_mkdir_with_parents (folder, 0700);
  for (i = 0; i < G_N_ELEMENTS (files); i++)
    {
      Settings s;

      g_assert_true (g_file_set_contents (path, files[i].text, -1, NULL));
      settings_set_defaults (&s);
      settings_load_from (&s, path);
      g_assert_cmpstr (s.colours, ==, files[i].id);
      settings_clear (&s);
    }
  g_free (folder);
  remove_temp (path);
}

static gdouble
light_of (const gchar *hex, gint at)
{
  gchar   two[3] = { hex[at], hex[at + 1], 0 };
  gdouble c = g_ascii_strtoull (two, NULL, 16) / 255.0;

  return c <= 0.03928 ? c / 12.92 : pow ((c + 0.055) / 1.055, 2.4);
}

/* White letters can be read on each of them (WCAG: 4.5 to 1). */
static void
test_accents_are_readable (void)
{
  guint i;

  for (i = 0; i < mc_n_accents; i++)
    if (mc_accents[i].colour != NULL)
      {
        const gchar *c = mc_accents[i].colour;
        gdouble      l = 0.2126 * light_of (c, 1) + 0.7152 * light_of (c, 3) +
                         0.0722 * light_of (c, 5);

        g_test_message ("%s: %.2f", mc_accents[i].id, 1.05 / (l + 0.05));
        g_assert_cmpfloat (1.05 / (l + 0.05), >=, 4.5);
      }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/settings/defaults", test_defaults);
  g_test_add_func ("/settings/round-trip", test_round_trip);
  g_test_add_func ("/settings/missing-file-keeps-defaults",
                   test_missing_file_keeps_defaults);
  g_test_add_func ("/settings/bad-values", test_bad_values);
  g_test_add_func ("/settings/preview-box-values", test_preview_box_values);
  g_test_add_func ("/settings/unwritable-path", test_unwritable_path);

  g_test_add_func ("/settings/colours", test_colours);
  g_test_add_func ("/settings/accents-are-readable",
                   test_accents_are_readable);
  return g_test_run ();
}
