/* compress.c - "Compress…" in the context menu: the selected files and
 * folders into an archive next to them, in the background. */
#include <mc-plugin.h>

#include <string.h>

#include "compress-core.h"

#include "../job-dialog.h"
#include "../plugin-i18n.h"

static const McHostApi *host;

/* ---- the job ------------------------------------------------------------ */

typedef struct {
  gchar         *archive;
  CompressFormat format;
  CompressLevel  level;
  gchar         *password;
  gchar         *dir;
  gchar        **names;
  volatile gint *permille;
} Job;

static void
wipe (gchar *password)
{
  if (password != NULL)
    memset (password, 0, strlen (password));
  g_free (password);
}

static void
job_free (gpointer data)
{
  Job *job = data;

  wipe (job->password);
  g_free (job->archive);
  g_free (job->dir);
  g_strfreev (job->names);
  g_free (job);
}

static void
on_progress (guint64 done, guint64 total, gpointer user_data)
{
  g_atomic_int_set (((Job *) user_data)->permille,
                    total > 0 ? (gint) (done * 1000 / total) : 0);
}

static gboolean
work (gpointer data, volatile gint *permille, GCancellable *cancellable,
      GError **error)
{
  Job            *job = data;
  CompressOptions options = { job->format, job->level, job->password };

  job->permille = permille;
  return compress_run (job->archive, &options, job->dir,
                       (const gchar *const *) job->names, on_progress, job,
                       cancellable, error);
}

static void
on_done (GtkWindow *window, gpointer data, const GError *error)
{
  Job     *job = data;
  gboolean cancelled = g_error_matches (error, G_IO_ERROR,
                                        G_IO_ERROR_CANCELLED);
  gchar   *text;

  if (error == NULL)
    text = g_strdup_printf (_("Compressed %u items to %s"),
                            g_strv_length (job->names), job->archive);
  else
    text = g_strdup_printf (_("%s — Compressing %s: %s"),
                            cancelled ? _("Cancelled") : _("Error"),
                            job->archive, error->message);
  host->log_activity (window, text);
  g_free (text);
  if (error != NULL && !cancelled)
    host->show_message (window, _("Could not compress"), error->message);
}

/* ---- the question ------------------------------------------------------- */

typedef struct {
  McSheet   *sheet;
  GtkWidget *entry;
  GtkWidget *formats[COMPRESS_N_FORMATS];
  GtkWidget *levels[3];
  GtkWidget *what;              /* what the format is good for */
  GtkWidget *secret;            /* the box of both passwords */
  GtkWidget *password, *again;
  GtkWidget *warning;
  gchar     *dir;
  gchar     *room;              /* "38 GB free there", or NULL */
  CompressFormat shown;         /* the format the name's extension is for */
} Ask;

static gint
chosen (GtkWidget *const *buttons, gint n)
{
  while (--n > 0 &&
         !gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (buttons[n])))
    ;
  return n;
}

static const gchar *
password_of (Ask *ask)
{
  const gchar *text = gtk_entry_get_text (GTK_ENTRY (ask->password));

  return gtk_widget_get_sensitive (ask->secret) && *text != '\0' ? text : NULL;
}

/* What there is to know of the password, for the format chosen. */
static void
update_warning (Ask *ask)
{
  GtkStyleContext *style = gtk_widget_get_style_context (ask->warning);
  const gchar     *text = NULL;

  if (ask->shown == COMPRESS_7Z && !compress_can_lock (COMPRESS_7Z))
    text = _("For a password it takes the program 7zip, which is not "
             "installed here.");
  else if (!compress_can_lock (ask->shown))
    text = _("A tar cannot have a password: choose zip or 7z for that.");
  gtk_style_context_remove_class (style, "mc-sheet-warning");
  if (text == NULL && password_of (ask) != NULL)
    {
      gtk_style_context_add_class (style, "mc-sheet-warning");
      text = ask->shown == COMPRESS_ZIP
          ? _("With a password (AES-256) 7-Zip opens it, the Explorer of "
              "Windows perhaps not. The names of the files, and where "
              "links lead, can still be seen: 7z hides them. If you lose the "
              "password, the files are lost.")
          : _("The names of the files are hidden too. If you lose the "
              "password, the files are lost.");
    }
  gtk_label_set_text (GTK_LABEL (ask->warning), text != NULL ? text : "");
  gtk_widget_set_visible (ask->warning, text != NULL);
}

