/* properties.c - the Properties window. See properties.h. */
#include "properties.h"

#include "checksums.h"
#include "i18n.h"
#include "permissions.h"
#include "window.h"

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
    return g_strdup (_("Not known"));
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
    add_row (rows, key, label, g_strdup (_("Not recorded by the file system")));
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
    return g_strdup (_("Folder"));
  type = mc_entry_get_content_type (entry);
  description = g_content_type_get_description (type);
  text = entry->is_symlink
             ? g_strdup_printf (_("Link to a %s"), entry->is_dir
                                                    ? _("folder")
                                                    : _("file"))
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

  add_row (rows, "name", _("Name"), name);
  add_row (rows, "kind", _("Kind"), kind_of (entry));
  add_row (rows, "location", _("Location"), location_of (entry));
  if (entry->is_symlink && info != NULL &&
      g_file_info_get_symlink_target (info) != NULL)
    add_row (rows, "target", _("Points to"),
             g_strdup (g_file_info_get_symlink_target (info)));

  if (entry->is_dir && !entry->is_symlink)
    add_row (rows, "size", _("Size"), g_strdup (_("Counting…")));
  else
    add_row (rows, "size", _("Size"),
             g_format_size_full (entry->size, G_FORMAT_SIZE_LONG_FORMAT));

  if (info != NULL)
    {
      add_time (rows, info, "modified", _("Modified"), "time::modified");
      add_time (rows, info, "accessed", _("Accessed"), "time::access");
      add_time (rows, info, "created", _("Created"), "time::created");
      add_time (rows, info, "changed", _("Details changed"), "time::changed");
    }
  else
    add_row (rows, "modified", _("Modified"),
             entry->mtime != 0 ? format_time (entry->mtime)
                               : g_strdup (_("Not known")));

  if (info != NULL && g_file_info_has_attribute (info, "unix::mode"))
    add_row (rows, "permissions", _("Permissions"),
             format_mode (g_file_info_get_attribute_uint32 (info,
                                                            "unix::mode")));
  else if (entry->mode != 0)
    add_row (rows, "permissions", _("Permissions"), format_mode (entry->mode));

  if (info != NULL && g_file_info_has_attribute (info, "owner::user"))
    add_row (rows, "owner", _("Owner"),
             g_strdup (g_file_info_get_attribute_string (info,
                                                         "owner::user")));
  if (info != NULL && g_file_info_has_attribute (info, "owner::group"))
    add_row (rows, "group", _("Group"),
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

/* ---- checksums ---------------------------------------------------------- */

/* The checksums part of the window, shared with the reading, which may end
 * after the window is gone. */
typedef struct {
  GtkWidget    *dialog;        /* NULL once the window is gone */
  GtkWidget    *calculate, *progress, *values_box, *status;
  GtkWidget    *values[MC_N_CHECKSUMS], *copies[MC_N_CHECKSUMS];
  GtkWidget    *compare, *verdict;
  gchar        *uri;
  guint64       total;
  gchar       **sums;          /* once read */
  GCancellable *cancellable;
  gint          permille;      /* written by the reading thread */
  guint         tick;
  gint          owners;
} Sums;

static void
sums_release (Sums *sums)
{
  if (--sums->owners > 0)
    return;
  g_clear_object (&sums->cancellable);
  g_strfreev (sums->sums);
  g_free (sums->uri);
  g_free (sums);
}

/* What the pasted checksum is, said under the box. */
static void
show_verdict (Sums *sums)
{
  const gchar *pasted = gtk_entry_get_text (GTK_ENTRY (sums->compare));
  gchar       *trimmed = g_strstrip (g_strdup (pasted));
  gchar       *text;
  gint         found;

  if (*trimmed == '\0')
    text = g_strdup ("");
  else if (sums->sums == NULL)
    text = g_strdup (_("Calculate the checksums to compare."));
  else if ((found = mc_checksum_match (trimmed, sums->sums)) >= 0)
    text = g_strdup_printf (_("✔ Same file: the %s matches."),
                            mc_checksum_names[found]);
  else
    text = g_strdup (_("✖ Matches none of the four: not the same "
                       "file, or a checksum of another kind."));
  gtk_label_set_text (GTK_LABEL (sums->verdict), text);
  g_free (text);
  g_free (trimmed);
}

static void
on_compare_changed (GtkEditable *editable, gpointer user_data)
{
  show_verdict (user_data);
}

static gboolean
on_sums_tick (gpointer user_data)
{
  Sums *sums = user_data;

  gtk_progress_bar_set_fraction (
      GTK_PROGRESS_BAR (sums->progress),
      g_atomic_int_get (&sums->permille) / 1000.0);
  return G_SOURCE_CONTINUE;
}

static void
on_sums_read (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Sums   *sums = user_data;
  GError *error = NULL;
  gchar **values = mc_checksums_finish (result, &error);
  gint    i;

  if (sums->tick != 0)
    {
      g_source_remove (sums->tick);
      sums->tick = 0;
    }
  if (sums->dialog != NULL)
    {
      gtk_widget_hide (sums->progress);
      if (values != NULL)
        {
          sums->sums = values;
          values = NULL;
          for (i = 0; i < MC_N_CHECKSUMS; i++)
            {
              gtk_label_set_text (GTK_LABEL (sums->values[i]), sums->sums[i]);
              gtk_widget_set_sensitive (sums->copies[i], TRUE);
            }
          gtk_widget_hide (sums->calculate);
          show_verdict (sums);
        }
      else
        {
          gtk_label_set_text (GTK_LABEL (sums->status), error->message);
          gtk_widget_show (sums->status);
          gtk_widget_set_sensitive (sums->calculate, TRUE);
        }
    }
  g_strfreev (values);
  g_clear_error (&error);
  sums_release (sums);
}

static void
on_calculate (GtkButton *button, gpointer user_data)
{
  Sums *sums = user_data;

  gtk_widget_set_sensitive (sums->calculate, FALSE);
  gtk_widget_hide (sums->status);
  g_atomic_int_set (&sums->permille, 0);
  gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (sums->progress), 0);
  gtk_widget_show (sums->progress);
  sums->tick = g_timeout_add (100, on_sums_tick, sums);
  sums->owners++;
  mc_checksums_async (sums->uri, sums->total, &sums->permille,
                      sums->cancellable, on_sums_read, sums);
}

