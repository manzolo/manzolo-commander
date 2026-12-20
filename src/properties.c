/* properties.c - the Properties window. See properties.h. */
#include "properties.h"

static void
row_free (gpointer data)
{
  McPropertyRow *row = data;

  g_free (row->label);
  g_free (row->value);
  g_free (row);
}

static void
add_row (GPtrArray *rows, const gchar *key, const gchar *label,
         gchar *value)
{
  McPropertyRow *row = g_new0 (McPropertyRow, 1);

  row->key = key;
  row->label = g_strdup (label);
  row->value = value;
  g_ptr_array_add (rows, row);
}

/* Seconds since 1970 as local time, to the second. */
static gchar *
format_time (guint64 seconds)
{
  GDateTime *when = g_date_time_new_from_unix_local ((gint64) seconds);
  gchar     *text;

  if (when == NULL)
    return g_strdup ("Not known");
  text = g_date_time_format (when, "%Y-%m-%d %H:%M:%S");
  g_date_time_unref (when);
  return text;
}

static void
add_time (GPtrArray *rows, GFileInfo *info, const gchar *key,
          const gchar *label, const gchar *attribute)
{
  if (g_file_info_has_attribute (info, attribute))
    add_row (rows, key, label,
             format_time (g_file_info_get_attribute_uint64 (info,
                                                            attribute)));
  else
    add_row (rows, key, label, g_strdup ("Not recorded by the file system"));
}

/* "rw-r--r-- (644)": the letters, then the number chmod takes. */
static gchar *
format_mode (guint32 mode)
{
  static const gchar bits[] = "rwxrwxrwx";
  gchar letters[10];
  gint  i;

  for (i = 0; i < 9; i++)
    letters[i] = (mode & (1u << (8 - i))) ? bits[i] : '-';
  letters[9] = '\0';
  return g_strdup_printf ("%s (%03o)", letters, mode & 07777);
}

/* The folder the entry is in, as the path bar shows it. */
static gchar *
location_of (const McEntry *entry)
{
  const McVfs *vfs = mc_vfs_for_uri (entry->uri);
  gchar       *parent = vfs->get_parent (entry->uri);
  gchar       *shown;

  if (parent == NULL)
    return g_strdup ("");
  shown = mc_vfs_for_uri (parent)->display_name (parent);
  g_free (parent);
  return shown;
}

static gchar *
kind_of (const McEntry *entry)
{
  gchar *type, *description, *text;

  if (entry->is_dir && !entry->is_symlink)
    return g_strdup ("Folder");
  type = mc_entry_get_content_type (entry);
  description = g_content_type_get_description (type);
  text = entry->is_symlink
             ? g_strdup_printf ("Link to a %s", entry->is_dir
                                                    ? "folder"
                                                    : "file")
             : g_strdup_printf ("%s (%s)", description, type);
  g_free (description);
  g_free (type);
  return text;
}

GPtrArray *
mc_properties_rows (const McEntry *entry, GFileInfo *info)
{
  GPtrArray *rows = g_ptr_array_new_with_free_func (row_free);
  gchar     *name = g_filename_display_name (entry->name);

  add_row (rows, "name", "Name", name);
  add_row (rows, "kind", "Kind", kind_of (entry));
  add_row (rows, "location", "Location", location_of (entry));
  if (entry->is_symlink && info != NULL &&
      g_file_info_get_symlink_target (info) != NULL)
    add_row (rows, "target", "Points to",
             g_strdup (g_file_info_get_symlink_target (info)));

  if (entry->is_dir && !entry->is_symlink)
    add_row (rows, "size", "Size", g_strdup ("Counting…"));
  else
    add_row (rows, "size", "Size",
             g_format_size_full (entry->size, G_FORMAT_SIZE_LONG_FORMAT));

  if (info != NULL)
    {
      add_time (rows, info, "modified", "Modified", "time::modified");
      add_time (rows, info, "accessed", "Accessed", "time::access");
      add_time (rows, info, "created", "Created", "time::created");
      add_time (rows, info, "changed", "Details changed", "time::changed");
    }
  else
    add_row (rows, "modified", "Modified",
             entry->mtime != 0 ? format_time (entry->mtime)
                               : g_strdup ("Not known"));

  if (info != NULL && g_file_info_has_attribute (info, "unix::mode"))
    add_row (rows, "permissions", "Permissions",
             format_mode (g_file_info_get_attribute_uint32 (info,
                                                            "unix::mode")));
  else if (entry->mode != 0)
    add_row (rows, "permissions", "Permissions", format_mode (entry->mode));

  if (info != NULL && g_file_info_has_attribute (info, "owner::user"))
    add_row (rows, "owner", "Owner",
             g_strdup (g_file_info_get_attribute_string (info,
                                                         "owner::user")));
  if (info != NULL && g_file_info_has_attribute (info, "owner::group"))
    add_row (rows, "group", "Group",
             g_strdup (g_file_info_get_attribute_string (info,
                                                         "owner::group")));
  return rows;
}

/* ---- the window --------------------------------------------------------- */

/* Shared by the window and the count, which may end in either order. */
typedef struct {
  GtkWidget    *size;          /* the value label; NULL once the window is
                                * gone */
  GCancellable *cancellable;
  gint          owners;        /* the window and the count */
} Counting;

static void
counting_release (Counting *counting)
{
  if (--counting->owners > 0)
    return;
  g_object_unref (counting->cancellable);
  g_free (counting);
}

