/* sftp-core.c - see sftp-core.h.
 *
 * One connection for each server, used by one thread at a time: each call to
 * libssh2 is taken to its end before another begins, as it wants. A call
 * that was stopped half way leaves the connection of no use: it is
 * dropped, and made again when it is needed. */
#include "sftp-core.h"

#include <errno.h>
#include <libssh2.h>
#include <libssh2_sftp.h>
#include <string.h>

#include "known-hosts.h"

#include "../plugin-i18n.h"

#define CONNECT_SECONDS 15
#define ANSWER_SECONDS  30
#define GRACE_SECONDS   3       /* to finish what is stopped half way */
#define IDLE_SECONDS    20      /* after so long, is it still there? */
#define BLOCK           32000
#define MODE(attributes) ((attributes)->flags & LIBSSH2_SFTP_ATTR_PERMISSIONS \
                              ? (attributes)->permissions : 0)

/* ---- addresses ---------------------------------------------------------- */

#define SCHEME "sftp://"

SftpAddress *
sftp_address_new (const gchar *uri)
{
  SftpAddress *a;
  gchar       *user = NULL, *host = NULL, *path = NULL;
  gint         port = -1;

  if (!g_str_has_prefix (uri, SCHEME) ||
      !g_uri_split_with_user (uri, G_URI_FLAGS_ENCODED, NULL, &user, NULL,
                              NULL, &host, &port, &path, NULL, NULL, NULL) ||
      host == NULL || *host == '\0')
    {
      g_free (user);
      g_free (host);
      g_free (path);
      return NULL;
    }
  a = g_new0 (SftpAddress, 1);
  a->user = user != NULL && *user != '\0'
                ? g_uri_unescape_string (user, NULL)
                : g_strdup (g_get_user_name ());
  a->host = g_ascii_strdown (host, -1);
  a->port = port > 0 ? (guint) port : 22;
  a->path = path != NULL && *path != '\0' ? g_uri_unescape_string (path, NULL)
                                          : g_strdup ("/");
  g_free (user);
  g_free (host);
  g_free (path);
  if (a->user == NULL || a->path == NULL)
    {
      sftp_address_free (a);
      return NULL;
    }
  return a;
}

void
sftp_address_free (SftpAddress *a)
{
  if (a == NULL)
    return;
  g_free (a->user);
  g_free (a->host);
  g_free (a->path);
  g_free (a);
}

/* ---- connections -------------------------------------------------------- */

typedef struct {
  gint               owners;    /* the server, and each file still open */
  GMutex             lock;      /* one call at a time */
  GSocketConnection *stream;
  GSocket           *socket;
  LIBSSH2_SESSION   *session;
  LIBSSH2_SFTP      *sftp;
  gboolean           broken;
  gboolean           ended;     /* the other side has closed */
  gint64             used;      /* the last time it answered */
} Conn;

typedef struct {
  gchar    *key;                /* user@host:port */
  GMutex    connecting;         /* one at a time tries to get in */
  /* The rest under `servers_lock`. */
  Conn     *conn;
  gchar    *password;           /* of the server, or of `key_file` */
  gchar    *key_file;           /* the only one to use, or NULL */
  gboolean  asks;
  gchar    *seen_kind;          /* the key of a server not known */
  GBytes   *seen_key;
} Server;

static GMutex      servers_lock;
static GHashTable *servers;     /* never emptied: there are few */

static Server *
server_for (const SftpAddress *a)
{
  gchar  *key = g_strdup_printf ("%s@%s:%u", a->user, a->host, a->port);
  Server *server;

  g_mutex_lock (&servers_lock);
  if (servers == NULL)
    servers = g_hash_table_new (g_str_hash, g_str_equal);
  server = g_hash_table_lookup (servers, key);
  if (server == NULL)
    {
      server = g_new0 (Server, 1);
      server->key = g_strdup (key);
      g_mutex_init (&server->connecting);
      g_hash_table_insert (servers, server->key, server);
    }
  g_mutex_unlock (&servers_lock);
  g_free (key);
  return server;
}

static Conn *
conn_ref (Conn *conn)
{
  g_atomic_int_inc (&conn->owners);
  return conn;
}

static void
conn_unref (Conn *conn)
{
  if (conn == NULL || !g_atomic_int_dec_and_test (&conn->owners))
    return;
  /* No good-bye: it would wait for the other side. */
  if (conn->socket != NULL)
    g_socket_close (conn->socket, NULL);
  if (conn->sftp != NULL)
    libssh2_sftp_shutdown (conn->sftp);
  if (conn->session != NULL)
    libssh2_session_free (conn->session);
  g_clear_object (&conn->stream);
  g_mutex_clear (&conn->lock);
  g_free (conn);
}

/* The bytes go through GSocket: on Windows it must see when there is no
 * more room, or no more to read, to wait for it rightly. */
static ssize_t
send_bytes (libssh2_socket_t fd, const void *buffer, size_t length, int flags,
            void **abstract)
{
  Conn   *conn = *abstract;
  GError *error = NULL;
  gssize  n = g_socket_send_with_blocking (conn->socket, buffer, length, FALSE,
                                           NULL, &error);

  if (n < 0)
    n = g_error_matches (error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)
            ? -EAGAIN : -EIO;
  g_clear_error (&error);
  return n;
}

static ssize_t
receive_bytes (libssh2_socket_t fd, void *buffer, size_t length, int flags,
               void **abstract)
{
  Conn   *conn = *abstract;
  GError *error = NULL;
  gssize  n = g_socket_receive_with_blocking (conn->socket, buffer, length,
                                              FALSE, NULL, &error);

  if (n < 0)
    n = g_error_matches (error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)
            ? -EAGAIN : -EIO;
  if (n == 0 || n == -EIO)
    conn->ended = TRUE;
  g_clear_error (&error);
  return n;
}

typedef struct {
  GCancellable *cancellable;
  gint64        until;          /* 0: not started */
  gboolean      stopping;
} Patience;

/* Until the server has something for us, or room for more. FALSE: the
 * connection is broken, and `error` says why. */
static gboolean
wait_for_it (Conn *conn, Patience *p, GError **error)
{
  gint         directions = libssh2_session_block_directions (conn->session);
  GIOCondition condition = 0;
  gint64       now = g_get_monotonic_time (), limit;
  GError      *waiting = NULL;

  if (p->until == 0)
    p->until = now + ANSWER_SECONDS * G_USEC_PER_SEC;
  if (!p->stopping && g_cancellable_is_cancelled (p->cancellable))
    {
      p->stopping = TRUE;
      p->until = MIN (p->until, now + GRACE_SECONDS * G_USEC_PER_SEC);
    }
  /* libssh2 may go on waiting for what will never come. */
  if (conn->ended)
    {
      conn->broken = TRUE;
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CLOSED,
                           _("The connection was lost"));
      return FALSE;
    }
  if (now >= p->until)
    {
      conn->broken = TRUE;
      if (!g_cancellable_set_error_if_cancelled (p->cancellable, error))
        g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
                             _("The server does not answer"));
      return FALSE;
    }
  if (directions & LIBSSH2_SESSION_BLOCK_OUTBOUND)
    condition |= G_IO_OUT;
  if ((directions & LIBSSH2_SESSION_BLOCK_INBOUND) || condition == 0)
    condition |= G_IO_IN;
  limit = MIN (p->until - now, G_USEC_PER_SEC);
  if (!g_socket_condition_timed_wait (conn->socket, condition, limit,
                                      p->stopping ? NULL : p->cancellable,
                                      &waiting) &&
      !g_error_matches (waiting, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) &&
      !g_error_matches (waiting, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      conn->broken = TRUE;
      g_propagate_error (error, waiting);
      return FALSE;
    }
  g_clear_error (&waiting);
  return TRUE;
}

/* `call` to its end. FALSE if the connection broke meanwhile, with `error`;
 * what the call itself answered is in `rc`. */
#define TO_THE_END(alive, rc, conn, cancellable, error, call) \
  G_STMT_START { \
    Patience patience_ = { cancellable, 0, FALSE }; \
    alive = TRUE; \
    while (((rc) = (call)) == LIBSSH2_ERROR_EAGAIN && alive) \
      alive = wait_for_it (conn, &patience_, error); \
  } G_STMT_END

/* The same for what answers with a pointer. */
#define TO_THE_POINTER(alive, pointer, conn, cancellable, error, call) \
  G_STMT_START { \
    Patience patience_ = { cancellable, 0, FALSE }; \
    alive = TRUE; \
    while (((pointer) = (call)) == NULL && alive && \
           libssh2_session_last_errno ((conn)->session) == \
               LIBSSH2_ERROR_EAGAIN) \
      alive = wait_for_it (conn, &patience_, error); \
  } G_STMT_END

