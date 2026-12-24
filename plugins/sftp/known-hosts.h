/* known-hosts.h - the keys of the servers already met, in the file that ssh
 * itself keeps (~/.ssh/known_hosts). */
#ifndef KNOWN_HOSTS_H
#define KNOWN_HOSTS_H

#include <gio/gio.h>

typedef enum {
  KNOWN_HOST_NEW,               /* nothing is known of this server */
  KNOWN_HOST_OK,
  KNOWN_HOST_CHANGED,           /* it was another key, or it was revoked */
  KNOWN_HOST_UNREADABLE         /* the file is there and cannot be read */
} KnownHost;

/* ~/.ssh/known_hosts. MC_TEST_SSH_DIR says another folder than ~/.ssh. */
gchar *known_hosts_path (void);

/* What the file says of the key `blob` (as the server sends it) of `kind`
 * ("ssh-ed25519"...). */
KnownHost known_hosts_check (const gchar *path, const gchar *host, guint port,
                             const gchar *kind, const guchar *blob,
                             gsize length);

/* The kinds of key it has for this server, to ask it for one of those:
 * names to be freed with g_ptr_array_unref(). */
GPtrArray *known_hosts_kinds (const gchar *path, const gchar *host,
                              guint port);

/* Adds the key at the end of the file, which is made if it is not there. */
gboolean known_hosts_add (const gchar *path, const gchar *host, guint port,
                          const gchar *kind, const guchar *blob, gsize length,
                          GError **error);

/* "SHA256:..." as ssh writes it. */
gchar *known_hosts_fingerprint (const guchar *blob, gsize length);

#endif
