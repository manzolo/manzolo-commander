/* vfs.c - the virtual file system: the registry of providers, and what is
 * common to all of them. */
#include "vfs.h"

#include <string.h>
#include <sys/stat.h>
#ifdef G_OS_WIN32
#include <windows.h>
#endif

static GPtrArray *providers;    /* const McVfs*, the first asked last */
static GPtrArray *batches;      /* const McVfsBatch*, or NULL, one for each */
static GPtrArray *locks;        /* const McVfsLock*, or NULL, one for each */
static GPtrArray *closers;      /* what closes their connections, or NULL */

void
mc_vfs_init (void)
{
  if (providers != NULL)
    return;
  providers = g_ptr_array_new ();
  g_ptr_array_add (providers, (gpointer) mc_vfs_gio ());
  batches = g_ptr_array_new ();
  g_ptr_array_add (batches, NULL);
  locks = g_ptr_array_new ();
  g_ptr_array_add (locks, NULL);
  closers = g_ptr_array_new ();
  g_ptr_array_add (closers, NULL);
}

void
mc_vfs_register (const McVfs *vfs)
{
  g_return_if_fail (vfs != NULL && vfs->handles != NULL && vfs->list != NULL);

  mc_vfs_init ();
  g_ptr_array_add (providers, (gpointer) vfs);
  g_ptr_array_add (batches, NULL);
  g_ptr_array_add (locks, NULL);
  g_ptr_array_add (closers, NULL);
}

void
mc_vfs_register_batch (const McVfs *vfs, const McVfsBatch *batch)
{
  guint i;

  g_return_if_fail (vfs != NULL && batch != NULL && batch->begin != NULL &&
                    batch->changed != NULL && batch->end != NULL);
  mc_vfs_init ();
  for (i = 1; i < providers->len; i++)
    if (g_ptr_array_index (providers, i) == vfs)
      g_ptr_array_index (batches, i) = (gpointer) batch;
}

const McVfsBatch *
mc_vfs_get_batch (const McVfs *vfs)
{
  guint i;

  mc_vfs_init ();
  for (i = 0; i < providers->len; i++)
    if (g_ptr_array_index (providers, i) == vfs)
      return g_ptr_array_index (batches, i);
  return NULL;
}

void
mc_vfs_register_lock (const McVfs *vfs, const McVfsLock *lock)
{
  guint i;

  g_return_if_fail (vfs != NULL && lock != NULL && lock->state != NULL &&
                    lock->unlock != NULL);
  mc_vfs_init ();
  for (i = 1; i < providers->len; i++)
    if (g_ptr_array_index (providers, i) == vfs)
      g_ptr_array_index (locks, i) = (gpointer) lock;
}

const McVfsLock *
mc_vfs_get_lock (const gchar *uri)
{
  const McVfs     *vfs = mc_vfs_for_uri (uri);
  const McVfsLock *lock = NULL;
  guint            i;

  for (i = 0; i < providers->len; i++)
    if (g_ptr_array_index (providers, i) == vfs)
      lock = g_ptr_array_index (locks, i);
  return lock != NULL && lock->state (uri) != MC_LOCK_NONE ? lock : NULL;
}

void
mc_vfs_register_disconnect (const McVfs *vfs,
                            void (*disconnect) (const gchar *uri))
{
  guint i;

  g_return_if_fail (vfs != NULL && disconnect != NULL);
  mc_vfs_init ();
  for (i = 1; i < providers->len; i++)
    if (g_ptr_array_index (providers, i) == vfs)
      g_ptr_array_index (closers, i) = (gpointer) disconnect;
}

void (*
mc_vfs_get_disconnect (const gchar *uri)) (const gchar *uri)
{
  const McVfs *vfs = mc_vfs_for_uri (uri);
  gpointer     closer = NULL;
  guint        i;

  for (i = 0; i < providers->len; i++)
    if (g_ptr_array_index (providers, i) == vfs)
      closer = g_ptr_array_index (closers, i);
  return (void (*) (const gchar *)) closer;
}