/* What libssh2 says went wrong in the session: it is over. */
static gboolean
session_failed (Conn *conn, const gchar *what, GError **error)
{
  gchar *text = NULL;

  libssh2_session_last_error (conn->session, &text, NULL, 0);
  conn->broken = TRUE;
  if (error != NULL && *error == NULL)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s: %s", what,
                 text != NULL && *text != '\0' ? text : _("unknown error"));
  return FALSE;
}

/* ---- getting in --------------------------------------------------------- */

/* The one answer there is goes to the first question that hides what is
 * typed; a second one (a code) has none, and it fails. */
static void
answer_questions (const char *name, int name_len, const char *instruction,
                  int instruction_len, int n,
                  const LIBSSH2_USERAUTH_KBDINT_PROMPT *prompts,
                  LIBSSH2_USERAUTH_KBDINT_RESPONSE *responses, void **abstract)
{
  Conn        *conn = *abstract;
  const gchar *password = g_object_get_data (G_OBJECT (conn->socket),
                                             "mc-password");
  gint         i;

  for (i = 0; i < n; i++)
    if (!prompts[i].echo && password != NULL)
      {
        /* libssh2 frees it, with free(). */
        responses[i].text = strdup (password);
        responses[i].length = (unsigned int) strlen (password);
        g_object_set_data (G_OBJECT (conn->socket), "mc-password", NULL);
        password = NULL;
      }
}

static gboolean
has_method (const gchar *methods, const gchar *method)
{
  gchar  **list = g_strsplit (methods, ",", -1);
  gboolean found = g_strv_contains ((const gchar *const *) list, method);

  g_strfreev (list);
  return found;
}

/* The keys kept by the SSH agent. Not all: the server counts the tries. */
static gboolean
try_agent (Conn *conn, const gchar *user, GCancellable *cancellable,
           GError **error)
{
  LIBSSH2_AGENT *agent = libssh2_agent_init (conn->session);
  struct libssh2_agent_publickey *key = NULL, *before = NULL;
  gboolean alive = TRUE, in = FALSE;
  gint     rc, tries = 0;

  if (agent == NULL)
    return FALSE;
  if (libssh2_agent_connect (agent) == 0 &&
      libssh2_agent_list_identities (agent) == 0)
    while (!in && alive && tries++ < 4 &&
           libssh2_agent_get_identity (agent, &key, before) == 0)
      {
        TO_THE_END (alive, rc, conn, cancellable, error,
                    libssh2_agent_userauth (agent, user, key));
        in = alive && rc == 0;
        before = key;
      }
  libssh2_agent_disconnect (agent);
  libssh2_agent_free (agent);
  return in;
}

/* The keys in ~/.ssh that have no password of their own. */
static gboolean
try_files (Conn *conn, const gchar *user, GCancellable *cancellable,
           GError **error)
{
  static const gchar *const names[] = { "id_ed25519", "id_ecdsa", "id_rsa" };
  gchar   *known = known_hosts_path (), *folder = g_path_get_dirname (known);
  gboolean in = FALSE, alive = TRUE;
  guint    i;

  for (i = 0; i < G_N_ELEMENTS (names) && !in && alive; i++)
    {
      gchar *path = g_build_filename (folder, names[i], NULL);
      gchar *text = NULL;
      gsize  length = 0;
      gint   rc;

      /* Read by us: libssh2 opens the names of Windows in another code. */
      if (g_file_get_contents (path, &text, &length, NULL))
        {
          TO_THE_END (alive, rc, conn, cancellable, error,
                      libssh2_userauth_publickey_frommemory (
                          conn->session, user, strlen (user), NULL, 0, text,
                          length, NULL));
          in = alive && rc == 0;
          memset (text, 0, length);
          g_free (text);
        }
      g_free (path);
    }
  g_free (folder);
  g_free (known);
  return in;
}

typedef enum { KEY_OPEN, KEY_LOCKED, KEY_PUBLIC, KEY_PUTTY, KEY_NONE } KeyKind;

/* What a file is, by its text. */
static KeyKind
kind_of_key (const gchar *text)
{
  static const gchar begin[] = "-----BEGIN OPENSSH PRIVATE KEY-----";
  const gchar *start;
  KeyKind      kind = KEY_NONE;

  if (g_str_has_prefix (text, "PuTTY-User-Key-File"))
    return KEY_PUTTY;
  if ((start = strstr (text, begin)) != NULL)
    {
      /* "openssh-key-v1", a zero, and the cipher after its length. */
      static const gchar magic[] = "openssh-key-v1";
      const gsize name = sizeof magic + 4;
      gchar  *body = g_strdup (start + strlen (begin)), *end;
      guchar *data;
      gsize   n = 0;

      if ((end = strstr (body, "-----")) != NULL)
        *end = '\0';
      data = g_base64_decode (body, &n);
      if (n >= name + 4 && memcmp (data, magic, sizeof magic) == 0)
        kind = data[name - 1] == 4 && memcmp (data + name, "none", 4) == 0
                   ? KEY_OPEN : KEY_LOCKED;
      memset (body, 0, strlen (body));
      memset (data, 0, n);
      g_free (data);
      g_free (body);
      return kind;
    }
  if (strstr (text, "PRIVATE KEY-----") != NULL)
    return strstr (text, "ENCRYPTED") != NULL ? KEY_LOCKED : KEY_OPEN;
  if (g_str_has_prefix (text, "ssh-") || g_str_has_prefix (text, "ecdsa-") ||
      g_str_has_prefix (text, "sk-"))
    return KEY_PUBLIC;
  return KEY_NONE;
}

/* With the key that was chosen, and nothing else: `password` is the key's. */
static SftpAnswer
get_in_with (Conn *conn, const gchar *user, const gchar *path,
             const gchar *password, GCancellable *cancellable, GError **error)
{
  SftpAnswer  answer = SFTP_FAILED;
  gchar      *text = NULL, *name = g_path_get_basename (path);
  gsize       length = 0;
  KeyKind     kind;
  gboolean    alive;
  gint        rc;

  if (!g_file_get_contents (path, &text, &length, error))
    {
      g_free (name);
      return SFTP_FAILED;
    }
  kind = kind_of_key (text);
  if (kind == KEY_PUTTY)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                 _("“%s” is a key of PuTTY: PuTTYgen makes one for OpenSSH of it (Conversions › Export OpenSSH key)"),
                 name);
  else if (kind == KEY_PUBLIC)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                 _("“%s” is the public half of a key: choose the other file, without .pub"),
                 name);
  else if (kind == KEY_NONE)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                 _("“%s” is not a private key"), name);
  else if (kind == KEY_LOCKED && password == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                   _("The key “%s” asks for its password"), name);
      answer = SFTP_ASKS_PASSWORD;
    }
  else
    {
      TO_THE_END (alive, rc, conn, cancellable, error,
                  libssh2_userauth_publickey_frommemory (
                      conn->session, user, strlen (user), NULL, 0, text,
                      length, kind == KEY_LOCKED ? password : NULL));
      if (alive && rc == 0)
        answer = SFTP_CONNECTED;
      else if (alive && (rc == LIBSSH2_ERROR_AUTHENTICATION_FAILED ||
                         rc == LIBSSH2_ERROR_PUBLICKEY_UNVERIFIED))
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                     _("The server does not accept the key “%s”"), name);
      /* Not opened: the server has not seen it. */
      else if (alive && kind == KEY_LOCKED)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                               _("The password is not right"));
          answer = SFTP_ASKS_PASSWORD;
        }
      else if (alive)
        session_failed (conn, name, error);
    }
  memset (text, 0, length);
  g_free (text);
  g_free (name);
  return answer;
}

/* The name of the first key in ~/.ssh that is closed by a password, to be
 * freed; NULL if none is. */
static gchar *
locked_file_name (void)
{
  static const gchar *const names[] = { "id_ed25519", "id_ecdsa", "id_rsa" };
  gchar *known = known_hosts_path (), *folder = g_path_get_dirname (known);
  gchar *found = NULL;
  guint  i;

  for (i = 0; i < G_N_ELEMENTS (names) && found == NULL; i++)
    {
      gchar *path = g_build_filename (folder, names[i], NULL);
      gchar *text = NULL;
      gsize  length = 0;

      if (g_file_get_contents (path, &text, &length, NULL))
        {
          if (kind_of_key (text) == KEY_LOCKED)
            found = g_strdup (names[i]);
          memset (text, 0, length);
          g_free (text);
        }
      g_free (path);
    }
  g_free (folder);
  g_free (known);
  return found;
}

