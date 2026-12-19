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
  g_free (entry);
}

McEntry *
mc_entry_copy (const McEntry *entry)
{
  McEntry *copy = g_memdup2 (entry, sizeof *entry);

  copy->name = g_strdup (entry->name);
  copy->uri = g_strdup (entry->uri);
  return copy;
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
