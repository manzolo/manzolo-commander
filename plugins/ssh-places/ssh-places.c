/* ssh-places.c - Go > SSH Places, using GIO or a local sshfs mount; or, built
 * with SSH_BUILTIN as on Windows, the SFTP of the plugin itself. */
#include <mc-plugin.h>
#include "ssh-places-core.h"
#ifdef SSH_BUILTIN
#include "../sftp/sftp-core.h"
#endif

#include <string.h>

#include "../plugin-i18n.h"

static const McHostApi *host;
static GtkWidget *open_dialog;

enum { SAVE = 1, REMOVE, CONNECT, UNMOUNT };

typedef struct {
  GtkWidget *dialog, *combo, *name, *hostname, *user, *port, *folder;
  GtkWidget *grid, *problem, *key;
  GtkWindow *parent;
  GPtrArray *places;
  gchar *path;
  GCancellable *cancel;
  SshPlace *pending;
  gchar *uri;
  gboolean busy, closed, unmounting, held;
#ifdef SSH_BUILTIN
  SftpAnswer answer;
  gchar *fingerprint;
#endif
  guint timer;          /* the clock of a connection */
  gboolean timed_out;
} PlacesDialog;

/* How long a server gets to answer, a question to the person (a password,
 * its key) not counted. As in the panels. */
static guint
answer_timeout_ms (void)
{
  const gchar *test = g_getenv ("MC_TEST_ANSWER_TIMEOUT_MS");

  return test != NULL ? (guint) g_ascii_strtoull (test, NULL, 10) : 15000;
}

static gboolean
on_timeout (gpointer data)
{
  PlacesDialog *d = data;

  d->timer = 0;
  d->timed_out = TRUE;
  if (d->cancel != NULL)
    g_cancellable_cancel (d->cancel);
  return G_SOURCE_REMOVE;
}

static void
clock_start (PlacesDialog *d)
{
  if (d->timer == 0)
    d->timer = g_timeout_add (answer_timeout_ms (), on_timeout, d);
}

static void
clock_stop (PlacesDialog *d)
{
  if (d->timer != 0)
    g_source_remove (d->timer);
  d->timer = 0;
}

#ifdef SSH_BUILTIN
static gboolean
place_connected (const SshPlace *p)
{
  gchar   *uri = ssh_place_uri (p);
  gboolean there = sftp_is_connected (uri);

  g_free (uri);
  return there;
}
#else
/* The GVfs connection already there for this place, if any: its host,
 * user and port the same. Read from the volume monitor, without asking
 * the server anything. */
static GMount *
gvfs_mount_for (const SshPlace *p)
{
  GVolumeMonitor *monitor = g_volume_monitor_get ();
  GList          *mounts = g_volume_monitor_get_mounts (monitor);
  GMount         *found = NULL;

  for (GList *l = mounts; l != NULL && found == NULL; l = l->next)
    {
      GFile *root = g_mount_get_root (l->data);
      gchar *uri = g_file_get_uri (root);
      GUri  *parsed = g_uri_parse (uri, G_URI_FLAGS_NONE, NULL);

      if (parsed != NULL && g_strcmp0 (g_uri_get_scheme (parsed), "sftp") == 0 &&
          g_ascii_strcasecmp (g_uri_get_host (parsed), p->host) == 0 &&
          g_strcmp0 (g_uri_get_user (parsed), p->user) == 0 &&
          (g_uri_get_port (parsed) == -1 ? 22 : (guint) g_uri_get_port (parsed)) == p->port)
        found = g_object_ref (l->data);
      if (parsed != NULL)
        g_uri_unref (parsed);
      g_free (uri);
      g_object_unref (root);
    }
  g_list_free_full (mounts, g_object_unref);
  g_object_unref (monitor);
  return found;
}

static gboolean
place_connected (const SshPlace *p)
{
  GMount  *mount;
  gboolean found;

  if (ssh_place_is_mounted (p))
    return TRUE;
  mount = gvfs_mount_for (p);
  found = mount != NULL;
  g_clear_object (&mount);
  return found;
}
#endif

