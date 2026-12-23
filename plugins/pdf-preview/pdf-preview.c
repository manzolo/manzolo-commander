/* pdf-preview - a PDF in the preview pane (F9), a page at a time, drawn by
 * Poppler. Local files only. */
#include <mc-plugin.h>
#include <poppler.h>

#include "../plugin-i18n.h"

#define PAGE_MARGIN 4
/* A whole page is shown when it is at least this large (1 is the size on
 * paper, at 72 dots an inch): with the whole screen it is. */
#define READABLE 1.0

typedef struct {
  PopplerDocument *document;
  gint             page, n_pages;
  gdouble          zoom;
  gint             width, height;       /* the room the page is drawn for */
  guint            redraw;
  gint64           turned;              /* when the wheel last turned a page */
  GtkWidget       *scroller, *image, *label, *before, *after;
} Book;

static gboolean
pdf_applies (const McEntry *entry, const gchar *content_type,
             gpointer user_data)
{
  return g_content_type_is_a (content_type, "application/pdf") &&
         g_str_has_prefix (entry->uri, "file://");
}

/* On white paper, as wide as the pane: read by scrolling down, where a whole
 * page made to fit a small pane was too small to read. */
static void
draw_page (Book *b)
{
  PopplerPage     *page = poppler_document_get_page (b->document, b->page);
  cairo_surface_t *surface;
  cairo_t         *cr;
  GdkPixbuf       *pixbuf;
  gdouble          width, height, scale, whole;
  gchar           *text;

  if (page == NULL)
    return;
  poppler_page_get_size (page, &width, &height);
  scale = MIN (MAX (b->width - 24, 64) / width, 3.0);
  whole = (b->height - 2 * PAGE_MARGIN - 2) / height;
  if (whole >= READABLE)
    scale = MIN (scale, whole);
  scale *= b->zoom;
  scale = MIN (scale, 6000 / MAX (width, height));
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24,
                                        MAX (1, (gint) (width * scale)),
                                        MAX (1, (gint) (height * scale)));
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
  gtk_image_set_from_pixbuf (GTK_IMAGE (b->image), pixbuf);
  g_object_unref (pixbuf);

  text = b->n_pages == 1 ? g_strdup (_("1 page"))
                         : g_strdup_printf (_("Page %d of %d"), b->page + 1,
                                            b->n_pages);
  gtk_label_set_text (GTK_LABEL (b->label), text);
  g_free (text);
  gtk_widget_set_sensitive (b->before, b->page > 0);
  gtk_widget_set_sensitive (b->after, b->page < b->n_pages - 1);
}

static GtkAdjustment *
down_of (Book *b)
{
  return gtk_scrolled_window_get_vadjustment (
      GTK_SCROLLED_WINDOW (b->scroller));
}

/* Another page, from its top, or from its bottom when going back by
 * scrolling. FALSE at the ends. */
static gboolean
turn_to (Book *b, gint page, gboolean bottom)
{
  if (page < 0 || page >= b->n_pages || page == b->page)
    return FALSE;
  b->page = page;
  draw_page (b);
  gtk_adjustment_set_value (down_of (b),
                            bottom ? gtk_adjustment_get_upper (down_of (b)) : 0);
  return TRUE;
}

static void
on_before (GtkButton *button, gpointer user_data)
{
  Book *b = user_data;

  turn_to (b, b->page - 1, FALSE);
}

static void
on_after (GtkButton *button, gpointer user_data)
{
  Book *b = user_data;

  turn_to (b, b->page + 1, FALSE);
}

static gboolean
at_end (Book *b, gboolean forward)
{
  GtkAdjustment *a = down_of (b);
  gdouble        value = gtk_adjustment_get_value (a);

  return forward ? value + gtk_adjustment_get_page_size (a)
                       >= gtk_adjustment_get_upper (a) - 1
                 : value <= gtk_adjustment_get_lower (a) + 1;
}

/* Down or up the page; from its end, the next one. */
static void
scroll_or_turn (Book *b, gdouble by)
{
  if (at_end (b, by > 0))
    turn_to (b, b->page + (by > 0 ? 1 : -1), by < 0);
  else
    gtk_adjustment_set_value (down_of (b),
                              gtk_adjustment_get_value (down_of (b)) + by);
}

static gboolean
on_scroll (GtkWidget *widget, GdkEventScroll *event, gpointer user_data)
{
  Book   *b = user_data;
  gdouble by = event->direction == GDK_SCROLL_DOWN   ? 1
               : event->direction == GDK_SCROLL_UP     ? -1
               : event->direction == GDK_SCROLL_SMOOTH ? event->delta_y
                                                       : 0;

  if (by == 0 || !at_end (b, by > 0))
    return FALSE;
  /* One page for a turn of the wheel, however many events it makes. */
  if (g_get_monotonic_time () - b->turned > 300 * 1000
      && turn_to (b, b->page + (by > 0 ? 1 : -1), by < 0))
    b->turned = g_get_monotonic_time ();
  return TRUE;
}

