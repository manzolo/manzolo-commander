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
  const McSearchOptions *options;
  gboolean    (*found) (const McEntry *entry, gpointer data);
  void        (*entering) (const gchar *folder_uri, gpointer data);
  gpointer      data;
  McSearchCount count;
  gboolean      stop;
  GCancellable *cancellable;
} Search;

/* ---- the text of a file -------------------------------------------------- */

/* The line of the last file whose text was found, for `found` to ask. */
static GPrivate line_found = G_PRIVATE_INIT (g_free);

#define BEFORE 40               /* bytes of the line kept before the text */
#define LINE   200              /* and in all */

static void
keep_line (const gchar *block, gsize length, gint from, gint to)
{
  gsize  start = from, end = to;
  gchar *valid, *text;

  while (start > 0 && from - start < BEFORE && block[start - 1] != '\n' &&
         block[start - 1] != '\r')
    start--;
  /* not from the middle of a letter */
  while (start < (gsize) from && ((guchar) block[start] & 0xc0) == 0x80)
    start++;
  while (end < length && end - start < LINE && block[end] != '\n' &&
         block[end] != '\r')
    end++;
  while (end > (gsize) to && end < length &&
         ((guchar) block[end] & 0xc0) == 0x80)
    end--;
  if (g_utf8_validate (block + start, end - start, NULL))
    valid = g_strndup (block + start, end - start);
  else
    {
      valid = g_convert (block + start, end - start, "UTF-8", "ISO-8859-1",
                         NULL, NULL, NULL);
      if (valid == NULL)
        valid = g_utf8_make_valid (block + start, end - start);
    }
  for (text = valid; *text != '\0'; text++)
    if (g_ascii_iscntrl (*text))
      *text = ' ';
  g_private_replace (&line_found, g_strdup (g_strstrip (valid)));
  g_free (valid);
}

gchar *
mc_search_get_line (void)
{
  return g_strdup (g_private_get (&line_found));
}

static gboolean
match_in (const GRegex *regex, const gchar *block, gsize length)
{
  GMatchInfo *info = NULL;
  gboolean    has = g_regex_match_full (regex, block, length, 0, 0, &info,
                                        NULL);
  gint        from, to;

  if (has && g_match_info_fetch_pos (info, 0, &from, &to))
    keep_line (block, length, from, to);
  g_match_info_free (info);
  return has;
}

static gboolean
block_has_text (const Search *s, const gchar *block, gsize length)
{
  gboolean has;

  if (s->ascii || g_utf8_validate (block, length, NULL))
    has = match_in (s->utf8, block, length);
  else
    {
      gchar *valid = g_utf8_make_valid (block, length);

      has = match_in (s->utf8, valid, strlen (valid));
      g_free (valid);
    }
  return has || (s->latin1 != NULL && match_in (s->latin1, block, length));
}

/* FALSE too if it cannot be read (counted). A file of no bytes has no text,
 * and is not opened: such are pipes and devices, where reading may wait for
 * ever, and the files of /proc, some of which never end. */
