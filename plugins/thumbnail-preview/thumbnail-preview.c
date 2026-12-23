/* thumbnail-preview - videos, audio with a cover, fonts, e-books, comics
 * and whatever else the system can draw a picture of, in the preview.
 *
 * It follows the freedesktop thumbnailer convention that file managers
 * use: each *.thumbnailer file in $XDG_DATA_DIRS/thumbnailers names the
 * program that draws a picture of some content types. The picture is
 * drawn in the background, the preview showing a spinner meanwhile:
 * moving on cancels it. A picture the desktop already made (in
 * ~/.cache/thumbnails/large, still matching the file's date) is shown at
 * once; those drawn here are kept in ~/.cache/manzolo-commander/thumbnails.
 * Local files only. */
#include <glib/gstdio.h>
#include <mc-plugin.h>
#include <string.h>

#include "thumbnailers.h"

#include "../plugin-i18n.h"

#define PICTURE_SIZE 512
#define TIMEOUT_SECONDS 15

static GPtrArray *thumbnailers;   /* Thumbnailer*, read once */

static const Thumbnailer *
find_for (const gchar *content_type)
{
  if (thumbnailers == NULL)
    thumbnailers = thumbnailers_load_default ();
  return thumbnailers_find (thumbnailers, content_type);
}

/* An image the program draws itself: its own preview is quicker and
 * shows it at its real size. */
static gboolean
pixbuf_reads (const gchar *content_type)
{
  GSList  *formats = gdk_pixbuf_get_formats (), *l;
  gboolean found = FALSE;

  for (l = formats; l != NULL && !found; l = l->next)
    {
      gchar **types = gdk_pixbuf_format_get_mime_types (l->data);
      guint   i;

      for (i = 0; types[i] != NULL && !found; i++)
        found = g_content_type_equals (content_type, types[i]);
      g_strfreev (types);
    }
  g_slist_free (formats);
  return found;
}

static gboolean
thumb_applies (const McEntry *entry, const gchar *content_type,
               gpointer user_data)
{
  if (!g_str_has_prefix (entry->uri, "file://") || entry->is_dir)
    return FALSE;
  /* What the program shows better by itself: text, and the images it
   * reads. */
  if (g_content_type_is_a (content_type, "text/plain") ||
      (g_str_has_prefix (content_type, "image/") &&
       pixbuf_reads (content_type)))
    return FALSE;
  return find_for (content_type) != NULL;
}

/* ---- what the preview shows -------------------------------------------- */

typedef struct {
  GtkWidget    *box;
  GtkWidget    *spinner;
  GCancellable *cancellable;
  GSubprocess  *process;
  guint         timeout;
  gchar        *output;        /* where the picture is drawn */
  gchar        *keep;          /* where it is kept afterwards */
  gint          width, height;
} Job;

static void
job_free (Job *job)
{
  if (job->timeout != 0)
    g_source_remove (job->timeout);
  g_clear_object (&job->process);
  g_object_unref (job->cancellable);
  if (job->output != NULL)
    g_unlink (job->output);
  g_free (job->output);
  g_free (job->keep);
  g_free (job);
}

/* The preview went away (the cursor moved on): stop drawing. */
static void
on_box_destroyed (GtkWidget *box, gpointer user_data)
{
  Job *job = user_data;

  job->box = NULL;
  g_cancellable_cancel (job->cancellable);
  if (job->process != NULL)
    g_subprocess_force_exit (job->process);
}

static void
show_picture (GtkWidget *box, GtkWidget *spinner, const gchar *path,
              gint width, gint height)
{
  GError    *error = NULL;
  GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale (path, width, height,
                                                         TRUE, &error);
  GtkWidget *shown;

  if (pixbuf != NULL)
    {
      shown = gtk_image_new_from_pixbuf (pixbuf);
      g_object_unref (pixbuf);
    }
  else
    {
      shown = gtk_label_new (_("No picture could be made of this file"));
      gtk_style_context_add_class (gtk_widget_get_style_context (shown),
                                   "dim-label");
      g_error_free (error);
    }
  gtk_box_pack_start (GTK_BOX (box), shown, FALSE, FALSE, 0);
  gtk_box_reorder_child (GTK_BOX (box), shown, 0);
  gtk_widget_show (shown);
  if (spinner != NULL)
    gtk_widget_destroy (spinner);
}