/* Whether the keys of ~/.ssh closed by a password are asked about (see
 * sftp_use_locked_keys()), and the servers where the person said no. */
static gboolean    locked_keys_asked;
static GHashTable *without_keys;      /* "user@host:port", under servers_lock */

void
sftp_use_locked_keys (gboolean use)
{
  locked_keys_asked = use;
}

static gboolean
keys_declined (const gchar *who, gint change)
{
  gboolean declined;

  g_mutex_lock (&servers_lock);
  if (without_keys == NULL)
    without_keys = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                          NULL);
  if (change > 0)
    g_hash_table_add (without_keys, g_strdup (who));
  else if (change < 0)
    g_hash_table_remove (without_keys, who);
  declined = g_hash_table_contains (without_keys, who);
  g_mutex_unlock (&servers_lock);
  return declined;
}

typedef enum { LOCKED_IN, LOCKED_WRONG, LOCKED_REFUSED, LOCKED_BROKEN } Locked;

/* The keys in ~/.ssh that are closed by a password, opened with the one
 * just typed. A wrong one opens nothing, and the server sees no try: that
 * password never leaves this computer. `refused` gets the name of a key
 * that was opened and the server did not take. */
static Locked
try_locked_files (Conn *conn, const gchar *user, const gchar *password,
                  gchar **refused, GCancellable *cancellable, GError **error)
{
  static const gchar *const names[] = { "id_ed25519", "id_ecdsa", "id_rsa" };
  gchar   *known = known_hosts_path (), *folder = g_path_get_dirname (known);
  gboolean in = FALSE, alive = TRUE;
  guint    i;

  *refused = NULL;
  for (i = 0; i < G_N_ELEMENTS (names) && !in && alive; i++)
    {
      gchar *path = g_build_filename (folder, names[i], NULL);
      gchar *text = NULL;
      gsize  length = 0;
      gint   rc;

      if (g_file_get_contents (path, &text, &length, NULL))
        {
          if (kind_of_key (text) == KEY_LOCKED)
            {
              TO_THE_END (alive, rc, conn, cancellable, error,
                          libssh2_userauth_publickey_frommemory (
                              conn->session, user, strlen (user), NULL, 0,
                              text, length, password));
              in = alive && rc == 0;
              if (alive && *refused == NULL &&
                  (rc == LIBSSH2_ERROR_AUTHENTICATION_FAILED ||
                   rc == LIBSSH2_ERROR_PUBLICKEY_UNVERIFIED))
                *refused = g_strdup (names[i]);
            }
          memset (text, 0, length);
          g_free (text);
        }
      g_free (path);
    }
  g_free (folder);
  g_free (known);
  if (!alive)
    g_clear_pointer (refused, g_free);
  return !alive ? LOCKED_BROKEN : in ? LOCKED_IN
         : *refused != NULL ? LOCKED_REFUSED : LOCKED_WRONG;
}

static SftpAnswer
get_in (Conn *conn, const gchar *who, const gchar *user,
        const gchar *key_file, const gchar *password,
        GCancellable *cancellable, GError **error)
{
  const gchar *methods;
  gboolean     alive, in = FALSE;
  GError      *local = NULL;
  gchar       *locked = NULL;
  gint         rc = LIBSSH2_ERROR_AUTHENTICATION_FAILED;

  TO_THE_POINTER (alive, methods, conn, cancellable, &local,
                  libssh2_userauth_list (conn->session, user,
                                         (unsigned int) strlen (user)));
  if (!alive)
    goto broken;
  if (methods == NULL)
    {
      if (libssh2_userauth_authenticated (conn->session))
        return SFTP_CONNECTED;
      session_failed (conn, _("The server does not let in"), error);
      return SFTP_FAILED;
    }
  if (key_file != NULL)
    return get_in_with (conn, user, key_file, password, cancellable, error);
  if (password == NULL)
    {
      gchar *list = g_strdup (methods);

      if (has_method (list, "publickey"))
        in = try_agent (conn, user, cancellable, &local) ||
             (local == NULL && try_files (conn, user, cancellable, &local));
      if (in || local != NULL)
        {
          g_free (list);
          if (in)
            return SFTP_CONNECTED;
          goto broken;
        }
      /* A key of ~/.ssh closed by a password: that is what to ask for,
       * unless the person said to leave it. */
      if (locked_keys_asked && has_method (list, "publickey") &&
          !keys_declined (who, 0) &&
          (locked = locked_file_name ()) != NULL)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                       _("The key “%s” asks for its password"), locked);
          g_free (locked);
          g_free (list);
          return SFTP_ASKS_PASSWORD;
        }
      if (!has_method (list, "password") &&
          !has_method (list, "keyboard-interactive"))
        {
          g_set_error_literal (
              error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
              _("The server takes only a key, and none of those here is "
                "good: one that has a password must be in the SSH agent"));
          g_free (list);
          return SFTP_FAILED;
        }
      g_free (list);
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                           _("The server asks for a password"));
      return SFTP_ASKS_PASSWORD;
    }

  /* What was typed after "The key ... asks for its password" is for the
   * key alone: it is never sent to the server, right or wrong. Nothing
   * typed: not the key, the password of the server then. */
  if (locked_keys_asked && has_method (methods, "publickey") &&
      !keys_declined (who, 0) && (locked = locked_file_name ()) != NULL)
    {
      gboolean takes = has_method (methods, "password") ||
                       has_method (methods, "keyboard-interactive");
      gchar   *refused = NULL;
      Locked   how = LOCKED_WRONG;

      if (*password != '\0')
        how = try_locked_files (conn, user, password, &refused, cancellable,
                                &local);
      if (how == LOCKED_IN || how == LOCKED_BROKEN)
        {
          g_free (locked);
          if (how == LOCKED_IN)
            return SFTP_CONNECTED;
          goto broken;
        }
      if (*password == '\0' || how == LOCKED_REFUSED)
        {
          keys_declined (who, 1);
          if (how == LOCKED_REFUSED)
            g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                         takes ? _("The server does not accept the key “%s”: it asks for its own password")
                               : _("The server does not accept the key “%s”"),
                         refused);
          else
            g_set_error_literal (error, G_IO_ERROR,
                                 G_IO_ERROR_PERMISSION_DENIED,
                                 takes ? _("The server asks for a password")
                                       : _("The server does not take passwords"));
          g_free (refused);
          g_free (locked);
          return takes ? SFTP_ASKS_PASSWORD : SFTP_FAILED;
        }
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                   _("That is not the password of the key “%s”. To use the password of the server, leave this empty."),
                   locked);
      g_free (locked);
      return SFTP_ASKS_PASSWORD;
    }
  if (has_method (methods, "password"))
    {
      TO_THE_END (alive, rc, conn, cancellable, &local,
                  libssh2_userauth_password_ex (
                      conn->session, user, (unsigned int) strlen (user),
                      password, (unsigned int) strlen (password), NULL));
      in = alive && rc == 0;
    }
  else if (has_method (methods, "keyboard-interactive"))
    {
      g_object_set_data_full (G_OBJECT (conn->socket), "mc-password",
                              g_strdup (password), g_free);
      TO_THE_END (alive, rc, conn, cancellable, &local,
                  libssh2_userauth_keyboard_interactive_ex (
                      conn->session, user, (unsigned int) strlen (user),
                      answer_questions));
      g_object_set_data (G_OBJECT (conn->socket), "mc-password", NULL);
      in = alive && rc == 0;
    }
  else
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                           _("The server does not take passwords"));
      return SFTP_FAILED;
    }
  if (!alive)
    goto broken;
  if (in)
    return SFTP_CONNECTED;
  if (rc != LIBSSH2_ERROR_AUTHENTICATION_FAILED &&
      rc != LIBSSH2_ERROR_PUBLICKEY_UNVERIFIED)
    {
      session_failed (conn, _("The server does not let in"), error);
      return SFTP_FAILED;
    }
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                       _("The password is not right"));
  return SFTP_ASKS_PASSWORD;
broken:
  g_propagate_error (error, local);
  return SFTP_FAILED;
}

static const gchar *
name_of_kind (gint kind)
{
  switch (kind)
    {
    case LIBSSH2_HOSTKEY_TYPE_ED25519:   return "ssh-ed25519";
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_256: return "ecdsa-sha2-nistp256";
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_384: return "ecdsa-sha2-nistp384";
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_521: return "ecdsa-sha2-nistp521";
    case LIBSSH2_HOSTKEY_TYPE_RSA:       return "ssh-rsa";
    default:                             return "unknown";
    }
}

