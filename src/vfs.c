/* vfs.c - the virtual file system: the registry of providers, and what is
 * common to all of them. */
#include "vfs.h"

#include <string.h>
#include <sys/stat.h>

static GPtrArray *providers;    /* const McVfs*, the first asked last */

void
mc_vfs_init (void)
{
  if (providers != NULL)
    return;
  providers = g_ptr_array_new ();
  g_ptr_array_add (providers, (gpointer) mc_vfs_gio ());
}

void
mc_vfs_register (const McVfs *vfs)
{
  g_return_if_fail (vfs != NULL && vfs->handles != NULL && vfs->list != NULL);

  mc_vfs_init ();
  g_ptr_array_add (providers, (gpointer) vfs);
}

guint
mc_vfs_get_n_providers (void)
{
  mc_vfs_init ();
  return providers->len;
}

void
mc_vfs_forget_providers_after (guint n_providers)
{
  mc_vfs_init ();
  if (n_providers >= 1 && n_providers < providers->len)
    g_ptr_array_set_size (providers, n_providers);
}

const McVfs *
mc_vfs_for_uri (const gchar *uri)
{
  guint i;

  mc_vfs_init ();
  for (i = providers->len; i-- > 0;)
    {
      const McVfs *vfs = g_ptr_array_index (providers, i);

      if (vfs->handles (uri))
        return vfs;
    }
  return mc_vfs_gio ();
}

gchar *
mc_vfs_uri_from_input (const gchar *text)
{
  gchar *trimmed = g_strstrip (g_strdup (text));
  gchar *expanded = NULL;
  gchar *uri;
  GFile *file;

  if (*trimmed == '\0')
    {
      g_free (trimmed);
      return NULL;
    }

  /* A location of a plugin's provider is taken as it is. */
  if (strstr (trimmed, "://") != NULL &&
      mc_vfs_for_uri (trimmed) != mc_vfs_gio ())
    return trimmed;

  if (trimmed[0] == '~' && (trimmed[1] == '\0' || trimmed[1] == '/'))
    expanded = g_build_filename (g_get_home_dir (), trimmed + 1, NULL);

  file = g_file_new_for_commandline_arg (expanded != NULL ? expanded
                                                           : trimmed);
  uri = g_file_get_uri (file);
  g_object_unref (file);
  g_free (expanded);
  g_free (trimmed);
  return uri;
}

gchar *
mc_vfs_enter (const McEntry *entry)
{
  guint i;

  mc_vfs_init ();
  for (i = providers->len; i-- > 0;)
    {
      const McVfs *vfs = g_ptr_array_index (providers, i);
      gchar       *uri = vfs->enter != NULL ? vfs->enter (entry) : NULL;

      if (uri != NULL)
        return uri;
    }
  return NULL;
}

void
mc_entry_free (McEntry *entry)
{
  if (entry == NULL)
    return;
  g_free (entry->name);
  g_free (entry->uri);
  g_free (entry->content_type);
  g_free (entry);
}

McEntry *
mc_entry_copy (const McEntry *entry)
{
  McEntry *copy = g_memdup2 (entry, sizeof *entry);

  copy->name = g_strdup (entry->name);
  copy->uri = g_strdup (entry->uri);
  copy->content_type = g_strdup (entry->content_type);
  return copy;
}

const gchar *
mc_name_extension (const gchar *name)
{
  const gchar *dot = strrchr (name, '.');

  if (dot == NULL || dot == name || dot[1] == '\0')
    return name + strlen (name);
  return dot + 1;
}

gint
mc_entry_compare (const McEntry *a, const McEntry *b, McSortColumn column,
                  gboolean descending)
{
  gint   result = 0;
  gchar *key_a, *key_b;

  /* Folders stay on top whichever way the rest is sorted. */
  if (a->is_dir != b->is_dir)
    return a->is_dir ? -1 : 1;

  if (column == MC_SORT_SIZE && a->size != b->size)
    result = a->size < b->size ? -1 : 1;
  else if (column == MC_SORT_DATE && a->mtime != b->mtime)
    result = a->mtime < b->mtime ? -1 : 1;
  else if (column == MC_SORT_EXT && !a->is_dir)
    {
      gchar *ext_a = g_utf8_casefold (mc_name_extension (a->name), -1);
      gchar *ext_b = g_utf8_casefold (mc_name_extension (b->name), -1);

      result = strcmp (ext_a, ext_b);
      g_free (ext_a);
      g_free (ext_b);
    }

  if (result == 0)
    {
      /* "file10" after "file9", and case does not matter: folded by hand,
       * because the collation of the "C" locale would put capitals first. */
      gchar *folded_a = g_utf8_casefold (a->name, -1);
      gchar *folded_b = g_utf8_casefold (b->name, -1);

      key_a = g_utf8_collate_key_for_filename (folded_a, -1);
      key_b = g_utf8_collate_key_for_filename (folded_b, -1);
      result = strcmp (key_a, key_b);
      if (result == 0)
        result = strcmp (a->name, b->name);
      g_free (key_a);
      g_free (key_b);
      g_free (folded_a);
      g_free (folded_b);
    }
  return descending ? -result : result;
}

