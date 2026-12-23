/* bookmarks.c - the user's shortcuts. See bookmarks.h. */
#include <gio/gio.h>

#include "bookmarks.h"
#include "i18n.h"

#define GROUP_PREFIX "bookmark "

McBookmark *
mc_bookmark_new (const gchar *name, const gchar *uri, const gchar *icon)
{
  McBookmark *b = g_new0 (McBookmark, 1);

  b->name = g_strdup (name);
  b->uri = g_strdup (uri);
  b->icon = g_strdup (icon != NULL && *icon != '\0' ? icon : "folder");
  return b;
}

void
mc_bookmark_free (McBookmark *b)
{
  if (b == NULL)
    return;
  g_free (b->name);
  g_free (b->uri);
  g_free (b->icon);
  g_free (b);
}

GPtrArray *
mc_bookmarks_new (void)
{
  return g_ptr_array_new_with_free_func ((GDestroyNotify) mc_bookmark_free);
}

static void
add_path (GPtrArray *bookmarks, const gchar *name, const gchar *path,
          const gchar *icon)
{
  gchar *uri;

  if (path == NULL || !g_file_test (path, G_FILE_TEST_IS_DIR))
    return;
  uri = g_filename_to_uri (path, NULL, NULL);
  g_ptr_array_add (bookmarks, mc_bookmark_new (name, uri, icon));
  g_free (uri);
}

GPtrArray *
mc_bookmarks_defaults (void)
{
  static const struct {
    GUserDirectory dir;
    const gchar   *icon;
  } places[] = {
    { G_USER_DIRECTORY_DESKTOP, "user-desktop" },
    { G_USER_DIRECTORY_DOWNLOAD, "folder-download" },
    { G_USER_DIRECTORY_DOCUMENTS, "folder-documents" },
    { G_USER_DIRECTORY_PICTURES, "folder-pictures" },
    { G_USER_DIRECTORY_MUSIC, "folder-music" },
    { G_USER_DIRECTORY_VIDEOS, "folder-videos" },
  };
  GPtrArray *bookmarks = mc_bookmarks_new ();
  gsize      i;

  add_path (bookmarks, "Home", g_get_home_dir (), "user-home");
  for (i = 0; i < G_N_ELEMENTS (places); i++)
    {
      const gchar *path = g_get_user_special_dir (places[i].dir);
      gchar       *name;

      /* An unset special folder is the home folder: not twice. */
      if (path == NULL || g_strcmp0 (path, g_get_home_dir ()) == 0)
        continue;
      name = g_path_get_basename (path);
      add_path (bookmarks, name, path, places[i].icon);
      g_free (name);
    }
  /* The wastebasket, where it can be opened (GVfs). */
  {
    const gchar *const *schemes =
        g_vfs_get_supported_uri_schemes (g_vfs_get_default ());

    if (schemes != NULL && g_strv_contains (schemes, "trash"))
      g_ptr_array_add (bookmarks,
                       mc_bookmark_new (_("Wastebasket"), "trash:///", "user-trash"));
  }
  return bookmarks;
}

GPtrArray *
mc_bookmarks_load (const gchar *path)
{
  GKeyFile  *kf = g_key_file_new ();
  GPtrArray *bookmarks;
  gchar    **groups;
  guint      i;

  if (!g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, NULL))
    {
      g_key_file_free (kf);
      return NULL;
    }

  bookmarks = mc_bookmarks_new ();
  groups = g_key_file_get_groups (kf, NULL);
  for (i = 0; groups[i] != NULL; i++)
    {
      gchar *name, *uri, *icon;

      if (!g_str_has_prefix (groups[i], GROUP_PREFIX))
        continue;
      name = g_key_file_get_string (kf, groups[i], "name", NULL);
      uri = g_key_file_get_string (kf, groups[i], "uri", NULL);
      icon = g_key_file_get_string (kf, groups[i], "icon", NULL);
      if (name != NULL && *name != '\0' && uri != NULL && *uri != '\0')
        g_ptr_array_add (bookmarks, mc_bookmark_new (name, uri, icon));
      g_free (name);
      g_free (uri);
      g_free (icon);
    }
  g_strfreev (groups);
  g_key_file_free (kf);
  return bookmarks;
}

gboolean
mc_bookmarks_save (GPtrArray *bookmarks, const gchar *path, GError **error)
{
  GKeyFile *kf = g_key_file_new ();
  gchar    *dir = g_path_get_dirname (path);
  gboolean  ok;
  guint     i;

  for (i = 0; i < bookmarks->len; i++)
    {
      McBookmark *b = g_ptr_array_index (bookmarks, i);
      gchar      *group = g_strdup_printf (GROUP_PREFIX "%u", i + 1);

      g_key_file_set_string (kf, group, "name", b->name);
      g_key_file_set_string (kf, group, "uri", b->uri);
      g_key_file_set_string (kf, group, "icon", b->icon);
      g_free (group);
    }
  g_mkdir_with_parents (dir, 0700);
  ok = g_key_file_save_to_file (kf, path, error);
  g_free (dir);
  g_key_file_free (kf);
  return ok;
}

void
mc_bookmarks_move (GPtrArray *bookmarks, guint from, guint to)
{
  gpointer b;

  if (from >= bookmarks->len || to >= bookmarks->len || from == to)
    return;
  b = g_ptr_array_steal_index (bookmarks, from);
  g_ptr_array_insert (bookmarks, to, b);
}

const gchar *const *
mc_bookmarks_icon_choices (void)
{
  static const gchar *const icons[] = {
    "folder", "user-home", "user-desktop", "folder-download",
    "folder-documents", "folder-pictures", "folder-music", "folder-videos",
    "folder-publicshare", "folder-templates", "folder-code", "folder-games",
    "folder-cloud", "folder-remote", "folder-root", "network-server",
    "network-workgroup", "drive-harddisk", "drive-removable-media",
    "media-optical", "computer", "user-trash", "starred", "user-bookmarks",
    "emblem-favorite", "utilities-terminal", "package-x-generic",
    "image-x-generic", "audio-x-generic", "video-x-generic",
    "text-x-generic", "x-office-document", "application-x-executable",
    NULL
  };

  return icons;
}

gchar *
mc_bookmarks_default_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "manzolo-commander",
                           "bookmarks.ini", NULL);
}