static void
free_dialog (gpointer data)
{
  PlacesDialog *d = data;

  clock_stop (d);
  g_ptr_array_unref (d->places);
  g_free (d->path);
  g_free (d->uri);
#ifdef SSH_BUILTIN
  g_free (d->fingerprint);
#endif
  ssh_place_free (d->pending);
  g_clear_object (&d->cancel);
  g_object_unref (d->parent);
  g_free (d);
}

static void
closed (GtkWidget *widget, gpointer data)
{
  PlacesDialog *d = data;

  d->closed = TRUE;
  open_dialog = NULL;
  if (d->cancel != NULL)
    g_cancellable_cancel (d->cancel);
}

static SshPlace *
read_fields (PlacesDialog *d)
{
  SshPlace *p = g_new0 (SshPlace, 1);

  p->name = g_strdup (gtk_entry_get_text (GTK_ENTRY (d->name)));
  p->host = g_strdup (gtk_entry_get_text (GTK_ENTRY (d->hostname)));
  p->user = g_strdup (gtk_entry_get_text (GTK_ENTRY (d->user)));
  p->folder = g_strdup (gtk_entry_get_text (GTK_ENTRY (d->folder)));
  p->port = gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (d->port));
  p->key = g_strstrip (g_strdup (gtk_entry_get_text (GTK_ENTRY (d->key))));
  return p;
}

/* Already connected: Connect only opens it, and says so. */
static void
connect_label (PlacesDialog *d, gboolean connected)
{
  gtk_button_set_label (GTK_BUTTON (gtk_dialog_get_widget_for_response (
      GTK_DIALOG (d->dialog), CONNECT)), connected ? _("_Open") : _("_Connect"));
}

static void
show_connected (PlacesDialog *d, gboolean connected)
{
  connect_label (d, connected);
  gtk_label_set_text (GTK_LABEL (d->problem),
                      connected ? _("Already connected: Open shows it.") : "");
}

static void
selected (GtkComboBox *combo, gpointer data)
{
  PlacesDialog *d = data;
  gint index = gtk_combo_box_get_active (combo) - 1;
  SshPlace fresh = { "", "", (gchar *) g_get_user_name (), "/", 22, NULL };
  SshPlace *p = index >= 0 && (guint) index < d->places->len
                   ? d->places->pdata[index] : &fresh;

  gtk_entry_set_text (GTK_ENTRY (d->name), p->name);
  gtk_entry_set_text (GTK_ENTRY (d->hostname), p->host);
  gtk_entry_set_text (GTK_ENTRY (d->user), p->user);
  gtk_entry_set_text (GTK_ENTRY (d->folder), p->folder);
  gtk_spin_button_set_value (GTK_SPIN_BUTTON (d->port), p->port);
  gtk_entry_set_text (GTK_ENTRY (d->key), p->key != NULL ? p->key : "");
  gtk_dialog_set_response_sensitive (GTK_DIALOG (d->dialog), REMOVE, index >= 0);
  show_connected (d, index >= 0 && place_connected (p));
}

static void
fill_list (PlacesDialog *d, gint selected_index)
{
  gtk_combo_box_text_remove_all (GTK_COMBO_BOX_TEXT (d->combo));
  gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (d->combo), _("New connection"));
  for (guint i = 0; i < d->places->len; i++)
    gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (d->combo),
                                    ((SshPlace *) d->places->pdata[i])->name);
  gtk_combo_box_set_active (GTK_COMBO_BOX (d->combo), selected_index + 1);
}

static SshPlace *
copy_place (const SshPlace *p)
{
  SshPlace *copy = g_new0 (SshPlace, 1);

  copy->name = g_strdup (p->name);
  copy->host = g_strdup (p->host);
  copy->user = g_strdup (p->user);
  copy->folder = g_strdup (p->folder);
  copy->port = p->port;
  copy->key = g_strdup (p->key);
  return copy;
}

/* Which key each saved server wants, so that a bookmark or a path typed gets
 * in as Connect does. */
