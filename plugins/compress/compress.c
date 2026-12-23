/* compress.c - "Compress…" in the context menu: the selected files and
 * folders into a zip or a tar.gz, next to them, in the background. */
#include <mc-plugin.h>

#include <string.h>

#include "compress-core.h"

#include "../plugin-i18n.h"

static const McHostApi *host;

/* ---- the job ------------------------------------------------------------ */

typedef struct {
  gchar         *archive;
  CompressFormat format;
  gchar         *dir;
  gchar        **names;
  GCancellable  *cancellable;
  GtkWidget     *dialog;      /* the progress, until it is over */
  GtkWidget     *bar;
  GtkWindow     *parent;
  gulong         parent_closing; /* its delete-event, while the work runs */
  gboolean       close_parent;   /* asked to close: done once it stops */
  /* Written by the worker, read by the timer. */
  volatile gint  permille;
} Job;

static void
job_free (Job *job)
{
  g_free (job->archive);
  g_free (job->dir);
  g_strfreev (job->names);
  g_object_unref (job->cancellable);
  g_clear_object (&job->parent);
  g_free (job);
}

static void
on_progress (guint64 done, guint64 total, gpointer user_data)
{
  Job *job = user_data;

  g_atomic_int_set (&job->permille,
                    total > 0 ? (gint) (done * 1000 / total) : 0);
}

static gboolean
show_progress (gpointer user_data)
{
  Job *job = user_data;

  if (job->bar == NULL)
    return G_SOURCE_REMOVE;
  gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (job->bar),
                                 g_atomic_int_get (&job->permille) / 1000.0);
  return G_SOURCE_CONTINUE;
}

static void
work (GTask *task, gpointer source, gpointer task_data,
      GCancellable *cancellable)
{
  Job    *job = task_data;
  GError *error = NULL;

  if (compress_run (job->archive, job->format, job->dir,
                    (const gchar *const *) job->names, on_progress, job,
                    cancellable, &error))
    g_task_return_boolean (task, TRUE);
  else
    g_task_return_error (task, error);
}

static void
on_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Job    *job = g_task_get_task_data (G_TASK (result));
  GError *error = NULL;
  guint   timer = GPOINTER_TO_UINT (user_data);

  g_source_remove (timer);
  job->bar = NULL;
  gtk_widget_destroy (job->dialog);
  g_clear_object (&job->dialog);
  g_signal_handler_disconnect (job->parent, job->parent_closing);
  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      gchar *text = g_strdup_printf (_("%s — Compressing %s: %s"),
          g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)
              ? _("Cancelled") : _("Error"), job->archive, error->message);

      host->log_activity (job->parent, text);
      g_free (text);
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        host->show_message (job->parent, _("Could not compress"),
                            error->message);
      g_error_free (error);
    }
  else
    {
      gchar *text = g_strdup_printf (_("Compressed %u items to %s"),
                                     g_strv_length (job->names), job->archive);

      host->log_activity (job->parent, text);
      g_free (text);
    }
  host->refresh_panels ();
  if (job->close_parent)
    gtk_window_close (job->parent);
  if (g_application_get_default () != NULL)
    g_application_release (g_application_get_default ());
}

/* The window closed (or the program quit) while compressing: the work is
 * cancelled, its half-made archive removed, and then the window closes. */
static gboolean
on_parent_closing (GtkWidget *window, GdkEvent *event, gpointer user_data)
{
  Job *job = user_data;

  job->close_parent = TRUE;
  g_cancellable_cancel (job->cancellable);
  return TRUE;
}

static void
on_progress_response (GtkDialog *dialog, gint response, gpointer user_data)
{
  Job *job = user_data;

  g_cancellable_cancel (job->cancellable);
}

static gboolean
on_progress_closed (GtkWidget *dialog, GdkEvent *event, gpointer user_data)
{
  Job *job = user_data;

  g_cancellable_cancel (job->cancellable);
  return TRUE;
}

