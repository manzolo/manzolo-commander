/* window.c - the main window. See window.h. */
#include "window.h"

#include <gdk/gdkkeysyms.h>
#include <string.h>

#include "operations.h"
#include "panel.h"
#include "plugin.h"
#include "settings.h"
#include "vfs.h"

#define WINDOW_DATA_KEY "mc-window"

typedef struct {
  GtkWidget *window;
  McPanel   *panels[2];
  gint       active;          /* index of the panel commands start from */
  GtkWidget *context_menu;    /* the last one shown, kept until the next */
  gboolean   busy;            /* a job is running: no other command */
} McWindow;

static McWindow *
get_data (GtkWidget *window)
{
  return g_object_get_data (G_OBJECT (window), WINDOW_DATA_KEY);
}

static McPanel *
active_panel (McWindow *w)
{
  return w->panels[w->active];
}

static McPanel *
other_panel (McWindow *w)
{
  return w->panels[1 - w->active];
}

static void
reload_both (McWindow *w)
{
  mc_panel_reload (w->panels[0]);
  mc_panel_reload (w->panels[1]);
}

/* ---- dialogs ------------------------------------------------------------ */

static void
show_error (McWindow *w, const gchar *summary, const gchar *detail)
{
  GtkWidget *dialog = gtk_message_dialog_new (
      GTK_WINDOW (w->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", summary);

  if (detail != NULL)
    gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog),
                                              "%s", detail);
  gtk_dialog_run (GTK_DIALOG (dialog));
  gtk_widget_destroy (dialog);
}

/* A question with one line to type. Returns the text, to be freed, or NULL
 * if the user gave up or left it empty. */
static gchar *
ask_text (McWindow *w, const gchar *title, const gchar *message,
          const gchar *initial, const gchar *ok_label)
{
  GtkWidget *dialog = gtk_dialog_new_with_buttons (
      title, GTK_WINDOW (w->window),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "A_nnulla", GTK_RESPONSE_CANCEL, ok_label, GTK_RESPONSE_OK, NULL);
  GtkWidget *content = gtk_dialog_get_content_area (GTK_DIALOG (dialog));
  GtkWidget *label = gtk_label_new (message);
  GtkWidget *entry = gtk_entry_new ();
  gchar     *text = NULL;

  gtk_dialog_set_default_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_label_set_line_wrap (GTK_LABEL (label), TRUE);
  gtk_entry_set_text (GTK_ENTRY (entry), initial != NULL ? initial : "");
  gtk_entry_set_activates_default (GTK_ENTRY (entry), TRUE);
  gtk_entry_set_width_chars (GTK_ENTRY (entry), 50);

  g_object_set (content, "margin", 12, "spacing", 8, NULL);
  gtk_box_pack_start (GTK_BOX (content), label, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (content), entry, FALSE, FALSE, 0);
  gtk_widget_show_all (content);

  if (gtk_dialog_run (GTK_DIALOG (dialog)) == GTK_RESPONSE_OK)
    {
      text = g_strstrip (g_strdup (gtk_entry_get_text (GTK_ENTRY (entry))));
      if (*text == '\0')
        g_clear_pointer (&text, g_free);
    }
  gtk_widget_destroy (dialog);
  return text;
}

/* A question with named answers: (label, response) pairs, NULL at the end.
 * The last one is the default. Returns the response chosen. */
static gint
ask_choice (McWindow *w, const gchar *question, const gchar *detail, ...)
{
  GtkWidget   *dialog = gtk_message_dialog_new (
      GTK_WINDOW (w->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", question);
  const gchar *label;
  gint         response = GTK_RESPONSE_CANCEL;
  va_list      args;

  if (detail != NULL)
    gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog),
                                              "%s", detail);
  va_start (args, detail);
  while ((label = va_arg (args, const gchar *)) != NULL)
    {
      response = va_arg (args, gint);
      gtk_dialog_add_button (GTK_DIALOG (dialog), label, response);
    }
  va_end (args);
  gtk_dialog_set_default_response (GTK_DIALOG (dialog), response);

  response = gtk_dialog_run (GTK_DIALOG (dialog));
  gtk_widget_destroy (dialog);
  return response;
}

