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

/* For a program whose question can say what it asks for (the terminal one).
 * With `use`, a key of ~/.ssh that is closed by a password is asked about
 * before the password of the server: sftp_connect() then answers
 * SFTP_ASKS_PASSWORD with "The key ... asks for its password", and what comes
 * back is tried on the key alone, never sent to the server; an empty
 * password means "not the key", and the next one is the server's. Without,
 * as it always was: such keys are not tried, a password is the server's. */
void sftp_use_locked_keys (gboolean use);

/* The key last seen by sftp_connect(), if it has this fingerprint, goes among
 * the known ones. */
gboolean sftp_trust (const gchar *uri, const gchar *fingerprint,
                     GError **error);

/* At once, without asking the server. */
gboolean sftp_is_connected (const gchar *uri);
/* The password is forgotten too. */
void     sftp_disconnect   (const gchar *uri);

#endif
