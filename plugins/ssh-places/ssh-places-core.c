/* ssh-places-core.c - no GTK: exercised with local fake programs. */
#include "ssh-places-core.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>

#include "../plugin-i18n.h"

void
ssh_place_free (SshPlace *p)
{
  if (p == NULL)
    return;
  g_free (p->name);
  g_free (p->host);
  g_free (p->user);
  g_free (p->folder);
  g_free (p->key);
  g_free (p);
}

static gboolean
plain (const gchar *text, const gchar *extra)
{
  const guchar *s = (const guchar *) text;

  if (s == NULL || *s == 0 || *s == '-')
    return FALSE;
  for (; *s; s++)
    if (!g_ascii_isalnum (*s) && strchr (extra, *s) == NULL)
      return FALSE;
  return TRUE;
}

gboolean
ssh_place_validate (const SshPlace *p, GError **error)
{
  const gchar *problem = NULL;

  if (!plain (p->name, "_.- ") || g_str_equal (p->name, ".") ||
      g_str_equal (p->name, "..") || strlen (p->name) > 100)
    problem = _("Use a connection name of up to 100 letters, digits, spaces, dots, underscores or hyphens.");
  else if (!plain (p->host, ".-:"))
    problem = _("Enter a host name or IP address, without a scheme, user or brackets.");
  else if (strchr (p->host, ':') != NULL)
    {
      GInetAddress *address = g_inet_address_new_from_string (p->host);

      if (address == NULL)
        problem = _("Enter a valid IPv6 address, without brackets.");
      g_clear_object (&address);
    }
  if (problem == NULL && !plain (p->user, "_.-"))
    problem = _("Enter an SSH user name (letters, digits, dots, underscores or hyphens).");
  if (problem == NULL && (p->port == 0 || p->port > 65535))
    problem = _("The port must be between 1 and 65535.");
  if (problem == NULL && (p->folder == NULL || p->folder[0] != '/' ||
                           !g_utf8_validate (p->folder, -1, NULL)))
    problem = _("Enter an absolute remote folder, starting with /.");
  if (problem == NULL)
    for (const gchar *s = p->folder; *s; s++)
      if ((guchar) *s < 32 || *s == 127)
        problem = _("The remote folder cannot contain control characters.");
  if (problem == NULL && p->key != NULL && *p->key != '\0')
    {
      if (!g_path_is_absolute (p->key) || !g_utf8_validate (p->key, -1, NULL))
        problem = _("Choose the key with its whole path, or leave it empty.");
      for (const gchar *s = p->key; *s; s++)
        if ((guchar) *s < 32 || *s == 127)
          problem = _("Choose the key with its whole path, or leave it empty.");
#ifndef G_OS_WIN32
      /* It goes through the options of sshfs and then of ssh, where these
       * mean something else. */
      if (problem == NULL && strpbrk (p->key, " ,\"'\\%$#") != NULL)
        problem = _("sshfs does not take a key whose path has spaces, quotes or one of , \\ % $ #: move or rename it.");
#endif
    }
  if (problem != NULL)
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, problem);
  return problem == NULL;
}

gchar *
ssh_place_remote_host (const SshPlace *p)
{
  return strchr (p->host, ':') != NULL ? g_strdup_printf ("[%s]", p->host)
                                      : g_strdup (p->host);
}

gchar *
ssh_place_uri (const SshPlace *p)
{
  gchar *host = ssh_place_remote_host (p);
  gchar *user = g_uri_escape_string (p->user, NULL, FALSE);
  gchar *folder = g_uri_escape_string (p->folder, "/", FALSE);
  gchar *uri = g_strdup_printf ("sftp://%s@%s:%u%s", user, host, p->port, folder);

  g_free (host);
  g_free (user);
  g_free (folder);
  return uri;
}

gchar *
ssh_places_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "manzolo-commander",
                            "ssh-places.ini", NULL);
}