static gboolean
on_key_press (GtkWidget *box, GdkEventKey *event, gpointer user_data)
{
  Book   *b = user_data;
  gdouble page = gtk_adjustment_get_page_size (down_of (b)) * 0.9;

  switch (event->keyval)
    {
    case GDK_KEY_Right:
    case GDK_KEY_Page_Down:
      turn_to (b, b->page + 1, FALSE);
      return TRUE;
    case GDK_KEY_Left:
    case GDK_KEY_Page_Up:
      turn_to (b, b->page - 1, FALSE);
      return TRUE;
    case GDK_KEY_Home:
      turn_to (b, 0, FALSE);
      return TRUE;
    case GDK_KEY_End:
      turn_to (b, b->n_pages - 1, FALSE);
      return TRUE;
    case GDK_KEY_space:
      scroll_or_turn (b, page);
      return TRUE;
    case GDK_KEY_Down:
      scroll_or_turn (b, 60);
      return TRUE;
    case GDK_KEY_Up:
      scroll_or_turn (b, -60);
      return TRUE;
    case GDK_KEY_plus:
    case GDK_KEY_equal:
    case GDK_KEY_KP_Add:
      b->zoom = MIN (b->zoom * 1.25, 8);
      break;
    case GDK_KEY_minus:
    case GDK_KEY_KP_Subtract:
      b->zoom = MAX (b->zoom / 1.25, 0.25);
      break;
    case GDK_KEY_0:
    case GDK_KEY_KP_0:
      b->zoom = 1;
      break;
    default:
      return FALSE;
    }
  draw_page (b);
  return TRUE;
}

static gboolean
on_redraw (gpointer user_data)
{
  Book *b = user_data;

  b->redraw = 0;
  draw_page (b);
  return G_SOURCE_REMOVE;
}

static void
on_room_changed (GtkWidget *widget, GdkRectangle *room, gpointer user_data)
{
  Book *b = user_data;

  if (room->width == b->width && room->height == b->height)
    return;
  b->width = room->width;
  b->height = room->height;
  if (b->redraw != 0)
    g_source_remove (b->redraw);
  b->redraw = g_timeout_add (120, on_redraw, b);
}

static void
book_free (gpointer data)
{
  Book *b = data;

  if (b->redraw != 0)
    g_source_remove (b->redraw);
  g_object_unref (b->document);
  g_free (b);
}

static GtkWidget *
page_button (const gchar *icon, const gchar *tip, GCallback clicked, Book *b)
{
  GtkWidget *button = gtk_button_new_from_icon_name (icon, GTK_ICON_SIZE_MENU);

  gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
  gtk_widget_set_can_focus (button, FALSE);
  gtk_widget_set_tooltip_text (button, tip);
  gtk_widget_set_no_show_all (button, b->n_pages == 1);
  g_signal_connect (button, "clicked", clicked, b);
  return button;
}

static GtkWidget *
pdf_create (const McEntry *entry, const gchar *content_type, gint width,
            gint height, GError **error, gpointer user_data)
{
  PopplerDocument *document;
  Book            *b;
  GtkWidget       *box, *line;

  document = poppler_document_new_from_file (entry->uri, NULL, error);
  if (document == NULL)
    return NULL;
  if (poppler_document_get_n_pages (document) == 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                   _("The document has no pages"));
      g_object_unref (document);
      return NULL;
    }

  b = g_new0 (Book, 1);
  b->document = document;
  b->n_pages = poppler_document_get_n_pages (document);
  b->zoom = 1;
  b->width = width;
  b->height = height;

  b->image = gtk_image_new ();
  gtk_widget_set_valign (b->image, GTK_ALIGN_START);
  g_object_set (b->image, "margin", PAGE_MARGIN, NULL);
  b->scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_container_add (GTK_CONTAINER (b->scroller), b->image);
  gtk_widget_set_can_focus (b->scroller, FALSE);

  b->label = gtk_label_new (NULL);
  b->before = page_button ("go-previous-symbolic", _("The page before"),
                           G_CALLBACK (on_before), b);
  b->after = page_button ("go-next-symbolic", _("The next page"),
                          G_CALLBACK (on_after), b);
  line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign (line, GTK_ALIGN_CENTER);
  gtk_box_pack_start (GTK_BOX (line), b->before, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (line), b->label, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (line), b->after, FALSE, FALSE, 0);

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_name (box, "pdf-book");
  gtk_box_pack_start (GTK_BOX (box), b->scroller, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), line, FALSE, FALSE, 0);
  g_object_set_data_full (G_OBJECT (box), "pdf-book", b, book_free);
  draw_page (b);

  g_signal_connect (b->scroller, "size-allocate",
                    G_CALLBACK (on_room_changed), b);
  g_signal_connect (b->scroller, "scroll-event", G_CALLBACK (on_scroll), b);
  g_signal_connect (box, "key-press-event", G_CALLBACK (on_key_press), b);
  return box;
}

static const McPreviewer pdf_previewer = {
  .id = "pdf-preview.pdf",
  .applies = pdf_applies,
  .create = pdf_create,
};

MC_PLUGIN_DEFINE ("pdf-preview", N_ ("PDF files in the preview, page by page"),
                  "1.1")
{
  plugin_translate = host_api->translate;
  host_api->register_previewer (&pdf_previewer);
  return TRUE;
}
