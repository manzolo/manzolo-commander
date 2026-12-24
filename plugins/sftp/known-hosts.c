/* known-hosts.c - see known-hosts.h. */
#include "known-hosts.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

gchar *
known_hosts_path (void)
{
  const gchar *test = g_getenv ("MC_TEST_SSH_DIR");

  return test != NULL
             ? g_build_filename (test, "known_hosts", NULL)
             : g_build_filename (g_get_home_dir (), ".ssh", "known_hosts",
                                 NULL);
}

/* As ssh writes it: with the port only when it is not 22. */
static gchar *
name_for (const gchar *host, guint port)
{
  gchar *lower = g_ascii_strdown (host, -1), *name;

  if (port == 22)
    return lower;
  name = g_strdup_printf ("[%s]:%u", lower, port);
  g_free (lower);
  return name;
}

/* "|1|SALT|HASH": the name hidden, the HMAC-SHA1 of it with the salt. */
static gboolean
hashed_matches (const gchar *pattern, const gchar *name)
{
  gchar  **parts = g_strsplit (pattern, "|", -1);
  gboolean same = FALSE;

  if (g_strv_length (parts) == 4 && g_str_equal (parts[1], "1") &&
      *parts[2] != '\0' && *parts[3] != '\0')
    {
      gsize   n_salt, n_hash, n = 20;
      guchar *salt = g_base64_decode (parts[2], &n_salt);
      guchar *hash = g_base64_decode (parts[3], &n_hash);
      guchar  made[20];
      GHmac  *hmac = g_hmac_new (G_CHECKSUM_SHA1, salt, n_salt);

      g_hmac_update (hmac, (const guchar *) name, -1);
      g_hmac_get_digest (hmac, made, &n);
      same = n_hash == n && memcmp (made, hash, n) == 0;
      g_hmac_unref (hmac);
      g_free (hash);
      g_free (salt);
    }
  g_strfreev (parts);
  return same;
}

/* The first word of a line: names with commas, "*" and "?", and "!" for the
 * ones that are not. */
static gboolean
names_match (const gchar *names, const gchar *name)
{
  gchar  **list;
  gboolean found = FALSE, refused = FALSE;
  guint    i;

  if (*names == '|')
    return hashed_matches (names, name);
  list = g_strsplit (names, ",", -1);
  for (i = 0; list[i] != NULL; i++)
    {
      gboolean     not = *list[i] == '!';
      gchar       *pattern = g_ascii_strdown (list[i] + (not ? 1 : 0), -1);

      if (*pattern != '\0' && g_pattern_match_simple (pattern, name))
        {
          if (not)
            refused = TRUE;
          else
            found = TRUE;
        }
      g_free (pattern);
    }
  g_strfreev (list);
  return found && !refused;
}

typedef gboolean (*EachKey) (const gchar *kind, const gchar *key,
                             gboolean revoked, gpointer user_data);

/* Each key for this server, until one answers FALSE. FALSE if the file is
 * there and cannot be read. */
static gboolean
each_key (const gchar *path, const gchar *host, guint port, EachKey each,
          gpointer user_data)
{
  gchar  *text = NULL, *name, **lines;
  GError *error = NULL;
  guint   i;

  if (!g_file_get_contents (path, &text, NULL, &error))
    {
      gboolean missing = g_error_matches (error, G_FILE_ERROR,
                                          G_FILE_ERROR_NOENT);

      g_error_free (error);
      return missing;
    }
  name = name_for (host, port);
  lines = g_strsplit (text, "\n", -1);
  for (i = 0; lines[i] != NULL; i++)
    {
      gchar  **words = g_strsplit_set (g_strstrip (lines[i]), " \t", -1);
      gchar   *word[4] = { NULL };
      gint     n = 0, first = 0;
      guint    j;
      gboolean go_on = TRUE;

      for (j = 0; words[j] != NULL && n < 4; j++)
        if (*words[j] != '\0')
          word[n++] = words[j];
      /* @cert-authority is for certificates, which are not used here. */
      if (n > 0 && *word[0] == '@')
        first = 1;
      if (n >= first + 3 && *word[0] != '#' &&
          (first == 0 || g_str_equal (word[0], "@revoked")) &&
          names_match (word[first], name))
        go_on = each (word[first + 1], word[first + 2], first == 1,
                      user_data);
      g_strfreev (words);
      if (!go_on)
        break;
    }
  g_strfreev (lines);
  g_free (name);
  g_free (text);
  return TRUE;
}