static void
remember_keys (GPtrArray *places)
{
#ifdef SSH_BUILTIN
  for (guint i = 0; i < places->len; i++)
    {
      const SshPlace *p = places->pdata[i];
      gchar          *uri = ssh_place_uri (p);

      if (p->key != NULL && *p->key != '\0')
        sftp_set_key (uri, p->key);
      g_free (uri);
    }
#endif
}

static void
save_fields (PlacesDialog *d, gboolean remove)
{
  gint index = gtk_combo_box_get_active (GTK_COMBO_BOX (d->combo)) - 1;
  GPtrArray *next = g_ptr_array_new_with_free_func ((GDestroyNotify) ssh_place_free);
  SshPlace *p = remove ? NULL : read_fields (d);
  GError *error = NULL;

  for (guint i = 0; i < d->places->len; i++)
    if ((gint) i != index)
      g_ptr_array_add (next, copy_place (d->places->pdata[i]));
  if (p != NULL)
    g_ptr_array_add (next, p);
  if (ssh_places_save (d->path, next, &error))
    {
      g_ptr_array_unref (d->places);
      d->places = next;
      remember_keys (next);
      fill_list (d, remove ? -1 : (gint) next->len - 1);
      gtk_label_set_text (GTK_LABEL (d->problem), remove ? _("Connection removed. Any active mount stays connected.")
                                                       : _("Connection saved. No password is stored."));
    }
  else
    {
      gtk_label_set_text (GTK_LABEL (d->problem), error->message);
      g_clear_error (&error);
      g_ptr_array_unref (next);
    }
}

static void
set_busy (PlacesDialog *d, gboolean busy)
{
  d->busy = busy;
  gtk_widget_set_sensitive (d->grid, !busy);
  for (gint response = SAVE; response <= UNMOUNT; response++)
    gtk_dialog_set_response_sensitive (GTK_DIALOG (d->dialog), response, !busy);
  if (!busy)
    gtk_dialog_set_response_sensitive (GTK_DIALOG (d->dialog), REMOVE,
        gtk_combo_box_get_active (GTK_COMBO_BOX (d->combo)) > 0);
  gtk_button_set_label (GTK_BUTTON (gtk_dialog_get_widget_for_response (
      GTK_DIALOG (d->dialog), GTK_RESPONSE_CLOSE)), busy ? _("_Cancel") : _("_Close"));
}

static void
finished (PlacesDialog *d, GError *error)
{
  gboolean connected = error == NULL && !d->unmounting;

  if (d->timed_out && error != NULL && d->pending != NULL)
    {
      gchar *text = g_strdup_printf (_("%s did not answer in %u seconds."),
                                     d->pending->host,
                                     (answer_timeout_ms () + 999) / 1000);

      g_clear_error (&error);
      g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, text);
      g_free (text);
    }
  if (!d->closed)
    {
      set_busy (d, FALSE);
      gtk_label_set_text (GTK_LABEL (d->problem), error != NULL ? error->message :
          d->unmounting ? _("Disconnected.") : _("Connected."));
      if (error == NULL && d->unmounting)
        connect_label (d, FALSE);
      if (error == NULL && !d->unmounting)
        host->open_location (d->parent, d->uri);
    }
  g_clear_error (&error);
  ssh_place_free (d->pending);
  d->pending = NULL;
  g_clear_pointer (&d->uri, g_free);
  g_clear_object (&d->cancel);
  clock_stop (d);
  if (d->held)
    {
      d->held = FALSE;
      g_application_release (g_application_get_default ());
    }
  /* Connected: the panel is there, the dialog has nothing more to do. */
  if (connected && !d->closed)
    gtk_widget_destroy (d->dialog);
}