/* Asks the server for a key of a kind that is known, if there is one. */
static void
prefer_known (Conn *conn, const gchar *path, const SftpAddress *a)
{
  static const gchar *const all[] = {
    "ssh-ed25519", "ecdsa-sha2-nistp256", "ecdsa-sha2-nistp384",
    "ecdsa-sha2-nistp521", "rsa-sha2-512", "rsa-sha2-256"
  };
  GPtrArray *kinds = known_hosts_kinds (path, a->host, a->port);
  GString   *list = g_string_new (NULL);
  gint       pass;
  guint      i, j;

  for (pass = 0; pass < 2; pass++)
    for (i = 0; i < G_N_ELEMENTS (all); i++)
      {
        const gchar *kind = g_str_has_prefix (all[i], "rsa-") ? "ssh-rsa"
                                                              : all[i];
        gboolean     known = FALSE;

        for (j = 0; j < kinds->len; j++)
          known = known || g_str_equal (kinds->pdata[j], kind);
        if (known == (pass == 0))
          g_string_append_printf (list, "%s%s", list->len > 0 ? "," : "",
                                  all[i]);
      }
  libssh2_session_method_pref (conn->session, LIBSSH2_METHOD_HOSTKEY,
                               list->str);
  g_string_free (list, TRUE);
  g_ptr_array_unref (kinds);
}

/* Is it the server it says it is? */
static SftpAnswer
check_server (Conn *conn, Server *server, const SftpAddress *a,
              const gchar *path, gchar **fingerprint, GError **error)
{
  size_t       length = 0;
  gint         kind = 0;
  const gchar *key = libssh2_session_hostkey (conn->session, &length, &kind);
  gchar       *print;
  SftpAnswer   answer = SFTP_FAILED;

  if (key == NULL)
    {
      session_failed (conn, a->host, error);
      return SFTP_FAILED;
    }
  print = known_hosts_fingerprint ((const guchar *) key, length);
  switch (known_hosts_check (path, a->host, a->port, name_of_kind (kind),
                             (const guchar *) key, length))
    {
    case KNOWN_HOST_OK:
      answer = SFTP_CONNECTED;
      break;
    case KNOWN_HOST_NEW:
      g_mutex_lock (&servers_lock);
      g_free (server->seen_kind);
      g_clear_pointer (&server->seen_key, g_bytes_unref);
      server->seen_kind = g_strdup (name_of_kind (kind));
      server->seen_key = g_bytes_new (key, length);
      g_mutex_unlock (&servers_lock);
      if (fingerprint != NULL)
        *fingerprint = g_strdup (print);
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("%s is a server never seen before: connect to it from Go › SSH Places"),
                   a->host);
      answer = SFTP_NEW_SERVER;
      break;
    case KNOWN_HOST_CHANGED:
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("The key of %s is NOT the one known: another computer "
                     "may be in its place. Not connected. (Its key now: %s. If "
                     "it was changed for good, take its line out of %s)"),
                   a->host, print, path);
      break;
    default:
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("The list of the known servers cannot be read: %s"),
                   path);
      break;
    }
  g_free (print);
  return answer;
}

/* Closed before it even said what it is? OpenSSH does so, for some seconds, to
 * who has just failed to get in more than a few times. */
static gboolean
turned_away (Conn *conn)
{
  const char *banner = libssh2_session_banner_get (conn->session);

  return conn->ended && (banner == NULL || !g_str_has_prefix (banner, "SSH-"));
}

/* A new connection, all the way. NULL unless the answer is
 * SFTP_CONNECTED. */
static Conn *
conn_new (Server *server, const SftpAddress *a, const gchar *key_file,
          const gchar *password, gchar **fingerprint, SftpAnswer *answer, GCancellable *cancellable,
          GError **error)
{
  static gsize   ready;
  Conn          *conn = g_new0 (Conn, 1);
  GSocketClient *client = g_socket_client_new ();
  GSocketConnectable *address = g_network_address_new (a->host,
                                                       (guint16) a->port);
  gchar         *path = known_hosts_path ();
  gboolean       alive;
  gint           rc;

  if (g_once_init_enter (&ready))
    {
      libssh2_init (0);
      g_once_init_leave (&ready, 1);
    }
  *answer = SFTP_FAILED;
  conn->owners = 1;
  g_mutex_init (&conn->lock);
  g_socket_client_set_timeout (client, CONNECT_SECONDS);
  g_socket_client_set_enable_proxy (client, FALSE);
  conn->stream = g_socket_client_connect (client, address, cancellable, error);
  g_object_unref (address);
  g_object_unref (client);
  if (conn->stream == NULL)
    goto failed;
  conn->socket = g_socket_connection_get_socket (conn->stream);
  g_socket_set_timeout (conn->socket, 0);
  g_socket_set_keepalive (conn->socket, TRUE);
  g_socket_set_blocking (conn->socket, FALSE);
  g_socket_set_option (conn->socket, 6 /* TCP */, 1 /* no delay */, 1, NULL);

  conn->session = libssh2_session_init_ex (NULL, NULL, NULL, conn);
  if (conn->session == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           _("unknown error"));
      goto failed;
    }
  libssh2_session_callback_set2 (conn->session, LIBSSH2_CALLBACK_SEND,
                                 (libssh2_cb_generic *) send_bytes);
  libssh2_session_callback_set2 (conn->session, LIBSSH2_CALLBACK_RECV,
                                 (libssh2_cb_generic *) receive_bytes);
  libssh2_session_set_blocking (conn->session, 0);
  prefer_known (conn, path, a);
  TO_THE_END (alive, rc, conn, cancellable, error,
              libssh2_session_handshake (conn->session,
                                         g_socket_get_fd (conn->socket)));
  if ((!alive || rc != 0) && turned_away (conn) &&
      !g_cancellable_is_cancelled (cancellable))
    {
      g_clear_error (error);
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_CONNECTION_REFUSED,
                   _("%s closes the door at once: after some wrong passwords a "
                     "server may do so for a while. Try again in a minute"),
                   a->host);
      goto failed;
    }
  if (!alive)
    goto failed;
  if (rc != 0)
    {
      session_failed (conn, a->host, error);
      goto failed;
    }
  /* Before anything is said of us. */
  *answer = check_server (conn, server, a, path, fingerprint, error);
  if (*answer != SFTP_CONNECTED)
    goto failed;
  *answer = get_in (conn, server->key, a->user, key_file, password,
                    cancellable, error);
  if (*answer != SFTP_CONNECTED)
    goto failed;
  TO_THE_POINTER (alive, conn->sftp, conn, cancellable, error,
                  libssh2_sftp_init (conn->session));
  if (conn->sftp == NULL)
    {
      if (alive)
        session_failed (conn, _("The server lets in, but gives no files"),
                        error);
      *answer = SFTP_FAILED;
      goto failed;
    }
  conn->used = g_get_monotonic_time ();
  g_free (path);
  return conn;
failed:
  g_free (path);
  conn_unref (conn);
  return NULL;
}

/* Is it still there? After a while of silence it is asked, rather than fail
 * at what was wanted. Its lock is held. */
static gboolean
still_there (Conn *conn, GCancellable *cancellable)
{
  LIBSSH2_SFTP_ATTRIBUTES attributes;
  gboolean                alive;
  gint                    rc;

  if (conn->broken || g_socket_is_closed (conn->socket))
    return FALSE;
  if (g_get_monotonic_time () - conn->used < IDLE_SECONDS * G_USEC_PER_SEC)
    return TRUE;
  TO_THE_END (alive, rc, conn, cancellable, NULL,
              libssh2_sftp_stat_ex (conn->sftp, "/", 1, LIBSSH2_SFTP_STAT,
                                    &attributes));
  if (alive && (rc == 0 || rc == LIBSSH2_ERROR_SFTP_PROTOCOL))
    {
      conn->used = g_get_monotonic_time ();
      return TRUE;
    }
  conn->broken = TRUE;
  return FALSE;
}

/* The connection to that server, its lock held; made again if it was lost.
 * Where a password is known to be needed the keys are tried anew only if
 * `fresh`: each time counts as a failure for the server, that after a few
 * stops answering. */