GPtrArray *
ssh_places_load (const gchar *path, GError **error)
{
  GKeyFile *ini = g_key_file_new ();
  GPtrArray *places = g_ptr_array_new_with_free_func ((GDestroyNotify) ssh_place_free);
  GError *local = NULL;
  gchar **groups = NULL;

  if (!g_key_file_load_from_file (ini, path, G_KEY_FILE_NONE, &local))
    {
      if (g_error_matches (local, G_FILE_ERROR, G_FILE_ERROR_NOENT))
        g_clear_error (&local);
      goto out;
    }
  groups = g_key_file_get_groups (ini, NULL);
  for (guint i = 0; groups[i] != NULL && local == NULL; i++)
    {
      SshPlace *p = g_new0 (SshPlace, 1);

      p->name = g_key_file_get_string (ini, groups[i], "name", NULL);
      p->host = g_key_file_get_string (ini, groups[i], "host", NULL);
      p->user = g_key_file_get_string (ini, groups[i], "user", NULL);
      p->folder = g_key_file_get_string (ini, groups[i], "folder", NULL);
      p->port = g_key_file_get_integer (ini, groups[i], "port", NULL);
      p->key = g_key_file_get_string (ini, groups[i], "key", NULL);
      if (ssh_place_validate (p, &local))
        for (guint j = 0; j < places->len; j++)
          if (g_str_equal (p->name, ((SshPlace *) places->pdata[j])->name))
            {
              g_set_error_literal (&local, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                   _("Duplicate SSH connection name."));
              break;
            }
      if (local == NULL)
        g_ptr_array_add (places, p);
      else
        ssh_place_free (p);
    }
out:
  g_strfreev (groups);
  g_key_file_unref (ini);
  if (local != NULL)
    {
      g_propagate_error (error, local);
      g_ptr_array_unref (places);
      return NULL;
    }
  return places;
}

gboolean
ssh_places_save (const gchar *path, GPtrArray *places, GError **error)
{
  GKeyFile *ini = g_key_file_new ();
  gchar *dir = g_path_get_dirname (path);
  gchar *data = NULL;
  GFile *file;
  gboolean ok = FALSE;

  for (guint i = 0; i < places->len; i++)
    {
      SshPlace *p = places->pdata[i];
      gchar *group = g_strdup_printf ("connection %u", i + 1);

      if (!ssh_place_validate (p, error))
        { g_free (group); goto out; }
      for (guint j = 0; j < i; j++)
        if (g_str_equal (p->name, ((SshPlace *) places->pdata[j])->name))
          {
            g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                                 _("There is already a connection with this name."));
            g_free (group);
            goto out;
          }
      g_key_file_set_string (ini, group, "name", p->name);
      g_key_file_set_string (ini, group, "host", p->host);
      g_key_file_set_string (ini, group, "user", p->user);
      g_key_file_set_string (ini, group, "folder", p->folder);
      g_key_file_set_integer (ini, group, "port", p->port);
      if (p->key != NULL && *p->key != '\0')
        g_key_file_set_string (ini, group, "key", p->key);
      g_free (group);
    }
  if (g_mkdir_with_parents (dir, 0700) != 0)
    {
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errno),
                   _("Cannot create %s: %s"), dir, g_strerror (errno));
      goto out;
    }
  data = g_key_file_to_data (ini, NULL, NULL);
  file = g_file_new_for_path (path);
  /* Replace privately and atomically; only these six fields survive. */
  ok = g_file_replace_contents (file, data, strlen (data), NULL, FALSE,
                                G_FILE_CREATE_PRIVATE | G_FILE_CREATE_REPLACE_DESTINATION,
                                NULL, NULL, error);
  g_object_unref (file);
out:
  g_free (data);
  g_free (dir);
  g_key_file_unref (ini);
  return ok;
}

SshBackend
ssh_backend_choose (const gchar *const *schemes)
{
  gchar *program;

  for (guint i = 0; schemes != NULL && schemes[i] != NULL; i++)
    if (g_str_equal (schemes[i], "sftp"))
      return SSH_BACKEND_GVFS;
  program = g_find_program_in_path ("sshfs");
  if (program == NULL)
    return SSH_BACKEND_NONE;
  g_free (program);
  return SSH_BACKEND_SSHFS;
}