#ifdef SSH_BUILTIN
static void
sftp_work (GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  PlacesDialog *d = data;
  GError       *error = NULL;

  if (d->unmounting)
    {
      sftp_disconnect (d->uri);
      d->answer = SFTP_CONNECTED;
    }
  else
    d->answer = sftp_connect (d->uri, NULL, &d->fingerprint, cancel, &error);
  if (error != NULL)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

/* The one question there is no way around: is it the right computer? */
static gboolean
ask_trust (PlacesDialog *d)
{
  GtkWidget *ask = gtk_message_dialog_new (
      GTK_WINDOW (d->dialog), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
      _("“%s” is a server never seen before"), d->pending->host);
  gint       answer;

  gtk_message_dialog_format_secondary_text (
      GTK_MESSAGE_DIALOG (ask),
      _("Its key is\n%s\n\nIf who keeps the server gave you a key, it must be "
        "this one. It will be remembered: if one day it is another, there "
        "will be no connection."), d->fingerprint);
  gtk_widget_set_name (ask, "ssh-trust");
  gtk_dialog_add_buttons (GTK_DIALOG (ask), _("_Cancel"), GTK_RESPONSE_CANCEL,
                          _("_Trust It"), GTK_RESPONSE_YES, NULL);
  gtk_dialog_set_default_response (GTK_DIALOG (ask), GTK_RESPONSE_CANCEL);
  answer = gtk_dialog_run (GTK_DIALOG (ask));
  if (answer != GTK_RESPONSE_NONE)
    gtk_widget_destroy (ask);
  return answer == GTK_RESPONSE_YES;
}

static void start_sftp (PlacesDialog *d);

static void
sftp_done (GObject *source, GAsyncResult *result, gpointer data)
{
  PlacesDialog *d = data;
  GError       *error = NULL;

  clock_stop (d);
  g_task_propagate_boolean (G_TASK (result), &error);
  if (d->answer == SFTP_NEW_SERVER && !d->closed)
    {
      g_clear_error (&error);
      if (!ask_trust (d) || d->closed)
        g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                             _("Not connected."));
      else if (sftp_trust (d->uri, d->fingerprint, &error))
        {
          start_sftp (d);
          return;
        }
    }
  /* The panel asks for the password, when it goes there. */
  else if (d->answer == SFTP_ASKS_PASSWORD)
    g_clear_error (&error);
  finished (d, error);
}

static void
start_sftp (PlacesDialog *d)
{
  GTask *task = g_task_new (d->dialog, d->cancel, sftp_done, d);

  g_clear_pointer (&d->fingerprint, g_free);
  d->answer = SFTP_FAILED;
  d->timed_out = FALSE;
  clock_start (d);
  g_task_set_check_cancellable (task, FALSE);
  g_task_set_task_data (task, d, NULL);
  g_task_run_in_thread (task, sftp_work);
  g_object_unref (task);
}

static void
connect_place (PlacesDialog *d, gboolean unmounting)
{
  GError   *error = NULL;
  SshPlace *p = read_fields (d);

  if (ssh_place_validate (p, &error) && unmounting)
    {
      SshPlace top = *p;
      gchar   *uri, *plain;

      top.folder = (gchar *) "/";
      uri = ssh_place_uri (&top);
      /* The same server, written without its usual port. */
      plain = g_str_has_suffix (uri, ":22/")
                  ? g_strndup (uri, strlen (uri) - 4) : g_strdup (uri);
      if (!host->leave_location (d->parent, uri) ||
          !host->leave_location (d->parent, plain))
        g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_BUSY,
                             _("The panels could not leave this location, or a file operation is still running."));
      g_free (plain);
      g_free (uri);
    }
  if (error != NULL)
    {
      gtk_label_set_text (GTK_LABEL (d->problem), error->message);
      g_clear_error (&error);
      ssh_place_free (p);
      return;
    }
  g_free (d->uri);
  d->uri = ssh_place_uri (p);
  if (!unmounting)
    sftp_set_key (d->uri, p->key);
  d->pending = p;
  d->unmounting = unmounting;
  d->cancel = g_cancellable_new ();
  set_busy (d, TRUE);
  gtk_label_set_text (GTK_LABEL (d->problem),
                      unmounting ? _("Disconnecting…") : _("Connecting…"));
  if (g_application_get_default () != NULL)
    {
      g_application_hold (g_application_get_default ());
      d->held = TRUE;
    }
  start_sftp (d);
}
#else
static void
sshfs_work (GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  PlacesDialog *d = data;
  GError *error = NULL;
  gchar *uri = NULL;

  if (d->unmounting)
    {
      if (ssh_place_unmount (d->pending, cancel, &error))
        uri = g_strdup ("");
    }
  else
    uri = ssh_place_mount (d->pending, cancel, &error);
  if (uri != NULL)
    g_task_return_pointer (task, uri, g_free);
  else
    g_task_return_error (task, error);
}

