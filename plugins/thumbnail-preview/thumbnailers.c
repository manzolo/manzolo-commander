/* thumbnailers.c - see thumbnailers.h. */
#include "thumbnailers.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <string.h>

#define GROUP "Thumbnailer Entry"

static void
thumbnailer_free (gpointer data)
{
  Thumbnailer *t = data;

  g_free (t->name);
  g_free (t->exec);
  g_strfreev (t->mime_types);
  g_free (t);
}

static gboolean
installed (const gchar *program)
{
  gchar   *found;
  gboolean yes;

  if (g_path_is_absolute (program))
    return g_file_test (program, G_FILE_TEST_IS_EXECUTABLE);
  found = g_find_program_in_path (program);
  yes = found != NULL;
  g_free (found);
  return yes;
}

static Thumbnailer *
read_one (const gchar *path, const gchar *name)
{
  GKeyFile    *kf = g_key_file_new ();
  Thumbnailer *t = NULL;
  gchar       *try_exec;

  if (!g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, NULL))
    goto out;
  try_exec = g_key_file_get_string (kf, GROUP, "TryExec", NULL);
  if (try_exec != NULL && !installed (try_exec))
    {
      g_free (try_exec);
      goto out;
    }
  g_free (try_exec);
  t = g_new0 (Thumbnailer, 1);
  t->exec = g_key_file_get_string (kf, GROUP, "Exec", NULL);
  t->mime_types = g_key_file_get_string_list (kf, GROUP, "MimeType", NULL,
                                              NULL);
  if (t->exec == NULL || t->mime_types == NULL)
    {
      thumbnailer_free (t);
      t = NULL;
      goto out;
    }
  t->name = g_strdup (name);
out:
  g_key_file_free (kf);
  return t;
}

/* g_ptr_array_sort() gives pointers to the elements. */
static gint
compare_names (gconstpointer a, gconstpointer b)
{
  return strcmp (*(const gchar *const *) a, *(const gchar *const *) b);
}

GPtrArray *
thumbnailers_load (const gchar *const *data_dirs)
{
  GPtrArray  *all = g_ptr_array_new_with_free_func (thumbnailer_free);
  GHashTable *seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                            NULL);
  guint       i;

  for (i = 0; data_dirs != NULL && data_dirs[i] != NULL; i++)
    {
      gchar       *dir_path = g_build_filename (data_dirs[i], "thumbnailers",
                                                NULL);
      GDir        *dir = g_dir_open (dir_path, 0, NULL);
      GPtrArray   *names = g_ptr_array_new_with_free_func (g_free);
      const gchar *name;
      guint        k;

      while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
        if (g_str_has_suffix (name, ".thumbnailer"))
          g_ptr_array_add (names, g_strdup (name));
      /* The same order whatever the file system says. */
      g_ptr_array_sort (names, compare_names);
      for (k = 0; k < names->len; k++)
        {
          const gchar *only = g_ptr_array_index (names, k);
          gchar       *path;
          Thumbnailer *t;

          if (g_hash_table_contains (seen, only))
            continue;
          g_hash_table_add (seen, g_strdup (only));
          path = g_build_filename (dir_path, only, NULL);
          t = read_one (path, only);
          if (t != NULL)
            g_ptr_array_add (all, t);
          g_free (path);
        }
      g_ptr_array_unref (names);
      if (dir != NULL)
        g_dir_close (dir);
      g_free (dir_path);
    }
  g_hash_table_unref (seen);
  return all;
}

GPtrArray *
thumbnailers_load_default (void)
{
  const gchar *const *system = g_get_system_data_dirs ();
  GPtrArray          *dirs = g_ptr_array_new ();
  GPtrArray          *all;
  guint               i;

  g_ptr_array_add (dirs, (gpointer) g_get_user_data_dir ());
  for (i = 0; system[i] != NULL; i++)
    g_ptr_array_add (dirs, (gpointer) system[i]);
  g_ptr_array_add (dirs, NULL);
  all = thumbnailers_load ((const gchar *const *) dirs->pdata);
  g_ptr_array_unref (dirs);
  return all;
}