/* ---- jobs: copy, move and delete in a worker thread ---------------------- */

typedef enum { JOB_COPY, JOB_MOVE, JOB_DELETE } JobKind;

typedef struct {
  McWindow   *w;
  JobKind     kind;
  GPtrArray  *items;          /* McEntry*, what to work on */
  gchar      *dst_dir;        /* copy and move: the folder to put them in */
  gchar      *new_name;       /* a single item under another name, or NULL */
  McOpContext context;
  GError     *error;
  GThread    *thread;

  /* Written by the worker, read by the window: under the lock. */
  GMutex      lock;
  gchar      *current;
  gboolean    finished;

  GtkWidget  *dialog;
  GtkWidget  *label;
  GtkWidget  *bar;
  guint       ticks;
} Job;

static const gchar *
job_title (JobKind kind)
{
  switch (kind)
    {
    case JOB_COPY:
      return "Copia in corso";
    case JOB_MOVE:
      return "Spostamento in corso";
    default:
      return "Eliminazione in corso";
    }
}

/* Runs in the worker thread: no GTK here. */
static void
job_progress (const gchar *name, gpointer user_data)
{
  Job *job = user_data;

  g_mutex_lock (&job->lock);
  g_free (job->current);
  job->current = g_strdup (name);
  g_mutex_unlock (&job->lock);
}

static gpointer
job_thread (gpointer user_data)
{
  Job  *job = user_data;
  guint i;

  for (i = 0; i < job->items->len && job->error == NULL; i++)
    {
      const McEntry *item = g_ptr_array_index (job->items, i);

      switch (job->kind)
        {
        case JOB_COPY:
          mc_op_copy (item->uri, job->dst_dir, job->new_name, &job->context,
                      &job->error);
          break;
        case JOB_MOVE:
          mc_op_move (item->uri, job->dst_dir, job->new_name, &job->context,
                      &job->error);
          break;
        case JOB_DELETE:
          mc_op_delete (item->uri, &job->context, &job->error);
          break;
        }
    }

  g_mutex_lock (&job->lock);
  job->finished = TRUE;
  g_mutex_unlock (&job->lock);
  return NULL;
}

static void
job_free (Job *job)
{
  g_ptr_array_unref (job->items);
  g_object_unref (job->context.cancellable);
  g_clear_error (&job->error);
  g_mutex_clear (&job->lock);
  g_free (job->current);
  g_free (job->dst_dir);
  g_free (job->new_name);
  g_free (job);
}