static void
sshfs_done (GObject *source, GAsyncResult *result, gpointer data)
{
  PlacesDialog *d = data;
  GError *error = NULL;

  g_free (d->uri);
  d->uri = g_task_propagate_pointer (G_TASK (result), &error);
  finished (d, error);
}

static void
start_sshfs (PlacesDialog *d)
{
  GTask *task = g_task_new (d->dialog, d->cancel, sshfs_done, d);

  /* The worker reports cancellation after its cleanup, without losing success. */
  g_task_set_check_cancellable (task, FALSE);
  g_task_set_task_data (task, d, NULL);
  g_task_run_in_thread (task, sshfs_work);
  g_object_unref (task);
}

/* GTK may offer a remember option; always send NEVER back to the backend. */
static void
never_save (GObject *op, GParamSpec *pspec, gpointer data)
{
  if (g_mount_operation_get_password_save (G_MOUNT_OPERATION (op)) != G_PASSWORD_SAVE_NEVER)
    g_mount_operation_set_password_save (G_MOUNT_OPERATION (op), G_PASSWORD_SAVE_NEVER);
}

/* Remove the remember choices before GTK builds its password dialog. */
static void
ask_password (GMountOperation *op, const gchar *message, const gchar *user,
              const gchar *domain, GAskPasswordFlags flags, gpointer data)
{
  if ((flags & G_ASK_PASSWORD_SAVING_SUPPORTED) != 0)
    {
      g_signal_stop_emission_by_name (op, "ask-password");
      g_signal_emit_by_name (op, "ask-password", message, user, domain,
                             flags & ~G_ASK_PASSWORD_SAVING_SUPPORTED);
    }
}

static GMountOperation *
mount_operation (PlacesDialog *d)
{
  GMountOperation *op = gtk_mount_operation_new (GTK_WINDOW (d->dialog));

  g_signal_connect (op, "ask-password", G_CALLBACK (ask_password), NULL);
  g_signal_connect_swapped (op, "ask-password", G_CALLBACK (clock_stop), d);
  g_signal_connect_swapped (op, "ask-question", G_CALLBACK (clock_stop), d);
  g_signal_connect_swapped (op, "reply", G_CALLBACK (clock_start), d);
  g_signal_connect (op, "notify::password-save", G_CALLBACK (never_save), NULL);
  return op;
}

static void
mounted (GObject *source, GAsyncResult *result, gpointer data)
{
  PlacesDialog *d = data;
  GError *error = NULL;

  if (!g_file_mount_enclosing_volume_finish (G_FILE (source), result, &error))
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED))
        g_clear_error (&error);
      else if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED) && !d->closed)
        {
          /* Some GVfs installs advertise SFTP but lack its executable. */
          g_clear_error (&error);
          if (ssh_backend_choose (NULL) == SSH_BACKEND_SSHFS)
            {
              start_sshfs (d);
              g_object_unref (d->dialog);
              return;
            }
          g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
              _("SSH folders need the GVfs SFTP backend (gvfs-backends) or sshfs. Neither is available."));
        }
    }
  else
    host->connection_opened (d->uri);
  finished (d, error);
  g_object_unref (d->dialog);
}

static void
unmounted (GObject *source, GAsyncResult *result, gpointer data)
{
  PlacesDialog *d = data;
  GError *error = NULL;

  g_mount_unmount_with_operation_finish (G_MOUNT (source), result, &error);
  finished (d, error);
  g_object_unref (d->dialog);
}