static void
on_typed (GtkWidget *entry, gpointer user_data)
{
  Ask *ask = user_data;

  host->sheet_set_note (ask->sheet, ask->room, FALSE);
  update_warning (ask);
}

/* Another format: the name takes its extension. */
static void
on_format_chosen (GtkToggleButton *button, gpointer user_data)
{
  static const gchar *const good_for[COMPRESS_N_FORMATS] = {
    N_ ("Opens everywhere, on Windows and on a phone too."),
    N_ ("Small files; with a password it hides the names too."),
    N_ ("Very fast, and small: for keeping things on Linux."),
    N_ ("Among the smallest, but slow to make."),
    N_ ("The usual one on Linux; keeps rights and links."),
    N_ ("For who asks for it: xz and zst do better."),
  };
  Ask         *ask = user_data;
  const gchar *old_ext = compress_extension (ask->shown);
  const gchar *text = gtk_entry_get_text (GTK_ENTRY (ask->entry));
  gchar       *stem, *name;

  if (!gtk_toggle_button_get_active (button))
    return;                     /* the one left: the other comes too */
  ask->shown = chosen (ask->formats, COMPRESS_N_FORMATS);
  stem = g_str_has_suffix (text, old_ext)
             ? g_strndup (text, strlen (text) - strlen (old_ext))
             : g_strdup (text);
  name = g_strconcat (stem, compress_extension (ask->shown), NULL);
  gtk_entry_set_text (GTK_ENTRY (ask->entry), name);
  gtk_label_set_text (GTK_LABEL (ask->what), _(good_for[ask->shown]));
  gtk_widget_set_sensitive (ask->secret, compress_can_lock (ask->shown));
  update_warning (ask);
  g_free (name);
  g_free (stem);
}

static gboolean
check (McSheet *sheet, gpointer user_data)
{
  Ask         *ask = user_data;
  const gchar *name = gtk_entry_get_text (GTK_ENTRY (ask->entry));
  const gchar *wrong = NULL;
  gchar       *path = NULL;

  if (*name == '\0' || strchr (name, '/') != NULL ||
      g_strcmp0 (name, ".") == 0 || g_strcmp0 (name, "..") == 0)
    wrong = _("A name, without “/”, please.");
  else
    {
      path = g_build_filename (ask->dir, name, NULL);
      /* Never written over: another name. */
      if (g_file_test (path, G_FILE_TEST_EXISTS) ||
          g_file_test (path, G_FILE_TEST_IS_SYMLINK))
        wrong = _("There is already a file with this name.");
      else if (gtk_widget_get_sensitive (ask->secret) &&
               g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (ask->password)),
                          gtk_entry_get_text (GTK_ENTRY (ask->again))) != 0)
        {
          wrong = _("The two passwords are not the same.");
          gtk_widget_grab_focus (ask->again);
        }
    }
  g_free (path);
  if (wrong != NULL)
    host->sheet_set_note (sheet, wrong, TRUE);
  return wrong == NULL;
}