const Thumbnailer *
thumbnailers_find (GPtrArray *thumbnailers, const gchar *content_type)
{
  guint i, k;
  gint  pass;

  /* First a thumbnailer naming the type itself, then a parent type. */
  for (pass = 0; pass < 2; pass++)
    for (i = 0; i < thumbnailers->len; i++)
      {
        const Thumbnailer *t = g_ptr_array_index (thumbnailers, i);

        for (k = 0; t->mime_types[k] != NULL; k++)
          if (pass == 0 ? g_content_type_equals (content_type,
                                                 t->mime_types[k])
                        : g_content_type_is_a (content_type,
                                               t->mime_types[k]))
            return t;
      }
  return NULL;
}

gchar **
thumbnailer_argv (const Thumbnailer *t, const gchar *uri,
                  const gchar *output, gint size)
{
  gchar  **argv = NULL;
  GPtrArray *out;
  gchar   *path = g_filename_from_uri (uri, NULL, NULL);
  gint     argc, i;

  if (!g_shell_parse_argv (t->exec, &argc, &argv, NULL))
    {
      g_free (path);
      return NULL;
    }
  out = g_ptr_array_new ();
  for (i = 0; i < argc; i++)
    {
      GString     *arg = g_string_new (NULL);
      const gchar *c;

      for (c = argv[i]; *c != '\0'; c++)
        {
          if (*c != '%' || c[1] == '\0')
            {
              g_string_append_c (arg, *c);
              continue;
            }
          c++;
          switch (*c)
            {
            case 'u': g_string_append (arg, uri); break;
            case 'i': g_string_append (arg, path != NULL ? path : ""); break;
            case 'o': g_string_append (arg, output); break;
            case 's': g_string_append_printf (arg, "%d", size); break;
            case '%': g_string_append_c (arg, '%'); break;
            default:  break;   /* unknown: dropped, as the spec says */
            }
        }
      g_ptr_array_add (out, g_string_free (arg, FALSE));
    }
  g_ptr_array_add (out, NULL);
  g_strfreev (argv);
  g_free (path);
  return (gchar **) g_ptr_array_free (out, FALSE);
}

static gchar *
md5_name (const gchar *text)
{
  gchar *md5 = g_compute_checksum_for_string (G_CHECKSUM_MD5, text, -1);
  gchar *name = g_strconcat (md5, ".png", NULL);

  g_free (md5);
  return name;
}

gchar *
thumbnail_desktop_cached (const gchar *uri, gint64 mtime)
{
  static const gchar *const sizes[] = { "large", "x-large", "normal" };
  gchar *name = md5_name (uri);
  gchar *found = NULL;
  guint  i;

  for (i = 0; i < G_N_ELEMENTS (sizes) && found == NULL; i++)
    {
      gchar     *path = g_build_filename (g_get_user_cache_dir (),
                                          "thumbnails", sizes[i], name, NULL);
      GdkPixbuf *pixbuf = g_file_test (path, G_FILE_TEST_EXISTS)
                              ? gdk_pixbuf_new_from_file (path, NULL)
                              : NULL;

      if (pixbuf != NULL)
        {
          const gchar *stamp = gdk_pixbuf_get_option (pixbuf,
                                                      "tEXt::Thumb::MTime");

          /* A picture of an older version of the file is no use. */
          if (stamp != NULL && g_ascii_strtoll (stamp, NULL, 10) == mtime)
            found = g_strdup (path);
          g_object_unref (pixbuf);
        }
      g_free (path);
    }
  g_free (name);
  return found;
}

gchar *
thumbnail_own_path (const gchar *uri, gint64 mtime, guint64 size)
{
  gchar *key = g_strdup_printf ("%s\n%" G_GINT64_FORMAT "\n%" G_GUINT64_FORMAT,
                                uri, mtime, size);
  gchar *name = md5_name (key);
  gchar *path = g_build_filename (g_get_user_cache_dir (), "manzolo-commander",
                                  "thumbnails", name, NULL);

  g_free (name);
  g_free (key);
  return path;
}
