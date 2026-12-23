/* search.c - finding files under a folder. See search.h. */
#include "search.h"

#include <string.h>

#include "namematch.h"

#define BLOCK (256 * 1024)

typedef struct {
  McNameMatch  *names;
  GRegex       *utf8;           /* the text sought; NULL: none */
  GRegex       *latin1;         /* the same in Latin-1, if written otherwise */
  gboolean      ascii;          /* the text is: any encoding will do */
  gsize         overlap;        /* between two blocks, not to cut it */
  gboolean      hidden;
  gboolean    (*found) (const McEntry *entry, gpointer data);
  void        (*entering) (const gchar *folder_uri, gpointer data);
  gpointer      data;
  McSearchCount count;
  gboolean      stop;
  GCancellable *cancellable;
} Search;

/* ---- the text of a file -------------------------------------------------- */

static gboolean
block_has_text (const Search *s, const gchar *block, gsize length)
{
  gboolean has;

  if (s->ascii || g_utf8_validate (block, length, NULL))
    has = g_regex_match_full (s->utf8, block, length, 0, 0, NULL, NULL);
  else
    {
      gchar *valid = g_utf8_make_valid (block, length);

      has = g_regex_match_full (s->utf8, valid, -1, 0, 0, NULL, NULL);
      g_free (valid);
    }
  return has || (s->latin1 != NULL &&
                 g_regex_match_full (s->latin1, block, length, 0, 0, NULL,
                                     NULL));
}

/* Opening a pipe or a device may wait for ever: only what is a file. */
static gboolean
is_regular (const McEntry *entry)
{
  GFile    *file;
  GFileType type;

  if (mc_vfs_for_uri (entry->uri) != mc_vfs_gio ())
    return TRUE;
  file = g_file_new_for_uri (entry->uri);
  type = g_file_query_file_type (file, G_FILE_QUERY_INFO_NONE, NULL);
  g_object_unref (file);
  return type == G_FILE_TYPE_REGULAR;
}

/* FALSE too if it cannot be read (counted). A file of no bytes has no text;
 * so are those of /proc, some of which never end. */
static gboolean
file_has_text (Search *s, const McEntry *entry)
{
  GInputStream *in;
  gchar        *buffer;
  gsize         kept = 0;
  gboolean      has = FALSE;
  gssize        n;

  if (entry->size == 0 || !is_regular (entry))
    return FALSE;
  in = mc_vfs_for_uri (entry->uri)->open_read (entry->uri, s->cancellable,
                                               NULL);
  if (in == NULL)
    {
      s->count.unreadable++;
      return FALSE;
    }
  buffer = g_malloc (s->overlap + BLOCK);
  while (!has && (n = g_input_stream_read (in, buffer + kept, BLOCK,
                                           s->cancellable, NULL)) > 0)
    {
      gsize length = kept + n;

      has = block_has_text (s, buffer, length);
      kept = MIN (length, s->overlap);
      memmove (buffer, buffer + length - kept, kept);
    }
  if (!has && n < 0 && !g_cancellable_is_cancelled (s->cancellable))
    s->count.unreadable++;
  g_free (buffer);
  g_input_stream_close (in, NULL, NULL);
  g_object_unref (in);
  return has;
}

static gboolean
prepare_text (Search *s, const McSearchOptions *options, GError **error)
{
  GRegexCompileFlags flags = G_REGEX_OPTIMIZE |
      (options->match_case ? 0 : G_REGEX_CASELESS);
  gchar             *escaped, *latin1;

  if (options->text == NULL || *options->text == '\0')
    return TRUE;
  s->ascii = g_str_is_ascii (options->text);
  s->overlap = strlen (options->text) * 4 + 8;
  escaped = g_regex_escape_string (options->text, -1);
  s->utf8 = g_regex_new (escaped, flags | (s->ascii ? G_REGEX_RAW : 0), 0,
                         error);
  latin1 = s->ascii ? NULL : g_convert (escaped, -1, "ISO-8859-1", "UTF-8",
                                        NULL, NULL, NULL);
  if (latin1 != NULL)
    s->latin1 = g_regex_new (latin1, flags | G_REGEX_RAW, 0, NULL);
  g_free (latin1);
  g_free (escaped);
  return s->utf8 != NULL;
}

/* ---- the folders ---------------------------------------------------------- */

static gint
by_name (gconstpointer a, gconstpointer b)
{
  return mc_entry_compare (*(McEntry *const *) a, *(McEntry *const *) b,
                           MC_SORT_NAME, FALSE);
}

/* What is in this folder first, then the folders in it. */
static gboolean
look_into (Search *s, const gchar *uri, GError **error)
{
  GPtrArray *entries;
  guint      i;

  if (s->entering != NULL)
    s->entering (uri, s->data);
  entries = mc_vfs_for_uri (uri)->list (uri, s->cancellable, error);
  if (entries == NULL)
    return FALSE;
  s->count.folders++;
  g_ptr_array_sort (entries, by_name);

  for (i = 0; i < entries->len && !s->stop; i++)
    {
      const McEntry *entry = g_ptr_array_index (entries, i);

      if (g_cancellable_is_cancelled (s->cancellable))
        break;
      if ((entry->is_hidden && !s->hidden) ||
          !mc_name_match_test (s->names, entry->name) ||
          (s->utf8 != NULL && (entry->is_dir || !file_has_text (s, entry))))
        continue;
      if (!s->found (entry, s->data))
        s->stop = TRUE;
    }
  for (i = 0; i < entries->len && !s->stop; i++)
    {
      const McEntry *entry = g_ptr_array_index (entries, i);

      if (g_cancellable_is_cancelled (s->cancellable))
        break;
      if (entry->is_dir && !entry->is_symlink &&
          (!entry->is_hidden || s->hidden) &&
          !look_into (s, entry->uri, NULL) &&
          !g_cancellable_is_cancelled (s->cancellable))
        s->count.unreadable++;
    }
  g_ptr_array_unref (entries);
  return TRUE;
}

gboolean
mc_search (const gchar *folder_uri, const McSearchOptions *options,
           gboolean (*found) (const McEntry *entry, gpointer data),
           void (*entering) (const gchar *folder_uri, gpointer data),
           gpointer data, McSearchCount *count, GCancellable *cancellable,
           GError **error)
{
  Search   s = { 0 };
  gboolean ok;

  s.found = found;
  s.entering = entering;
  s.data = data;
  s.hidden = options->hidden;
  s.cancellable = cancellable;
  ok = prepare_text (&s, options, error);
  if (ok)
    {
      s.names = mc_name_match_new (options->names);
      ok = look_into (&s, folder_uri, error);
      mc_name_match_free (s.names);
      if (ok && g_cancellable_set_error_if_cancelled (cancellable, error))
        ok = FALSE;
    }
  g_clear_pointer (&s.utf8, g_regex_unref);
  g_clear_pointer (&s.latin1, g_regex_unref);
  if (count != NULL)
    *count = s.count;
  return ok;
}
