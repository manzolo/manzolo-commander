/* places.c - see places.h. */
#include "places.h"
#include "ui.h"
#include "i18n.h"
#include "vfs.h"

#include <string.h>

#ifdef TUI_ARCHIVES
void mc_archives_register (const gchar *(*translate) (const gchar *text),
                           void (*register_vfs) (const McVfs *vfs),
                           void (*register_batch) (const McVfs *vfs,
                                                   const McVfsBatch *batch),
                           void (*register_lock) (const McVfs *vfs,
                                                  const McVfsLock *lock));
#endif
#ifdef TUI_SSH
#include "sftp/sftp-core.h"
#include "ssh-places/ssh-places-core.h"
#endif

/* The plugins' own texts go through this. */
extern const gchar *(*plugin_translate) (const gchar *text);

void
tui_places_register (void)
{
  plugin_translate = mc_tr;
#ifdef TUI_ARCHIVES
  mc_archives_register (mc_tr, mc_vfs_register, mc_vfs_register_batch,
                        mc_vfs_register_lock);
#endif
#ifdef TUI_SSH
  {
    gchar     *path = ssh_places_path ();
    GPtrArray *places = ssh_places_load (path, NULL);
    guint      i;

    sftp_use_locked_keys (TRUE);
    mc_vfs_register (sftp_vfs ());
    mc_vfs_register_lock (sftp_vfs (), sftp_lock ());
    mc_vfs_register_batch (sftp_vfs (), sftp_batch ());
    mc_vfs_register_disconnect (sftp_vfs (), sftp_disconnect);
    /* The key chosen for a connection that was kept. */
    for (i = 0; places != NULL && i < places->len; i++)
      {
        const SshPlace *place = g_ptr_array_index (places, i);
        gchar          *uri = ssh_place_uri (place);

        if (place->key != NULL && *place->key != '\0')
          sftp_set_key (uri, place->key);
        g_free (uri);
      }
    g_clear_pointer (&places, g_ptr_array_unref);
    g_free (path);
  }
#endif
}

gboolean
tui_places_has_ssh (void)
{
#ifdef TUI_SSH
  return TRUE;
#else
  return FALSE;
#endif
}

/* "me@server" of "sftp://me@server:22/folder"; the last name of anything
 * else. To be freed. */
static gchar *
name_of (const gchar *uri)
{
  gchar *shown, *name;

  if (g_str_has_prefix (uri, "sftp://"))
    return g_strndup (uri + 7, strcspn (uri + 7, "/"));
  shown = mc_vfs_for_uri (uri)->display_name (uri);
  name = g_path_get_basename (shown);
  g_free (shown);
  return name;
}

/* ---- a password ---------------------------------------------------------- */

typedef struct {
  const McVfsLock *lock;
  const gchar     *uri;
  const gchar     *password;
  gboolean         ok;
  GError          *error;
} Unlocking;

static void
unlock_work (gpointer data, GCancellable *cancellable)
{
  Unlocking *u = data;

  u->ok = u->lock->unlock (u->uri, u->password, cancellable, &u->error);
}