/* Buttons side by side, one of them pressed. */
static GtkWidget *
choice (const gchar *const *labels, gint n, gint first, gboolean joined,
        GtkWidget **buttons)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, joined ? 0 : 6);
  gint       i;

  gtk_box_set_homogeneous (GTK_BOX (box), TRUE);
  gtk_style_context_add_class (gtk_widget_get_style_context (box),
                               "mc-choice");
  if (joined)
    gtk_style_context_add_class (gtk_widget_get_style_context (box),
                                 "linked");
  for (i = 0; i < n; i++)
    {
      buttons[i] = gtk_radio_button_new_with_label_from_widget (
          i > 0 ? GTK_RADIO_BUTTON (buttons[0]) : NULL, labels[i]);
      gtk_toggle_button_set_mode (GTK_TOGGLE_BUTTON (buttons[i]), FALSE);
      gtk_box_pack_start (GTK_BOX (box), buttons[i], TRUE, TRUE, 0);
    }
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (buttons[first]), TRUE);
  return box;
}

static GtkWidget *
small_line (const gchar *text)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_line_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 60);
  gtk_style_context_add_class (gtk_widget_get_style_context (label),
                               "mc-sheet-detail");
  return label;
}

/* The two passwords, side by side. */
static GtkWidget *
password_row (Ask *ask)
{
  GtkWidget *grid = gtk_grid_new ();
  GtkWidget *box, *label;

  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 12);
  gtk_grid_set_row_spacing (GTK_GRID (grid), 3);
  ask->password = host->password_entry_new (ask->sheet, &box);
  ask->again = host->password_entry_new (ask->sheet, NULL);
  gtk_widget_set_name (ask->password, "compress-password");
  gtk_widget_set_name (ask->again, "compress-again");
  g_object_bind_property (ask->password, "visibility", ask->again,
                          "visibility", G_BINDING_DEFAULT);
  label = small_line (_("Password (optional)"));
  gtk_label_set_mnemonic_widget (GTK_LABEL (label), ask->password);
  gtk_grid_attach (GTK_GRID (grid), label, 0, 0, 1, 1);
  label = small_line (_("Repeat the password"));
  gtk_label_set_mnemonic_widget (GTK_LABEL (label), ask->again);
  gtk_grid_attach (GTK_GRID (grid), label, 1, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), box, 0, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), ask->again, 1, 1, 1, 1);
  return grid;
}

