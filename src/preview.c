/* preview.c - the preview pane. See preview.h. */
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

#include "localcopy.h"
#include "plugin.h"
#include "i18n.h"
#include "preview.h"
#include "vfs.h"

struct _McPreview {
  GtkWidget *box;         /* the pane */
  GtkWidget *scroller;    /* in it: the content never asks for room, or a
                           * picture would keep the window from shrinking */
  GtkWidget *holder;      /* in the scroller: the content's box */
  GtkWidget *content;     /* what shows the file now, or the card */
  McEntry   *shown;       /* the file shown, if it is drawn to measure */
  gint       width;       /* the room it was drawn for */
  gint       height;
  guint      resize_timer;
  McEntry   *current;     /* what is on show, NULL for the hint */
  gdouble    zoom;        /* of a picture; 1 is made to fit */
  McEntry   *copy;        /* on this disk, of a file in an archive */
  McEntry   *copy_of;
  GCancellable *copying;  /* while it is being made */
  McEntry   *pending;     /* to be shown when the timer fires */
  guint      timer;
  gboolean   passive;     /* the preview box must not take keyboard focus */
};

/* ---- the program's own previewers --------------------------------------- */

/* The path of a local file, NULL for anything else: the built-in previewers
 * do not read through the network. */
static gchar *
local_path (const McEntry *entry)
{
  return g_str_has_prefix (entry->uri, "file://")
             ? g_filename_from_uri (entry->uri, NULL, NULL)
             : NULL;
}

static gboolean
image_applies (const McEntry *entry, const gchar *content_type,
               gpointer user_data)
{
  gchar   *path;
  gboolean ok;

  if (!g_str_has_prefix (content_type, "image/") ||
      entry->size > MC_PREVIEW_IMAGE_BYTES)
    return FALSE;
  path = local_path (entry);
  ok = path != NULL;
  g_free (path);
  return ok;
}

static GtkWidget *
image_create (const McEntry *entry, const gchar *content_type, gint width,
              gint height, GError **error, gpointer user_data)
{
  gchar     *path = local_path (entry);
  GdkPixbuf *pixbuf;
  GtkWidget *image;
  gint       w = 0, h = 0;

  /* Larger images are made to fit; smaller ones are not blown up. */
  if (gdk_pixbuf_get_file_info (path, &w, &h) == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                   _("Not an image this program can read"));
      g_free (path);
      return NULL;
    }
  pixbuf = gdk_pixbuf_new_from_file_at_scale (path, MIN (w, width),
                                              MIN (h, height), TRUE, error);
  g_free (path);
  if (pixbuf == NULL)
    return NULL;
  image = gtk_image_new_from_pixbuf (pixbuf);
  g_object_unref (pixbuf);
  return image;
}

/* The same picture, `zoom` times what it is when made to fit. */
static GtkWidget *
image_zoomed (const McEntry *entry, gint width, gint height, gdouble zoom,
              GError **error)
{
  gchar     *path = local_path (entry);
  GdkPixbuf *pixbuf;
  GtkWidget *image;
  gint       w = 0, h = 0;
  gdouble    scale;

  if (path == NULL || gdk_pixbuf_get_file_info (path, &w, &h) == NULL)
    {
      g_free (path);
      return NULL;
    }
  scale = MIN (1.0, MIN ((gdouble) width / w, (gdouble) height / h)) * zoom;
  /* Enough for any screen, little enough for the memory. */
  scale = MIN (scale, MIN (8000.0 / w, 8000.0 / h));
  pixbuf = gdk_pixbuf_new_from_file_at_scale (path, MAX (1, (gint) (w * scale)),
                                              MAX (1, (gint) (h * scale)), TRUE,
                                              error);
  g_free (path);
  if (pixbuf == NULL)
    return NULL;
  image = gtk_image_new_from_pixbuf (pixbuf);
  g_object_unref (pixbuf);
  return image;
}

