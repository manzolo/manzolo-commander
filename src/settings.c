/* settings.c - the few preferences kept between runs, in a key file. */
#include "settings.h"
#include "accents.h"
#include "dates.h"

#define GROUP_VIEW   "view"
#define GROUP_WINDOW "window"
#define GROUP_PANELS "panels"
#define GROUP_TOOLS  "tools"

static Settings app_settings;
static gboolean app_settings_ready = FALSE;

Settings *
settings_get (void)
{
  if (!app_settings_ready)
    {
      settings_set_defaults (&app_settings);
      app_settings_ready = TRUE;
    }
  return &app_settings;
}

void
settings_set_defaults (Settings *s)
{
  s->language = NULL;
  s->show_hidden = FALSE;
  s->dark_theme = FALSE;
  s->preview = FALSE;
  s->activity_log = FALSE;
  s->preview_box = FALSE;
  s->preview_box_height = 0;   /* not chosen yet: a share of the window */
  s->manzolo_icons = FALSE;
  s->colours = mc_accents[0].id;
  s->bookmark_bar = TRUE;
  s->key_bar = TRUE;
  s->drive_bar = TRUE;
  s->single_panel = FALSE;
  s->icon_size = 64;
  s->dates = mc_date_style_find (NULL)->id;
  s->places_width = 200;
  s->column_ext = TRUE;
  s->column_size = TRUE;
  s->column_date = TRUE;
  s->column_mode = TRUE;
  s->width = 1100;
  s->height = 650;
  s->left = NULL;
  s->right = NULL;
  s->left_tabs = s->right_tabs = NULL;
  s->closed_disks = NULL;
  s->toolbar = NULL;
  s->left_tab = s->right_tab = 0;
  s->terminal = NULL;
  s->editor = g_strdup (SETTINGS_DEFAULT_EDITOR);
}

void
settings_clear (Settings *s)
{
  g_clear_pointer (&s->language, g_free);
  g_clear_pointer (&s->left, g_free);
  g_clear_pointer (&s->right, g_free);
  g_clear_pointer (&s->left_tabs, g_strfreev);
  g_clear_pointer (&s->terminal, g_free);
  g_clear_pointer (&s->right_tabs, g_strfreev);
  g_clear_pointer (&s->closed_disks, g_strfreev);
  g_clear_pointer (&s->toolbar, g_strfreev);
  g_clear_pointer (&s->editor, g_free);
}

gchar *
settings_default_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "manzolo-commander",
                           "settings.ini", NULL);
}

/* The value of a key, or `fallback` when it is missing or unreadable. */
static gboolean
read_boolean (GKeyFile *kf, const gchar *group, const gchar *key,
              gboolean fallback)
{
  GError  *error = NULL;
  gboolean value = g_key_file_get_boolean (kf, group, key, &error);

  if (error != NULL)
    {
      g_error_free (error);
      return fallback;
    }
  return value;
}

static gint
read_integer (GKeyFile *kf, const gchar *group, const gchar *key,
              gint fallback, gint min, gint max)
{
  GError *error = NULL;
  gint    value = g_key_file_get_integer (kf, group, key, &error);

  if (error != NULL)
    {
      g_error_free (error);
      return fallback;
    }
  return CLAMP (value, min, max);
}

/* Replaces `*target` if the key holds a non-empty string. */
static void
read_string (GKeyFile *kf, const gchar *group, const gchar *key,
             gchar **target)
{
  gchar *value = g_key_file_get_string (kf, group, key, NULL);

  if (value != NULL && *value != '\0')
    {
      g_free (*target);
      *target = value;
    }
  else
    g_free (value);
}

/* The tabs of a panel, and the one in front: always one of them. */
static void
read_tabs (GKeyFile *kf, const gchar *list_key, const gchar *index_key,
           gchar ***tabs, gint *index)
{
  gsize   n = 0;
  gchar **list = g_key_file_get_string_list (kf, GROUP_PANELS, list_key, &n,
                                             NULL);

  if (n == 0)
    {
      g_strfreev (list);
      return;
    }
  g_strfreev (*tabs);
  *tabs = list;
  *index = read_integer (kf, GROUP_PANELS, index_key, 0, 0, (gint) n - 1);
}

