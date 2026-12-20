/* checksums.h - MD5, SHA-1, SHA-256 and SHA-512 of a file, in one read. */
#ifndef MANZOLO_COMMANDER_CHECKSUMS_H
#define MANZOLO_COMMANDER_CHECKSUMS_H

#include <gio/gio.h>

#define MC_N_CHECKSUMS 4

/* "MD5", "SHA-1", "SHA-256", "SHA-512": the order of every array below. */
extern const gchar *const mc_checksum_names[MC_N_CHECKSUMS];

/* Reads `in` to its end and returns the four checksums in lower-case hex,
 * a NULL-ended array to free with g_strfreev(); NULL with `error` set if
 * reading failed or was cancelled. `permille`, if not NULL, is kept up to
 * date (atomically) from 0 to 1000 against `total` bytes, for a progress
 * bar in another thread. */
gchar **mc_checksums_compute (GInputStream *in, guint64 total,
                              gint *permille, GCancellable *cancellable,
                              GError **error);

/* The same for the file at `uri`, read through its provider, in a worker
 * thread. `permille` must live until the callback runs. */
void    mc_checksums_async  (const gchar *uri, guint64 total, gint *permille,
                             GCancellable *cancellable,
                             GAsyncReadyCallback callback,
                             gpointer user_data);
gchar **mc_checksums_finish (GAsyncResult *result, GError **error);

/* Which of `values` a pasted checksum is: its index, or -1. Case and the
 * spaces around it do not count, and a line as sha256sum writes it
 * ("checksum  name") is taken by its first word. */
gint mc_checksum_match (const gchar *pasted, gchar *const *values);

#endif