gboolean
mc_preview_looks_like_text (const guchar *data, gsize length)
{
  gsize i, odd = 0;

  for (i = 0; i < length; i++)
    {
      guchar c = data[i];

      if (c == 0)
        return FALSE;
      if ((c < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\f' &&
           c != '\v' && c != 0x1b) ||
          c == 0x7f)
        odd++;
    }
  /* One in a hundred at most. */
  return odd * 100 <= length;
}

/* A file whose name says nothing (.profile, .bashrc, fstab, LICENSE): its
 * first bytes do. */
static gboolean
sniffed_as_text (const gchar *path)
{
  guchar   data[MC_PREVIEW_SNIFF_BYTES];
  gsize    n = 0;
  gboolean text = FALSE;
  FILE    *f = g_fopen (path, "rb");

  if (f == NULL)
    return FALSE;
  n = fread (data, 1, sizeof data, f);
  fclose (f);
  if (n > 0)
    text = mc_preview_looks_like_text (data, n);
  return text;
}

static gboolean
text_applies (const McEntry *entry, const gchar *content_type,
              gpointer user_data)
{
  gchar   *path;
  gboolean ok;

  path = local_path (entry);
  if (path == NULL || entry->is_dir)
    ok = FALSE;
  else if (g_content_type_is_a (content_type, "text/plain"))
    ok = TRUE;
  else
    ok = g_content_type_is_unknown (content_type) && sniffed_as_text (path);
  g_free (path);
  return ok;
}

static GtkWidget *
text_create (const McEntry *entry, const gchar *content_type, gint width,
             gint height, GError **error, gpointer user_data)
{
  GFile        *file = g_file_new_for_uri (entry->uri);
  GInputStream *in = G_INPUT_STREAM (g_file_read (file, NULL, error));
  gchar        *data, *text;
  gsize         n = 0;
  GtkWidget    *view, *scroller;

  g_object_unref (file);
  if (in == NULL)
    return NULL;
  data = g_malloc (MC_PREVIEW_TEXT_BYTES + 1);
  if (!g_input_stream_read_all (in, data, MC_PREVIEW_TEXT_BYTES, &n, NULL,
                                error))
    {
      g_object_unref (in);
      g_free (data);
      return NULL;
    }
  g_object_unref (in);
  if (memchr (data, '\0', n) != NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                   _("Binary content"));
      g_free (data);
      return NULL;
    }
  /* Cut at the last whole line when the file goes on. */
  if (n == MC_PREVIEW_TEXT_BYTES)
    {
      gchar *last = g_strrstr_len (data, n, "\n");

      if (last != NULL)
        n = last - data + 1;
    }
  text = g_utf8_make_valid (data, n);
  g_free (data);

  view = gtk_text_view_new ();
  gtk_text_view_set_editable (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_monospace (GTK_TEXT_VIEW (view), TRUE);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (view), 6);
  gtk_text_buffer_set_text (gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)),
                            text, -1);
  g_free (text);
  scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_container_add (GTK_CONTAINER (scroller), view);
  return scroller;
}

static const McPreviewer image_previewer = {
  .id = "builtin.image",
  .applies = image_applies,
  .create = image_create,
};

static const McPreviewer text_previewer = {
  .id = "builtin.text",
  .applies = text_applies,
  .create = text_create,
};

void
mc_preview_register_builtin (void)
{
  mc_plugins_register_previewer (&image_previewer);
  mc_plugins_register_previewer (&text_previewer);
}

const McPreviewer *
mc_preview_choose (const McEntry *entry)
{
  const GPtrArray   *all = mc_plugins_get_previewers ();
  const McPreviewer *chosen = NULL;
  gchar             *type;
  guint              i;

  if (entry == NULL || entry->is_dir)
    return NULL;
  type = mc_entry_get_mime_type (entry);
  for (i = 0; chosen == NULL && i < all->len; i++)
    {
      const McPreviewer *p = g_ptr_array_index (all, i);

      if (p->applies (entry, type, p->user_data))
        chosen = p;
    }
  g_free (type);
  return chosen;
}

/* ---- the pane ----------------------------------------------------------- */