static void
write_tabs (GKeyFile *kf, const gchar *list_key, const gchar *index_key,
            gchar **tabs, gint index)
{
  if (tabs == NULL || g_strv_length (tabs) < 2)
    return;
  g_key_file_set_string_list (kf, GROUP_PANELS, list_key,
                              (const gchar *const *) tabs,
                              g_strv_length (tabs));
  g_key_file_set_integer (kf, GROUP_PANELS, index_key, index);
}

void
settings_load_from (Settings *s, const gchar *path)
{
  GKeyFile *kf = g_key_file_new ();

  if (g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, NULL))
    {
      read_string (kf, GROUP_VIEW, "language", &s->language);
      s->show_hidden = read_boolean (kf, GROUP_VIEW, "show-hidden",
                                     s->show_hidden);
      s->dark_theme = read_boolean (kf, GROUP_VIEW, "dark-theme",
                                    s->dark_theme);
      s->activity_log = read_boolean (kf, GROUP_VIEW, "activity-log",
                                      s->activity_log);
      s->preview = read_boolean (kf, GROUP_VIEW, "preview", s->preview);
      s->preview_box = read_boolean (kf, GROUP_VIEW, "preview-box",
                                     s->preview_box);
      s->preview_box_height = read_integer (kf, GROUP_VIEW,
                                            "preview-box-size",
                                            s->preview_box_height, 0, 10000);
      s->manzolo_icons = read_boolean (kf, GROUP_VIEW, "manzolo-icons",
                                       s->manzolo_icons);
      {
        gchar *colours = NULL;

        read_string (kf, GROUP_VIEW, "colours", &colours);
        if (colours != NULL)
          s->colours = mc_accent_find (colours)->id;
        /* Until 0.22 there were only two choices. */
        else if (read_boolean (kf, GROUP_VIEW, "theme-colours", FALSE))
          s->colours = mc_accent_find ("desktop")->id;
        g_free (colours);
      }
      s->bookmark_bar = read_boolean (kf, GROUP_VIEW, "bookmark-bar",
                                      s->bookmark_bar);
      if (g_key_file_has_key (kf, GROUP_VIEW, "toolbar", NULL))
        {
          /* an empty one counts: no button at all */
          g_strfreev (s->toolbar);
          s->toolbar = g_key_file_get_string_list (kf, GROUP_VIEW, "toolbar",
                                                   NULL, NULL);
        }
      s->key_bar = read_boolean (kf, GROUP_VIEW, "key-bar", s->key_bar);
      s->drive_bar = read_boolean (kf, GROUP_VIEW, "drive-bar", s->drive_bar);
      {
        gchar **closed = g_key_file_get_string_list (kf, GROUP_VIEW,
                                                     "closed-disks", NULL, NULL);

        if (closed != NULL)
          {
            g_strfreev (s->closed_disks);
            s->closed_disks = closed;
          }
      }
      s->single_panel = read_boolean (kf, GROUP_VIEW, "single-panel",
                                      s->single_panel);
      s->icons_view = read_boolean (kf, GROUP_VIEW, "icons", s->icons_view);
      s->icon_size = read_integer (kf, GROUP_VIEW, "icon-size", s->icon_size,
                                   48, 128);
      {
        gchar *dates = NULL;

        read_string (kf, GROUP_VIEW, "dates", &dates);
        if (dates != NULL)
          s->dates = mc_date_style_find (dates)->id;
        g_free (dates);
      }
      s->places_width = read_integer (kf, GROUP_VIEW, "places-width",
                                      s->places_width, 80, 2000);
      s->column_ext = read_boolean (kf, GROUP_VIEW, "column-ext",
                                    s->column_ext);
      s->column_size = read_boolean (kf, GROUP_VIEW, "column-size",
                                     s->column_size);
      s->column_date = read_boolean (kf, GROUP_VIEW, "column-modified",
                                     s->column_date);
      s->column_mode = read_boolean (kf, GROUP_VIEW, "column-permissions",
                                     s->column_mode);
      s->width = read_integer (kf, GROUP_WINDOW, "width", s->width,
                               500, 10000);
      s->height = read_integer (kf, GROUP_WINDOW, "height", s->height,
                                300, 10000);
      read_string (kf, GROUP_PANELS, "left", &s->left);
      read_string (kf, GROUP_PANELS, "right", &s->right);
      read_tabs (kf, "left-tabs", "left-tab", &s->left_tabs, &s->left_tab);
      read_tabs (kf, "right-tabs", "right-tab", &s->right_tabs, &s->right_tab);
      read_string (kf, GROUP_TOOLS, "editor", &s->editor);
      read_string (kf, GROUP_TOOLS, "terminal", &s->terminal);
    }
  g_key_file_free (kf);
}

