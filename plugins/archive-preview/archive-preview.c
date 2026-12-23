/* archive-preview - what an archive holds, in the preview: how many files
 * and folders, their size unpacked, and the first of them by name. The
 * headers are read in a worker thread, so a large tar.gz does not hold
 * the window; moving on cancels it. Local files only. */
#include <mc-plugin.h>

#include "archive-list.h"

#include "../plugin-i18n.h"

#define MAX_ITEMS 200
#define MAX_ENTRIES 100000

static const gchar *const archive_types[] = {
  "application/zip",
  "application/x-tar",
  "application/x-compressed-tar",
  "application/x-bzip-compressed-tar",
  "application/x-bzip2-compressed-tar",
  "application/x-xz-compressed-tar",
  "application/x-zstd-compressed-tar",
  "application/x-lzma-compressed-tar",
  "application/x-7z-compressed",
  "application/vnd.rar",
  "application/x-rar",
  "application/x-cpio",
  "application/x-iso9660-image",
  "application/java-archive",
  "application/vnd.debian.binary-package",
  "application/x-xar",
  "application/vnd.ms-cab-compressed",
  NULL,
};

static gboolean
archive_applies (const McEntry *entry, const gchar *content_type,
                 gpointer user_data)
{
  guint i;

  if (!g_str_has_prefix (entry->uri, "file://") || entry->is_dir)
    return FALSE;
  /* Exactly these: an office document or an e-book is a zip too, but
   * not something to show as a list of its parts. */
  for (i = 0; archive_types[i] != NULL; i++)
    if (g_content_type_equals (content_type, archive_types[i]))
      return TRUE;
  return FALSE;
}

/* ---- in the worker thread ---------------------------------------------- */

static void
list_in_thread (GTask *task, gpointer source, gpointer path,
                GCancellable *cancellable)
{
  GError         *error = NULL;
  ArchiveListing *listing = archive_list (path, MAX_ITEMS, MAX_ENTRIES,
                                          cancellable, &error);

  if (listing != NULL)
    g_task_return_pointer (task, listing,
                           (GDestroyNotify) archive_listing_free);
  else
    g_task_return_error (task, error);
}

/* ---- what the preview shows -------------------------------------------- */

typedef struct {
  GtkWidget    *box;
  GtkWidget    *spinner;
  GCancellable *cancellable;
} Job;

static void
on_box_destroyed (GtkWidget *box, gpointer user_data)
{
  Job *job = user_data;

  job->box = NULL;
  g_cancellable_cancel (job->cancellable);
}

static gchar *
summary_text (const ArchiveListing *l)
{
  gchar   *size = g_format_size (l->size);
  GString *text = g_string_new (NULL);

  g_string_append_printf (text, l->files == 1 ? _("%u file") : _("%u files"),
                          l->files);
  if (l->dirs > 0)
    g_string_append_printf (text, l->dirs == 1 ? _(", %u folder")
                                               : _(", %u folders"),
                            l->dirs);
  g_string_append_printf (text, _(" · %s unpacked"), size);
  if (l->incomplete)
    g_string_append (text, _(" · or more: not read to the end"));
  g_free (size);
  return g_string_free (text, FALSE);
}

static gchar *
items_text (const ArchiveListing *l)
{
  GString *text = g_string_new (NULL);
  guint    i;

  for (i = 0; i < l->items->len; i++)
    {
      const ArchiveItem *item = g_ptr_array_index (l->items, i);
      gchar             *size = item->is_dir ? g_strdup ("")
                                             : g_format_size (item->size);

      g_string_append_printf (text, "%10s  %s%s\n", size, item->name,
                              item->is_dir && !g_str_has_suffix (item->name,
                                                                 "/")
                                  ? "/"
                                  : "");
      g_free (size);
    }
  if (l->files + l->dirs > l->items->len)
    g_string_append_printf (text, _("%10s  … %u more\n"), "",
                            l->files + l->dirs - l->items->len);
  if (text->len > 0)
    g_string_truncate (text, text->len - 1);
  return g_string_free (text, FALSE);
}

static void
show_listing (GtkWidget *box, const ArchiveListing *l)
{
  gchar     *text = summary_text (l);
  GtkWidget *summary = gtk_label_new (text);
  GtkWidget *items;

  g_free (text);
  gtk_label_set_xalign (GTK_LABEL (summary), 0.0);
  gtk_widget_set_name (summary, "archive-summary");
  gtk_box_pack_start (GTK_BOX (box), summary, FALSE, FALSE, 0);

  text = items_text (l);
  items = gtk_label_new (text);
  g_free (text);
  gtk_label_set_xalign (GTK_LABEL (items), 0.0);
  gtk_label_set_yalign (GTK_LABEL (items), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (items), PANGO_ELLIPSIZE_END);
  gtk_widget_set_name (items, "archive-items");
  gtk_style_context_add_class (gtk_widget_get_style_context (items),
                               "monospace");
  gtk_box_pack_start (GTK_BOX (box), items, FALSE, FALSE, 0);
  gtk_widget_show_all (box);
}

static void
on_listed (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Job            *job = user_data;
  GError         *error = NULL;
  ArchiveListing *listing = g_task_propagate_pointer (G_TASK (result),
                                                      &error);

  if (job->box != NULL)
    {
      g_signal_handlers_disconnect_by_data (job->box, job);
      gtk_widget_destroy (job->spinner);
      if (listing != NULL)
        show_listing (job->box, listing);
      else
        {
          gchar     *text = g_strdup_printf (_("The archive cannot be read: %s"),
                                             error->message);
          GtkWidget *label = gtk_label_new (text);

          g_free (text);
          gtk_label_set_line_wrap (GTK_LABEL (label), TRUE);
          gtk_style_context_add_class (gtk_widget_get_style_context (label),
                                       "dim-label");
          gtk_box_pack_start (GTK_BOX (job->box), label, FALSE, FALSE, 0);
          gtk_widget_show (label);
        }
    }
  archive_listing_free (listing);
  g_clear_error (&error);
  g_object_unref (job->cancellable);
  g_free (job);
}

static GtkWidget *
archive_create (const McEntry *entry, const gchar *content_type, gint width,
                gint height, GError **error, gpointer user_data)
{
  gchar *path = g_filename_from_uri (entry->uri, NULL, error);
  Job   *job;
  GTask *task;

  if (path == NULL)
    return NULL;
  job = g_new0 (Job, 1);
  job->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  g_object_set (job->box, "margin", 12, NULL);
  job->spinner = gtk_spinner_new ();
  gtk_spinner_start (GTK_SPINNER (job->spinner));
  gtk_box_pack_start (GTK_BOX (job->box), job->spinner, FALSE, FALSE, 0);
  job->cancellable = g_cancellable_new ();
  g_signal_connect (job->box, "destroy", G_CALLBACK (on_box_destroyed), job);

  task = g_task_new (NULL, job->cancellable, on_listed, job);
  g_task_set_task_data (task, path, g_free);
  g_task_run_in_thread (task, list_in_thread);
  g_object_unref (task);
  return job->box;
}

static const McPreviewer archive_previewer = {
  .id = "archive-preview.archives",
  .applies = archive_applies,
  .create = archive_create,
};

MC_PLUGIN_DEFINE ("archive-preview",
                  N_ ("What zip, tar, 7z and other archives hold, in the preview"),
                  "1.0")
{
  plugin_translate = host_api->translate;
  host_api->register_previewer (&archive_previewer);
  return TRUE;
}
