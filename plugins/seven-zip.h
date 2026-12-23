/* seven-zip.h - the program 7z, for what libarchive cannot do: a 7z with a
 * password. The password goes to its standard input, never in the command
 * line, which every program can read. Only on Unix for now. */
#ifndef SEVEN_ZIP_H
#define SEVEN_ZIP_H

#include <gio/gio.h>

/* Is it installed? MC_TEST_SEVEN_ZIP says where it is, "" that it is not. */
gboolean seven_available (void);

typedef struct _Seven Seven;

/* Starts it with `args` (NULL at the end) in the folder `cwd`, NULL for the
 * one we are in. It asks for the password once to read, twice to write;
 * NULL: it never asks. */
Seven *seven_start (const gchar *const *args, const gchar *cwd,
                    const gchar *password, GError **error);

/* What it prints: 0 at the end, -1 on error or when stopped. */
gssize seven_read (Seven *seven, void *buffer, gsize count,
                   GCancellable *cancellable, GError **error);

/* Reads what is left, and takes it for the percentages of -bsp1: `permille`,
 * if not NULL, follows them. */
gboolean seven_follow (Seven *seven, volatile gint *permille,
                       GCancellable *cancellable, GError **error);

/* Waits for the end; FALSE, with its own words, if it did not go well. */
gboolean seven_finish (Seven *seven, GError **error);

/* Stops it if it is still running. */
void seven_free (Seven *seven);

#endif