static gchar *
format_date (gint64 mtime)
{
  GDateTime *date = mtime > 0 ? g_date_time_new_from_unix_local (mtime) : NULL;
  gchar     *text = date != NULL ? g_date_time_format (date, "%Y-%m-%d %H:%M")
                                 : g_strdup ("");

  if (date != NULL)
    g_date_time_unref (date);
  return text;
}

/* The card: the icon of the kind of file, its name and details, and why
 * there is no preview, when there was a reason. */
static GtkWidget *
make_card (const McEntry *entry, const gchar *problem)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *image, *label;
  GIcon     *icon = mc_entry_get_icon (entry);
  gchar     *type = mc_entry_get_content_type (entry);
  gchar     *description = g_content_type_get_description (type);
  gchar     *size = entry->is_dir ? g_strdup ("") : g_format_size (entry->size);
  gchar     *date = format_date (entry->mtime);
  gchar     *markup;

  image = gtk_image_new_from_gicon (icon, GTK_ICON_SIZE_DIALOG);
  gtk_image_set_pixel_size (GTK_IMAGE (image), 96);
  markup = g_markup_printf_escaped (
      "<b>%s</b>\n%s\n%s%s%s%s%s",
      entry->name, description, size, *size != '\0' ? "\n" : "", date,
      problem != NULL ? "\n\n" : "", problem != NULL ? problem : "");
  label = gtk_label_new (NULL);
  gtk_label_set_markup (GTK_LABEL (label), markup);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_label_set_line_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_selectable (GTK_LABEL (label), TRUE);

  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_box_pack_start (GTK_BOX (box), image, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), label, FALSE, FALSE, 0);
  g_object_unref (icon);
  g_free (type);
  g_free (description);
  g_free (size);
  g_free (date);
  g_free (markup);
  return box;
}

static void
disable_focus (GtkWidget *widget, gpointer user_data)
{
  gtk_widget_set_can_focus (widget, FALSE);
  if (GTK_IS_CONTAINER (widget))
    gtk_container_forall (GTK_CONTAINER (widget), disable_focus, NULL);
}

void
mc_preview_set_passive (McPreview *p)
{
  p->passive = TRUE;
  disable_focus (p->box, NULL);
}

/* A double click is seen wherever nothing else wants it. */
static void
hear_buttons (GtkWidget *widget, gpointer user_data)
{
  if (!gtk_widget_get_realized (widget))
    gtk_widget_add_events (widget, GDK_BUTTON_PRESS_MASK);
  if (GTK_IS_CONTAINER (widget))
    gtk_container_forall (GTK_CONTAINER (widget), hear_buttons, NULL);
}

static gboolean
on_button_press (GtkWidget *widget, GdkEventButton *event, gpointer user_data)
{
  GtkWidget *window = gtk_widget_get_toplevel (widget);

  if (event->type != GDK_2BUTTON_PRESS || event->button != GDK_BUTTON_PRIMARY
      || !G_IS_ACTION_GROUP (window))
    return FALSE;
  g_action_group_activate_action (G_ACTION_GROUP (window), "full-preview",
                                  NULL);
  return TRUE;
}

static void
set_content (McPreview *p, GtkWidget *content)
{
  if (p->content != NULL)
    gtk_widget_destroy (p->content);
  p->content = content;
  if (content != NULL)
    {
      if (p->passive)
        disable_focus (content, NULL);
      hear_buttons (content, NULL);
      gtk_box_pack_start (GTK_BOX (p->holder), content, TRUE, TRUE, 0);
      gtk_widget_show_all (content);
    }
}

static gboolean
same_file (const McEntry *a, const McEntry *b)
{
  return a != NULL && b != NULL && g_strcmp0 (a->uri, b->uri) == 0
         && a->size == b->size && a->mtime == b->mtime;
}

static void show_entry (McPreview *p, const McEntry *entry);

/* ---- files in an archive: a copy on this disk is shown */

static void
drop_copy (McPreview *p)
{
  if (p->copying != NULL)
    g_cancellable_cancel (p->copying);
  g_clear_object (&p->copying);
  g_clear_pointer (&p->copy, mc_local_copy_drop);
  g_clear_pointer (&p->copy_of, mc_entry_free);
}