static void
found_mount (GObject *source, GAsyncResult *result, gpointer data)
{
  PlacesDialog *d = data;
  GError *error = NULL;
  GMount *mount = g_file_find_enclosing_mount_finish (G_FILE (source), result, &error);

  if (mount != NULL && !d->closed)
    {
      GFile *root = g_mount_get_root (mount);
      gchar *uri = g_file_get_uri (root);

      if (host->leave_location (d->parent, uri))
        {
          GMountOperation *op = mount_operation (d);

          g_mount_unmount_with_operation (mount, G_MOUNT_UNMOUNT_NONE, op,
                                          d->cancel, unmounted, d);
          g_object_unref (op);
        }
      else
        g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_BUSY,
                             _("The panels could not leave this location, or a file operation is still running."));
      g_free (uri);
      g_object_unref (root);
    }
  if (mount == NULL || error != NULL || d->closed)
    {
      finished (d, error);
      g_object_unref (d->dialog);
    }
  g_clear_object (&mount);
}

static void
connect_place (PlacesDialog *d, gboolean unmounting)
{
  GError *error = NULL;
  SshPlace *p = read_fields (d);
  SshBackend backend = ssh_backend_choose (g_vfs_get_supported_uri_schemes (g_vfs_get_default ()));

  if (!ssh_place_validate (p, &error))
    goto failed;
  /* Already connected: just show it. */
  if (!unmounting && place_connected (p))
    {
      gchar *uri = ssh_place_is_mounted (p) ? NULL : ssh_place_uri (p);

      if (uri == NULL)
        {
          gchar *path = ssh_place_mountpoint (p, NULL);

          uri = path != NULL ? g_filename_to_uri (path, NULL, NULL) : NULL;
          g_free (path);
        }
      if (uri != NULL)
        host->open_location (d->parent, uri);
      g_free (uri);
      ssh_place_free (p);
      gtk_widget_destroy (d->dialog);
      return;
    }
  /* Existing sshfs mounts can still be removed after GVfs is installed. */
  if (unmounting && ssh_place_is_mounted (p))
    backend = SSH_BACKEND_SSHFS;
  /* GVfs cannot be told which key. */
  else if (!unmounting && *p->key != '\0' &&
           (backend = ssh_backend_choose (NULL)) == SSH_BACKEND_NONE)
    {
      g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
          _("To use a chosen key sshfs must be installed. Or name the key in ~/.ssh/config, that GVfs reads too, and leave it empty here."));
      goto failed;
    }
  if (backend == SSH_BACKEND_NONE)
    {
      g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
          _("SSH folders need the GVfs SFTP backend (gvfs-backends) or sshfs. Neither is available."));
      goto failed;
    }
  d->uri = ssh_place_uri (p);
  if (backend == SSH_BACKEND_SSHFS && unmounting)
    {
      gchar *path = ssh_place_mountpoint (p, &error);
      gchar *uri = path != NULL ? g_filename_to_uri (path, NULL, &error) : NULL;

      if (uri != NULL && !host->leave_location (d->parent, uri))
        g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_BUSY,
                             _("The panels could not leave this location, or a file operation is still running."));
      g_free (path);
      g_free (uri);
      if (error != NULL)
        { g_clear_pointer (&d->uri, g_free); goto failed; }
    }
  d->pending = p;
  d->unmounting = unmounting;
  d->cancel = g_cancellable_new ();
  set_busy (d, TRUE);
  gtk_label_set_text (GTK_LABEL (d->problem), unmounting ? _("Disconnecting…") :
      backend == SSH_BACKEND_GVFS ? _("Connecting through GVfs…") : _("Connecting through sshfs; trying keys and the SSH agent first…"));
  if (g_application_get_default () != NULL)
    {
      g_application_hold (g_application_get_default ());
      d->held = TRUE;
    }
  if (backend == SSH_BACKEND_SSHFS)
    start_sshfs (d);
  else
    {
      GFile *file = g_file_new_for_uri (d->uri);

      g_object_ref (d->dialog);
      if (unmounting)
        g_file_find_enclosing_mount_async (file, G_PRIORITY_DEFAULT, d->cancel, found_mount, d);
      else
        {
          GMountOperation *op = mount_operation (d);

          d->timed_out = FALSE;
          clock_start (d);
          g_file_mount_enclosing_volume (file, G_MOUNT_MOUNT_NONE, op, d->cancel, mounted, d);
          g_object_unref (op);
        }
      g_object_unref (file);
    }
  return;
failed:
  gtk_label_set_text (GTK_LABEL (d->problem), error->message);
  g_clear_error (&error);
  ssh_place_free (p);
}
#endif

