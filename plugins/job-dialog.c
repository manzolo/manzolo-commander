/* job-dialog.c - see job-dialog.h. */
#include "job-dialog.h"

#include "plugin-i18n.h"

typedef struct {
  const McHostApi *host;
  JobWork          work;
  JobDone          done;
  gpointer         data;
  GDestroyNotify   free_data;
  GCancellable    *cancellable;
  GtkWidget       *dialog;
  GtkWidget       *bar;            /* NULL once it is over */
  guint            timer;
  GtkWindow       *parent;
  gulong           parent_closing; /* its delete-event, while the work runs */
  gboolean         close_parent;   /* asked to close: done once it stops */
  volatile gint    permille;       /* written by the worker */
} Job;

static void
job_free (gpointer user_data)
{
  Job *job = user_data;

  if (job->free_data != NULL)
    job->free_data (job->data);
  g_object_unref (job->cancellable);
  g_object_unref (job->parent);
  g_free (job);
}

/* One more, or one less, of the jobs of the window. */
static void
count_job (Job *job, gint change)
{
  gint n = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (job->parent),
                                               MC_WINDOW_JOBS_KEY));

  g_object_set_data (G_OBJECT (job->parent), MC_WINDOW_JOBS_KEY,
                     GINT_TO_POINTER (n + change));
}

static gboolean
show_progress (gpointer user_data)
{
  Job *job = user_data;

  gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (job->bar),
                                 g_atomic_int_get (&job->permille) / 1000.0);
  return G_SOURCE_CONTINUE;
}

static void
in_thread (GTask *task, gpointer source, gpointer task_data,
           GCancellable *cancellable)
{
  Job    *job = task_data;
  GError *error = NULL;

  if (job->work (job->data, &job->permille, cancellable, &error))
    g_task_return_boolean (task, TRUE);
  else
    g_task_return_error (task, error);
}

static void
on_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Job    *job = g_task_get_task_data (G_TASK (result));
  GError *error = NULL;

  count_job (job, -1);
  g_source_remove (job->timer);
  job->bar = NULL;
  gtk_widget_destroy (job->dialog);
  g_clear_object (&job->dialog);
  g_signal_handler_disconnect (job->parent, job->parent_closing);
  g_task_propagate_boolean (G_TASK (result), &error);
  /* Not a word, nor a question, to a window that is closing. */
  if (!job->close_parent)
    job->done (job->parent, job->data, error);
  g_clear_error (&error);
  job->host->refresh_panels ();
  if (job->close_parent)
    gtk_window_close (job->parent);
  if (g_application_get_default () != NULL)
    g_application_release (g_application_get_default ());
}

static gboolean
on_parent_closing (GtkWidget *window, GdkEvent *event, gpointer user_data)
{
  Job *job = user_data;

  job->close_parent = TRUE;
  g_cancellable_cancel (job->cancellable);
  return TRUE;
}

static void
on_response (GtkDialog *dialog, gint response, gpointer user_data)
{
  g_cancellable_cancel (((Job *) user_data)->cancellable);
}

/* Closing it is cancelling it; it goes when the work stops. */
static gboolean
on_closed (GtkWidget *dialog, GdkEvent *event, gpointer user_data)
{
  g_cancellable_cancel (((Job *) user_data)->cancellable);
  return TRUE;
}

void
job_start (const McHostApi *host, GtkWindow *parent, const gchar *title,
           const gchar *text, JobWork work, JobDone done, gpointer data,
           GDestroyNotify free_data)
{
  Job       *job = g_new0 (Job, 1);
  GtkWidget *area, *label;
  GTask     *task;

  job->host = host;
  job->work = work;
  job->done = done;
  job->data = data;
  job->free_data = free_data;
  job->parent = g_object_ref (parent);
  count_job (job, 1);
  job->cancellable = g_cancellable_new ();
  /* Held until the work is over: nothing else destroys it under us. */
  job->dialog = g_object_ref_sink (gtk_dialog_new_with_buttons (
      title, parent, 0, _("_Cancel"), GTK_RESPONSE_CANCEL, NULL));
  area = gtk_dialog_get_content_area (GTK_DIALOG (job->dialog));
  g_object_set (area, "margin", 12, "spacing", 8, NULL);
  label = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 60);
  job->bar = gtk_progress_bar_new ();
  gtk_widget_set_size_request (job->bar, 360, -1);
  gtk_container_add (GTK_CONTAINER (area), label);
  gtk_container_add (GTK_CONTAINER (area), job->bar);
  g_signal_connect (job->dialog, "response", G_CALLBACK (on_response), job);
  g_signal_connect (job->dialog, "delete-event", G_CALLBACK (on_closed), job);
  gtk_widget_show_all (job->dialog);
  job->parent_closing = g_signal_connect (
      parent, "delete-event", G_CALLBACK (on_parent_closing), job);
  /* The program stays until the work has stopped and cleaned up. */
  if (g_application_get_default () != NULL)
    g_application_hold (g_application_get_default ());

  job->timer = g_timeout_add (100, show_progress, job);
  task = g_task_new (NULL, job->cancellable, on_done, NULL);
  g_task_set_task_data (task, job, job_free);
  /* What the work says counts: done just before Cancel, it is done. */
  g_task_set_check_cancellable (task, FALSE);
  g_task_run_in_thread (task, in_thread);
  g_object_unref (task);
}
