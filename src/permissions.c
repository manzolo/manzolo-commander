/* permissions.c - see permissions.h. */
#define _GNU_SOURCE             /* O_PATH */
#include "permissions.h"

#include <errno.h>
#include <string.h>

#include "i18n.h"
#include "vfs.h"
#ifdef G_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

gboolean
mc_permissions_parse (const gchar *text, guint32 *mode)
{
  gsize   n = strlen (text), i;
  guint32 value = 0;

  if (n < 3 || n > 4)
    return FALSE;
  for (i = 0; i < n; i++)
    {
      if (text[i] < '0' || text[i] > '7')
        return FALSE;
      value = value * 8 + (guint32) (text[i] - '0');
    }
  *mode = value;
  return TRUE;
}

#ifdef G_OS_UNIX

gboolean
mc_permissions_set (const gchar *path, guint64 device, guint64 inode,
                    guint32 mode, GError **error)
{
  struct stat st;
  gboolean    ok = FALSE;
  gint        saved = 0;
#ifdef O_PATH
  /* The very file that was looked at: not opened, so also one that nobody
   * can read, and no pipe that waits. */
  gint fd = open (path, O_PATH | O_NOFOLLOW | O_CLOEXEC);

  if (fd < 0 || fstat (fd, &st) != 0)
    saved = errno;
  else if (S_ISLNK (st.st_mode) || (guint64) st.st_dev != device ||
           (guint64) st.st_ino != inode)
    saved = ESTALE;
  else
    {
      gchar *same = g_strdup_printf ("/proc/self/fd/%d", fd);

      if (chmod (same, mode & 07777) == 0)
        ok = TRUE;
      else
        saved = errno;
      g_free (same);
    }
  if (fd >= 0)
    close (fd);
#else
  if (lstat (path, &st) != 0)
    saved = errno;
  else if (S_ISLNK (st.st_mode) || (guint64) st.st_dev != device ||
           (guint64) st.st_ino != inode)
    saved = ESTALE;
  else if (chmod (path, mode & 07777) == 0)
    ok = TRUE;
  else
    saved = errno;
#endif
  if (!ok && saved == ESTALE)
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                         _("Another file has taken its place meanwhile"));
  else if (!ok)
    g_set_error_literal (error, G_IO_ERROR, g_io_error_from_errno (saved),
                         g_strerror (saved));
  return ok;
}

typedef struct {
  GtkWidget *bits[9];           /* the owner's read, write, run; ... */
  GtkWidget *number, *apply, *status;
  gchar     *path;
  guint64    device, inode;
  guint32    mode;              /* as it is on the disk */
  gboolean   updating;
  McPermissionsDone done;
  gpointer   user_data;
} Page;

static void
page_free (gpointer data)
{
  Page *p = data;

  g_free (p->path);
  g_free (p);
}

static void
say (Page *p, const gchar *text, gboolean problem)
{
  GtkStyleContext *style = gtk_widget_get_style_context (p->status);

  if (problem)
    gtk_style_context_add_class (style, "error");
  else
    gtk_style_context_remove_class (style, "error");
  gtk_label_set_text (GTK_LABEL (p->status), text);
}

/* What the page asks for; FALSE while the number is not one. */
static gboolean
wanted (Page *p, guint32 *mode)
{
  return mc_permissions_parse (gtk_entry_get_text (GTK_ENTRY (p->number)),
                               mode);
}

static void
update_apply (Page *p)
{
  guint32 mode;

  gtk_widget_set_sensitive (p->apply, wanted (p, &mode) && mode != p->mode);
  say (p, "", FALSE);
}

static void
show_number (Page *p, guint32 mode)
{
  gchar *text = g_strdup_printf ("%03o", mode & 07777);

  p->updating = TRUE;
  gtk_entry_set_text (GTK_ENTRY (p->number), text);
  p->updating = FALSE;
  g_free (text);
}