static Conn *
conn_get (const SftpAddress *a, gboolean fresh, const gchar *new_password,
          gchar **fingerprint,
          SftpAnswer *answer, GCancellable *cancellable, GError **error)
{
  Server *server = server_for (a);
  Conn   *conn;
  gchar  *password, *key_file;
  gboolean asks;

  *answer = SFTP_CONNECTED;
  g_mutex_lock (&server->connecting);
  g_mutex_lock (&servers_lock);
  conn = server->conn != NULL ? conn_ref (server->conn) : NULL;
  password = g_strdup (new_password != NULL ? new_password
                                            : server->password);
  key_file = g_strdup (server->key_file);
  asks = server->asks;
  g_mutex_unlock (&servers_lock);
  if (conn != NULL)
    {
      g_mutex_lock (&conn->lock);
      if (!still_there (conn, cancellable))
        {
          g_mutex_unlock (&conn->lock);
          g_clear_pointer (&conn, conn_unref);
        }
    }
  if (conn == NULL && asks && password == NULL && !fresh)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                           _("The server asks for a password"));
      *answer = SFTP_ASKS_PASSWORD;
    }
  else if (conn == NULL && !g_cancellable_set_error_if_cancelled (cancellable,
                                                             error))
    {
      conn = conn_new (server, a, key_file, password, fingerprint, answer,
                       cancellable, error);
      g_mutex_lock (&servers_lock);
      conn_unref (g_steal_pointer (&server->conn));
      if (conn != NULL)
        {
          server->conn = conn_ref (conn);
          server->asks = FALSE;
          if (new_password != NULL)
            {
              g_free (server->password);
              server->password = g_strdup (new_password);
            }
        }
      else if (*answer == SFTP_ASKS_PASSWORD)
        {
          server->asks = TRUE;
          /* The one it had is good no more. */
          if (new_password == NULL)
            g_clear_pointer (&server->password, g_free);
        }
      /* Something else went wrong with a password: it is still wanted. */
      else if (new_password == NULL)
        server->asks = FALSE;
      g_mutex_unlock (&servers_lock);
      if (conn != NULL)
        g_mutex_lock (&conn->lock);
    }
  else if (conn == NULL)
    *answer = SFTP_FAILED;
  g_mutex_unlock (&server->connecting);
  if (password != NULL)
    memset (password, 0, strlen (password));
  g_free (password);
  g_free (key_file);
  return conn;
}

static void
conn_done (Conn *conn)
{
  if (!conn->broken)
    conn->used = g_get_monotonic_time ();
  g_mutex_unlock (&conn->lock);
  conn_unref (conn);
}

SftpAnswer
sftp_connect (const gchar *uri, const gchar *password, gchar **fingerprint,
              GCancellable *cancellable, GError **error)
{
  SftpAddress *a = sftp_address_new (uri);
  SftpAnswer   answer = SFTP_FAILED;
  Conn        *conn;

  if (fingerprint != NULL)
    *fingerprint = NULL;
  if (a == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("Not the address of a server: %s"), uri);
      return SFTP_FAILED;
    }
  conn = conn_get (a, TRUE, password, fingerprint, &answer, cancellable, error);
  if (conn != NULL)
    conn_done (conn);
  sftp_address_free (a);
  return answer;
}

void
sftp_set_key (const gchar *uri, const gchar *path)
{
  SftpAddress *a = sftp_address_new (uri);
  Server      *server = a != NULL ? server_for (a) : NULL;

  if (path != NULL && *path == '\0')
    path = NULL;
  if (server != NULL)
    {
      g_mutex_lock (&servers_lock);
      if (g_strcmp0 (server->key_file, path) != 0)
        {
          g_free (server->key_file);
          server->key_file = g_strdup (path);
          /* The password was for the other way. */
          if (server->password != NULL)
            memset (server->password, 0, strlen (server->password));
          g_clear_pointer (&server->password, g_free);
          server->asks = FALSE;
        }
      g_mutex_unlock (&servers_lock);
    }
  sftp_address_free (a);
}

gboolean
sftp_trust (const gchar *uri, const gchar *fingerprint, GError **error)
{
  SftpAddress *a = sftp_address_new (uri);
  Server      *server = a != NULL ? server_for (a) : NULL;
  gchar       *path = known_hosts_path (), *kind = NULL, *seen = NULL;
  GBytes      *key = NULL;
  gboolean     ok = FALSE;

  if (server != NULL)
    {
      g_mutex_lock (&servers_lock);
      kind = g_strdup (server->seen_kind);
      key = server->seen_key != NULL ? g_bytes_ref (server->seen_key) : NULL;
      g_mutex_unlock (&servers_lock);
    }
  if (key != NULL)
    seen = known_hosts_fingerprint (g_bytes_get_data (key, NULL),
                                    g_bytes_get_size (key));
  /* The one that the person saw, not one that came later. */
  if (seen != NULL && g_strcmp0 (seen, fingerprint) == 0)
    ok = known_hosts_add (path, a->host, a->port, kind,
                          g_bytes_get_data (key, NULL), g_bytes_get_size (key),
                          error);
  else
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                         _("The server has shown another key: try again"));
  g_clear_pointer (&key, g_bytes_unref);
  g_free (seen);
  g_free (kind);
  g_free (path);
  sftp_address_free (a);
  return ok;
}

gboolean
sftp_is_connected (const gchar *uri)
{
  SftpAddress *a = sftp_address_new (uri);
  gboolean     there = FALSE;

  if (a != NULL)
    {
      Server *server = server_for (a);

      g_mutex_lock (&servers_lock);
      there = server->conn != NULL && !server->conn->broken;
      g_mutex_unlock (&servers_lock);
    }
  sftp_address_free (a);
  return there;
}

void
sftp_disconnect (const gchar *uri)
{
  SftpAddress *a = sftp_address_new (uri);
  Conn        *conn = NULL;

  if (a != NULL)
    {
      Server *server = server_for (a);

      g_mutex_lock (&servers_lock);
      conn = g_steal_pointer (&server->conn);
      if (server->password != NULL)
        memset (server->password, 0, strlen (server->password));
      g_clear_pointer (&server->password, g_free);
      server->asks = FALSE;
      g_mutex_unlock (&servers_lock);
      /* The key of ~/.ssh is offered again the next time. */
      keys_declined (server->key, -1);
    }
  conn_unref (conn);
  sftp_address_free (a);
}

/* ---- what goes wrong with a file ---------------------------------------- */

/* The last call on `path` answered `rc`, an error. */
static void
file_failed (Conn *conn, gint rc, const gchar *path, GError **error)
{
  gulong       code = libssh2_sftp_last_error (conn->sftp);
  GIOErrorEnum kind = G_IO_ERROR_FAILED;
  const gchar *why = _("the server refused");

  if (rc != LIBSSH2_ERROR_SFTP_PROTOCOL)
    {
      session_failed (conn, path, error);
      return;
    }
  switch (code)
    {
    case LIBSSH2_FX_NO_SUCH_FILE:
    case LIBSSH2_FX_NO_SUCH_PATH:
      kind = G_IO_ERROR_NOT_FOUND;
      why = _("there is no such file or folder");
      break;
    case LIBSSH2_FX_PERMISSION_DENIED:
    case LIBSSH2_FX_WRITE_PROTECT:
      kind = G_IO_ERROR_PERMISSION_DENIED;
      why = _("permission denied");
      break;
    case LIBSSH2_FX_FILE_ALREADY_EXISTS:
      kind = G_IO_ERROR_EXISTS;
      why = _("it is there already");
      break;
    case LIBSSH2_FX_OP_UNSUPPORTED:
      kind = G_IO_ERROR_NOT_SUPPORTED;
      why = _("the server cannot do it");
      break;
    case LIBSSH2_FX_NO_SPACE_ON_FILESYSTEM:
    case LIBSSH2_FX_QUOTA_EXCEEDED:
      kind = G_IO_ERROR_NO_SPACE;
      why = _("there is no more room");
      break;
    case LIBSSH2_FX_DIR_NOT_EMPTY:
      kind = G_IO_ERROR_NOT_EMPTY;
      why = _("the folder is not empty");
      break;
    default:
      break;
    }
  g_set_error (error, G_IO_ERROR, kind, "%s: %s", path, why);
}

static gboolean
attributes_of (Conn *conn, const gchar *path, gboolean follow,
               LIBSSH2_SFTP_ATTRIBUTES *attributes, GCancellable *cancellable,
               GError **error)
{
  gboolean alive;
  gint     rc;

  memset (attributes, 0, sizeof *attributes);
  TO_THE_END (alive, rc, conn, cancellable, error,
              libssh2_sftp_stat_ex (conn->sftp, path,
                                    (unsigned int) strlen (path),
                                    follow ? LIBSSH2_SFTP_STAT
                                           : LIBSSH2_SFTP_LSTAT, attributes));
  if (alive && rc != 0)
    file_failed (conn, rc, path, error);
  return alive && rc == 0;
}