static gchar *
free_room (const gchar *dir)
{
  GFile     *file = g_file_new_for_path (dir);
  GFileInfo *info = g_file_query_filesystem_info (
      file, G_FILE_ATTRIBUTE_FILESYSTEM_FREE, NULL, NULL);
  gchar     *text = NULL;

  if (info != NULL &&
      g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE))
    {
      gchar *size = g_format_size (g_file_info_get_attribute_uint64 (
          info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE));

      text = g_strdup_printf (_("%s free there"), size);
      g_free (size);
    }
  g_clear_object (&info);
  g_object_unref (file);
  return text;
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
  static const gchar *const formats[COMPRESS_N_FORMATS] = {
    "zip", "7z", "tar.zst", "tar.xz", "tar.gz", "tar.bz2"
  };
  const gchar *levels[] = { _("Fast"), _("Normal"), _("Best") };
  Ask        ask = { 0 };
  GtkWidget *body;
  GtkWindow *window = g_object_ref (selection->window);
  gchar    **names = g_new0 (gchar *, selection->n_entries + 1);
  gchar     *title, *name;
  gint       response;
  guint      i;

  for (i = 0; i < selection->n_entries; i++)
    names[i] = g_strdup (selection->entries[i]->name);
  if (i == 1)
    {
      name = g_filename_display_name (names[0]);
      title = g_strdup_printf (_("Compress “%s”"), name);
      g_free (name);
    }
  else
    title = g_strdup_printf (_("Compress %u items"), i);
  ask.sheet = host->sheet_new (window, "compress", title);
  g_free (title);
  if (ask.sheet == NULL)
    {
      g_strfreev (names);
      g_object_unref (window);
      return;
    }
  ask.dir = local_path (selection->directory_uri);
  ask.room = free_room (ask.dir);
  host->sheet_describe (ask.sheet, selection);
  name = compress_suggest_name (ask.dir, (const gchar *const *) names,
                                COMPRESS_ZIP);
  ask.entry = host->sheet_add_entry (ask.sheet, _("Name"), name);
  gtk_widget_set_name (ask.entry, "compress-name");
  g_free (name);
  host->sheet_add_field (ask.sheet, _("Format"),
                         choice (formats, COMPRESS_N_FORMATS, COMPRESS_ZIP,
                                 FALSE, ask.formats));
  body = host->sheet_get_body (ask.sheet);
  ask.what = small_line (NULL);
  gtk_widget_set_margin_bottom (ask.what, 6);
  gtk_box_pack_start (GTK_BOX (body), ask.what, FALSE, FALSE, 0);
  host->sheet_add_field (ask.sheet, _("Compression"),
                         choice (levels, 3, COMPRESS_NORMAL, TRUE,
                                 ask.levels));
  ask.secret = password_row (&ask);
  gtk_box_pack_start (GTK_BOX (body), ask.secret, FALSE, FALSE, 4);
  ask.warning = small_line (NULL);
  gtk_widget_set_no_show_all (ask.warning, TRUE);
  gtk_box_pack_start (GTK_BOX (body), ask.warning, FALSE, FALSE, 0);

  host->sheet_add_answer (ask.sheet, _("Cancel"), GTK_RESPONSE_CANCEL);
  host->sheet_add_answer (ask.sheet, _("Compress"), GTK_RESPONSE_OK);
  host->sheet_set_check (ask.sheet, check, &ask);
  for (i = 0; i < COMPRESS_N_FORMATS; i++)
    g_signal_connect (ask.formats[i], "toggled",
                      G_CALLBACK (on_format_chosen), &ask);
  on_format_chosen (GTK_TOGGLE_BUTTON (ask.formats[COMPRESS_ZIP]), &ask);
  g_signal_connect (ask.entry, "changed", G_CALLBACK (on_typed), &ask);
  g_signal_connect (ask.password, "changed", G_CALLBACK (on_typed), &ask);
  g_signal_connect (ask.again, "changed", G_CALLBACK (on_typed), &ask);
  on_typed (NULL, &ask);
  /* The name without its extension, ready to be typed over. */
  gtk_editable_select_region (
      GTK_EDITABLE (ask.entry), 0,
      (gint) g_utf8_strlen (gtk_entry_get_text (GTK_ENTRY (ask.entry)), -1) -
          (gint) strlen (compress_extension (COMPRESS_ZIP)));

  response = host->sheet_run (ask.sheet, ask.entry);
  if (response == GTK_RESPONSE_OK)
    {
      Job   *job = g_new0 (Job, 1);
      gchar *text;

      job->archive = g_build_filename (
          ask.dir, gtk_entry_get_text (GTK_ENTRY (ask.entry)), NULL);
      job->format = ask.shown;
      job->level = chosen (ask.levels, 3);
      job->password = g_strdup (password_of (&ask));
      job->dir = g_strdup (ask.dir);
      job->names = g_strdupv (names);
      host->sheet_free (ask.sheet);
      name = g_path_get_basename (job->archive);
      text = g_strdup_printf (_("Writing “%s”…"), name);
      job_start (host, window, _("Compressing"), text, work, on_done, job,
                 job_free);
      g_free (text);
      g_free (name);
    }
  else
    host->sheet_free (ask.sheet);
  g_strfreev (names);
  g_free (ask.room);
  g_free (ask.dir);
  g_object_unref (window);
}

static const McAction compress_action = {
  .id = "compress.compress",
  .label = N_ ("Compress…"),
  .applies = compress_applies,
  .activate = compress_activate,
};

MC_PLUGIN_DEFINE ("compress",
                  N_ ("Puts files and folders into an archive, with a password too"), "2.0")
{
  plugin_translate = host_api->translate;
  host = host_api;
  host->register_action (&compress_action);
  return TRUE;
}
