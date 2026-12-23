/* pathhints.c - recent folders, and hints for a path. See pathhints.h. */
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

#include "pathhints.h"

#define SAVE_AFTER_SECONDS 2

/* ---- the folders seen lately --------------------------------------------- */

static GPtrArray *recent;       /* NULL until the first use */
static guint      save_timer;

gchar *
mc_recent_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "manzolo-commander",
                           "recent-folders", NULL);
}

static gboolean
worth_keeping (const gchar *uri)
{
  const gchar *host = uri != NULL ? strstr (uri, "://") : NULL;
  gsize        n;

  if (host == NULL || strpbrk (uri, "\r\n") != NULL
      || g_str_has_prefix (uri, "trash:"))
    return FALSE;
  /* sftp://me:secret@host/: a password is not for a file. */
  host += 3;
  n = strcspn (host, "/");
  return !(memchr (host, ':', n) != NULL && memchr (host, '@', n) != NULL
           && (const gchar *) memchr (host, ':', n)
                  < (const gchar *) memchr (host, '@', n));
}

static GPtrArray *
recent_get (void)
{
  gchar  *path, *text = NULL;
  gchar **lines;
  gsize   i;

  if (recent != NULL)
    return recent;
  recent = g_ptr_array_new_with_free_func (g_free);
  path = mc_recent_path ();
  if (g_file_get_contents (path, &text, NULL, NULL)
      && g_utf8_validate (text, -1, NULL))
    {
      lines = g_strsplit (text, "\n", -1);
      for (i = 0; lines[i] != NULL && recent->len < MC_RECENT_MAX; i++)
        if (worth_keeping (g_strstrip (lines[i])))
          g_ptr_array_add (recent, g_strdup (lines[i]));
      g_strfreev (lines);
    }
  g_free (text);
  g_free (path);
  return recent;
}

const GPtrArray *
mc_recent_list (void)
{
  return recent_get ();
}

void
mc_recent_flush (void)
{
  GString *text;
  gchar   *path, *folder;
  guint    i;

  if (save_timer == 0)
    return;
  g_source_remove (save_timer);
  save_timer = 0;

  text = g_string_new (NULL);
  for (i = 0; i < recent_get ()->len; i++)
    g_string_append_printf (text, "%s\n",
                            (const gchar *) g_ptr_array_index (recent, i));
  path = mc_recent_path ();
  folder = g_path_get_dirname (path);
  g_mkdir_with_parents (folder, 0700);
  /* A help lost is not worth a message. */
  if (g_file_set_contents (path, text->str, text->len, NULL))
    g_chmod (path, 0600);
  g_free (folder);
  g_free (path);
  g_string_free (text, TRUE);
}

static gboolean
on_save_timer (gpointer user_data)
{
  mc_recent_flush ();
  return G_SOURCE_REMOVE;
}

void
mc_recent_add (const gchar *uri)
{
  GPtrArray *list = recent_get ();
  guint      i;

  if (!worth_keeping (uri))
    return;
  if (list->len > 0 && g_str_equal (g_ptr_array_index (list, 0), uri))
    return;
  uri = g_strdup (uri);         /* it may be the one about to be removed */
  for (i = 0; i < list->len; i++)
    if (g_str_equal (g_ptr_array_index (list, i), uri))
      {
        g_ptr_array_remove_index (list, i);
        break;
      }
  g_ptr_array_insert (list, 0, (gpointer) uri);
  if (list->len > MC_RECENT_MAX)
    g_ptr_array_set_size (list, MC_RECENT_MAX);
  if (save_timer == 0)
    save_timer = g_timeout_add_seconds (SAVE_AFTER_SECONDS, on_save_timer,
                                        NULL);
}

void
mc_recent_clear (void)
{
  gchar *path = mc_recent_path ();

  g_ptr_array_set_size (recent_get (), 0);
  if (save_timer != 0)
    g_source_remove (save_timer);
  save_timer = 0;
  g_unlink (path);
  g_free (path);
}

void
mc_recent_reload (void)
{
  g_clear_pointer (&recent, g_ptr_array_unref);
}

/* ---- a path being typed --------------------------------------------------- */

gboolean
mc_hint_split (const gchar *text, gchar **folder, gchar **beginning)
{
  gchar       *path;
  const gchar *end;

  if (text[0] == '~' && G_IS_DIR_SEPARATOR (text[1]))
    path = g_strconcat (g_get_home_dir (), text + 1, NULL);
  else
    path = g_strdup (text);
  if (!g_path_is_absolute (path))
    {
      g_free (path);
      return FALSE;
    }
  end = path + strlen (path);
  while (end > path && !G_IS_DIR_SEPARATOR (end[-1]))
    end--;
  *folder = g_strndup (path, end - path);
  *beginning = g_strdup (end);
  g_free (path);
  return TRUE;
}

static gint
compare_names (gconstpointer a, gconstpointer b)
{
  return g_utf8_collate (*(const gchar *const *) a, *(const gchar *const *) b);
}

GPtrArray *
mc_hint_folders (const gchar *folder)
{
  GPtrArray       *names = g_ptr_array_new_with_free_func (g_free);
  GFile           *file = g_file_new_for_path (folder);
  GFileEnumerator *found;
  GFileInfo       *info;

  /* Links followed: one to a folder is a folder. */
  found = g_file_enumerate_children (file,
                                     G_FILE_ATTRIBUTE_STANDARD_NAME ","
                                     G_FILE_ATTRIBUTE_STANDARD_TYPE,
                                     G_FILE_QUERY_INFO_NONE, NULL, NULL);
  g_object_unref (file);
  if (found == NULL)
    return names;
  while ((info = g_file_enumerator_next_file (found, NULL, NULL)) != NULL)
    {
      if (g_file_info_get_file_type (info) == G_FILE_TYPE_DIRECTORY
          && g_utf8_validate (g_file_info_get_name (info), -1, NULL))
        g_ptr_array_add (names, g_strdup (g_file_info_get_name (info)));
      g_object_unref (info);
    }
  g_object_unref (found);
  g_ptr_array_sort (names, compare_names);
  return names;
}

GPtrArray *
mc_hint_match (const GPtrArray *names, const gchar *beginning, gboolean hidden)
{
  GPtrArray *matching = g_ptr_array_new ();
  gchar     *wanted = g_utf8_casefold (beginning, -1);
  guint      i;

  for (i = 0; i < names->len; i++)
    {
      gchar *name = g_ptr_array_index (names, i);
      gchar *folded = g_utf8_casefold (name, -1);

      if (g_str_has_prefix (folded, wanted)
          && (name[0] != '.' || hidden || beginning[0] == '.'))
        g_ptr_array_add (matching, name);
      g_free (folded);
    }
  g_free (wanted);
  return matching;
}

gchar *
mc_hint_common (const GPtrArray *names)
{
  const gchar *first;
  gsize        n;
  guint        i;

  if (names->len == 0)
    return NULL;
  first = g_ptr_array_index (names, 0);
  n = strlen (first);
  for (i = 1; i < names->len; i++)
    {
      const gchar *other = g_ptr_array_index (names, i);
      gsize        same = 0;

      while (same < n && first[same] == other[same])
        same++;
      n = same;
    }
  while (n > 0 && (first[n] & 0xc0) == 0x80)    /* not half a letter */
    n--;
  return g_strndup (first, n);
}

gboolean
mc_hint_contains (const gchar *text, const gchar *part)
{
  gchar   *a = g_utf8_casefold (text, -1);
  gchar   *b = g_utf8_casefold (part, -1);
  gboolean found = strstr (a, b) != NULL;

  g_free (a);
  g_free (b);
  return found;
}