static void
on_copy (GtkButton *button, gpointer user_data)
{
  Sums *sums = user_data;
  gint  i = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "which"));
  gchar *said;

  if (sums->sums == NULL)
    return;
  gtk_clipboard_set_text (
      gtk_widget_get_clipboard (GTK_WIDGET (button), GDK_SELECTION_CLIPBOARD),
      sums->sums[i], -1);
  said = g_strdup_printf (_("%s copied."), mc_checksum_names[i]);
  gtk_label_set_text (GTK_LABEL (sums->status), said);
  gtk_widget_show (sums->status);
  g_free (said);
}

static void
on_sums_destroy (GtkWidget *dialog, gpointer user_data)
{
  Sums *sums = user_data;

  sums->dialog = NULL;
  if (sums->tick != 0)
    {
      g_source_remove (sums->tick);
      sums->tick = 0;
    }
  g_cancellable_cancel (sums->cancellable);
  sums_release (sums);
}

static GtkWidget *
dim (const gchar *text)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_style_context_add_class (gtk_widget_get_style_context (label),
                               "dim-label");
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  return label;
}

/* The Checksums part, for a file: nothing is read until asked. */
static GtkWidget *
checksums_part (GtkWidget *dialog, const McEntry *entry)
{
  Sums      *sums = g_new0 (Sums, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *grid = gtk_grid_new ();
  GtkWidget *compare_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gint       i;

  sums->dialog = dialog;
  sums->uri = g_strdup (entry->uri);
  sums->total = entry->size;
  sums->cancellable = g_cancellable_new ();
  sums->owners = 1;
  g_signal_connect (dialog, "destroy", G_CALLBACK (on_sums_destroy), sums);

  g_object_set (box, "margin", 18, "margin-top", 0, NULL);
  sums->calculate = gtk_button_new_with_mnemonic (
      _("C_alculate MD5, SHA-1, SHA-256, SHA-512"));
  gtk_widget_set_name (sums->calculate, "checksums-calculate");
  g_signal_connect (sums->calculate, "clicked", G_CALLBACK (on_calculate),
                    sums);
  gtk_box_pack_start (GTK_BOX (head), sums->calculate, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), head, FALSE, FALSE, 0);

  sums->progress = gtk_progress_bar_new ();
  gtk_widget_set_name (sums->progress, "checksums-progress");
  gtk_widget_set_no_show_all (sums->progress, TRUE);
  gtk_box_pack_start (GTK_BOX (box), sums->progress, FALSE, FALSE, 0);

  gtk_grid_set_row_spacing (GTK_GRID (grid), 4);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 10);
  for (i = 0; i < MC_N_CHECKSUMS; i++)
    {
      GtkWidget *name = dim (mc_checksum_names[i]);
      GtkWidget *value = gtk_label_new (NULL);
      GtkWidget *copy = gtk_button_new_from_icon_name ("edit-copy-symbolic",
                                                       GTK_ICON_SIZE_BUTTON);
      gchar     *id = g_ascii_strdown (mc_checksum_names[i], -1);
      gchar     *widget_name = g_strdup_printf ("checksum-%s", id);
      gchar     *tip = g_strdup_printf (_("Copy the %s"), mc_checksum_names[i]);

      gtk_widget_set_halign (name, GTK_ALIGN_END);
      gtk_widget_set_valign (name, GTK_ALIGN_START);
      gtk_label_set_selectable (GTK_LABEL (value), TRUE);
      gtk_label_set_line_wrap (GTK_LABEL (value), TRUE);
      gtk_label_set_line_wrap_mode (GTK_LABEL (value), PANGO_WRAP_CHAR);
      gtk_label_set_width_chars (GTK_LABEL (value), 64);
      gtk_label_set_max_width_chars (GTK_LABEL (value), 64);
      gtk_label_set_xalign (GTK_LABEL (value), 0);
      gtk_widget_set_hexpand (value, TRUE);
      gtk_style_context_add_class (gtk_widget_get_style_context (value),
                                   "monospace");
      gtk_widget_set_can_focus (value, FALSE);
      gtk_widget_set_name (value, widget_name);
      sums->values[i] = value;
      sums->copies[i] = copy;
      gtk_widget_set_sensitive (copy, FALSE);
      gtk_widget_set_valign (copy, GTK_ALIGN_START);
      gtk_widget_set_tooltip_text (copy, tip);
      gtk_button_set_relief (GTK_BUTTON (copy), GTK_RELIEF_NONE);
      g_object_set_data (G_OBJECT (copy), "which", GINT_TO_POINTER (i));
      g_free (widget_name);
      widget_name = g_strdup_printf ("copy-%s", id);
      gtk_widget_set_name (copy, widget_name);
      g_signal_connect (copy, "clicked", G_CALLBACK (on_copy), sums);
      gtk_grid_attach (GTK_GRID (grid), name, 0, i, 1, 1);
      gtk_grid_attach (GTK_GRID (grid), value, 1, i, 1, 1);
      gtk_grid_attach (GTK_GRID (grid), copy, 2, i, 1, 1);
      g_free (tip);
      g_free (widget_name);
      g_free (id);
    }
  /* Empty until read, but there: the window does not change size. */
  sums->values_box = grid;
  gtk_box_pack_start (GTK_BOX (box), grid, FALSE, FALSE, 0);

  sums->status = dim ("");
  gtk_widget_set_name (sums->status, "checksums-status");
  gtk_widget_set_no_show_all (sums->status, TRUE);
  gtk_box_pack_start (GTK_BOX (box), sums->status, FALSE, FALSE, 0);

  gtk_box_pack_start (GTK_BOX (compare_row), dim (_("Compare with")), FALSE,
                      FALSE, 0);
  sums->compare = gtk_entry_new ();
  gtk_widget_set_name (sums->compare, "checksums-compare");
  gtk_entry_set_placeholder_text (GTK_ENTRY (sums->compare),
                                  _("paste the checksum the site gives"));
  gtk_widget_set_hexpand (sums->compare, TRUE);
  g_signal_connect (sums->compare, "changed",
                    G_CALLBACK (on_compare_changed), sums);
  gtk_box_pack_start (GTK_BOX (compare_row), sums->compare, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), compare_row, FALSE, FALSE, 0);
  sums->verdict = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (sums->verdict), 0);
  gtk_label_set_line_wrap (GTK_LABEL (sums->verdict), TRUE);
  gtk_label_set_width_chars (GTK_LABEL (sums->verdict), 50);
  gtk_widget_set_name (sums->verdict, "checksums-verdict");
  gtk_box_pack_start (GTK_BOX (box), sums->verdict, FALSE, FALSE, 0);
  return box;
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