static gboolean
is_there (Conn *conn, const gchar *path, GCancellable *cancellable)
{
  LIBSSH2_SFTP_ATTRIBUTES attributes;

  return attributes_of (conn, path, FALSE, &attributes, cancellable, NULL);
}

/* What every function begins with: the address and its connection. */
static Conn *
begin (const gchar *uri, SftpAddress **address, GCancellable *cancellable,
       GError **error)
{
  SftpAnswer answer;
  Conn      *conn;

  *address = sftp_address_new (uri);
  if (*address == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("Not the address of a server: %s"), uri);
      return NULL;
    }
  conn = conn_get (*address, FALSE, NULL, NULL, &answer, cancellable, error);
  if (conn == NULL)
    g_clear_pointer (address, sftp_address_free);
  return conn;
}

static void
finish (Conn *conn, SftpAddress *address)
{
  conn_done (conn);
  sftp_address_free (address);
}

/* ---- the provider ------------------------------------------------------- */

static gboolean
handles (const gchar *uri)
{
  return g_str_has_prefix (uri, SCHEME);
}

/* Where the path begins in the URI, or its end. */
static const gchar *
path_in (const gchar *uri)
{
  const gchar *slash = strchr (uri + strlen (SCHEME), '/');

  return slash != NULL ? slash : uri + strlen (uri);
}

static gchar *
get_child (const gchar *uri, const gchar *name)
{
  gchar *escaped = g_uri_escape_string (name, NULL, FALSE);
  gchar *child = g_strconcat (uri, g_str_has_suffix (uri, "/") ? "" : "/",
                              escaped, NULL);

  g_free (escaped);
  return child;
}

static gchar *
get_parent (const gchar *uri)
{
  const gchar *path = path_in (uri);
  gsize        end = strlen (uri), start = (gsize) (path - uri);

  while (end > start && uri[end - 1] == '/')
    end--;
  if (end == start)
    return NULL;
  while (end > start && uri[end - 1] != '/')
    end--;
  /* "/" stays; "/a/" becomes "/a". */
  return g_strndup (uri, end > start + 1 ? end - 1 : start + 1);
}

static gchar *
display_name (const gchar *uri)
{
  gchar *head = g_strndup (uri, (gsize) (path_in (uri) - uri));
  gchar *path = g_uri_unescape_string (path_in (uri), NULL);
  gchar *shown = path != NULL ? g_filename_display_name (path)
                              : g_strdup (path_in (uri));
  gchar *whole = g_strconcat (head, shown, NULL);

  g_free (shown);
  g_free (path);
  g_free (head);
  return whole;
}

static McEntry *
entry_new (Conn *conn, const gchar *path, const gchar *name, gchar *uri,
           const LIBSSH2_SFTP_ATTRIBUTES *attributes,
           GCancellable *cancellable)
{
  McEntry *entry = g_new0 (McEntry, 1);
  gulong   mode = MODE (attributes);
  LIBSSH2_SFTP_ATTRIBUTES there;

  entry->name = g_strdup (name);
  entry->uri = uri;
  entry->is_hidden = *name == '.';
  entry->is_symlink = LIBSSH2_SFTP_S_ISLNK (mode);
  entry->is_dir = LIBSSH2_SFTP_S_ISDIR (mode);
  if (entry->is_symlink &&
      attributes_of (conn, path, TRUE, &there, cancellable, NULL))
    entry->is_dir = LIBSSH2_SFTP_S_ISDIR (MODE (&there));
  if (attributes->flags & LIBSSH2_SFTP_ATTR_SIZE)
    entry->size = attributes->filesize;
  if (attributes->flags & LIBSSH2_SFTP_ATTR_ACMODTIME)
    entry->mtime = (gint64) attributes->mtime;
  entry->mode = (guint32) mode;
  return entry;
}

static GPtrArray *
list_names (Conn *conn, const gchar *path, const gchar *uri,
            GCancellable *cancellable, GError **error)
{
  LIBSSH2_SFTP_HANDLE *folder;
  GPtrArray           *entries;
  gboolean             alive, ok = TRUE;
  gint                 rc;
  /* As long as a line of ls can be. */
  gchar               *name = g_malloc (8192);

  TO_THE_POINTER (alive, folder, conn, cancellable, error,
                  libssh2_sftp_open_ex (conn->sftp, path,
                                        (unsigned int) strlen (path), 0, 0,
                                        LIBSSH2_SFTP_OPENDIR));
  if (folder == NULL)
    {
      if (alive)
        file_failed (conn, libssh2_session_last_errno (conn->session), path,
                     error);
      g_free (name);
      return NULL;
    }
  entries = g_ptr_array_new ();
  while (ok)
    {
      LIBSSH2_SFTP_ATTRIBUTES attributes = { 0 };

      TO_THE_END (alive, rc, conn, cancellable, error,
                  libssh2_sftp_readdir_ex (folder, name, 8191, NULL, 0,
                                           &attributes));
      if (alive && rc == 0)
        break;
      if (!alive || rc < 0)
        {
          if (alive)
            file_failed (conn, rc, path, error);
          ok = FALSE;
          break;
        }
      name[rc] = '\0';
      if (g_str_equal (name, ".") || g_str_equal (name, ".."))
        continue;
      /* A name with a "/" would lead somewhere else: no file has one. */
      if (strchr (name, '/') == NULL && *name != '\0')
        {
          gchar *full = g_strconcat (path, g_str_has_suffix (path, "/") ? ""
                                                                      : "/",
                                     name, NULL);

          g_ptr_array_add (entries, entry_new (conn, full, name,
                                               get_child (uri, name),
                                               &attributes, cancellable));
          g_free (full);
        }
      if (g_cancellable_set_error_if_cancelled (cancellable, error))
        ok = FALSE;
      if (conn->broken)
        ok = FALSE;
    }
  if (!conn->broken)
    TO_THE_END (alive, rc, conn, NULL, NULL,
                libssh2_sftp_close_handle (folder));
  g_free (name);
  if (!ok && error != NULL && *error == NULL)
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                         _("The connection was lost"));
  if (!ok)
    {
      guint i;

      for (i = 0; i < entries->len; i++)
        {
          McEntry *e = entries->pdata[i];

          g_free (e->name);
          g_free (e->uri);
          g_free (e);
        }
      g_ptr_array_unref (entries);
      return NULL;
    }
  return entries;
}

static void
entry_free (gpointer data)
{
  McEntry *entry = data;

  g_free (entry->name);
  g_free (entry->uri);
  g_free (entry->content_type);
  g_free (entry);
}

static GPtrArray *
list (const gchar *uri, GCancellable *cancellable, GError **error)
{
  SftpAddress *a;
  Conn        *conn = begin (uri, &a, cancellable, error);
  GPtrArray   *entries;

  if (conn == NULL)
    return NULL;
  entries = list_names (conn, a->path, uri, cancellable, error);
  if (entries != NULL)
    g_ptr_array_set_free_func (entries, entry_free);
  finish (conn, a);
  return entries;
}

static McEntry *
stat_uri (const gchar *uri, GCancellable *cancellable, GError **error)
{
  LIBSSH2_SFTP_ATTRIBUTES attributes;
  SftpAddress *a;
  Conn        *conn = begin (uri, &a, cancellable, error);
  McEntry     *entry = NULL;

  if (conn == NULL)
    return NULL;
  if (attributes_of (conn, a->path, FALSE, &attributes, cancellable, error))
    {
      gchar *name = g_path_get_basename (a->path);

      entry = entry_new (conn, a->path, name, g_strdup (uri), &attributes,
                         cancellable);
      g_free (name);
    }
  finish (conn, a);
  return entry;
}

/* ---- files, open -------------------------------------------------------- */

typedef struct {
  Conn                *conn;
  LIBSSH2_SFTP_HANDLE *handle;
  gchar               *path;
} File;

static void
file_free (File *file)
{
  if (file->conn == NULL)
    return;
  g_mutex_lock (&file->conn->lock);
  if (file->handle != NULL && !file->conn->broken)
    {
      gboolean alive;
      gint     rc;

      TO_THE_END (alive, rc, file->conn, NULL, NULL,
                  libssh2_sftp_close_handle (file->handle));
      (void) rc;
      (void) alive;
    }
  file->handle = NULL;
  g_mutex_unlock (&file->conn->lock);
  g_clear_pointer (&file->conn, conn_unref);
  g_clear_pointer (&file->path, g_free);
}

