/* pdf-preview - the first page of a PDF in the preview pane (F9), as wide
 * as the pane, drawn by Poppler. Local files only. */
#include <mc-plugin.h>
#include <poppler.h>

static gboolean
pdf_applies (const McEntry *entry, const gchar *content_type,
             gpointer user_data)
{
  return g_content_type_is_a (content_type, "application/pdf") &&
         g_str_has_prefix (entry->uri, "file://");
}

static GtkWidget *
pdf_create (const McEntry *entry, const gchar *content_type, gint width,
            gint height, GError **error, gpointer user_data)
{
  PopplerDocument *document;
  PopplerPage     *page;
  cairo_surface_t *surface;
  cairo_t         *cr;
  GdkPixbuf       *pixbuf;
  GtkWidget       *box, *image, *label, *scroller;
  gdouble          page_width, page_height, scale;
  gchar           *text;
  gint             n_pages;

  document = poppler_document_new_from_file (entry->uri, NULL, error);
  if (document == NULL)
    return NULL;
  n_pages = poppler_document_get_n_pages (document);
  if (n_pages == 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                   "The document has no pages");
      g_object_unref (document);
      return NULL;
    }

  /* The first page on white paper, as wide as the pane: it is read by
   * scrolling down, where a whole page made to fit was too small to read.
   * A page narrower than tall is not blown up past three times its size. */
  page = poppler_document_get_page (document, 0);
  poppler_page_get_size (page, &page_width, &page_height);
  scale = MIN (MAX (width - 24, 64) / page_width, 3.0);
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24,
                                        MAX (1, (gint) (page_width * scale)),
                                        MAX (1, (gint) (page_height * scale)));
  cr = cairo_create (surface);
  cairo_set_source_rgb (cr, 1, 1, 1);
  cairo_paint (cr);
  cairo_scale (cr, scale, scale);
  poppler_page_render (page, cr);
  cairo_destroy (cr);
  pixbuf = gdk_pixbuf_get_from_surface (
      surface, 0, 0, cairo_image_surface_get_width (surface),
      cairo_image_surface_get_height (surface));
  cairo_surface_destroy (surface);
  g_object_unref (page);
  g_object_unref (document);

  image = gtk_image_new_from_pixbuf (pixbuf);
  g_object_unref (pixbuf);
  text = g_strdup_printf (n_pages == 1 ? "%d page" : "Page 1 of %d",
                          n_pages);
  label = gtk_label_new (text);
  g_free (text);

  gtk_widget_set_valign (image, GTK_ALIGN_START);
  g_object_set (image, "margin", 4, NULL);
  scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add (GTK_CONTAINER (scroller), image);
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_pack_start (GTK_BOX (box), scroller, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), label, FALSE, FALSE, 0);
  return box;
}

static const McPreviewer pdf_previewer = {
  .id = "pdf-preview.pdf",
  .applies = pdf_applies,
  .create = pdf_create,
};

MC_PLUGIN_DEFINE ("pdf-preview", "The first page of PDF files in the preview",
                  "1.0")
{
  host_api->register_previewer (&pdf_previewer);
  return TRUE;
}