static void
job_finish (Job *job)
{
  McWindow *w = job->w;

  g_thread_join (job->thread);
  gtk_widget_destroy (job->dialog);
  w->busy = FALSE;
  reload_both (w);

  if (job->error != NULL &&
      !g_error_matches (job->error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    show_error (w, "L'operazione si è fermata", job->error->message);
  job_free (job);
}

/* Ten times a second: what the worker is doing, and whether it is done. */
static gboolean
job_tick (gpointer user_data)
{
  Job     *job = user_data;
  gchar   *current;
  gboolean finished;

  g_mutex_lock (&job->lock);
  current = g_strdup (job->current);
  finished = job->finished;
  g_mutex_unlock (&job->lock);

  if (finished)
    {
      g_free (current);
      job_finish (job);
      return G_SOURCE_REMOVE;
    }

  if (current != NULL)
    {
      gchar *shown = g_filename_display_name (current);

      gtk_label_set_text (GTK_LABEL (job->label), shown);
      g_free (shown);
      g_free (current);
    }
  gtk_progress_bar_pulse (GTK_PROGRESS_BAR (job->bar));

  /* Most jobs are over before anyone could read a dialog: show it only
   * for the ones that last. */
  if (++job->ticks == 4)
    gtk_widget_show (job->dialog);
  return G_SOURCE_CONTINUE;
}

static void
on_job_response (GtkDialog *dialog, gint response, gpointer user_data)
{
  Job *job = user_data;

  g_cancellable_cancel (job->context.cancellable);
  gtk_label_set_text (GTK_LABEL (job->label), "Interruzione…");
}

static gboolean
on_job_delete_event (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  on_job_response (GTK_DIALOG (widget), GTK_RESPONSE_CANCEL, user_data);
  return TRUE;        /* it closes when the worker has stopped */
}

/* Takes ownership of `items`. */
static void
job_start (McWindow *w, JobKind kind, GPtrArray *items, const gchar *dst_dir,
           const gchar *new_name, gboolean overwrite)
{
  Job       *job = g_new0 (Job, 1);
  GtkWidget *content;

  job->w = w;
  job->kind = kind;
  job->items = items;
  job->dst_dir = g_strdup (dst_dir);
  job->new_name = g_strdup (new_name);
  job->context.cancellable = g_cancellable_new ();
  job->context.overwrite = overwrite;
  job->context.progress = job_progress;
  job->context.user_data = job;
  g_mutex_init (&job->lock);

  job->dialog = gtk_dialog_new_with_buttons (
      job_title (kind), GTK_WINDOW (w->window),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Interrompi", GTK_RESPONSE_CANCEL, NULL);
  job->label = gtk_label_new ("");
  job->bar = gtk_progress_bar_new ();
  gtk_label_set_xalign (GTK_LABEL (job->label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (job->label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_widget_set_size_request (job->label, 420, -1);

  content = gtk_dialog_get_content_area (GTK_DIALOG (job->dialog));
  g_object_set (content, "margin", 12, "spacing", 8, NULL);
  gtk_box_pack_start (GTK_BOX (content), job->label, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (content), job->bar, FALSE, FALSE, 0);
  gtk_widget_show_all (content);

  g_signal_connect (job->dialog, "response", G_CALLBACK (on_job_response),
                    job);
  g_signal_connect (job->dialog, "delete-event",
                    G_CALLBACK (on_job_delete_event), job);

  w->busy = TRUE;
  job->thread = g_thread_new ("mc-job", job_thread, job);
  g_timeout_add (100, job_tick, job);
}

/* ---- copy and move ------------------------------------------------------ */

/* The last part of a location, as a file name. */
static gchar *
uri_basename (const gchar *uri)
{
  const gchar *slash = strrchr (uri, '/');
  gchar       *name = g_uri_unescape_string (slash != NULL ? slash + 1 : uri,
                                             NULL);

  return name != NULL ? name : g_strdup (slash != NULL ? slash + 1 : uri);
}

/* Works out where the items go from what the user typed. An existing folder
 * receives them under their own names. Anything else is, for a single
 * item, a new name in a folder that exists ("copy as"). */
static gboolean
resolve_destination (const gchar *dest_uri, guint n_items, gchar **dst_dir,
                     gchar **new_name, GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (dest_uri);
  McEntry     *entry = vfs->stat (dest_uri, NULL, NULL);
  gchar       *parent;
  McEntry     *parent_entry;

  *dst_dir = NULL;
  *new_name = NULL;

  if (entry != NULL && entry->is_dir)
    {
      mc_entry_free (entry);
      *dst_dir = g_strdup (dest_uri);
      return TRUE;
    }
  mc_entry_free (entry);

  parent = vfs->get_parent (dest_uri);
  parent_entry = parent != NULL ? vfs->stat (parent, NULL, NULL) : NULL;
  if (n_items != 1 || parent_entry == NULL || !parent_entry->is_dir)
    {
      mc_entry_free (parent_entry);
      g_free (parent);
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY,
                           "La destinazione non è una cartella che esiste");
      return FALSE;
    }
  mc_entry_free (parent_entry);
  *dst_dir = parent;
  *new_name = uri_basename (dest_uri);
  return TRUE;
}

static void
transfer (McWindow *w, gboolean move)
{
  GPtrArray     *items = mc_panel_get_selection (active_panel (w));
  const gchar   *dst_location = mc_panel_get_location (other_panel (w));
  const McEntry *first;
  gchar         *message, *shown, *typed, *dest_uri, *first_name;
  gchar         *dst_dir = NULL, *new_name = NULL;
  GError        *error = NULL;
  gboolean       overwrite = FALSE;
  guint          conflicts = 0;
  guint          i;

  if (items->len == 0 || dst_location == NULL)
    {
      g_ptr_array_unref (items);
      return;
    }

  first = g_ptr_array_index (items, 0);
  first_name = g_filename_display_name (first->name);
  message = items->len == 1
      ? g_strdup_printf ("%s «%s» in:", move ? "Sposta" : "Copia", first_name)
      : g_strdup_printf ("%s %u elementi in:", move ? "Sposta" : "Copia",
                         items->len);
  shown = mc_vfs_for_uri (dst_location)->display_name (dst_location);
  typed = ask_text (w, move ? "Sposta" : "Copia", message, shown,
                    move ? "_Sposta" : "_Copia");
  g_free (first_name);
  g_free (message);
  g_free (shown);
  if (typed == NULL)
    {
      g_ptr_array_unref (items);
      return;
    }

  dest_uri = mc_vfs_uri_from_input (typed);
  g_free (typed);
  if (dest_uri == NULL ||
      !resolve_destination (dest_uri, items->len, &dst_dir, &new_name, &error))
    {
      show_error (w, move ? "Impossibile spostare" : "Impossibile copiare",
                  error != NULL ? error->message : NULL);
      g_clear_error (&error);
      g_free (dest_uri);
      g_ptr_array_unref (items);
      return;
    }
  g_free (dest_uri);

  /* Asked once, before starting, for everything that is already there. */
  for (i = 0; i < items->len; i++)
    {
      const McEntry *item = g_ptr_array_index (items, i);

      if (mc_op_exists (dst_dir, new_name != NULL ? new_name : item->name))
        conflicts++;
    }
  if (conflicts > 0)
    {
      gchar *question = g_strdup_printf (
          conflicts == 1 ? "%u elemento esiste già nella destinazione"
                         : "%u elementi esistono già nella destinazione",
          conflicts);
      gint   response = ask_choice (
          w, question,
          "Le cartelle con lo stesso nome vengono unite. I file con lo "
          "stesso nome si possono saltare o sovrascrivere.",
          "A_nnulla", GTK_RESPONSE_CANCEL,
          "_Sovrascrivi", GTK_RESPONSE_YES,
          "Sa_lta", GTK_RESPONSE_NO, NULL);

      g_free (question);
      if (response != GTK_RESPONSE_YES && response != GTK_RESPONSE_NO)
        {
          g_free (dst_dir);
          g_free (new_name);
          g_ptr_array_unref (items);
          return;
        }
      overwrite = response == GTK_RESPONSE_YES;
    }

  job_start (w, move ? JOB_MOVE : JOB_COPY, items, dst_dir, new_name,
             overwrite);
  g_free (dst_dir);
  g_free (new_name);
}

/* ---- actions ------------------------------------------------------------ */

static void
on_copy (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow *w = user_data;

  if (!w->busy)
    transfer (w, FALSE);
}

static void
on_move (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow *w = user_data;

  if (!w->busy)
    transfer (w, TRUE);
}

static void
on_delete (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow  *w = user_data;
  GPtrArray *items;
  gchar     *question;

  if (w->busy)
    return;
  items = mc_panel_get_selection (active_panel (w));
  if (items->len == 0)
    {
      g_ptr_array_unref (items);
      return;
    }

  if (items->len == 1)
    {
      const McEntry *item = g_ptr_array_index (items, 0);
      gchar         *name = g_filename_display_name (item->name);

      question = g_strdup_printf (
          item->is_dir && !item->is_symlink
              ? "Eliminare la cartella «%s» con tutto il suo contenuto?"
              : "Eliminare «%s»?",
          name);
      g_free (name);
    }
  else
    question = g_strdup_printf ("Eliminare %u elementi?", items->len);

  if (ask_choice (w, question,
                  "L'eliminazione è definitiva: non passa dal cestino.",
                  "_Elimina", GTK_RESPONSE_YES,
                  "A_nnulla", GTK_RESPONSE_CANCEL, NULL) == GTK_RESPONSE_YES)
    job_start (w, JOB_DELETE, items, NULL, NULL, FALSE);
  else
    g_ptr_array_unref (items);
  g_free (question);
}

/* F7 and Shift+F4: something new in the active panel's folder. */
static void
create_item (McWindow *w, gboolean folder)
{
  const gchar *location = mc_panel_get_location (active_panel (w));
  GError      *error = NULL;
  gchar       *name;
  gboolean     ok;

  if (w->busy || location == NULL)
    return;
  name = ask_text (w, folder ? "Nuova cartella" : "Nuovo file",
                   folder ? "Nome della nuova cartella:"
                          : "Nome del nuovo file:",
                   NULL, "_Crea");
  if (name == NULL)
    return;

  ok = folder ? mc_op_make_directory (location, name, &error)
              : mc_op_create_file (location, name, &error);
  if (ok)
    {
      reload_both (w);
      mc_panel_select_name (active_panel (w), name);
    }
  else
    {
      show_error (w, folder ? "Impossibile creare la cartella"
                            : "Impossibile creare il file",
                  error->message);
      g_error_free (error);
    }
  g_free (name);
}

static void
on_make_directory (GSimpleAction *action, GVariant *parameter,
                   gpointer user_data)
{
  create_item (user_data, TRUE);
}

static void
on_new_file (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  create_item (user_data, FALSE);
}

static void
on_rename (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow      *w = user_data;
  GPtrArray     *items;
  const McEntry *item;
  GError        *error = NULL;
  gchar         *old_name, *new_name;

  if (w->busy)
    return;
  items = mc_panel_get_selection (active_panel (w));
  if (items->len != 1)
    {
      if (items->len > 1)
        show_error (w, "Si rinomina un elemento alla volta", NULL);
      g_ptr_array_unref (items);
      return;
    }
  item = g_ptr_array_index (items, 0);

  old_name = g_filename_display_name (item->name);
  new_name = ask_text (w, "Rinomina", "Nuovo nome:", old_name, "_Rinomina");
  if (new_name != NULL && !g_str_equal (new_name, old_name))
    {
      if (mc_op_rename (item->uri, new_name, &error))
        {
          reload_both (w);
          mc_panel_select_name (active_panel (w), new_name);
        }
      else
        {
          show_error (w, "Impossibile rinominare", error->message);
          g_error_free (error);
        }
    }
  g_free (new_name);
  g_free (old_name);
  g_ptr_array_unref (items);
}

/* The file commands "view" and "edit" work on: the one under the cursor. */
static McEntry *
single_file (McWindow *w)
{
  GPtrArray *items = mc_panel_get_selection (active_panel (w));
  McEntry   *entry = NULL;

  if (items->len == 1 && !((McEntry *) g_ptr_array_index (items, 0))->is_dir)
    entry = mc_entry_copy (g_ptr_array_index (items, 0));
  g_ptr_array_unref (items);
  return entry;
}

/* Opens a file with the program the desktop associates to it. */
static void
open_with_default (McWindow *w, const McEntry *entry)
{
  GError *error = NULL;

  if (!g_app_info_launch_default_for_uri (entry->uri, NULL, &error))
    {
      show_error (w, "Impossibile aprire il file", error->message);
      g_error_free (error);
    }
}

static void
on_view (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow *w = user_data;
  McEntry  *entry = single_file (w);

  if (entry != NULL)
    open_with_default (w, entry);
  mc_entry_free (entry);
}

/* F4: the editor of the settings, which is given the path of a local file
 * and the location of any other. Without that program, the default one. */
static void
on_edit (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow    *w = user_data;
  McEntry     *entry = single_file (w);
  const gchar *editor = settings_get ()->editor;
  gchar       *program;

  if (entry == NULL)
    return;

  program = editor != NULL ? g_find_program_in_path (editor) : NULL;
  if (program == NULL)
    open_with_default (w, entry);
  else
    {
      GFile  *file = g_file_new_for_uri (entry->uri);
      gchar  *path = g_file_get_path (file);
      gchar  *argv[] = { program, path != NULL ? path : entry->uri, NULL };
      GError *error = NULL;

      if (!g_spawn_async (NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL,
                          &error))
        {
          show_error (w, "Impossibile avviare l'editor", error->message);
          g_error_free (error);
        }
      g_free (path);
      g_object_unref (file);
      g_free (program);
    }
  mc_entry_free (entry);
}

static void
on_refresh (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  reload_both (user_data);
}

static void
on_go_up (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  mc_panel_go_up (active_panel (user_data));
}

static void
on_go_home (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);

  mc_panel_set_location (active_panel (user_data), home);
  g_free (home);
}

static void
on_focus_path (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  mc_panel_focus_path (active_panel (user_data));
}

/* Ctrl+U: the two panels trade folders. */
static void
on_swap (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow *w = user_data;
  gchar    *left = g_strdup (mc_panel_get_location (w->panels[0]));
  gchar    *right = g_strdup (mc_panel_get_location (w->panels[1]));

  if (left != NULL && right != NULL)
    {
      mc_panel_set_location (w->panels[0], right);
      mc_panel_set_location (w->panels[1], left);
    }
  g_free (left);
  g_free (right);
}

/* Alt+I: the other panel shows the folder of this one. */
static void
on_same_folder (GSimpleAction *action, GVariant *parameter,
                gpointer user_data)
{
  McWindow    *w = user_data;
  const gchar *location = mc_panel_get_location (active_panel (w));

  if (location != NULL)
    mc_panel_set_location (other_panel (w), location);
}

static void
on_select_all (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  mc_panel_select_all (active_panel (user_data));
}

/* ---- plugin actions ----------------------------------------------------- */

/* Hands a plugin's action the selection of the active panel: to run it
 * (`activate`), or to ask whether it applies. */
static gboolean
with_selection (McWindow *w, const McAction *action, gboolean activate)
{
  GPtrArray  *items = mc_panel_get_selection (active_panel (w));
  McSelection selection = {
    mc_panel_get_location (active_panel (w)),
    (const McEntry *const *) items->pdata,
    items->len,
    GTK_WINDOW (w->window),
  };
  gboolean    result = TRUE;

  if (activate)
    action->activate (&selection, action->user_data);
  else if (action->applies != NULL)
    result = action->applies (&selection, action->user_data);

  g_ptr_array_unref (items);
  return result;
}

static void
on_plugin_action (GSimpleAction *simple, GVariant *parameter,
                  gpointer user_data)
{
  McWindow       *w = user_data;
  const McAction *action =
      mc_plugins_find_action (g_variant_get_string (parameter, NULL));

  if (action != NULL && !w->busy)
    with_selection (w, action, TRUE);
}

static const GActionEntry window_actions[] = {
  { "view", on_view },
  { "edit", on_edit },
  { "copy", on_copy },
  { "move", on_move },
  { "make-directory", on_make_directory },
  { "new-file", on_new_file },
  { "rename", on_rename },
  { "delete", on_delete },
  { "refresh", on_refresh },
  { "go-up", on_go_up },
  { "go-home", on_go_home },
  { "focus-path", on_focus_path },
  { "swap", on_swap },
  { "same-folder", on_same_folder },
  { "select-all", on_select_all },
  { "plugin-action", on_plugin_action, "s" },
};

/* ---- what the panels ask ------------------------------------------------ */

static void
on_panel_focused (McPanel *panel, gpointer user_data)
{
  McWindow *w = user_data;

  w->active = panel == w->panels[1] ? 1 : 0;
  mc_panel_set_active (w->panels[0], w->active == 0);
  mc_panel_set_active (w->panels[1], w->active == 1);
}

/* Enter on a file: a plugin may open it like a folder (an archive);
 * otherwise it goes to the program the desktop associates to it. */
static void
on_file_activated (McPanel *panel, const McEntry *entry, gpointer user_data)
{
  McWindow *w = user_data;
  gchar    *inside = mc_vfs_enter (entry);

  if (inside != NULL)
    {
      mc_panel_set_location (panel, inside);
      g_free (inside);
    }
  else
    open_with_default (w, entry);
}

static gboolean
on_panel_key (McPanel *panel, GdkEventKey *event, gpointer user_data)
{
  McWindow *w = user_data;

  switch (event->keyval)
    {
    case GDK_KEY_Tab:
    case GDK_KEY_ISO_Left_Tab:
      mc_panel_grab_focus (other_panel (w));
      return TRUE;

    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete:
      g_action_group_activate_action (G_ACTION_GROUP (w->window), "delete",
                                      NULL);
      return TRUE;

    default:
      return FALSE;
    }
}

static void
drop_context_menu (McWindow *w)
{
  if (w->context_menu == NULL)
    return;
  gtk_widget_destroy (w->context_menu);
  g_object_unref (w->context_menu);
  w->context_menu = NULL;
}

static void
on_context_menu (McPanel *panel, const GdkEvent *event, gpointer user_data)
{
  McWindow        *w = user_data;
  const GPtrArray *actions = mc_plugins_get_actions ();
  GMenu           *menu = g_menu_new ();
  GMenu           *section;
  guint            i;

  section = g_menu_new ();
  g_menu_append (section, "Apri", "win.view");
  g_menu_append (section, "Modifica", "win.edit");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  section = g_menu_new ();
  g_menu_append (section, "Copia…", "win.copy");
  g_menu_append (section, "Sposta…", "win.move");
  g_menu_append (section, "Rinomina…", "win.rename");
  g_menu_append (section, "Elimina…", "win.delete");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  section = g_menu_new ();
  g_menu_append (section, "Nuova cartella…", "win.make-directory");
  g_menu_append (section, "Nuovo file…", "win.new-file");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  /* What the plugins offer for this selection. */
  section = g_menu_new ();
  for (i = 0; i < actions->len; i++)
    {
      const McAction *action = g_ptr_array_index (actions, i);

      if (with_selection (w, action, FALSE))
        {
          GMenuItem *item = g_menu_item_new (action->label, NULL);

          g_menu_item_set_action_and_target (item, "win.plugin-action", "s",
                                             action->id);
          g_menu_append_item (section, item);
          g_object_unref (item);
        }
    }
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  /* A menu cannot go when it closes, because its item is activated after
   * that: it goes when the next one is made. */
  drop_context_menu (w);
  w->context_menu = gtk_menu_new_from_model (G_MENU_MODEL (menu));
  g_object_ref_sink (w->context_menu);
  g_object_unref (menu);
  gtk_menu_attach_to_widget (GTK_MENU (w->context_menu), w->window, NULL);

  if (event != NULL)
    gtk_menu_popup_at_pointer (GTK_MENU (w->context_menu), event);
  else
    gtk_menu_popup_at_widget (GTK_MENU (w->context_menu),
                              mc_panel_get_widget (panel),
                              GDK_GRAVITY_CENTER, GDK_GRAVITY_CENTER, NULL);
}

/* ---- the window --------------------------------------------------------- */

static void
mc_window_free (gpointer data)
{
  McWindow *w = data;

  drop_context_menu (w);
  mc_panel_free (w->panels[0]);
  mc_panel_free (w->panels[1]);
  g_free (w);
}

static gboolean
on_delete_event (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  McWindow *w = user_data;
  Settings *settings = settings_get ();

  /* A job in progress has its own way to be stopped. */
  if (w->busy)
    return TRUE;

  if (!gtk_window_is_maximized (GTK_WINDOW (w->window)))
    gtk_window_get_size (GTK_WINDOW (w->window), &settings->width,
                         &settings->height);
  g_free (settings->left);
  g_free (settings->right);
  settings->left = g_strdup (mc_panel_get_location (w->panels[0]));
  settings->right = g_strdup (mc_panel_get_location (w->panels[1]));
  return FALSE;
}

/* The row of function keys at the bottom, as in Midnight Commander. */
static GtkWidget *
build_key_bar (void)
{
  static const struct {
    const gchar *label;
    const gchar *action;
  } keys[] = {
    { "F2 Rinomina", "win.rename" },
    { "F3 Apri", "win.view" },
    { "F4 Modifica", "win.edit" },
    { "F5 Copia", "win.copy" },
    { "F6 Sposta", "win.move" },
    { "F7 Nuova cartella", "win.make-directory" },
    { "F8 Elimina", "win.delete" },
    { "F10 Esci", "app.quit" },
  };
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gsize      i;

  gtk_style_context_add_class (gtk_widget_get_style_context (box),
                               "mc-keybar");
  gtk_box_set_homogeneous (GTK_BOX (box), TRUE);
  for (i = 0; i < G_N_ELEMENTS (keys); i++)
    {
      GtkWidget *button = gtk_button_new_with_label (keys[i].label);

      gtk_actionable_set_action_name (GTK_ACTIONABLE (button), keys[i].action);
      gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
      /* The keyboard focus stays in the panels. */
      gtk_widget_set_can_focus (button, FALSE);
      gtk_box_pack_start (GTK_BOX (box), button, TRUE, TRUE, 0);
    }
  return box;
}

static void
open_initial (McPanel *panel, const gchar *uri)
{
  if (uri != NULL)
    mc_panel_set_location (panel, uri);

  /* The folder of last time may be gone. */
  if (mc_panel_get_location (panel) == NULL)
    {
      gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);

      mc_panel_set_location (panel, home);
      g_free (home);
    }
}

GtkWidget *
mc_window_new (GtkApplication *app)
{
  static const McPanelCallbacks callbacks_template = {
    on_file_activated, on_panel_focused, on_context_menu, on_panel_key, NULL
  };
  McWindow        *w = g_new0 (McWindow, 1);
  Settings        *settings = settings_get ();
  McPanelCallbacks callbacks = callbacks_template;
  GtkWidget       *box, *paned;

  w->window = gtk_application_window_new (app);
  g_object_set_data_full (G_OBJECT (w->window), WINDOW_DATA_KEY, w,
                          mc_window_free);
  gtk_window_set_title (GTK_WINDOW (w->window), "Manzolo Commander");
  gtk_window_set_default_size (GTK_WINDOW (w->window), settings->width,
                               settings->height);

  callbacks.user_data = w;
  w->panels[0] = mc_panel_new (&callbacks);
  w->panels[1] = mc_panel_new (&callbacks);

  paned = gtk_paned_new (GTK_ORIENTATION_HORIZONTAL);
  gtk_paned_pack1 (GTK_PANED (paned), mc_panel_get_widget (w->panels[0]),
                   TRUE, FALSE);
  gtk_paned_pack2 (GTK_PANED (paned), mc_panel_get_widget (w->panels[1]),
                   TRUE, FALSE);
  gtk_paned_set_position (GTK_PANED (paned), settings->width / 2);

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_pack_start (GTK_BOX (box), paned, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box),
                      gtk_separator_new (GTK_ORIENTATION_HORIZONTAL),
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), build_key_bar (), FALSE, FALSE, 0);
  gtk_container_add (GTK_CONTAINER (w->window), box);

  g_action_map_add_action_entries (G_ACTION_MAP (w->window), window_actions,
                                   G_N_ELEMENTS (window_actions), w);
  g_signal_connect (w->window, "delete-event", G_CALLBACK (on_delete_event),
                    w);

  mc_window_apply_settings (w->window);
  open_initial (w->panels[0], settings->left);
  open_initial (w->panels[1], settings->right);

  gtk_widget_show_all (box);
  mc_panel_grab_focus (w->panels[0]);
  on_panel_focused (w->panels[0], w);
  return w->window;
}

void
mc_window_apply_settings (GtkWidget *window)
{
  McWindow *w = get_data (window);

  if (w == NULL)
    return;
  mc_panel_set_show_hidden (w->panels[0], settings_get ()->show_hidden);
  mc_panel_set_show_hidden (w->panels[1], settings_get ()->show_hidden);
}

void
mc_window_refresh (GtkWidget *window)
{
  McWindow *w = get_data (window);

  if (w != NULL)
    reload_both (w);
}

gpointer
mc_window_get_panel (GtkWidget *window, gint side)
{
  McWindow *w = get_data (window);

  return w != NULL ? w->panels[side == 1 ? 1 : 0] : NULL;
}

gboolean
mc_window_is_busy (GtkWidget *window)
{
  McWindow *w = get_data (window);

  return w != NULL && w->busy;
}