/* Says why nothing can be done with it any more. */
static gboolean
file_lost (File *file, GError **error)
{
  if (file->handle != NULL && !file->conn->broken)
    return FALSE;
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CLOSED,
                       _("The connection was lost"));
  return TRUE;
}

typedef struct { GInputStream parent; File file; } SftpInput;
typedef struct { GInputStreamClass parent; } SftpInputClass;
GType sftp_input_get_type (void);
G_DEFINE_TYPE (SftpInput, sftp_input, G_TYPE_INPUT_STREAM)

static void
sftp_input_init (SftpInput *input)
{
}

static gssize
sftp_input_read (GInputStream *stream, void *buffer, gsize count,
                 GCancellable *cancellable, GError **error)
{
  File    *file = &((SftpInput *) stream)->file;
  gssize   n = -1;
  gboolean alive;

  if (g_cancellable_set_error_if_cancelled (cancellable, error))
    return -1;
  g_mutex_lock (&file->conn->lock);
  if (!file_lost (file, error))
    {
      TO_THE_END (alive, n, file->conn, cancellable, error,
                  libssh2_sftp_read (file->handle, buffer, count));
      if (alive && n < 0)
        file_failed (file->conn, (gint) n, file->path, error);
      if (n < 0)
        n = -1;
      file->conn->used = g_get_monotonic_time ();
    }
  g_mutex_unlock (&file->conn->lock);
  return n;
}

static gboolean
sftp_input_close (GInputStream *stream, GCancellable *cancellable,
                  GError **error)
{
  file_free (&((SftpInput *) stream)->file);
  return TRUE;
}

static void
sftp_input_class_init (SftpInputClass *class)
{
  G_INPUT_STREAM_CLASS (class)->read_fn = sftp_input_read;
  G_INPUT_STREAM_CLASS (class)->close_fn = sftp_input_close;
}

typedef struct { GOutputStream parent; File file; } SftpOutput;
typedef struct { GOutputStreamClass parent; } SftpOutputClass;
GType sftp_output_get_type (void);
G_DEFINE_TYPE (SftpOutput, sftp_output, G_TYPE_OUTPUT_STREAM)

static void
sftp_output_init (SftpOutput *output)
{
}

static gssize
sftp_output_write (GOutputStream *stream, const void *buffer, gsize count,
                   GCancellable *cancellable, GError **error)
{
  File    *file = &((SftpOutput *) stream)->file;
  gsize    done = 0;
  gboolean alive = TRUE;

  if (g_cancellable_set_error_if_cancelled (cancellable, error))
    return -1;
  g_mutex_lock (&file->conn->lock);
  /* All of it: libssh2 sends ahead, and wants the same bytes again until it
   * has said that they arrived. */
  while (done < count)
    {
      gssize n;

      if (file_lost (file, error))
        break;
      TO_THE_END (alive, n, file->conn, cancellable, error,
                  libssh2_sftp_write (file->handle,
                                      (const char *) buffer + done,
                                      count - done));
      if (!alive)
        break;
      if (n < 0)
        {
          file_failed (file->conn, (gint) n, file->path, error);
          break;
        }
      done += (gsize) n;
    }
  file->conn->used = g_get_monotonic_time ();
  g_mutex_unlock (&file->conn->lock);
  return done == count ? (gssize) count : -1;
}

/* The server may say only now that there was no room. */
static gboolean
sftp_output_close (GOutputStream *stream, GCancellable *cancellable,
                   GError **error)
{
  File    *file = &((SftpOutput *) stream)->file;
  gboolean ok = FALSE, alive;
  gint     rc;

  if (file->conn == NULL)
    return TRUE;
  g_mutex_lock (&file->conn->lock);
  if (!file_lost (file, error))
    {
      TO_THE_END (alive, rc, file->conn, NULL, error,
                  libssh2_sftp_close_handle (file->handle));
      file->handle = NULL;
      if (alive && rc != 0)
        file_failed (file->conn, rc, file->path, error);
      ok = alive && rc == 0;
    }
  g_mutex_unlock (&file->conn->lock);
  file_free (file);
  return ok;
}

static void
sftp_output_class_init (SftpOutputClass *class)
{
  G_OUTPUT_STREAM_CLASS (class)->write_fn = sftp_output_write;
  G_OUTPUT_STREAM_CLASS (class)->close_fn = sftp_output_close;
}

static gboolean
open_file (const gchar *uri, gulong flags, File *file,
           GCancellable *cancellable, GError **error)
{
  SftpAddress *a;
  Conn        *conn = begin (uri, &a, cancellable, error);
  gboolean     alive;

  if (conn == NULL)
    return FALSE;
  TO_THE_POINTER (alive, file->handle, conn, cancellable, error,
                  libssh2_sftp_open_ex (conn->sftp, a->path,
                                        (unsigned int) strlen (a->path), flags,
                                        0666, LIBSSH2_SFTP_OPENFILE));
  if (file->handle != NULL)
    {
      file->conn = conn_ref (conn);
      file->path = g_strdup (a->path);
    }
  else if (alive)
    {
      gint rc = libssh2_session_last_errno (conn->session);

      /* The protocol has no word for "it is there already". */
      if ((flags & LIBSSH2_FXF_EXCL) && rc == LIBSSH2_ERROR_SFTP_PROTOCOL &&
          libssh2_sftp_last_error (conn->sftp) == LIBSSH2_FX_FAILURE &&
          is_there (conn, a->path, cancellable))
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS, "%s: %s", a->path,
                     _("it is there already"));
      else
        file_failed (conn, rc, a->path, error);
    }
  finish (conn, a);
  return file->handle != NULL;
}

static GInputStream *
open_read (const gchar *uri, GCancellable *cancellable, GError **error)
{
  File       file = { 0 };
  SftpInput *input;

  if (!open_file (uri, LIBSSH2_FXF_READ, &file, cancellable, error))
    return NULL;
  input = g_object_new (sftp_input_get_type (), NULL);
  input->file = file;
  return G_INPUT_STREAM (input);
}

static GOutputStream *
open_write (const gchar *uri, gboolean overwrite, GCancellable *cancellable,
            GError **error)
{
  File        file = { 0 };
  SftpOutput *output;

  if (!open_file (uri, LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT |
                           (overwrite ? LIBSSH2_FXF_TRUNC : LIBSSH2_FXF_EXCL),
                  &file, cancellable, error))
    return NULL;
  output = g_object_new (sftp_output_get_type (), NULL);
  output->file = file;
  return G_OUTPUT_STREAM (output);
}

/* ---- changes ------------------------------------------------------------ */

static gboolean
make_directory (const gchar *uri, GCancellable *cancellable, GError **error)
{
  SftpAddress *a;
  Conn        *conn = begin (uri, &a, cancellable, error);
  gboolean     alive;
  gint         rc;

  if (conn == NULL)
    return FALSE;
  TO_THE_END (alive, rc, conn, cancellable, error,
              libssh2_sftp_mkdir_ex (conn->sftp, a->path,
                                     (unsigned int) strlen (a->path), 0777));
  if (alive && rc == LIBSSH2_ERROR_SFTP_PROTOCOL &&
      is_there (conn, a->path, cancellable))
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS, "%s: %s", a->path,
                 _("it is there already"));
  else if (alive && rc != 0)
    file_failed (conn, rc, a->path, error);
  finish (conn, a);
  return alive && rc == 0;
}

static gboolean
remove_uri (const gchar *uri, GCancellable *cancellable, GError **error)
{
  LIBSSH2_SFTP_ATTRIBUTES attributes;
  SftpAddress *a;
  Conn        *conn = begin (uri, &a, cancellable, error);
  gboolean     alive, ok = FALSE;
  gint         rc;

  if (conn == NULL)
    return FALSE;
  if (attributes_of (conn, a->path, FALSE, &attributes, cancellable, error))
    {
      unsigned int length = (unsigned int) strlen (a->path);
      gboolean     folder = LIBSSH2_SFTP_S_ISDIR (MODE (&attributes));

      if (folder)
        TO_THE_END (alive, rc, conn, cancellable, error,
                    libssh2_sftp_rmdir_ex (conn->sftp, a->path, length));
      else
        TO_THE_END (alive, rc, conn, cancellable, error,
                    libssh2_sftp_unlink_ex (conn->sftp, a->path, length));
      ok = alive && rc == 0;
      if (alive && folder && rc == LIBSSH2_ERROR_SFTP_PROTOCOL &&
          libssh2_sftp_last_error (conn->sftp) == LIBSSH2_FX_FAILURE)
        {
          /* It does not say why: is something in it? */
          GPtrArray *inside = list_names (conn, a->path, uri, cancellable,
                                          NULL);
          gboolean   full = inside != NULL && inside->len > 0;

          if (inside != NULL)
            {
              g_ptr_array_set_free_func (inside, entry_free);
              g_ptr_array_unref (inside);
            }
          g_set_error (error, G_IO_ERROR,
                       full ? G_IO_ERROR_NOT_EMPTY : G_IO_ERROR_FAILED,
                       "%s: %s", a->path,
                       full ? _("the folder is not empty")
                            : _("the server refused"));
        }
      else if (alive && rc != 0)
        file_failed (conn, rc, a->path, error);
    }
  finish (conn, a);
  return ok;
}