/* What the previewers are given. */
static const McEntry *
readable (McPreview *p, const McEntry *entry)
{
  return p->copy != NULL && same_file (p->copy_of, entry) ? p->copy : entry;
}

static void
copy_in_thread (GTask *task, gpointer source, gpointer data,
                GCancellable *cancellable)
{
  GError  *error = NULL;
  McEntry *copy = mc_local_copy_make (data, cancellable, &error);

  if (copy != NULL)
    g_task_return_pointer (task, copy, (GDestroyNotify) mc_local_copy_drop);
  else
    g_task_return_error (task, error);
}

static void
on_copied (GObject *source, GAsyncResult *result, gpointer user_data)
{
  McPreview *p = user_data;     /* gone if this was cancelled */
  GTask     *task = G_TASK (result);
  gboolean   cancelled = g_cancellable_is_cancelled (
      g_task_get_cancellable (task));
  McEntry   *copy = g_task_propagate_pointer (task, NULL);

  if (cancelled)
    {
      mc_local_copy_drop (copy);
      return;
    }
  g_clear_object (&p->copying);
  if (copy == NULL)             /* the card stays */
    return;
  p->copy = copy;
  p->copy_of = mc_entry_copy (g_task_get_task_data (task));
  if (p->current != NULL && same_file (p->copy_of, p->current))
    {
      McEntry *entry = mc_entry_copy (p->current);

      show_entry (p, entry);
      mc_entry_free (entry);
    }
}

/* The card is shown meanwhile. */
static void
copy_later (McPreview *p, const McEntry *entry)
{
  GTask *task;

  p->copying = g_cancellable_new ();
  task = g_task_new (NULL, p->copying, on_copied, p);
  g_task_set_check_cancellable (task, FALSE);
  g_task_set_task_data (task, mc_entry_copy (entry),
                        (GDestroyNotify) mc_entry_free);
  g_task_run_in_thread (task, copy_in_thread);
  g_object_unref (task);
}

/* Pictures: made to fit, so made again when the room changes. The rest
 * adapts by itself: a song must not start over, nor a book from page one. */
static gboolean
drawn_to_measure (const McPreviewer *previewer)
{
  return previewer != NULL
         && (g_str_equal (previewer->id, "builtin.image")
             || g_str_equal (previewer->id, "thumbnail-preview.thumbnailers"));
}

static gboolean
on_resize_timer (gpointer user_data)
{
  McPreview *p = user_data;
  McEntry   *entry = p->shown;

  p->resize_timer = 0;
  p->shown = NULL;
  if (entry != NULL && p->pending == NULL)
    show_entry (p, entry);
  else
    /* What is about to be shown is drawn anew, also if it is the same. */
    g_clear_pointer (&p->current, mc_entry_free);
  mc_entry_free (entry);
  return G_SOURCE_REMOVE;
}

static void
on_room_changed (GtkWidget *widget, GdkRectangle *room, gpointer user_data)
{
  McPreview *p = user_data;

  if (p->shown == NULL
      || (room->width == p->width && room->height == p->height))
    return;
  /* When the dragging stops. */
  if (p->resize_timer != 0)
    g_source_remove (p->resize_timer);
  p->resize_timer = g_timeout_add (200, on_resize_timer, p);
}