static void
on_counted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Counting *counting = user_data;
  McDirSize size;
  GError   *error = NULL;
  gboolean  ok = mc_dir_size_finish (result, &size, &error);

  if (counting->size != NULL)
    {
      if (ok)
        {
          gchar *text = mc_dir_size_describe (&size);

          gtk_label_set_text (GTK_LABEL (counting->size), text);
          g_free (text);
        }
      else
        gtk_label_set_text (GTK_LABEL (counting->size), error->message);
    }
  g_clear_error (&error);
  counting_release (counting);
}

static void
on_destroy (GtkWidget *dialog, gpointer user_data)
{
  Counting *counting = user_data;

  counting->size = NULL;
  g_cancellable_cancel (counting->cancellable);
  counting_release (counting);
}

/* What GIO knows of the entry, or NULL where GIO does not serve it. */
static GFileInfo *
query (const McEntry *entry)
{
  GFile     *file;
  GFileInfo *info;

  if (mc_vfs_for_uri (entry->uri) != mc_vfs_gio ())
    return NULL;
  file = g_file_new_for_uri (entry->uri);
  info = g_file_query_info (file, "standard::*,time::*,unix::*,owner::*",
                            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL,
                            NULL);
  g_object_unref (file);
  return info;
}

GtkWidget *
mc_properties_show (GtkWindow *parent, const McEntry *entry,
                    const McDirSize *size)
{
  GFileInfo *info = query (entry);
  GPtrArray *rows = mc_properties_rows (entry, info);
  gchar     *name = g_filename_display_name (entry->name);
  gchar     *title = g_strdup_printf ("Properties of “%s”", name);
  GtkWidget *dialog, *grid, *icon, *size_label = NULL;
  GIcon     *gicon = mc_entry_get_icon (entry);
  guint      i;

  dialog = gtk_dialog_new_with_buttons (title, parent,
                                        GTK_DIALOG_DESTROY_WITH_PARENT,
                                        "_Close", GTK_RESPONSE_CLOSE, NULL);
  gtk_window_set_position (GTK_WINDOW (dialog), GTK_WIN_POS_CENTER_ON_PARENT);
  g_signal_connect (dialog, "response", G_CALLBACK (gtk_widget_destroy),
                    NULL);

  grid = gtk_grid_new ();
  gtk_grid_set_row_spacing (GTK_GRID (grid), 6);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 16);
  g_object_set (grid, "margin", 18, NULL);

  icon = gtk_image_new_from_gicon (gicon, GTK_ICON_SIZE_DIALOG);
  gtk_widget_set_halign (icon, GTK_ALIGN_START);
  gtk_widget_set_margin_bottom (icon, 6);
  gtk_grid_attach (GTK_GRID (grid), icon, 0, 0, 2, 1);

  for (i = 0; i < rows->len; i++)
    {
      const McPropertyRow *row = g_ptr_array_index (rows, i);
      GtkWidget           *label = gtk_label_new (row->label);
      GtkWidget           *value = gtk_label_new (row->value);
      gchar               *widget_name = g_strdup_printf ("property-%s",
                                                          row->key);

      gtk_style_context_add_class (gtk_widget_get_style_context (label),
                                   "dim-label");
      gtk_widget_set_halign (label, GTK_ALIGN_END);
      gtk_widget_set_valign (label, GTK_ALIGN_START);
      gtk_widget_set_halign (value, GTK_ALIGN_START);
      gtk_label_set_xalign (GTK_LABEL (value), 0);
      gtk_label_set_selectable (GTK_LABEL (value), TRUE);
      gtk_label_set_line_wrap (GTK_LABEL (value), TRUE);
      gtk_label_set_line_wrap_mode (GTK_LABEL (value),
                                    PANGO_WRAP_WORD_CHAR);
      /* Without a least width a label that wraps asks for one word per
       * line, and the window grows thousands of pixels tall. */
      gtk_label_set_width_chars (GTK_LABEL (value), 30);
      gtk_label_set_max_width_chars (GTK_LABEL (value), 48);
      gtk_widget_set_name (value, widget_name);
      gtk_widget_set_can_focus (value, FALSE);
      gtk_grid_attach (GTK_GRID (grid), label, 0, (gint) i + 1, 1, 1);
      gtk_grid_attach (GTK_GRID (grid), value, 1, (gint) i + 1, 1, 1);
      if (g_str_equal (row->key, "size"))
        size_label = value;
      g_free (widget_name);
    }

  gtk_container_add (
      GTK_CONTAINER (gtk_dialog_get_content_area (GTK_DIALOG (dialog))),
      grid);

  if (entry->is_dir && !entry->is_symlink && size_label != NULL)
    {
      if (size != NULL)
        {
          gchar *text = mc_dir_size_describe (size);

          gtk_label_set_text (GTK_LABEL (size_label), text);
          g_free (text);
        }
      else
        {
          Counting *counting = g_new0 (Counting, 1);

          counting->size = size_label;
          counting->cancellable = g_cancellable_new ();
          counting->owners = 2;
          g_signal_connect (dialog, "destroy", G_CALLBACK (on_destroy),
                            counting);
          mc_dir_size_async (entry->uri, counting->cancellable, on_counted,
                             counting);
        }
    }

  gtk_widget_show_all (dialog);
  g_ptr_array_unref (rows);
  g_clear_object (&info);
  g_object_unref (gicon);
  g_free (title);
  g_free (name);
  return dialog;
}