static void
show_bits (Page *p, guint32 mode)
{
  gint i;

  p->updating = TRUE;
  for (i = 0; i < 9; i++)
    gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (p->bits[i]),
                                  (mode & (1u << (8 - i))) != 0);
  p->updating = FALSE;
}

static void
on_bit (GtkToggleButton *button, gpointer user_data)
{
  Page   *p = user_data;
  guint32 mode;
  gint    i;

  if (p->updating)
    return;
  /* What has no box (setuid and the like) stays as it is. */
  if (!wanted (p, &mode))
    mode = p->mode;
  mode &= 07000;
  for (i = 0; i < 9; i++)
    if (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (p->bits[i])))
      mode |= 1u << (8 - i);
  show_number (p, mode);
  update_apply (p);
}

static void
on_number (GtkEditable *editable, gpointer user_data)
{
  Page   *p = user_data;
  guint32 mode;

  if (p->updating)
    return;
  if (wanted (p, &mode))
    show_bits (p, mode);
  update_apply (p);
}

static void
on_apply (GtkWidget *widget, gpointer user_data)
{
  Page       *p = user_data;
  GError     *error = NULL;
  struct stat st;
  guint32     mode;

  if (!gtk_widget_get_sensitive (p->apply) || !wanted (p, &mode))
    return;
  if (!mc_permissions_set (p->path, p->device, p->inode, mode, &error))
    {
      say (p, error->message, TRUE);
      g_clear_error (&error);
      return;
    }
  /* What the disk made of it: some keep none, or drop a bit. */
  p->mode = lstat (p->path, &st) == 0 ? st.st_mode & 07777 : mode;
  show_number (p, p->mode);
  show_bits (p, p->mode);
  update_apply (p);
  if (p->mode == mode)
    say (p, _("Permissions changed."), FALSE);
  else
    say (p, _("This disk did not take them all."), TRUE);
  p->done (p->mode, p->user_data);
}

static GtkWidget *
cell (GtkWidget *grid, GtkWidget *widget, gint column, gint row)
{
  gtk_grid_attach (GTK_GRID (grid), widget, column, row, 1, 1);
  return widget;
}