static void
show_entry (McPreview *p, const McEntry *entry)
{
  const McPreviewer *previewer;
  GtkWidget         *shown = NULL;
  GError            *error = NULL;
  gint               width, height;

  if (p->timer != 0)
    {
      g_source_remove (p->timer);
      p->timer = 0;
      g_clear_pointer (&p->pending, mc_entry_free);
    }
  if (p->resize_timer != 0)
    {
      g_source_remove (p->resize_timer);
      p->resize_timer = 0;
    }
  g_clear_pointer (&p->shown, mc_entry_free);
  if (!same_file (p->current, entry))
    p->zoom = 1;
  /* The copy first: `entry` can be the one held here. */
  {
    McEntry *copy = entry != NULL ? mc_entry_copy (entry) : NULL;

    g_clear_pointer (&p->current, mc_entry_free);
    p->current = copy;
  }
  if (entry == NULL)
    {
      /* On "..": what the pane is for, quietly. */
      GtkWidget *hint = gtk_label_new (_("Move the cursor onto a file to "
                                       "preview it"));

      gtk_style_context_add_class (gtk_widget_get_style_context (hint),
                                   "dim-label");
      gtk_label_set_line_wrap (GTK_LABEL (hint), TRUE);
      gtk_label_set_justify (GTK_LABEL (hint), GTK_JUSTIFY_CENTER);
      gtk_widget_set_valign (hint, GTK_ALIGN_CENTER);
      gtk_widget_set_vexpand (hint, TRUE);
      g_object_set (hint, "margin", 24, NULL);
      set_content (p, hint);
      return;
    }

  p->width = gtk_widget_get_allocated_width (p->scroller);
  p->height = gtk_widget_get_allocated_height (p->scroller);
  width = MAX (p->width - 2, 64);
  height = MAX (p->height - 2, 64);
  if (!same_file (p->copy_of, entry))
    {
      drop_copy (p);
      if (mc_local_copy_needed (entry) && entry->size <= MC_PREVIEW_COPY_BYTES)
        copy_later (p, entry);
    }
  previewer = mc_preview_choose (readable (p, entry));
  if (drawn_to_measure (previewer))
    p->shown = mc_entry_copy (entry);
  if (previewer == &image_previewer && p->zoom != 1)
    shown = image_zoomed (readable (p, entry), width, height, p->zoom, &error);
  else if (previewer != NULL)
    {
      gchar *type = mc_entry_get_mime_type (entry);

      shown = previewer->create (readable (p, entry), type, width, height, &error,
                                 previewer->user_data);
      g_free (type);
    }
  if (shown == NULL)
    shown = make_card (entry, error != NULL ? error->message : NULL);
  g_clear_error (&error);
  set_content (p, shown);
}

/* What is already on show stays: made again whenever a panel takes the focus,
 * a video would start over and a book go back to its first page. */
void
mc_preview_show_now (McPreview *p, const McEntry *entry)
{
  if (p->content == NULL || p->current == NULL
      || !same_file (p->current, entry))
    {
      show_entry (p, entry);
      return;
    }
  if (p->timer != 0)
    g_source_remove (p->timer);
  p->timer = 0;
  g_clear_pointer (&p->pending, mc_entry_free);
}

static gboolean
on_timer (gpointer user_data)
{
  McPreview *p = user_data;
  McEntry   *entry = p->pending;

  p->timer = 0;
  p->pending = NULL;
  mc_preview_show_now (p, entry);
  mc_entry_free (entry);
  return G_SOURCE_REMOVE;
}

void
mc_preview_show (McPreview *p, const McEntry *entry)
{
  mc_entry_free (p->pending);
  p->pending = entry != NULL ? mc_entry_copy (entry) : NULL;
  if (p->timer != 0)
    g_source_remove (p->timer);
  p->timer = g_timeout_add (150, on_timer, p);
}

static GtkWidget *
find_scroller (GtkWidget *widget)
{
  GtkWidget *found = NULL;
  GList     *children, *l;

  if (GTK_IS_SCROLLED_WINDOW (widget))
    return widget;
  if (!GTK_IS_CONTAINER (widget))
    return NULL;
  children = gtk_container_get_children (GTK_CONTAINER (widget));
  for (l = children; l != NULL && found == NULL; l = l->next)
    found = find_scroller (l->data);
  g_list_free (children);
  return found;
}

static gboolean
zoom_picture (McPreview *p, guint keyval)
{
  gdouble  zoom = p->zoom;
  McEntry *entry;

  if (p->shown == NULL || mc_preview_choose (readable (p, p->shown)) != &image_previewer)
    return FALSE;
  if (keyval == GDK_KEY_plus || keyval == GDK_KEY_equal
      || keyval == GDK_KEY_KP_Add)
    zoom = MIN (zoom * 1.25, 16);
  else if (keyval == GDK_KEY_minus || keyval == GDK_KEY_KP_Subtract)
    zoom = MAX (zoom / 1.25, 1.0 / 8);
  else if (keyval == GDK_KEY_0 || keyval == GDK_KEY_KP_0)
    zoom = 1;
  else
    return FALSE;
  if (ABS (zoom - 1) < 0.01)
    zoom = 1;
  p->zoom = zoom;
  entry = mc_entry_copy (p->shown);
  show_entry (p, entry);
  mc_entry_free (entry);
  return TRUE;
}