static void
response (GtkDialog *dialog, gint id, gpointer data)
{
  PlacesDialog *d = data;

  if (d->busy)
    { g_cancellable_cancel (d->cancel); return; }
  switch (id)
    {
    case SAVE: save_fields (d, FALSE); break;
    case REMOVE: save_fields (d, TRUE); break;
    case CONNECT: connect_place (d, FALSE); break;
    case UNMOUNT: connect_place (d, TRUE); break;
    default: gtk_widget_destroy (GTK_WIDGET (dialog)); break;
    }
}

static GtkWidget *
field (PlacesDialog *d, const gchar *label, const gchar *name, gint row)
{
  GtkWidget *entry = gtk_entry_new ();
  GtkWidget *caption = gtk_label_new (label);

  gtk_widget_set_name (entry, name);
  gtk_label_set_xalign (GTK_LABEL (caption), 1.0);
  gtk_grid_attach (GTK_GRID (d->grid), caption, 0, row, 1, 1);
  gtk_grid_attach (GTK_GRID (d->grid), entry, 1, row, 1, 1);
  return entry;
}

static void
choose_key (GtkButton *button, gpointer data)
{
  PlacesDialog *d = data;
  GtkWidget    *chooser = gtk_file_chooser_dialog_new (
      _("Choose a Private Key"), GTK_WINDOW (d->dialog),
      GTK_FILE_CHOOSER_ACTION_OPEN, _("_Cancel"), GTK_RESPONSE_CANCEL,
      _("_Open"), GTK_RESPONSE_ACCEPT, NULL);
  const gchar  *now = gtk_entry_get_text (GTK_ENTRY (d->key));
  gchar        *usual = g_build_filename (g_get_home_dir (), ".ssh", NULL);

  gtk_file_chooser_set_show_hidden (GTK_FILE_CHOOSER (chooser), TRUE);
  if (*now == '\0' || !gtk_file_chooser_set_filename (GTK_FILE_CHOOSER (chooser),
                                                     now))
    gtk_file_chooser_set_current_folder (GTK_FILE_CHOOSER (chooser), usual);
  if (gtk_dialog_run (GTK_DIALOG (chooser)) == GTK_RESPONSE_ACCEPT)
    {
      gchar *path = gtk_file_chooser_get_filename (GTK_FILE_CHOOSER (chooser));

      if (path != NULL)
        gtk_entry_set_text (GTK_ENTRY (d->key), path);
      g_free (path);
    }
  gtk_widget_destroy (chooser);
  g_free (usual);
}