static void
start (Job *job)
{
  GTask     *task;
  GtkWidget *area, *label;
  gchar     *name = g_path_get_basename (job->archive);
  gchar     *text = g_strdup_printf (_("Writing “%s”…"), name);
  guint      timer;

  /* Held until the work is over: nothing else destroys it under us. */
  job->dialog = g_object_ref_sink (gtk_dialog_new_with_buttons (
      _("Compressing"), job->parent, 0, _("_Cancel"), GTK_RESPONSE_CANCEL, NULL));
  area = gtk_dialog_get_content_area (GTK_DIALOG (job->dialog));
  g_object_set (area, "margin", 12, "spacing", 8, NULL);
  label = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  job->bar = gtk_progress_bar_new ();
  gtk_widget_set_size_request (job->bar, 360, -1);
  gtk_container_add (GTK_CONTAINER (area), label);
  gtk_container_add (GTK_CONTAINER (area), job->bar);
  g_signal_connect (job->dialog, "response",
                    G_CALLBACK (on_progress_response), job);
  /* Closing it is cancelling it; it goes when the work stops. */
  g_signal_connect (job->dialog, "delete-event",
                    G_CALLBACK (on_progress_closed), job);
  gtk_widget_show_all (job->dialog);
  job->parent_closing = g_signal_connect (
      job->parent, "delete-event", G_CALLBACK (on_parent_closing), job);
  /* The program stays until the work has stopped and cleaned up. */
  if (g_application_get_default () != NULL)
    g_application_hold (g_application_get_default ());

  timer = g_timeout_add (100, show_progress, job);
  task = g_task_new (NULL, job->cancellable, on_done, GUINT_TO_POINTER (timer));
  g_task_set_task_data (task, job, (GDestroyNotify) job_free);
  g_task_run_in_thread (task, work);
  g_object_unref (task);
  g_free (text);
  g_free (name);
}

/* ---- the question ------------------------------------------------------- */

typedef struct {
  GtkWidget *dialog;
  GtkWidget *entry;
  GtkWidget *format;
  GtkWidget *problem;
  gchar     *dir;
  gchar    **names;
  CompressFormat shown;     /* the format the name's extension is for */
} Ask;

static void
ask_free (Ask *ask)
{
  g_free (ask->dir);
  g_strfreev (ask->names);
  g_free (ask);
}

static CompressFormat
chosen_format (Ask *ask)
{
  return gtk_combo_box_get_active (GTK_COMBO_BOX (ask->format)) == 1
             ? COMPRESS_TAR_GZ
             : COMPRESS_ZIP;
}

/* Another format: the name takes its extension. */
static void
on_format_changed (GtkComboBox *combo, gpointer user_data)
{
  Ask         *ask = user_data;
  const gchar *old_ext = compress_extension (ask->shown);
  const gchar *text = gtk_entry_get_text (GTK_ENTRY (ask->entry));
  gchar       *stem;
  gchar       *name;

  ask->shown = chosen_format (ask);
  stem = g_str_has_suffix (text, old_ext)
             ? g_strndup (text, strlen (text) - strlen (old_ext))
             : g_strdup (text);
  name = g_strconcat (stem, compress_extension (ask->shown), NULL);
  gtk_entry_set_text (GTK_ENTRY (ask->entry), name);
  g_free (name);
  g_free (stem);
}

static void
on_ask_response (GtkDialog *dialog, gint response, gpointer user_data)
{
  Ask         *ask = user_data;
  const gchar *name = gtk_entry_get_text (GTK_ENTRY (ask->entry));
  gchar       *path;
  Job         *job;

  if (response != GTK_RESPONSE_OK)
    {
      gtk_widget_destroy (GTK_WIDGET (dialog));
      return;
    }
  if (*name == '\0' || strchr (name, '/') != NULL ||
      g_strcmp0 (name, ".") == 0 || g_strcmp0 (name, "..") == 0)
    {
      gtk_label_set_text (GTK_LABEL (ask->problem),
                          _("A name, without “/”, please."));
      return;
    }
  path = g_build_filename (ask->dir, name, NULL);
  if (g_file_test (path, G_FILE_TEST_EXISTS) ||
      g_file_test (path, G_FILE_TEST_IS_SYMLINK))
    {
      /* Never written over: another name. */
      gtk_label_set_text (GTK_LABEL (ask->problem),
                          _("There is already a file with this name."));
      g_free (path);
      return;
    }

  job = g_new0 (Job, 1);
  job->archive = path;
  job->format = chosen_format (ask);
  job->dir = g_strdup (ask->dir);
  job->names = g_strdupv (ask->names);
  job->cancellable = g_cancellable_new ();
  job->parent = g_object_ref (gtk_window_get_transient_for (
      GTK_WINDOW (dialog)));
  gtk_widget_destroy (GTK_WIDGET (dialog));
  start (job);
}