gboolean
mc_preview_key (McPreview *p, GdkEventKey *event)
{
  GtkWidget     *scroller;
  GtkAdjustment *across, *down;
  gboolean       done = FALSE;

  if (p->content == NULL)
    return FALSE;
  g_signal_emit_by_name (p->content, "key-press-event", event, &done);
  if (done || zoom_picture (p, event->keyval))
    return TRUE;

  scroller = find_scroller (p->content);
  if (scroller == NULL)
    scroller = p->scroller;
  across = gtk_scrolled_window_get_hadjustment (GTK_SCROLLED_WINDOW (scroller));
  down = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroller));
  switch (event->keyval)
    {
    case GDK_KEY_Down:
      gtk_adjustment_set_value (down, gtk_adjustment_get_value (down) + 60);
      return TRUE;
    case GDK_KEY_Up:
      gtk_adjustment_set_value (down, gtk_adjustment_get_value (down) - 60);
      return TRUE;
    case GDK_KEY_Right:
      gtk_adjustment_set_value (across, gtk_adjustment_get_value (across) + 60);
      return TRUE;
    case GDK_KEY_Left:
      gtk_adjustment_set_value (across, gtk_adjustment_get_value (across) - 60);
      return TRUE;
    case GDK_KEY_space:
    case GDK_KEY_Page_Down:
      gtk_adjustment_set_value (down, gtk_adjustment_get_value (down)
                                + gtk_adjustment_get_page_size (down) * 0.9);
      return TRUE;
    case GDK_KEY_Page_Up:
      gtk_adjustment_set_value (down, gtk_adjustment_get_value (down)
                                - gtk_adjustment_get_page_size (down) * 0.9);
      return TRUE;
    case GDK_KEY_Home:
      gtk_adjustment_set_value (down, 0);
      return TRUE;
    case GDK_KEY_End:
      gtk_adjustment_set_value (down, gtk_adjustment_get_upper (down));
      return TRUE;
    default:
      return FALSE;
    }
}

McPreview *
mc_preview_new (void)
{
  McPreview *p = g_new0 (McPreview, 1);

  p->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (p->box),
                               "mc-preview");
  p->holder = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  p->scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_widget_set_can_focus (p->scroller, FALSE);
  gtk_container_add (GTK_CONTAINER (p->scroller), p->holder);
  gtk_viewport_set_shadow_type (
      GTK_VIEWPORT (gtk_bin_get_child (GTK_BIN (p->scroller))),
      GTK_SHADOW_NONE);
  gtk_box_pack_start (GTK_BOX (p->box), p->scroller, TRUE, TRUE, 0);
  g_signal_connect (p->scroller, "size-allocate",
                    G_CALLBACK (on_room_changed), p);
  g_signal_connect (p->box, "button-press-event",
                    G_CALLBACK (on_button_press), NULL);
  hear_buttons (p->box, NULL);
  p->zoom = 1;
  g_object_ref (p->scroller);
  g_object_ref_sink (p->box);
  return p;
}

void
mc_preview_free (McPreview *p)
{
  if (p == NULL)
    return;
  if (p->timer != 0)
    g_source_remove (p->timer);
  if (p->resize_timer != 0)
    g_source_remove (p->resize_timer);
  drop_copy (p);
  mc_entry_free (p->pending);
  mc_entry_free (p->shown);
  mc_entry_free (p->current);
  g_signal_handlers_disconnect_by_data (p->scroller, p);
  g_object_unref (p->scroller);
  g_object_unref (p->box);
  g_free (p);
}

GtkWidget *
mc_preview_get_widget (McPreview *p)
{
  return p->box;
}