GtkWidget *
mc_permissions_page (const McEntry *entry, GFileInfo *info,
                     McPermissionsDone done, gpointer user_data)
{
  GFile      *file = g_file_new_for_uri (entry->uri);
  gchar      *path = g_file_is_native (file) ? g_file_get_path (file) : NULL;
  gchar      *who[3];
  const gchar *what[3];
  GtkWidget  *page, *grid, *row, *label;
  struct stat st;
  Page       *p;
  gboolean    mine;
  gint        i, j;

  g_object_unref (file);
  if (path == NULL || entry->is_symlink || lstat (path, &st) != 0 ||
      S_ISLNK (st.st_mode))
    {
      g_free (path);
      return NULL;
    }
  p = g_new0 (Page, 1);
  p->path = path;
  p->device = st.st_dev;
  p->inode = st.st_ino;
  p->mode = st.st_mode & 07777;
  p->done = done;
  p->user_data = user_data;
  mine = geteuid () == st.st_uid || geteuid () == 0;

  page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  gtk_widget_set_name (page, "permissions-page");
  g_object_set (page, "margin", 18, NULL);
  g_object_set_data_full (G_OBJECT (page), "mc-permissions", p, page_free);

  grid = gtk_grid_new ();
  gtk_grid_set_row_spacing (GTK_GRID (grid), 10);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 24);
  gtk_container_add (GTK_CONTAINER (page), grid);

  what[0] = S_ISDIR (st.st_mode) ? _("See the names") : _("Read");
  what[1] = S_ISDIR (st.st_mode) ? _("Add and remove") : _("Write");
  what[2] = S_ISDIR (st.st_mode) ? _("Go in") : _("Run as a program");
  who[0] = info != NULL &&
           g_file_info_get_attribute_string (info, "owner::user") != NULL
               ? g_strdup_printf (_("Owner (%s)"),
                                  g_file_info_get_attribute_string (
                                      info, "owner::user"))
               : g_strdup (_("Owner"));
  who[1] = info != NULL &&
           g_file_info_get_attribute_string (info, "owner::group") != NULL
               ? g_strdup_printf (_("Group (%s)"),
                                  g_file_info_get_attribute_string (
                                      info, "owner::group"))
               : g_strdup (_("Group"));
  who[2] = g_strdup (_("Everyone else"));
  for (j = 0; j < 3; j++)
    {
      label = cell (grid, gtk_label_new (what[j]), j + 1, 0);
      gtk_style_context_add_class (gtk_widget_get_style_context (label),
                                   "dim-label");
    }
  for (i = 0; i < 3; i++)
    {
      label = cell (grid, gtk_label_new (who[i]), 0, i + 1);
      gtk_label_set_xalign (GTK_LABEL (label), 0);
      for (j = 0; j < 3; j++)
        {
          GtkWidget *bit = gtk_check_button_new ();
          gchar     *tip = g_strdup_printf ("%s: %s", who[i], what[j]);
          gchar     *name = g_strdup_printf ("permission-%d", i * 3 + j);

          gtk_widget_set_name (bit, name);
          gtk_widget_set_tooltip_text (bit, tip);
          atk_object_set_name (gtk_widget_get_accessible (bit), tip);
          gtk_widget_set_halign (bit, GTK_ALIGN_CENTER);
          gtk_widget_set_sensitive (bit, mine);
          p->bits[i * 3 + j] = cell (grid, bit, j + 1, i + 1);
          g_free (name);
          g_free (tip);
        }
    }

  row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_container_add (GTK_CONTAINER (page), row);
  label = gtk_label_new_with_mnemonic (_("As a _number"));
  p->number = gtk_entry_new ();
  gtk_label_set_mnemonic_widget (GTK_LABEL (label), p->number);
  gtk_widget_set_name (p->number, "permissions-number");
  gtk_entry_set_max_length (GTK_ENTRY (p->number), 4);
  gtk_entry_set_width_chars (GTK_ENTRY (p->number), 5);
  gtk_widget_set_sensitive (p->number, mine);
  p->apply = gtk_button_new_with_mnemonic (_("_Apply"));
  gtk_widget_set_name (p->apply, "permissions-apply");
  gtk_box_pack_start (GTK_BOX (row), label, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), p->number, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (row), p->apply, FALSE, FALSE, 0);

  p->status = gtk_label_new (NULL);
  gtk_widget_set_name (p->status, "permissions-status");
  gtk_label_set_xalign (GTK_LABEL (p->status), 0);
  gtk_label_set_line_wrap (GTK_LABEL (p->status), TRUE);
  gtk_label_set_width_chars (GTK_LABEL (p->status), 30);
  gtk_label_set_max_width_chars (GTK_LABEL (p->status), 48);
  gtk_container_add (GTK_CONTAINER (page), p->status);

  show_bits (p, p->mode);
  show_number (p, p->mode);
  update_apply (p);
  if (!mine)
    say (p, _("Only the owner can change them."), FALSE);
  for (i = 0; i < 9; i++)
    g_signal_connect (p->bits[i], "toggled", G_CALLBACK (on_bit), p);
  g_signal_connect (p->number, "changed", G_CALLBACK (on_number), p);
  g_signal_connect (p->number, "activate", G_CALLBACK (on_apply), p);
  g_signal_connect (p->apply, "clicked", G_CALLBACK (on_apply), p);
  for (i = 0; i < 3; i++)
    g_free (who[i]);
  return page;
}

#else

gboolean
mc_permissions_set (const gchar *path, guint64 device, guint64 inode,
                    guint32 mode, GError **error)
{
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                       _("Not on this system"));
  return FALSE;
}

GtkWidget *
mc_permissions_page (const McEntry *entry, GFileInfo *info,
                     McPermissionsDone done, gpointer user_data)
{
  return NULL;
}

#endif