/* Only local files: libarchive reads them from the disk. */
static gchar *
local_path (const gchar *uri)
{
  GFile *file = g_file_new_for_uri (uri);
  gchar *path = g_file_is_native (file) ? g_file_get_path (file) : NULL;

  g_object_unref (file);
  return path;
}

static gboolean
compress_applies (const McSelection *selection, gpointer user_data)
{
  gchar   *dir;
  gboolean ok;
  guint    i;

  if (selection->n_entries == 0)
    return FALSE;
  for (i = 0; i < selection->n_entries; i++)
    if (g_strcmp0 (selection->entries[i]->name, "..") == 0)
      return FALSE;
  dir = local_path (selection->directory_uri);
  ok = dir != NULL;
  g_free (dir);
  return ok;
}

static void
compress_activate (const McSelection *selection, gpointer user_data)
{
  Ask       *ask = g_new0 (Ask, 1);
  GtkWidget *area, *grid, *label;
  gchar     *name;
  guint      i;

  ask->dir = local_path (selection->directory_uri);
  ask->names = g_new0 (gchar *, selection->n_entries + 1);
  for (i = 0; i < selection->n_entries; i++)
    ask->names[i] = g_strdup (selection->entries[i]->name);

  ask->dialog = gtk_dialog_new_with_buttons (
      _("Compress"), selection->window, GTK_DIALOG_DESTROY_WITH_PARENT,
      _("_Cancel"), GTK_RESPONSE_CANCEL, _("C_ompress"), GTK_RESPONSE_OK, NULL);
  gtk_dialog_set_default_response (GTK_DIALOG (ask->dialog), GTK_RESPONSE_OK);
  area = gtk_dialog_get_content_area (GTK_DIALOG (ask->dialog));
  grid = gtk_grid_new ();
  g_object_set (grid, "margin", 12, "row-spacing", 8, "column-spacing", 12,
                NULL);

  label = gtk_label_new_with_mnemonic (_("_Name:"));
  gtk_label_set_xalign (GTK_LABEL (label), 1.0);
  ask->entry = gtk_entry_new ();
  gtk_entry_set_activates_default (GTK_ENTRY (ask->entry), TRUE);
  gtk_entry_set_width_chars (GTK_ENTRY (ask->entry), 36);
  gtk_label_set_mnemonic_widget (GTK_LABEL (label), ask->entry);
  gtk_grid_attach (GTK_GRID (grid), label, 0, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), ask->entry, 1, 0, 1, 1);

  label = gtk_label_new_with_mnemonic (_("_Format:"));
  gtk_label_set_xalign (GTK_LABEL (label), 1.0);
  ask->format = gtk_combo_box_text_new ();
  gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (ask->format),
                                  _("zip (opens everywhere)"));
  gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (ask->format),
                                  _("tar.gz (keeps Linux permissions)"));
  gtk_combo_box_set_active (GTK_COMBO_BOX (ask->format), 0);
  gtk_label_set_mnemonic_widget (GTK_LABEL (label), ask->format);
  gtk_grid_attach (GTK_GRID (grid), label, 0, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), ask->format, 1, 1, 1, 1);

  ask->problem = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (ask->problem), 0.0);
  gtk_grid_attach (GTK_GRID (grid), ask->problem, 1, 2, 1, 1);
  gtk_container_add (GTK_CONTAINER (area), grid);

  ask->shown = COMPRESS_ZIP;
  name = compress_suggest_name (ask->dir, (const gchar *const *) ask->names,
                                COMPRESS_ZIP);
  gtk_entry_set_text (GTK_ENTRY (ask->entry), name);
  g_free (name);
  g_signal_connect (ask->format, "changed", G_CALLBACK (on_format_changed),
                    ask);
  g_signal_connect (ask->dialog, "response", G_CALLBACK (on_ask_response),
                    ask);
  g_signal_connect_swapped (ask->dialog, "destroy", G_CALLBACK (ask_free),
                            ask);
  gtk_widget_show_all (ask->dialog);
}

static const McAction compress_action = {
  .id = "compress.compress",
  .label = N_ ("Compress…"),
  .applies = compress_applies,
  .activate = compress_activate,
};

MC_PLUGIN_DEFINE ("compress",
                  N_ ("Puts files and folders into a zip or a tar.gz"), "1.0")
{
  plugin_translate = host_api->translate;
  host = host_api;
  host->register_action (&compress_action);
  return TRUE;
}