static gboolean
file_has_text (Search *s, const McEntry *entry)
{
  GInputStream *in;
  gchar        *buffer;
  gsize         kept = 0;
  gboolean      has = FALSE;
  gssize        n;

  if (entry->size == 0)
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

/* ---- what one chooses by, besides the name ---------------------------------- */

#if defined (G_OS_WIN32) || defined (MC_KIND_BY_ENDING)
/* Windows knows a file by what its registry says of the ending of its name:
 * little on a new PC, next to nothing in Windows PE. The endings are ours. */
static gboolean
ends_as (const gchar *name, McKind kind)
{
  static const struct
  {
    McKind       kind;
    const gchar *endings;
  } known[] = {
    { MC_KIND_DOCUMENT,
      " txt log md csv ini cfg conf json xml yml yaml htm html pdf rtf ps djvu "
      "epub doc docx docm dot dotx xls xlsx xlsm ppt pptx pps ppsx odt ods odp "
      "odg ott ots " },
    { MC_KIND_IMAGE,
      " jpg jpeg jpe jfif png gif bmp webp tif tiff svg svgz ico heic heif avif "
      "jxl psd xcf cr2 nef arw dng raf orf rw2 " },
    { MC_KIND_AUDIO,
      " mp3 flac ogg oga opus wav wma m4a aac aif aiff mid midi ape " },
    { MC_KIND_VIDEO,
      " mp4 m4v mkv webm avi mov wmv mpg mpeg ogv flv 3gp mts m2ts vob " },
    { MC_KIND_ARCHIVE,
      " zip 7z rar tar gz tgz bz2 tbz tbz2 xz txz zst lz lzma cab iso deb rpm "
      "jar " },
  };
  const gchar *dot = strrchr (name, '.');
  gchar       *lower, *wanted;
  gboolean     is = FALSE;
  gsize        i;

  if (dot == NULL || dot == name || strchr (dot, ' ') != NULL)
    return FALSE;
  lower = g_ascii_strdown (dot + 1, -1);
  wanted = g_strdup_printf (" %s ", lower);
  for (i = 0; i < G_N_ELEMENTS (known); i++)
    if (known[i].kind == kind)
      is = strstr (known[i].endings, wanted) != NULL;
  g_free (wanted);
  g_free (lower);
  return is;
}
#else
static gboolean
is_one_of (const gchar *type, const gchar *const *kinds)
{
  for (; *kinds != NULL; kinds++)
    if (g_content_type_is_a (type, *kinds))
      return TRUE;
  return FALSE;
}

static gboolean
type_is (const McEntry *entry, McKind kind)
{
  static const gchar *const documents[] = {
    "text/plain", "text/html", "application/pdf", "application/rtf",
    "application/msword", "application/vnd.ms-excel",
    "application/vnd.ms-powerpoint", "application/epub+zip",
    "application/postscript", "image/vnd.djvu", NULL
  };
  static const gchar *const archives[] = {
    "application/zip", "application/x-tar", "application/x-7z-compressed",
    "application/vnd.rar", "application/x-rar", "application/gzip",
    "application/x-gzip", "application/x-bzip2", "application/x-bzip",
    "application/x-xz", "application/zstd", "application/x-cd-image",
    "application/x-compressed-tar", "application/x-xz-compressed-tar",
    "application/x-bzip-compressed-tar", "application/x-bzip2-compressed-tar",
    "application/x-zstd-compressed-tar", "application/vnd.debian.binary-package",
    NULL
  };
  gchar   *type, *mime;
  gboolean is;

  type = entry->content_type != NULL
             ? g_strdup (entry->content_type)
             : g_content_type_guess (entry->name, NULL, 0, NULL);
  mime = g_content_type_get_mime_type (type);
  if (mime == NULL)
    mime = g_strdup ("application/octet-stream");
  /* ODT, DOCX and EPUB are zips too: a document is never an archive */
  is = is_one_of (type, documents) ||
       g_str_has_prefix (mime, "application/vnd.oasis.opendocument.") ||
       g_str_has_prefix (mime, "application/vnd.openxmlformats-officedocument.");
  switch (kind)
    {
    case MC_KIND_DOCUMENT:
      break;
    case MC_KIND_IMAGE:
      is = !is && g_str_has_prefix (mime, "image/");
      break;
    case MC_KIND_AUDIO:
      is = g_str_has_prefix (mime, "audio/");
      break;
    case MC_KIND_VIDEO:
      is = g_str_has_prefix (mime, "video/");
      break;
    default:
      is = !is && is_one_of (type, archives);
      break;
    }
  g_free (mime);
  g_free (type);
  return is;
}
#endif

gboolean
mc_entry_is_kind (const McEntry *entry, McKind kind)
{
  if (kind == MC_KIND_ANY)
    return TRUE;
  if (entry->is_dir || kind == MC_KIND_FOLDER)
    return entry->is_dir && kind == MC_KIND_FOLDER;
#if defined (G_OS_WIN32) || defined (MC_KIND_BY_ENDING)
  return ends_as (entry->name, kind);
#else
  return type_is (entry, kind);
#endif
}

/* Before the text is looked for: all this is known without opening it. */
static gboolean
is_wanted (const Search *s, const McEntry *entry)
{
  const McSearchOptions *o = s->options;

  if (entry->is_hidden && !s->hidden)
    return FALSE;
  if (o->since != 0 && entry->mtime < o->since)
    return FALSE;
  if ((o->min_size > 0 || o->max_size > 0) &&
      (entry->is_dir || entry->size < o->min_size ||
       (o->max_size > 0 && entry->size > o->max_size)))
    return FALSE;
  return mc_name_match_test (s->names, entry->name) &&
         mc_entry_is_kind (entry, o->kind);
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
      if (!is_wanted (s, entry) ||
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
  s.options = options;
  g_private_replace (&line_found, NULL);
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