gboolean
tui_places_unlock (const gchar *uri)
{
  Unlocking u = { mc_vfs_get_lock (uri), uri };
  gchar    *name, *title;
  gboolean  names, open = FALSE;

  if (u.lock == NULL || u.lock->state (uri) == MC_LOCK_NONE)
    return FALSE;
  names = u.lock->state (uri) == MC_LOCK_CONTENTS;
  name = name_of (uri);
  title = g_strdup_printf (_("“%s” asks for a password"), name);
  while (!open)
    {
      gchar *password = ui_password (
          title,
          g_str_has_prefix (uri, "sftp://")
              ? _("of the server or, where a key was chosen, of the key")
          : names ? _("Without it only the names of the files can be seen: "
                      "for that, leave it empty.")
                  : _("the names of the files are hidden too"));

      if (password == NULL)
        break;
      /* No password where the names are not hidden: in, only to look. */
      u.password = *password != '\0' || !names ? password : NULL;
      u.ok = FALSE;
      ui_wait (title, _("Opening…"), unlock_work, &u);
      memset (password, 0, strlen (password));
      g_free (password);
      if (u.ok)
        open = TRUE;
      else if (g_error_matches (u.error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        {
          g_clear_error (&u.error);
          break;
        }
      else
        ui_message (title, u.error != NULL ? u.error->message : "");
      g_clear_error (&u.error);
    }
  g_free (title);
  g_free (name);
  return open;
}

/* ---- servers ------------------------------------------------------------- */

#ifdef TUI_SSH

typedef struct {
  const gchar *uri;
  const gchar *password;
  SftpAnswer   answer;
  gchar       *fingerprint;
  GError      *error;
} Connecting;

static void
connect_work (gpointer data, GCancellable *cancellable)
{
  Connecting *c = data;

  c->answer = sftp_connect (c->uri, c->password, &c->fingerprint, cancellable,
                            &c->error);
}

static gboolean
connect_to (const gchar *uri)
{
  gchar   *name = name_of (uri);
  gchar   *password = NULL;
  gboolean connected = FALSE, going = TRUE;

  while (going)
    {
      Connecting c = { uri, password };

      ui_wait (name, _("Connecting…"), connect_work, &c);
      switch (c.answer)
        {
        case SFTP_CONNECTED:
          connected = TRUE;
          going = FALSE;
          break;
        case SFTP_NEW_SERVER:
          {
            const gchar *const buttons[] = { _("Cancel"), _("Trust It"), NULL };
            gchar *title = g_strdup_printf (
                _("“%s” is a server never seen before"), name);
            gchar *text = g_strdup_printf (
                _("Its key is\n%s\n\nIf who keeps the server gave you a key, it must be "
                  "this one. It will be remembered: if one day it is another, there "
                  "will be no connection."),
                c.fingerprint != NULL ? c.fingerprint : "");
            GError *error = NULL;

            if (ui_choice (title, text, NULL, buttons, 0) != 1)
              going = FALSE;
            else if (!sftp_trust (uri, c.fingerprint, &error))
              {
                ui_message (title, error != NULL ? error->message : "");
                g_clear_error (&error);
                going = FALSE;
              }
            g_free (text);
            g_free (title);
          }
          break;
        case SFTP_ASKS_PASSWORD:
          {
            gchar *title = g_strdup_printf (_("“%s” asks for a password"),
                                            name);
            /* What is asked for, as the connection said it: the password of
             * the server, of a key, or that the last one was not right. */
            gchar *label = g_strdup (c.error != NULL ? c.error->message : "");

            if (password != NULL)
              {
                memset (password, 0, strlen (password));
                g_free (password);
              }
            password = ui_password (title, label);
            going = password != NULL;
            if (!going)
              sftp_disconnect (uri);
            g_free (label);
            g_free (title);
          }
          break;
        default:
          if (!g_error_matches (c.error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            ui_message (name, c.error != NULL ? c.error->message : "");
          going = FALSE;
          break;
        }
      g_free (c.fingerprint);
      g_clear_error (&c.error);
    }
  if (password != NULL)
    {
      memset (password, 0, strlen (password));
      g_free (password);
    }
  g_free (name);
  return connected;
}

/* "me@server", "me@server:2222", "server/folder": a connection typed in one
 * line. NULL, with `error`, if it is not one. */
static SshPlace *
place_from_text (const gchar *text, GError **error)
{
  SshPlace    *place = g_new0 (SshPlace, 1);
  gchar       *line = g_strstrip (g_strdup (text));
  const gchar *rest = line;
  gchar       *at, *slash, *colon;

  if (g_str_has_prefix (rest, "sftp://") || g_str_has_prefix (rest, "ssh://"))
    rest = strstr (rest, "://") + 3;
  slash = strchr (rest, '/');
  place->folder = g_strdup (slash != NULL ? slash : "/");
  if (slash != NULL)
    *slash = '\0';
  at = strrchr (rest, '@');
  place->user = at != NULL ? g_strndup (rest, (gsize) (at - rest))
                           : g_strdup (g_get_user_name ());
  rest = at != NULL ? at + 1 : rest;
  /* A port after the last colon, unless the colons are those of an IPv6
   * address in brackets. */
  colon = strrchr (rest, ':');
  if (colon != NULL && strchr (colon, ']') == NULL)
    {
      place->port = (guint) g_ascii_strtoull (colon + 1, NULL, 10);
      *colon = '\0';
    }
  if (place->port == 0)
    place->port = 22;
  if (*rest == '[' && rest[strlen (rest) - 1] == ']')
    place->host = g_strndup (rest + 1, strlen (rest) - 2);
  else
    place->host = g_strdup (rest);
  /* A name may hold letters, digits, spaces, dots, lines: the rest of
   * "me@server" becomes a hyphen. */
  place->name = g_strdup_printf ("%s-%s", place->user, place->host);
  g_strcanon (place->name, G_CSET_A_2_Z G_CSET_a_2_z G_CSET_DIGITS "._-", '-');
  g_free (line);
  if (!ssh_place_validate (place, error))
    {
      ssh_place_free (place);
      return NULL;
    }
  return place;
}

gchar *
tui_places_servers (const gchar *current, gboolean *left)
{
  gchar     *path = ssh_places_path ();
  GPtrArray *places = ssh_places_load (path, NULL);
  GPtrArray *labels = g_ptr_array_new_with_free_func (g_free);
  gboolean   on_server = current != NULL && g_str_has_prefix (current, "sftp://");
  gchar     *uri = NULL;
  gint       chosen, n_places, extra = 0;
  guint      i;

  *left = FALSE;
  if (places == NULL)
    places = g_ptr_array_new_with_free_func ((GDestroyNotify) ssh_place_free);
  n_places = (gint) places->len;
  for (i = 0; i < places->len; i++)
    {
      const SshPlace *place = g_ptr_array_index (places, i);

      g_ptr_array_add (labels, g_strdup_printf ("%s   %s@%s", place->name,
                                                place->user, place->host));
    }
  g_ptr_array_add (labels, g_strdup (_("New connection…")));
  if (on_server)
    {
      g_ptr_array_add (labels, g_strdup (_("Disconnect from the server")));
      extra = 1;
    }
  chosen = ui_pick (_("Servers (SSH)"), (const gchar *const *) labels->pdata,
                    NULL, (gint) labels->len, 0);
  if (chosen >= 0 && chosen < n_places)
    uri = ssh_place_uri (g_ptr_array_index (places, chosen));
  else if (chosen == n_places)
    {
      gchar *typed = ui_input (
          _("New connection…"),
          _("The server, as for ssh: user@server, with :port and /folder "
            "if they are not the usual ones."), NULL);

      if (typed != NULL && *g_strstrip (typed) != '\0')
        {
          GError   *error = NULL;
          SshPlace *place = place_from_text (typed, &error);

          if (place == NULL)
            {
              ui_message (_("New connection…"),
                          error != NULL ? error->message : "");
              g_clear_error (&error);
            }
          else
            {
              uri = ssh_place_uri (place);
              if (connect_to (uri))
                {
                  const gchar *const buttons[] = { _("No"), _("Keep It"), NULL };

                  if (ui_choice (_("New connection…"),
                                 _("Keep this connection for next time?"),
                                 _("No password is kept: only the server, "
                                   "the user and the folder."),
                                 buttons, 0) == 1)
                    {
                      g_ptr_array_add (places, place);
                      place = NULL;
                      if (!ssh_places_save (path, places, &error))
                        {
                          ui_message (_("New connection…"),
                                      error != NULL ? error->message : "");
                          g_clear_error (&error);
                        }
                    }
                }
              else
                g_clear_pointer (&uri, g_free);
              if (place != NULL)
                ssh_place_free (place);
            }
        }
      g_free (typed);
    }
  else if (extra == 1 && chosen == n_places + 1)
    {
      tui_places_leave (current);
      *left = TRUE;
    }
  g_ptr_array_unref (labels);
  g_ptr_array_unref (places);
  g_free (path);
  return uri;
}

#else

gchar *
tui_places_servers (const gchar *current, gboolean *left)
{
  *left = FALSE;
  return NULL;
}

#endif

gboolean
tui_places_prepare (const gchar *uri)
{
#ifdef TUI_SSH
  if (g_str_has_prefix (uri, "sftp://") && !sftp_is_connected (uri))
    return connect_to (uri);
#endif
  return TRUE;
}

void
tui_places_leave (const gchar *uri)
{
  void (*disconnect) (const gchar *uri) = uri != NULL
      ? mc_vfs_get_disconnect (uri) : NULL;

  if (disconnect != NULL)
    disconnect (uri);
}