gboolean
settings_save_to (const Settings *s, const gchar *path)
{
  GKeyFile *kf = g_key_file_new ();
  gchar    *dir = g_path_get_dirname (path);
  gboolean  ok;

  if (s->language != NULL)
    g_key_file_set_string (kf, GROUP_VIEW, "language", s->language);
  g_key_file_set_boolean (kf, GROUP_VIEW, "show-hidden", s->show_hidden);
  g_key_file_set_boolean (kf, GROUP_VIEW, "dark-theme", s->dark_theme);
  g_key_file_set_boolean (kf, GROUP_VIEW, "activity-log", s->activity_log);
  g_key_file_set_boolean (kf, GROUP_VIEW, "preview", s->preview);
  g_key_file_set_boolean (kf, GROUP_VIEW, "preview-box", s->preview_box);
  g_key_file_set_integer (kf, GROUP_VIEW, "preview-box-size",
                          s->preview_box_height);
  g_key_file_set_boolean (kf, GROUP_VIEW, "manzolo-icons", s->manzolo_icons);
  g_key_file_set_string (kf, GROUP_VIEW, "colours", s->colours);
  g_key_file_set_boolean (kf, GROUP_VIEW, "bookmark-bar", s->bookmark_bar);
  g_key_file_set_boolean (kf, GROUP_VIEW, "key-bar", s->key_bar);
  g_key_file_set_boolean (kf, GROUP_VIEW, "drive-bar", s->drive_bar);
  if (s->toolbar != NULL)
    g_key_file_set_string_list (kf, GROUP_VIEW, "toolbar",
                                (const gchar *const *) s->toolbar,
                                g_strv_length (s->toolbar));
  if (s->closed_disks != NULL && s->closed_disks[0] != NULL)
    g_key_file_set_string_list (kf, GROUP_VIEW, "closed-disks",
                                (const gchar *const *) s->closed_disks,
                                g_strv_length (s->closed_disks));
  g_key_file_set_boolean (kf, GROUP_VIEW, "single-panel", s->single_panel);
  g_key_file_set_boolean (kf, GROUP_VIEW, "icons", s->icons_view);
  g_key_file_set_integer (kf, GROUP_VIEW, "icon-size", s->icon_size);
  g_key_file_set_string (kf, GROUP_VIEW, "dates", s->dates);
  g_key_file_set_integer (kf, GROUP_VIEW, "places-width", s->places_width);
  g_key_file_set_boolean (kf, GROUP_VIEW, "column-ext", s->column_ext);
  g_key_file_set_boolean (kf, GROUP_VIEW, "column-size", s->column_size);
  g_key_file_set_boolean (kf, GROUP_VIEW, "column-modified", s->column_date);
  g_key_file_set_boolean (kf, GROUP_VIEW, "column-permissions", s->column_mode);
  g_key_file_set_integer (kf, GROUP_WINDOW, "width", s->width);
  g_key_file_set_integer (kf, GROUP_WINDOW, "height", s->height);
  if (s->left != NULL)
    g_key_file_set_string (kf, GROUP_PANELS, "left", s->left);
  if (s->right != NULL)
    g_key_file_set_string (kf, GROUP_PANELS, "right", s->right);
  write_tabs (kf, "left-tabs", "left-tab", s->left_tabs, s->left_tab);
  write_tabs (kf, "right-tabs", "right-tab", s->right_tabs, s->right_tab);
  if (s->editor != NULL)
    g_key_file_set_string (kf, GROUP_TOOLS, "editor", s->editor);
  if (s->terminal != NULL)
    g_key_file_set_string (kf, GROUP_TOOLS, "terminal", s->terminal);

  g_mkdir_with_parents (dir, 0700);
  ok = g_key_file_save_to_file (kf, path, NULL);

  g_free (dir);
  g_key_file_free (kf);
  return ok;
}