static gint
rename_plain (Conn *conn, const gchar *from, const gchar *to,
              gboolean *alive, GCancellable *cancellable, GError **error)
{
  gint rc;

  TO_THE_END (*alive, rc, conn, cancellable, error,
              libssh2_sftp_rename_ex (conn->sftp, from,
                                      (unsigned int) strlen (from), to,
                                      (unsigned int) strlen (to),
                                      LIBSSH2_SFTP_RENAME_NATIVE));
  return rc;
}

/* In the place of `to`, in one step where the server can; or with the old
 * one put aside until the new one is there. */
static gboolean
rename_over (Conn *conn, const gchar *from, const gchar *to,
             GCancellable *cancellable, GError **error)
{
  LIBSSH2_SFTP_ATTRIBUTES old;
  gchar   *aside;
  gboolean alive;
  gint     rc;

  /* Who could read it, still can; and nobody else. */
  if (attributes_of (conn, to, FALSE, &old, cancellable, NULL) &&
      LIBSSH2_SFTP_S_ISREG (MODE (&old)))
    {
      LIBSSH2_SFTP_ATTRIBUTES mode = { 0 };

      mode.flags = LIBSSH2_SFTP_ATTR_PERMISSIONS;
      mode.permissions = old.permissions & 07777;
      TO_THE_END (alive, rc, conn, cancellable, error,
                  libssh2_sftp_stat_ex (conn->sftp, from,
                                        (unsigned int) strlen (from),
                                        LIBSSH2_SFTP_SETSTAT, &mode));
      if (!alive)
        return FALSE;
    }
  TO_THE_END (alive, rc, conn, cancellable, error,
              libssh2_sftp_posix_rename_ex (conn->sftp, from, strlen (from),
                                            to, strlen (to)));
  if (!alive)
    return FALSE;
  if (rc == 0)
    return TRUE;
  if (rc == LIBSSH2_ERROR_SFTP_PROTOCOL &&
      libssh2_sftp_last_error (conn->sftp) != LIBSSH2_FX_OP_UNSUPPORTED)
    {
      file_failed (conn, rc, to, error);
      return FALSE;
    }
  aside = g_strdup_printf ("%s.mc-old-%08x", to, g_random_int ());
  rc = rename_plain (conn, to, aside, &alive, cancellable, error);
  if (alive && rc != 0)
    file_failed (conn, rc, to, error);
  else if (alive)
    {
      rc = rename_plain (conn, from, to, &alive, cancellable, error);
      if (alive && rc != 0)
        {
          file_failed (conn, rc, to, error);
          rename_plain (conn, aside, to, &alive, NULL, NULL);
          alive = FALSE;
        }
      else if (alive)
        {
          gint gone;

          TO_THE_END (alive, gone, conn, NULL, NULL,
                      libssh2_sftp_unlink_ex (conn->sftp, aside,
                                              (unsigned int) strlen (aside)));
          (void) gone;
          alive = TRUE;
        }
    }
  g_free (aside);
  return alive && rc == 0;
}

static gboolean
same_server (const SftpAddress *a, const SftpAddress *b)
{
  return a->port == b->port && g_str_equal (a->host, b->host) &&
         g_str_equal (a->user, b->user);
}

static gboolean
move (const gchar *src, const gchar *dst, gboolean overwrite,
      GCancellable *cancellable, GError **error)
{
  SftpAddress *a, *to = sftp_address_new (dst);
  Conn        *conn;
  gboolean     ok = FALSE, alive;

  conn = begin (src, &a, cancellable, error);
  if (conn == NULL)
    {
      sftp_address_free (to);
      return FALSE;
    }
  if (to == NULL || !same_server (a, to))
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                         _("the server cannot do it"));
  else if (is_there (conn, to->path, cancellable))
    {
      if (overwrite)
        ok = rename_over (conn, a->path, to->path, cancellable, error);
      else
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS, "%s: %s", to->path,
                     _("it is there already"));
    }
  else if (!conn->broken)
    {
      gint rc = rename_plain (conn, a->path, to->path, &alive, cancellable,
                              error);

      ok = alive && rc == 0;
      /* Between two disks of the server: the long way. */
      if (alive && rc == LIBSSH2_ERROR_SFTP_PROTOCOL &&
          libssh2_sftp_last_error (conn->sftp) == LIBSSH2_FX_FAILURE)
        g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                             _("the server cannot do it"));
      else if (alive && rc != 0)
        file_failed (conn, rc, a->path, error);
    }
  else
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CLOSED,
                         _("The connection was lost"));
  finish (conn, a);
  sftp_address_free (to);
  return ok;
}

static gboolean
rename_uri (const gchar *uri, const gchar *new_name, GCancellable *cancellable,
            GError **error)
{
  gchar   *parent = get_parent (uri);
  gchar   *target = parent != NULL ? get_child (parent, new_name) : NULL;
  gboolean ok = FALSE;

  if (target == NULL || strchr (new_name, '/') != NULL || *new_name == '\0')
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                 _("Not a file name: %s"), new_name);
  else
    ok = move (uri, target, FALSE, cancellable, error);
  g_free (target);
  g_free (parent);
  return ok;
}

const McVfs *
sftp_vfs (void)
{
  static const McVfs vfs = {
    .id = "sftp",
    .description = N_("Files of a server, over SSH"),
    .handles = handles,
    .list = list,
    .stat = stat_uri,
    .get_parent = get_parent,
    .get_child = get_child,
    .display_name = display_name,
    .open_read = open_read,
    .open_write = open_write,
    .make_directory = make_directory,
    .remove = remove_uri,
    .rename = rename_uri,
    .move = move,
  };

  return &vfs;
}

/* ---- the password ------------------------------------------------------- */

static McLockState
lock_state (const gchar *uri)
{
  SftpAddress *a = sftp_address_new (uri);
  gboolean     asks = FALSE;

  if (a != NULL)
    {
      Server *server = server_for (a);

      g_mutex_lock (&servers_lock);
      asks = server->asks;
      g_mutex_unlock (&servers_lock);
    }
  sftp_address_free (a);
  return asks ? MC_LOCK_ALL : MC_LOCK_NONE;
}

static gboolean
lock_unlock (const gchar *uri, const gchar *password,
             GCancellable *cancellable, GError **error)
{
  return password != NULL &&
         sftp_connect (uri, password, NULL, cancellable, error) ==
             SFTP_CONNECTED;
}

const McVfsLock *
sftp_lock (void)
{
  static const McVfsLock lock = { lock_state, lock_unlock };

  return &lock;
}

/* ---- the dates ---------------------------------------------------------- */

static void
batch_begin (void)
{
}

static gboolean
batch_changed (void)
{
  return FALSE;
}

/* The rights stay those that the server gives to a new file. */
static void
batch_details (const gchar *uri, gint64 mtime, guint32 mode)
{
  LIBSSH2_SFTP_ATTRIBUTES dates = { 0 };
  SftpAddress *a;
  Conn        *conn;
  gboolean     alive;
  gint         rc;

  if (mtime <= 0 || (conn = begin (uri, &a, NULL, NULL)) == NULL)
    return;
  dates.flags = LIBSSH2_SFTP_ATTR_ACMODTIME;
  dates.atime = dates.mtime = (unsigned long) mtime;
  TO_THE_END (alive, rc, conn, NULL, NULL,
              libssh2_sftp_stat_ex (conn->sftp, a->path,
                                    (unsigned int) strlen (a->path),
                                    LIBSSH2_SFTP_SETSTAT, &dates));
  (void) rc;
  (void) alive;
  finish (conn, a);
}

static gboolean
batch_end (gboolean commit, GCancellable *cancellable, GError **error)
{
  return TRUE;
}

const McVfsBatch *
sftp_batch (void)
{
  static const McVfsBatch batch = {
    batch_begin, batch_changed, batch_details, batch_end
  };

  return &batch;
}