/* The new permissions, on the first page and in the panels. */
static void
on_permissions (guint32 mode, gpointer user_data)
{
  GtkLabel  *value = user_data;
  gchar     *text = format_mode (mode);
  GtkWindow *dialog = GTK_WINDOW (gtk_widget_get_toplevel (GTK_WIDGET (value)));
  GtkWindow *parent = gtk_window_get_transient_for (dialog);

  gtk_label_set_text (value, text);
  g_free (text);
  if (parent != NULL)
    mc_window_refresh (GTK_WIDGET (parent));
}

GtkWidget *
mc_properties_show (GtkWindow *parent, const McEntry *entry,
                    const McDirSize *size)
{
  GFileInfo *info = query (entry);
  GPtrArray *rows = mc_properties_rows (entry, info);
  gchar     *name = g_filename_display_name (entry->name);
  gchar     *title = g_strdup_printf (_("Properties of “%s”"), name);
  GtkWidget *dialog, *grid, *icon, *size_label = NULL;
  GtkWidget *mode_label = NULL, *sums = NULL, *permissions = NULL;
  GIcon     *gicon = mc_entry_get_icon (entry);
  guint      i;

  dialog = gtk_dialog_new_with_buttons (title, parent,
                                        GTK_DIALOG_DESTROY_WITH_PARENT,
                                        _("_Close"), GTK_RESPONSE_CLOSE, NULL);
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
      if (g_str_equal (row->key, "permissions"))
        mode_label = value;
      g_free (widget_name);
    }

  /* A file, or a link to one (what is read is what it points to): its
   * checksums on a tab of their own, or the window would not fit. */
  if (!entry->is_dir && mc_vfs_for_uri (entry->uri)->open_read != NULL)
    sums = checksums_part (dialog, entry);
  if (mode_label != NULL)
    permissions = mc_permissions_page (entry, info, on_permissions,
                                       mode_label);
  if (sums != NULL || permissions != NULL)
    {
      GtkWidget *pages = gtk_notebook_new ();

      gtk_widget_set_name (pages, "properties-pages");
      gtk_notebook_append_page (GTK_NOTEBOOK (pages), grid,
                                gtk_label_new_with_mnemonic (_("_General")));
      if (permissions != NULL)
        gtk_notebook_append_page (
            GTK_NOTEBOOK (pages), permissions,
            gtk_label_new_with_mnemonic (_("_Permissions")));
      if (sums != NULL)
        {
          g_object_set (sums, "margin-top", 18, NULL);
          gtk_notebook_append_page (
              GTK_NOTEBOOK (pages), sums,
              gtk_label_new_with_mnemonic (_("C_hecksums")));
        }
      g_object_set (pages, "margin", 8, NULL);
      gtk_container_add (
          GTK_CONTAINER (gtk_dialog_get_content_area (GTK_DIALOG (dialog))),
          pages);
    }
  else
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
