/* links-core.c - see links-core.h. */
#define _GNU_SOURCE
#include "links-core.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../plugin-i18n.h"

static gboolean
is_there (const gchar *folder, const gchar *name)
{
  gchar      *path = g_build_filename (folder, name, NULL);
  struct stat st;
  gboolean    there = lstat (path, &st) == 0;

  g_free (path);
  return there;
}

gchar *
links_suggest_name (const gchar *folder, const gchar *name)
{
  gchar *base, *found;
  gint   n;

  if (!is_there (folder, name))
    return g_strdup (name);
  base = g_strdup_printf (_("Link to %s"), name);
  found = g_strdup (base);
  for (n = 2; is_there (folder, found); n++)
    {
      g_free (found);
      found = g_strdup_printf ("%s (%d)", base, n);
    }
  g_free (base);
  return found;
}

/* The way from the folder `from` to the folder `to`, both without links in
 * their paths: "", "../../b/". */
static gchar *
way (const gchar *from, const gchar *to)
{
  GString *out = g_string_new (NULL);
  gchar  **a = g_strsplit (from + 1, "/", -1);
  gchar  **b = g_strsplit (to + 1, "/", -1);
  guint    same = 0, i;

  while (a[same] != NULL && b[same] != NULL && *a[same] != '\0' &&
         g_str_equal (a[same], b[same]))
    same++;
  for (i = same; a[i] != NULL; i++)
    if (*a[i] != '\0')
      g_string_append (out, "../");
  for (i = same; b[i] != NULL; i++)
    if (*b[i] != '\0')
      g_string_append_printf (out, "%s/", b[i]);
  g_strfreev (a);
  g_strfreev (b);
  return g_string_free (out, FALSE);
}

static gboolean
failed (GError **error, const gchar *what)
{
  gint saved = errno;

  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved), "%s: %s",
               what, g_strerror (saved));
  return FALSE;
}

gchar *
links_target (const gchar *dir, const gchar *name, const gchar *folder,
              gboolean relative, GError **error)
{
  gchar *to, *from, *between, *target;

  if (!relative)
    return g_build_filename (dir, name, NULL);
  /* The system follows ".." from where the folder really is. */
  if ((to = realpath (dir, NULL)) == NULL)
    {
      failed (error, dir);
      return NULL;
    }
  if ((from = realpath (folder, NULL)) == NULL)
    {
      failed (error, folder);
      free (to);
      return NULL;
    }
  between = way (from, to);
  target = g_strconcat (between, name, NULL);
  g_free (between);
  free (from);
  free (to);
  return target;
}

static gboolean
is_name (const gchar *name)
{
  return *name != '\0' && strchr (name, '/') == NULL &&
         !g_str_equal (name, ".") && !g_str_equal (name, "..");
}

gboolean
links_make (const gchar *dir, const gchar *const *names, const gchar *folder,
            const gchar *new_name, gboolean relative, GError **error)
{
  gint     fd = open (folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  gboolean ok = TRUE;
  guint    made = 0, i;

  if (fd < 0)
    return failed (error, folder);
  for (i = 0; ok && names[i] != NULL; i++)
    {
      const gchar *name = new_name != NULL && names[1] == NULL ? new_name
                                                               : names[i];
      gchar *target;

      if (!is_name (name))
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                       _("Not a file name: %s"), name);
          ok = FALSE;
          break;
        }
      target = links_target (dir, names[i], folder, relative, error);
      ok = target != NULL;
      if (ok && symlinkat (target, fd, name) != 0)
        {
          if (errno == EEXIST)
            g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                         _("“%s” is there already"), name);
          else if (errno == EPERM || errno == EOPNOTSUPP)
            g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                                 _("The disk of that folder cannot hold links"));
          else
            failed (error, name);
          ok = FALSE;
        }
      if (ok)
        made++;
      g_free (target);
    }
  /* All or none: away with those just made (links, still). */
  for (i = 0; !ok && i < made; i++)
    {
      struct stat st;

      if (fstatat (fd, names[i], &st, AT_SYMLINK_NOFOLLOW) == 0 &&
          S_ISLNK (st.st_mode))
        unlinkat (fd, names[i], 0);
    }
  close (fd);
  return ok;
}