typedef struct {
  const gchar *kind;
  gchar       *key;
  gboolean     any, same, revoked;
} Look;

static gboolean
look_at (const gchar *kind, const gchar *key, gboolean revoked,
         gpointer user_data)
{
  Look    *look = user_data;
  gboolean same = g_str_equal (kind, look->kind) &&
                  g_str_equal (key, look->key);

  if (revoked)
    look->revoked = look->revoked || same;
  else
    {
      look->any = TRUE;
      look->same = look->same || same;
    }
  return TRUE;
}

KnownHost
known_hosts_check (const gchar *path, const gchar *host, guint port,
                   const gchar *kind, const guchar *blob, gsize length)
{
  Look     look = { kind, g_base64_encode (blob, length) };
  gboolean read = each_key (path, host, port, look_at, &look);

  g_free (look.key);
  if (!read)
    return KNOWN_HOST_UNREADABLE;
  if (look.revoked)
    return KNOWN_HOST_CHANGED;
  if (look.same)
    return KNOWN_HOST_OK;
  /* Known by a key of another kind too: it was asked for that one, and does
   * not have it any more. */
  return look.any ? KNOWN_HOST_CHANGED : KNOWN_HOST_NEW;
}

static gboolean
take_kind (const gchar *kind, const gchar *key, gboolean revoked,
           gpointer user_data)
{
  if (!revoked)
    g_ptr_array_add (user_data, g_strdup (kind));
  return TRUE;
}

GPtrArray *
known_hosts_kinds (const gchar *path, const gchar *host, guint port)
{
  GPtrArray *kinds = g_ptr_array_new_with_free_func (g_free);

  each_key (path, host, port, take_kind, kinds);
  return kinds;
}

gboolean
known_hosts_add (const gchar *path, const gchar *host, guint port,
                 const gchar *kind, const guchar *blob, gsize length,
                 GError **error)
{
  gchar   *folder = g_path_get_dirname (path);
  gchar   *name = name_for (host, port), *key = g_base64_encode (blob, length);
  gchar   *line;
  FILE    *file;
  gboolean ok = g_mkdir_with_parents (folder, 0700) == 0;
  gint     fd = -1, last = '\n';

  /* Added to, never written again: what others put there stays. */
  if (ok)
    fd = g_open (path, O_RDWR | O_CREAT | O_APPEND
#ifdef O_BINARY
                 | O_BINARY
#endif
                 , 0600);
  file = fd >= 0 ? fdopen (fd, "a+b") : NULL;
  if (file == NULL)
    ok = FALSE;
  else
    {
      if (fseek (file, -1, SEEK_END) == 0)
        last = fgetc (file);
      fseek (file, 0, SEEK_END);
      line = g_strdup_printf ("%s%s %s %s\n", last == '\n' ? "" : "\n", name,
                              kind, key);
      ok = fputs (line, file) >= 0;
      ok = fclose (file) == 0 && ok;
      g_free (line);
    }
  if (!ok)
    {
      gint saved = errno;

      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved), "%s: %s",
                   path, g_strerror (saved));
    }
  g_free (key);
  g_free (name);
  g_free (folder);
  return ok;
}

gchar *
known_hosts_fingerprint (const guchar *blob, gsize length)
{
  GChecksum *sum = g_checksum_new (G_CHECKSUM_SHA256);
  guchar     digest[32];
  gsize      n = sizeof digest;
  gchar     *text, *whole;

  g_checksum_update (sum, blob, (gssize) length);
  g_checksum_get_digest (sum, digest, &n);
  g_checksum_free (sum);
  text = g_base64_encode (digest, n);
  while (*text != '\0' && g_str_has_suffix (text, "="))
    text[strlen (text) - 1] = '\0';
  whole = g_strconcat ("SHA256:", text, NULL);
  g_free (text);
  return whole;
}