static void
activate (const McSelection *selection, gpointer data)
{
  PlacesDialog *d;
  GtkWidget *area, *label;
  GError *error = NULL;

  if (open_dialog != NULL)
    { gtk_window_present (GTK_WINDOW (open_dialog)); return; }
  d = g_new0 (PlacesDialog, 1);
  d->parent = g_object_ref (selection->window);
  d->path = ssh_places_path ();
  d->places = ssh_places_load (d->path, &error);
  if (d->places == NULL)
    {
      host->show_message (d->parent, _("Cannot read SSH connections"), error->message);
      g_clear_error (&error);
      g_object_unref (d->parent);
      g_free (d->path);
      g_free (d);
      return;
    }
  d->dialog = gtk_dialog_new_with_buttons (_("SSH Places"), d->parent,
      GTK_DIALOG_DESTROY_WITH_PARENT, _("_Close"), GTK_RESPONSE_CLOSE,
      _("_Remove"), REMOVE, _("_Save"), SAVE, _("_Disconnect"), UNMOUNT,
      _("_Connect"), CONNECT, NULL);
  open_dialog = d->dialog;
  gtk_widget_set_name (d->dialog, "ssh-places");
  gtk_window_set_default_size (GTK_WINDOW (d->dialog), 560, -1);
  area = gtk_dialog_get_content_area (GTK_DIALOG (d->dialog));
  g_object_set (area, "margin", 12, "spacing", 10, NULL);
  d->grid = gtk_grid_new ();
  g_object_set (d->grid, "row-spacing", 8, "column-spacing", 12, NULL);
  gtk_container_add (GTK_CONTAINER (area), d->grid);
  d->combo = gtk_combo_box_text_new ();
  gtk_widget_set_name (d->combo, "ssh-saved");
  gtk_grid_attach (GTK_GRID (d->grid), gtk_label_new (_("Saved connections:")), 0, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (d->grid), d->combo, 1, 0, 1, 1);
  d->name = field (d, _("Name:"), "ssh-name", 1);
  d->hostname = field (d, _("Host:"), "ssh-host", 2);
  d->user = field (d, _("User:"), "ssh-user", 3);
  d->folder = field (d, _("Remote folder:"), "ssh-folder", 4);
  d->port = gtk_spin_button_new_with_range (1, 65535, 1);
  gtk_widget_set_name (d->port, "ssh-port");
  gtk_grid_attach (GTK_GRID (d->grid), gtk_label_new (_("Port:")), 0, 5, 1, 1);
  gtk_grid_attach (GTK_GRID (d->grid), d->port, 1, 5, 1, 1);
  d->key = field (d, _("Private key:"), "ssh-key", 6);
  gtk_widget_set_hexpand (d->key, TRUE);
  gtk_entry_set_placeholder_text (GTK_ENTRY (d->key),
                                  _("Empty: the agent and the keys in .ssh"));
  {
    GtkWidget *choose = gtk_button_new_with_mnemonic (_("C_hoose…"));

    gtk_widget_set_name (choose, "ssh-choose-key");
    g_signal_connect (choose, "clicked", G_CALLBACK (choose_key), d);
    gtk_grid_attach (GTK_GRID (d->grid), choose, 2, 6, 1, 1);
  }
#ifdef SSH_BUILTIN
  label = gtk_label_new (_("Keys and the SSH agent are tried first. A password is asked for in the window, and forgotten when the connection is closed. Save keeps a connection for next time."));
#else
  label = gtk_label_new (_("Keys and the SSH agent are tried first. Passwords are requested by GVfs or an SSH prompt helper and are never saved. Save keeps a connection for next time."));
#endif
  gtk_label_set_line_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 65);
  gtk_container_add (GTK_CONTAINER (area), label);
  d->problem = gtk_label_new (NULL);
  gtk_widget_set_name (d->problem, "ssh-status");
  gtk_label_set_line_wrap (GTK_LABEL (d->problem), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (d->problem), 65);
  gtk_container_add (GTK_CONTAINER (area), d->problem);
  g_object_set_data_full (G_OBJECT (d->dialog), "ssh-places-data", d, free_dialog);
  g_signal_connect (d->combo, "changed", G_CALLBACK (selected), d);
  g_signal_connect (d->dialog, "response", G_CALLBACK (response), d);
  g_signal_connect (d->dialog, "destroy", G_CALLBACK (closed), d);
  fill_list (d, d->places->len > 0 ? 0 : -1);
  gtk_widget_show_all (d->dialog);
}

static const McAction action = {
  .id = "ssh-places.connect",
  .label = N_ ("SSH Places…"),
  .activate = activate,
};

#ifdef SSH_BUILTIN
MC_PLUGIN_DEFINE ("ssh-places", N_ ("Files of a server, over SSH"), "2.0")
#else
MC_PLUGIN_DEFINE ("ssh-places", N_ ("Saved SSH folders through GVfs or sshfs"), "1.0")
#endif
{
  plugin_translate = host_api->translate;
  host = host_api;
#ifdef SSH_BUILTIN
  host->register_vfs (sftp_vfs ());
  host->register_vfs_lock (sftp_vfs (), sftp_lock ());
  host->register_vfs_batch (sftp_vfs (), sftp_batch ());
  host->register_vfs_disconnect (sftp_vfs (), sftp_disconnect);
  {
    gchar     *path = ssh_places_path ();
    GPtrArray *places = ssh_places_load (path, NULL);

    if (places != NULL)
      {
        remember_keys (places);
        g_ptr_array_unref (places);
      }
    g_free (path);
  }
#endif
  host->register_menu_action (&action);
  return TRUE;
}