static void
on_drawn (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Job      *job = user_data;
  gboolean  done = g_subprocess_wait_check_finish (G_SUBPROCESS (source),
                                                   result, NULL);

  if (job->box != NULL)
    {
      g_signal_handlers_disconnect_by_data (job->box, job);
      if (done && g_file_test (job->output, G_FILE_TEST_EXISTS))
        {
          show_picture (job->box, job->spinner, job->output, job->width,
                        job->height);
          /* Kept for the next time; a failure only costs a redraw. */
          if (g_rename (job->output, job->keep) == 0)
            g_clear_pointer (&job->output, g_free);
        }
      else
        show_picture (job->box, job->spinner, "", job->width, job->height);
    }
  job_free (job);
}

static gboolean
on_timeout (gpointer user_data)
{
  Job *job = user_data;

  job->timeout = 0;
  g_subprocess_force_exit (job->process);   /* on_drawn follows */
  return G_SOURCE_REMOVE;
}

/* What it is and how large, under the picture. */
static GtkWidget *
caption (const McEntry *entry, const gchar *content_type)
{
  gchar     *description = g_content_type_get_description (content_type);
  gchar     *size = g_format_size (entry->size);
  gchar     *text = g_strdup_printf ("%s · %s", description, size);
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_style_context_add_class (gtk_widget_get_style_context (label),
                               "dim-label");
  g_free (text);
  g_free (size);
  g_free (description);
  return label;
}

static GtkWidget *
thumb_create (const McEntry *entry, const gchar *content_type, gint width,
              gint height, GError **error, gpointer user_data)
{
  const Thumbnailer *thumbnailer = find_for (content_type);
  GtkWidget         *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gchar             *ready, *keep, *dir, **argv, *output;
  GSubprocess       *process;
  Job               *job;

  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  height -= 24;                         /* room for the caption */
  gtk_box_pack_end (GTK_BOX (box), caption (entry, content_type), FALSE,
                    FALSE, 0);

  /* Already drawn, by the desktop or by an earlier visit. */
  ready = thumbnail_desktop_cached (entry->uri, entry->mtime);
  keep = thumbnail_own_path (entry->uri, entry->mtime, entry->size);
  if (ready == NULL && g_file_test (keep, G_FILE_TEST_EXISTS))
    ready = g_strdup (keep);
  if (ready != NULL)
    {
      show_picture (box, NULL, ready, width, height);
      g_free (ready);
      g_free (keep);
      return box;
    }

  dir = g_path_get_dirname (keep);
  g_mkdir_with_parents (dir, 0700);
  output = g_strconcat (keep, ".part.png", NULL);
  argv = thumbnailer_argv (thumbnailer, entry->uri, output, PICTURE_SIZE);
  process = argv != NULL ? g_subprocess_newv ((const gchar *const *) argv,
                                              G_SUBPROCESS_FLAGS_STDOUT_SILENCE
                                              | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                              error)
                         : NULL;
  g_strfreev (argv);
  g_free (dir);
  if (process == NULL)
    {
      if (error != NULL && *error == NULL)
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                     _("The thumbnailer cannot be started"));
      g_free (output);
      g_free (keep);
      gtk_widget_destroy (g_object_ref_sink (box));
      g_object_unref (box);
      return NULL;
    }

  job = g_new0 (Job, 1);
  job->box = box;
  job->spinner = gtk_spinner_new ();
  job->cancellable = g_cancellable_new ();
  job->process = process;
  job->output = output;
  job->keep = keep;
  job->width = width;
  job->height = height;
  gtk_widget_set_size_request (job->spinner, 32, 32);
  gtk_spinner_start (GTK_SPINNER (job->spinner));
  gtk_box_pack_start (GTK_BOX (box), job->spinner, FALSE, FALSE, 0);
  g_signal_connect (box, "destroy", G_CALLBACK (on_box_destroyed), job);
  job->timeout = g_timeout_add_seconds (TIMEOUT_SECONDS, on_timeout, job);
  g_subprocess_wait_check_async (process, job->cancellable, on_drawn, job);
  return box;
}

static const McPreviewer thumb_previewer = {
  .id = "thumbnail-preview.thumbnailers",
  .applies = thumb_applies,
  .create = thumb_create,
};

MC_PLUGIN_DEFINE ("thumbnail-preview",
                  N_ ("Videos, covers, fonts, e-books: the system's thumbnailers "
                  "in the preview"),
                  "1.0")
{
  plugin_translate = host_api->translate;
  host_api->register_previewer (&thumb_previewer);
  return TRUE;
}
