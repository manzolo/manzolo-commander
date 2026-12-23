/* job-dialog.h - work done in a thread, with its progress in a dialog and
 * Cancel; for the plugins. */
#ifndef JOB_DIALOG_H
#define JOB_DIALOG_H

#include <mc-plugin.h>

/* In a thread. `permille` is for it to write: how far it is. */
typedef gboolean (*JobWork) (gpointer data, volatile gint *permille,
                             GCancellable *cancellable, GError **error);
/* In the main thread, once the dialog is gone: `error` is NULL if all went
 * well. The panels are read again after it. */
typedef void (*JobDone) (GtkWindow *parent, gpointer data,
                         const GError *error);

/* Closing the window, or the program, while it works stops the work, waits
 * for it to end, and only then closes. `data` is freed after `done`. */
void job_start (const McHostApi *host, GtkWindow *parent, const gchar *title,
                const gchar *text, JobWork work, JobDone done, gpointer data,
                GDestroyNotify free_data);

#endif
