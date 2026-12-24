/* ssh-places-core.h - saved connections and the sshfs fallback. */
#ifndef MC_SSH_PLACES_CORE_H
#define MC_SSH_PLACES_CORE_H

#include <gio/gio.h>

typedef struct {
  gchar *name;
  gchar *host;
  gchar *user;
  gchar *folder;
  guint port;
  gchar *key;                   /* the file of a private key; or NULL */
} SshPlace;

typedef enum { SSH_BACKEND_NONE, SSH_BACKEND_GVFS, SSH_BACKEND_SSHFS } SshBackend;

void       ssh_place_free (SshPlace *place);
gboolean   ssh_place_validate (const SshPlace *place, GError **error);
/* With brackets around an IPv6 address. */
gchar     *ssh_place_remote_host (const SshPlace *place);
gchar     *ssh_place_uri (const SshPlace *place);
gchar     *ssh_places_path (void);
GPtrArray *ssh_places_load (const gchar *path, GError **error);
gboolean   ssh_places_save (const gchar *path, GPtrArray *places, GError **error);
SshBackend ssh_backend_choose (const gchar *const *schemes);
gboolean   ssh_place_is_mounted (const SshPlace *place);
gchar     *ssh_place_mountpoint (const SshPlace *place, GError **error);
/* Blocking: call from a worker. No shell, password input or credential file. */
gchar     *ssh_place_mount (const SshPlace *place, GCancellable *cancel,
                            GError **error);
gboolean   ssh_place_unmount (const SshPlace *place, GCancellable *cancel,
                              GError **error);
#endif
