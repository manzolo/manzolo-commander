/* sftp-core.h - the files of a server, over SSH, with libssh2: a provider of
 * locations "sftp://user@host:port/folder", where there is neither GVfs nor
 * sshfs. No GTK here. */
#ifndef SFTP_CORE_H
#define SFTP_CORE_H

#include <mc-plugin.h>

/* What is not in a server's address goes here. */
typedef struct {
  gchar *user, *host, *path;    /* the path not escaped */
  guint  port;
} SftpAddress;

/* NULL if `uri` is not one of ours. */
SftpAddress *sftp_address_new  (const gchar *uri);
void         sftp_address_free (SftpAddress *address);

/* The two halves of the provider, to be registered. */
const McVfs      *sftp_vfs   (void);
const McVfsLock  *sftp_lock  (void);
/* Only for the dates of the files copied there. */
const McVfsBatch *sftp_batch (void);

typedef enum {
  SFTP_CONNECTED,
  SFTP_ASKS_PASSWORD,           /* the keys were not enough */
  SFTP_NEW_SERVER,              /* its key was never seen: ask the person */
  SFTP_FAILED
} SftpAnswer;

/* In a worker thread: gets in with the SSH agent and the keys of ~/.ssh or,
 * with `password`, with that alone. For all but SFTP_CONNECTED `error` says
 * what happened; for a new server `fingerprint` is its key's, to be
 * freed. Already connected, it does nothing. */
SftpAnswer sftp_connect (const gchar *uri, const gchar *password,
                         gchar **fingerprint, GCancellable *cancellable,
                         GError **error);

/* The one key to get in with, for that server: a file of a private key, whose
 * password, if it has one, is then what sftp_connect() asks for. NULL: the
 * agent and the usual ones. */
void sftp_set_key (const gchar *uri, const gchar *path);

/* The key last seen by sftp_connect(), if it has this fingerprint, goes among
 * the known ones. */
gboolean sftp_trust (const gchar *uri, const gchar *fingerprint,
                     GError **error);

/* At once, without asking the server. */
gboolean sftp_is_connected (const gchar *uri);
/* The password is forgotten too. */
void     sftp_disconnect   (const gchar *uri);

#endif