gchar *
mc_entry_format_mode (const McEntry *entry)
{
  static const gchar bits[] = "rwxrwxrwx";
  gchar text[11];
  gint  i;

  if (entry->mode == 0)
    return g_strdup ("");

  text[0] = entry->is_symlink ? 'l' : S_ISDIR (entry->mode) ? 'd' : '-';
  for (i = 0; i < 9; i++)
    text[i + 1] = (entry->mode & (1u << (8 - i))) ? bits[i] : '-';
  text[10] = '\0';
  return g_strdup (text);
}

gchar *
mc_entry_get_content_type (const McEntry *entry)
{
  if (entry->is_dir)
    return g_strdup ("inode/directory");
  if (entry->content_type != NULL)
    return g_strdup (entry->content_type);
  return g_content_type_guess (entry->name, NULL, 0, NULL);
}

/* The icons of the folders that have a name of their own on the desktop:
 * home, Desktop, Downloads... */
static const gchar *
special_folder_icon (const gchar *uri)
{
  static const struct {
    GUserDirectory dir;
    const gchar   *icon;
  } places[] = {
    { G_USER_DIRECTORY_DESKTOP, "user-desktop" },
    { G_USER_DIRECTORY_DOCUMENTS, "folder-documents" },
    { G_USER_DIRECTORY_DOWNLOAD, "folder-download" },
    { G_USER_DIRECTORY_MUSIC, "folder-music" },
    { G_USER_DIRECTORY_PICTURES, "folder-pictures" },
    { G_USER_DIRECTORY_PUBLIC_SHARE, "folder-publicshare" },
    { G_USER_DIRECTORY_TEMPLATES, "folder-templates" },
    { G_USER_DIRECTORY_VIDEOS, "folder-videos" },
  };
  gchar       *path = g_filename_from_uri (uri, NULL, NULL);
  const gchar *icon = NULL;
  gsize        i;

  if (path == NULL)
    return NULL;
  if (g_strcmp0 (path, g_get_home_dir ()) == 0)
    icon = "user-home";
  for (i = 0; icon == NULL && i < G_N_ELEMENTS (places); i++)
    {
      const gchar *dir = g_get_user_special_dir (places[i].dir);

      /* An unset special folder is the home folder itself. */
      if (dir != NULL && g_strcmp0 (dir, g_get_home_dir ()) != 0 &&
          g_strcmp0 (path, dir) == 0)
        icon = places[i].icon;
    }
  g_free (path);
  return icon;
}

GIcon *
mc_entry_get_icon (const McEntry *entry)
{
  GIcon *icon;

  if (entry->is_dir)
    {
      const gchar *special = special_folder_icon (entry->uri);
      const gchar *names[] = { special != NULL ? special : "folder",
                               "folder", NULL };

      icon = g_themed_icon_new_from_names ((gchar **) names, -1);
    }
  else
    {
      gchar *type = mc_entry_get_content_type (entry);

      icon = g_content_type_get_icon (type);
      g_free (type);
    }

  if (entry->is_symlink)
    {
      GIcon  *link = g_themed_icon_new ("emblem-symbolic-link");
      GEmblem *emblem = g_emblem_new (link);
      GIcon  *with = g_emblemed_icon_new (icon, emblem);

      g_object_unref (emblem);
      g_object_unref (link);
      g_object_unref (icon);
      icon = with;
    }
  return icon;
}

gchar *
mc_installed_path (const gchar *built_in, const gchar *beside)
{
#ifdef G_OS_WIN32
  gchar *base = g_win32_get_package_installation_directory_of_module (NULL);
  gchar *path = g_build_filename (base, beside, NULL);

  g_free (base);
  return path;
#else
  return g_strdup (built_in);
#endif
}