void
mc_vfs_batch_begin (void)
{
  guint i;

  mc_vfs_init ();
  for (i = 0; i < batches->len; i++)
    if (g_ptr_array_index (batches, i) != NULL)
      ((const McVfsBatch *) g_ptr_array_index (batches, i))->begin ();
}

gboolean
mc_vfs_batch_changed (void)
{
  guint i;

  for (i = 0; i < batches->len; i++)
    if (g_ptr_array_index (batches, i) != NULL &&
        ((const McVfsBatch *) g_ptr_array_index (batches, i))->changed ())
      return TRUE;
  return FALSE;
}

gboolean
mc_vfs_batch_end (gboolean commit, GCancellable *cancellable, GError **error)
{
  gboolean ok = TRUE;
  guint    i;

  for (i = 0; i < batches->len; i++)
    if (g_ptr_array_index (batches, i) != NULL)
      ok = ((const McVfsBatch *) g_ptr_array_index (batches, i))->end (
               commit && ok, cancellable, ok ? error : NULL) && ok;
  return ok;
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
    {
      g_ptr_array_set_size (providers, n_providers);
      g_ptr_array_set_size (batches, n_providers);
      g_ptr_array_set_size (locks, n_providers);
      g_ptr_array_set_size (closers, n_providers);
    }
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

/* "/home/me/a.zip/folder", or "/home/me/a.zip/": a path that goes on after a
 * file which can be entered. NULL for any other. */
static gchar *
uri_inside_file (GFile *file, gboolean ends_with_slash)
{
  GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
  GFile     *at = g_object_ref (file);
  gchar     *uri = NULL;
  GFileType  type;

  while (at != NULL &&
         (type = g_file_query_file_type (at, G_FILE_QUERY_INFO_NONE, NULL))
             == G_FILE_TYPE_UNKNOWN)
    {
      GFile *up = g_file_get_parent (at);

      g_ptr_array_add (names, g_file_get_basename (at));
      g_object_unref (at);
      at = up;
    }
  if (at != NULL && type == G_FILE_TYPE_REGULAR &&
      (names->len > 0 || ends_with_slash))
    {
      gchar   *file_uri = g_file_get_uri (at);
      McEntry *entry = mc_vfs_gio ()->stat (file_uri, NULL, NULL);
      guint    i;

      if (entry != NULL)
        uri = mc_vfs_enter (entry);
      for (i = names->len; uri != NULL && i-- > 0;)
        {
          gchar *child = mc_vfs_for_uri (uri)->get_child (
              uri, g_ptr_array_index (names, i));

          g_free (uri);
          uri = child;
        }
      mc_entry_free (entry);
      g_free (file_uri);
    }
  g_clear_object (&at);
  g_ptr_array_unref (names);
  return uri;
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
  uri = g_file_is_native (file)
      ? uri_inside_file (file, g_str_has_suffix (trimmed, "/")) : NULL;
  if (uri == NULL)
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

  text[0] = entry->is_symlink ? 'l' : entry->is_dir ||
            S_ISDIR (entry->mode) ? 'd' : '-';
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

/* ---- the kind of a file as a MIME type ---------------------------------- */

/* The kinds of file this program has something to show for, by the end of
 * the name. Where the system keeps a database of types GIO knows them on
 * its own; on Windows it calls a type by its extension (".pdf") and knows
 * nothing more, so they are spelled here, with the icon of their family.
 * A longer ending comes before the shorter one it ends with. */
static const struct {
  const gchar *ending;
  const gchar *mime;
  const gchar *icon;
} named_types[] = {
  { ".tar.gz", "application/x-compressed-tar", "package-x-generic" },
  { ".tar.bz2", "application/x-bzip-compressed-tar", "package-x-generic" },
  { ".tar.xz", "application/x-xz-compressed-tar", "package-x-generic" },
  { ".tar.zst", "application/x-zstd-compressed-tar", "package-x-generic" },
  { ".tar.lzma", "application/x-lzma-compressed-tar", "package-x-generic" },
  { ".tgz", "application/x-compressed-tar", "package-x-generic" },
  { ".tbz2", "application/x-bzip-compressed-tar", "package-x-generic" },
  { ".txz", "application/x-xz-compressed-tar", "package-x-generic" },
  { ".tzst", "application/x-zstd-compressed-tar", "package-x-generic" },
  { ".tlz", "application/x-lzma-compressed-tar", "package-x-generic" },
  { ".zip", "application/zip", "package-x-generic" },
  { ".jar", "application/java-archive", "package-x-generic" },
  { ".tar", "application/x-tar", "package-x-generic" },
  { ".7z", "application/x-7z-compressed", "package-x-generic" },
  { ".rar", "application/vnd.rar", "package-x-generic" },
  { ".cpio", "application/x-cpio", "package-x-generic" },
  { ".iso", "application/x-iso9660-image", "package-x-generic" },
  { ".deb", "application/vnd.debian.binary-package", "package-x-generic" },
  { ".xar", "application/x-xar", "package-x-generic" },
  { ".cab", "application/vnd.ms-cab-compressed", "package-x-generic" },
  { ".pdf", "application/pdf", "x-office-document" },
  { ".png", "image/png", "image-x-generic" },
  { ".jpg", "image/jpeg", "image-x-generic" },
  { ".jpeg", "image/jpeg", "image-x-generic" },
  { ".gif", "image/gif", "image-x-generic" },
  { ".bmp", "image/bmp", "image-x-generic" },
  { ".svg", "image/svg+xml", "image-x-generic" },
  { ".ico", "image/vnd.microsoft.icon", "image-x-generic" },
  { ".tif", "image/tiff", "image-x-generic" },
  { ".tiff", "image/tiff", "image-x-generic" },
  { ".webp", "image/webp", "image-x-generic" },
  { ".txt", "text/plain", "text-x-generic" },
};

static gssize
named_type_index (const gchar *name)
{
  gchar *lower;
  gssize found = -1;
  gsize  i;

  if (name == NULL)
    return -1;
  lower = g_ascii_strdown (name, -1);
  for (i = 0; found < 0 && i < G_N_ELEMENTS (named_types); i++)
    if (g_str_has_suffix (lower, named_types[i].ending))
      found = (gssize) i;
  g_free (lower);
  return found;
}

const gchar *
mc_mime_type_from_name (const gchar *name)
{
  gssize i = named_type_index (name);

  return i >= 0 ? named_types[i].mime : NULL;
}

#ifdef G_OS_WIN32
/* What Windows keeps about an extension, as far as a previewer or an icon
 * can use it. */
typedef struct {
  gchar       *mime;
  const gchar *icon;
} WindowsType;

static gboolean
registered_as_text (const gchar *mime)
{
  static const gchar *const texts[] = {
    "application/json", "application/xml", "application/javascript",
    "application/x-javascript", "application/x-sh", "application/x-yaml",
    "application/sql", "application/xhtml+xml",
  };
  gsize i;

  if (g_str_has_prefix (mime, "text/"))
    return TRUE;
  for (i = 0; i < G_N_ELEMENTS (texts); i++)
    if (g_ascii_strcasecmp (mime, texts[i]) == 0)
      return TRUE;
  return FALSE;
}

/* A value Windows keeps for an extension in its registry ("Content Type",
 * "PerceivedType"), or NULL. */
static gchar *
registry_says (const gchar *extension, const wchar_t *what)
{
  wchar_t *key;
  wchar_t  value[256];
  DWORD    size = sizeof value;
  gchar   *said = NULL;

  if (extension[0] != '.')
    return NULL;
  key = (wchar_t *) g_utf8_to_utf16 (extension, -1, NULL, NULL, NULL);
  if (key != NULL &&
      RegGetValueW (HKEY_CLASSES_ROOT, key, what, RRF_RT_REG_SZ, NULL, value,
                    &size) == ERROR_SUCCESS)
    said = g_utf16_to_utf8 ((const gunichar2 *) value, -1, NULL, NULL, NULL);
  g_free (key);
  return said;
}

/* Text of any dialect is "text/plain": without a database of types nothing
 * says that "text/x-csrc" is text. What is neither text nor picture nor
 * sound is left unknown ("*"), and the text previewer then looks at the
 * first bytes: here it is the only way to know that a .csv registered by a
 * spreadsheet, or a .bat, can be read. */
static WindowsType *
ask_windows (const gchar *type)
{
  static const struct {
    const gchar *family;    /* a PerceivedType of the registry */
    const gchar *prefix;    /* the MIME types of the family, if it has them */
    const gchar *icon;
  } families[] = {
    { "text", "text/", "text-x-generic" },
    { "image", "image/", "image-x-generic" },
    { "audio", "audio/", "audio-x-generic" },
    { "video", "video/", "video-x-generic" },
    { "compressed", NULL, "package-x-generic" },
    { "document", NULL, "x-office-document" },
  };
  WindowsType *known = g_new0 (WindowsType, 1);
  gchar       *said = registry_says (type, L"Content Type");
  gchar       *mime = said != NULL ? g_ascii_strdown (said, -1) : NULL;
  gchar       *family = registry_says (type, L"PerceivedType");
  gint         found = -1;
  gsize        i;

  /* The type registered says more than the family, when there is one. */
  if (mime != NULL && registered_as_text (mime))
    found = 0;
  for (i = 1; found < 0 && mime != NULL && i < G_N_ELEMENTS (families); i++)
    if (families[i].prefix != NULL &&
        g_str_has_prefix (mime, families[i].prefix))
      found = (gint) i;
  for (i = 0; found < 0 && family != NULL && i < G_N_ELEMENTS (families); i++)
    if (g_ascii_strcasecmp (family, families[i].family) == 0)
      found = (gint) i;

  if (found == 0)
    known->mime = g_strdup ("text/plain");
  else if (found > 0 && families[found].prefix != NULL)
    known->mime = mime != NULL && g_str_has_prefix (mime, families[found].prefix)
                      ? g_strdup (mime)
                      : g_strconcat (families[found].prefix, "x-unknown", NULL);
  else
    known->mime = g_strdup ("*");
  if (found >= 0)
    known->icon = families[found].icon;
  else
    known->icon = g_content_type_can_be_executable (type)
                      ? "application-x-executable"
                      : "text-x-generic";
  g_free (family);
  g_free (mime);
  g_free (said);
  return known;
}

/* Asked once for each extension: a folder is full of the same few, and
 * every row drawn asks again. The answers are kept until the program
 * ends. */
static const WindowsType *
windows_type (const McEntry *entry)
{
  static GMutex      lock;
  static GHashTable *asked;
  gchar             *type = mc_entry_get_content_type (entry);
  WindowsType       *known;

  g_mutex_lock (&lock);
  if (asked == NULL)
    asked = g_hash_table_new (g_str_hash, g_str_equal);
  known = g_hash_table_lookup (asked, type);
  if (known == NULL)
    {
      known = ask_windows (type);
      g_hash_table_insert (asked, g_strdup (type), known);
    }
  g_mutex_unlock (&lock);
  g_free (type);
  return known;
}

/* GIO answers with the icon Windows keeps inside a program file, which GTK
 * cannot draw: here the icon of the family, from the theme in the folder. */
static const gchar *
windows_icon_name (const McEntry *entry)
{
  gssize i = named_type_index (entry->name);

  return i >= 0 ? named_types[i].icon : windows_type (entry)->icon;
}
#endif

gchar *
mc_entry_get_mime_type (const McEntry *entry)
{
#ifdef G_OS_WIN32
  const gchar *named;

  if (entry->is_dir)
    return g_strdup ("inode/directory");
  named = mc_mime_type_from_name (entry->name);
  return g_strdup (named != NULL ? named : windows_type (entry)->mime);
#else
  return mc_entry_get_content_type (entry);
#endif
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
#ifdef G_OS_WIN32
      icon = g_themed_icon_new (windows_icon_name (entry));
#else
      gchar *type = mc_entry_get_content_type (entry);

      icon = g_content_type_get_icon (type);
      g_free (type);
#endif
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
