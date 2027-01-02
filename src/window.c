/* window.c - the main window. See window.h. */
#include "window.h"

#include "app.h"

#include <gdk/gdkkeysyms.h>
#include <string.h>

#include "activity.h"
#include "bookmarks.h"
#include "drives.h"
#include "dirsize.h"
#include "dates.h"
#include "i18n.h"
#include "localcopy.h"
#include "operations.h"
#include "panel.h"
#include "pathbar.h"
#include "pathhints.h"
#include "plugin.h"
#include "preview.h"

#define MC_TOOL_ICON_SIZE 24
#define MC_PREVIEW_BOX_SHARE 0.4
#include "properties.h"
#include "remote.h"
#include "renamedialog.h"
#include "searchdialog.h"
#include "shortcuts.h"
#include "altmenu.h"
#include "settings.h"
#include "toolitems.h"
#include "sheet.h"
#include "syncdialog.h"
#include "shellpane.h"
#include "terminal.h"
#include "untrash.h"
#include "vfs.h"

#ifdef G_OS_WIN32
#include <windows.h>
#include <shellapi.h>
#include "winshell.h"
#endif

#define WINDOW_DATA_KEY "mc-window"

/* How many commands Ctrl+Z goes back through. */
#define UNDO_LIMIT 50

/* What Ctrl+Z takes back: a move to the wastebasket, or the new names of
 * many files. */
typedef struct {
  GPtrArray *uris;            /* gchar*, where the items were */
  gint64     since;           /* when it started, in seconds */
  gchar     *folder;          /* of the new names, or NULL */
  GPtrArray *renames;         /* McRenameStep*, the way back */
} Undo;

typedef struct {
  GtkWidget *window;
  McPanel   *panels[2];
  gint       active;          /* index of the panel commands start from */
  GtkWidget *context_menu;    /* the last one shown, kept until the next */
  gboolean   busy;            /* a job is running: no other command */

  /* Each side shows its panel, or the preview of the file under the cursor
   * of the other side (F9). */
  GtkWidget *sides[2];        /* GtkStack: "panel" and "preview" */
  McPreview *previews[2];
  GtkWidget *preview_kind[2];     /* round each preview, the lines a panel */
  GtkWidget *preview_file[2];     /* has: kind of file, name, size and date */
  GtkWidget *preview_details[2];
  GtkWidget *preview_close[3];    /* the third is the box's */
  gboolean   full;                /* the preview has the whole screen */
  gboolean   full_opened;         /* ... and was not there before */
  gboolean   full_was;            /* ... and the window had it already */
  GtkWidget *key_bar;

  GtkWidget *preview_split;   /* panels above, preview box below */
  GtkWidget *preview_frame;
  GtkWidget *preview_name;    /* the file's name in the box's header */
  GtkWidget *preview_viewport;
  McPreview *preview_box;     /* exists only while the box is shown */
  gboolean   restore_preview_height;

  /* The terminal under everything (F12): see shellpane.h. */
  GtkWidget *shell_split;     /* panels and preview above, the terminal below */
#ifdef G_OS_UNIX
  McShellPane *shell;         /* NULL until asked for */
  gchar       *shell_followed;    /* the folder it was last taken to */
  gboolean     shell_warned;      /* closing was refused once, and said */
#endif

  GPtrArray *bookmarks;       /* McBookmark*, as the bar shows them */
  GtkWidget *bookmark_bar;

  /* USB sticks, discs, network places: after the bookmarks. */
  GPtrArray      *drives;     /* McDrive*, as the bar shows them */
  GtkWidget      *drive_bar;
  GVolumeMonitor *monitor;
  GPtrArray      *requests;   /* DriveRequest*, asked for and not answered */
  GtkWidget      *bars;           /* the row of both, hidden with both off:
                                   * a GtkPaned that follows the panels' one */
  GtkWidget      *panels_paned;

  /* The focus went to another window of this program (Properties, a
   * question): coming back from it is not coming back from elsewhere. */
  gboolean        away_inside;
  GtkWidget      *away_window;    /* the one it went to, watched */
  guint           away_check;
  guint           focus_refreshes; /* for the tests */
  GtkWidget      *bookmark_scroller;
  GtkWidget      *drive_scroller;
  GtkWidget      *bookmark_strip;   /* each scroller between its two arrows */
  GtkWidget      *drive_strip;
  /* With one panel only: the same bookmarks and disks in a column. */
  GtkWidget      *places;         /* its scroller */
  GtkWidget      *places_box;
  GtkWidget      *places_split;   /* the column | the panels */
  gchar          *places_here;    /* the folder whose row is marked now */
  GtkWidget      *trash_badge;    /* its picture: empty or not */
  GFileMonitor   *trash_monitor;
  gboolean        trash_empty;    /* known to hold nothing */

  /* A short notice at the bottom, gone by itself after a few seconds. */
  GtkWidget *notice;          /* GtkRevealer */
  GtkWidget *notice_bar;      /* GtkInfoBar */
  GtkWidget *notice_label;
  guint      notice_timer;

  McActivity *activity;
  GtkWidget  *activity_box;
  GtkWidget  *activity_button;
  GtkWidget  *activity_latest;
  GtkWidget  *activity_alert;    /* a warning sign beside an error */
  GtkWidget  *activity_revealer;
  GtkTextBuffer *activity_buffer;
  guint       activity_timer;

  McSearchDialog *search;     /* made the first time it is asked for */

  GtkWidget  *toolbar;
  GtkWidget  *stage;          /* GtkOverlay: all that is under the toolbar */
  GQueue      undos;          /* Undo*, the last one first */
  GPtrArray  *copies;         /* McEntry*, opened from an archive */
  GHashTable *why_not;        /* action name → why it is off now */
} McWindow;

/* How a file is opened and an editor started: the tests put their own. */
static McLaunchHooks launch_hooks;

static void         update_commands (McWindow *w);
static void         count_trash (McWindow *w);
static gboolean     focus_places (McWindow *w);
static void         set_key_words (McWindow *w, const gchar *action,
                                   const gchar *label, const gchar *tip);
static gboolean     place_key (McWindow *w, GdkEventKey *event);
static const gchar *why_not_edit    (McWindow *w);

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

/* View > One Panel: the other one is out of sight, so nothing is to be
 * said of it, nor sent where it is. */
static gboolean
one_panel (void)
{
  return settings_get ()->single_panel;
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

/* ---- activity ----------------------------------------------------------- */

static gboolean
clear_activity_latest (gpointer user_data)
{
  McWindow *w = user_data;

  w->activity_timer = 0;
  gtk_label_set_text (GTK_LABEL (w->activity_latest), "");
  gtk_style_context_remove_class (
      gtk_widget_get_style_context (w->activity_latest), "mc-error");
  gtk_widget_hide (w->activity_alert);
  return G_SOURCE_REMOVE;
}

static void
stop_activity_timer (McWindow *w)
{
  if (w->activity_timer != 0)
    g_source_remove (w->activity_timer);
  w->activity_timer = 0;
}

static void
refresh_activity (McWindow *w)
{
  GString *text = g_string_new (NULL);
  guint    i;

  for (i = 0; i < mc_activity_count (w->activity); i++)
    {
      if (i > 0)
        g_string_append_c (text, '\n');
      g_string_append (text, mc_activity_get (w->activity, i));
    }
  gtk_text_buffer_set_text (w->activity_buffer, text->str, -1);
  g_string_free (text, TRUE);
}

void
mc_window_log_activity (GtkWidget *window, const gchar *message)
{
  McWindow *w = get_data (window);

  if (w == NULL || gtk_widget_in_destruction (window))
    return;
  mc_activity_add (w->activity, message);
  /* Keeping history while hidden costs no layout or painting work. */
  if (!gtk_widget_get_visible (w->activity_box))
    return;
  refresh_activity (w);
  gtk_label_set_text (GTK_LABEL (w->activity_latest),
                      mc_activity_get (w->activity,
                                       mc_activity_count (w->activity) - 1));
  /* An error says so: in red, with a sign. The messages of a failure all
   * start with "Error —" or say what "stopped". */
  {
    gboolean error = g_str_has_prefix (message, _("Error")) ||
                     strstr (message, _(" stopped: ")) != NULL;
    GtkStyleContext *style = gtk_widget_get_style_context (w->activity_latest);

    if (error)
      gtk_style_context_add_class (style, "mc-error");
    else
      gtk_style_context_remove_class (style, "mc-error");
    gtk_widget_set_visible (w->activity_alert, error);
  }
  stop_activity_timer (w);
  w->activity_timer = g_timeout_add_seconds (5, clear_activity_latest, w);
}

static void G_GNUC_PRINTF (2, 3)
log_activity (McWindow *w, const gchar *format, ...)
{
  va_list args;
  gchar  *text;

  va_start (args, format);
  text = g_strdup_vprintf (format, args);
  va_end (args);
  mc_window_log_activity (w->window, text);
  g_free (text);
}

static void
on_activity_toggled (GtkToggleButton *button, gpointer user_data)
{
  McWindow *w = user_data;

  gboolean open = gtk_toggle_button_get_active (button);

  gtk_revealer_set_reveal_child (GTK_REVEALER (w->activity_revealer), open);
  gtk_image_set_from_icon_name (
      GTK_IMAGE (gtk_button_get_image (GTK_BUTTON (button))),
      open ? "pan-down-symbolic" : "pan-end-symbolic", GTK_ICON_SIZE_MENU);
}

static GtkWidget *
build_activity (McWindow *w)
{
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *scroller = gtk_scrolled_window_new (NULL, NULL);
  GtkWidget *view = gtk_text_view_new ();

  w->activity = mc_activity_new ();
  w->activity_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 3);
  gtk_widget_set_name (w->activity_box, "activity-log");
  gtk_style_context_add_class (gtk_widget_get_style_context (w->activity_box),
                               "mc-activity");
  w->activity_button = gtk_toggle_button_new_with_label (_("Activity Log"));
  gtk_widget_set_tooltip_text (w->activity_button, _("Show or hide recent activity"));
  gtk_widget_set_can_focus (w->activity_button, FALSE);
  /* Flat, with an arrow that says whether the log is open. */
  gtk_button_set_relief (GTK_BUTTON (w->activity_button), GTK_RELIEF_NONE);
  gtk_button_set_image (GTK_BUTTON (w->activity_button),
                        gtk_image_new_from_icon_name ("pan-end-symbolic",
                                                      GTK_ICON_SIZE_MENU));
  gtk_button_set_always_show_image (GTK_BUTTON (w->activity_button), TRUE);
  w->activity_alert = gtk_image_new_from_icon_name ("dialog-warning-symbolic",
                                                    GTK_ICON_SIZE_MENU);
  gtk_style_context_add_class (gtk_widget_get_style_context (w->activity_alert),
                               "mc-error");
  gtk_widget_set_name (w->activity_alert, "activity-alert");
  w->activity_latest = gtk_label_new ("");
  gtk_widget_set_name (w->activity_latest, "activity-latest");
  gtk_label_set_xalign (GTK_LABEL (w->activity_latest), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (w->activity_latest), PANGO_ELLIPSIZE_END);
  gtk_box_pack_start (GTK_BOX (header), w->activity_button, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (header), w->activity_alert, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (header), w->activity_latest, TRUE, TRUE, 0);
  w->activity_revealer = gtk_revealer_new ();
  gtk_revealer_set_transition_type (GTK_REVEALER (w->activity_revealer),
                                    GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
  gtk_revealer_set_transition_duration (GTK_REVEALER (w->activity_revealer), 180);
  gtk_text_view_set_editable (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (view), FALSE);
  w->activity_buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request (scroller, -1, 120);
  gtk_style_context_add_class (gtk_widget_get_style_context (scroller), "mc-log");
  gtk_container_add (GTK_CONTAINER (scroller), view);
  gtk_container_add (GTK_CONTAINER (w->activity_revealer), scroller);
  gtk_box_pack_start (GTK_BOX (w->activity_box), header, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (w->activity_box), w->activity_revealer,
                      FALSE, FALSE, 0);
  gtk_widget_show_all (w->activity_box);
  gtk_widget_hide (w->activity_alert);
  gtk_widget_set_no_show_all (w->activity_alert, TRUE);
  gtk_widget_set_no_show_all (w->activity_box, TRUE);
  gtk_widget_hide (w->activity_box);
  g_signal_connect (w->activity_button, "toggled",
                    G_CALLBACK (on_activity_toggled), w);
  g_signal_connect_swapped (w->activity_box, "destroy",
                            G_CALLBACK (stop_activity_timer), w);
  return w->activity_box;
}

static void
apply_activity_setting (McWindow *w)
{
  gboolean on = settings_get ()->activity_log && !w->full;

  if (on == gtk_widget_get_visible (w->activity_box))
    return;
  if (on)
    refresh_activity (w);
  else
    {
      stop_activity_timer (w);
      clear_activity_latest (w);
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (w->activity_button), FALSE);
    }
  gtk_widget_set_visible (w->activity_box, on);
}

/* ---- notices ------------------------------------------------------------ */

#define NOTICE_SECONDS 5

static gboolean
on_notice_timeout (gpointer user_data)
{
  McWindow *w = user_data;

  w->notice_timer = 0;
  gtk_revealer_set_reveal_child (GTK_REVEALER (w->notice), FALSE);
  return G_SOURCE_REMOVE;
}

static void
on_notice_response (GtkInfoBar *bar, gint response, gpointer user_data)
{
  McWindow *w = user_data;

  if (w->notice_timer != 0)
    g_source_remove (w->notice_timer);
  on_notice_timeout (w);
}

/* Says something at the bottom of the window, for a few seconds: what is
 * being done, or why it cannot be. */
static void G_GNUC_PRINTF (3, 4)
notify (McWindow *w, GtkMessageType type, const gchar *format, ...)
{
  va_list args;
  gchar  *text;

  va_start (args, format);
  text = g_strdup_vprintf (format, args);
  va_end (args);
  if (type == GTK_MESSAGE_ERROR)
    log_activity (w, _("Error — %s"), text);
  gtk_label_set_text (GTK_LABEL (w->notice_label), text);
  gtk_info_bar_set_message_type (GTK_INFO_BAR (w->notice_bar), type);
  gtk_revealer_set_reveal_child (GTK_REVEALER (w->notice), TRUE);
  if (w->notice_timer != 0)
    g_source_remove (w->notice_timer);
  w->notice_timer = g_timeout_add_seconds (NOTICE_SECONDS, on_notice_timeout,
                                           w);
  g_free (text);
}

/* A command that could not be done: a notice, not a dialog to dismiss. */
static void
show_error (McWindow *w, const gchar *summary, const gchar *detail)
{
  if (detail != NULL)
    notify (w, GTK_MESSAGE_ERROR, "%s: %s", summary, detail);
  else
    notify (w, GTK_MESSAGE_ERROR, "%s", summary);
}

/* ---- dialogs ------------------------------------------------------------ */

static void       paint_tool_icon (GtkWidget *image);
static GtkWidget *sheet_icon (const gchar *name);

/* The drawing of a command, as in the toolbar; a warning sign if NULL. */
GtkWidget *
mc_window_tool_icon (const gchar *name)
{
  return sheet_icon (name);
}

static GtkWidget *
sheet_icon (const gchar *name)
{
  GtkWidget *image;

  if (name == NULL)
    {
      image = gtk_image_new_from_icon_name ("dialog-warning",
                                            GTK_ICON_SIZE_LARGE_TOOLBAR);
      return image;
    }
  image = gtk_image_new ();
  g_object_set_data (G_OBJECT (image), "mc-icon", (gpointer) name);
  g_signal_connect (image, "style-updated", G_CALLBACK (paint_tool_icon), NULL);
  paint_tool_icon (image);
  return image;
}

static McSheet *
sheet_new (McWindow *w, const gchar *icon, const gchar *title,
           const gchar *detail)
{
  return mc_sheet_new (GTK_OVERLAY (w->stage), sheet_icon (icon), title,
                       detail);
}

static gboolean
is_asking (McWindow *w)
{
  return mc_sheet_shown (GTK_OVERLAY (w->stage)) != NULL;
}

static void
sheet_add_text (McSheet *sheet, const gchar *text)
{
  GtkWidget *line = gtk_label_new (text);

  gtk_widget_set_name (line, "sheet-text");
  gtk_label_set_xalign (GTK_LABEL (line), 0);
  gtk_label_set_line_wrap (GTK_LABEL (line), TRUE);
  gtk_label_set_line_wrap_mode (GTK_LABEL (line), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars (GTK_LABEL (line), 62);
  gtk_box_pack_start (GTK_BOX (mc_sheet_get_body (sheet)), line, FALSE, FALSE,
                      6);
}

/* A question with named answers: (label, response) pairs, NULL at the end.
 * The last one is the default. `about` is what it is asked of, or NULL.
 * Returns the response chosen. */
static gint
ask_choice (McWindow *w, const gchar *icon, const gchar *question,
            const gchar *about, const gchar *text, ...)
{
  McSheet     *sheet = sheet_new (w, icon, question, about);
  const gchar *label;
  gint         response;
  va_list      args;

  if (text != NULL)
    sheet_add_text (sheet, text);
  va_start (args, text);
  while ((label = va_arg (args, const gchar *)) != NULL)
    {
      response = va_arg (args, gint);
      mc_sheet_add_answer (sheet, label, response);
    }
  va_end (args);
  response = mc_sheet_run (sheet, NULL);
  mc_sheet_free (sheet);
  return response;
}

/* What went wrong halfway through a long operation stays until read. */
static void
show_error_dialog (McWindow *w, const gchar *summary, const gchar *detail)
{
  if (is_asking (w))
    show_error (w, summary, detail);
  else
    ask_choice (w, NULL, summary, NULL, detail, _("Close"), GTK_RESPONSE_CANCEL,
                NULL);
}

/* Is it one of those taken out of an archive to be opened? */
static gboolean
is_a_copy (McWindow *w, const McEntry *entry)
{
  guint i;

  for (i = 0; i < w->copies->len; i++)
    if (g_str_equal (((McEntry *) g_ptr_array_index (w->copies, i))->uri,
                     entry->uri))
      return TRUE;
  return FALSE;
}

/* ---- jobs: copy, move and delete in a worker thread ---------------------- */

typedef enum {
  JOB_COPY, JOB_MOVE, JOB_DELETE, JOB_TRASH, JOB_EMPTY_TRASH, JOB_SYNC,
  JOB_FETCH
} JobKind;

/* What to do with a file that had to be copied to this disk first. */
typedef void (*WithFile) (McWindow *w, const McEntry *entry, gpointer data);

typedef struct {
  McWindow   *w;
  JobKind     kind;
  McEntry    *copy;           /* JOB_FETCH: what it made, and for whom */
  WithFile    then;
  gpointer    then_data;
  GDestroyNotify then_free;
  GPtrArray  *items;          /* McEntry*, what to work on */
  GPtrArray  *copies;         /* McSyncCopy*, one for each: the comparison's */
  gchar      *dst_dir;        /* copy and move: the folder to put them in */
  gchar      *new_name;       /* a single item under another name, or NULL */
  GPtrArray  *names;          /* or a name for each item (NULL: its own) */
  McOpContext context;
  GError     *error;
  guint       stopped_at;     /* the item the error came with */
  GThread    *thread;

  /* Written by the worker, read by the window: under the lock. */
  GMutex      lock;
  gchar      *current;
  gboolean    finished;

  GtkWidget  *dialog;
  GtkWidget  *label;
  GtkWidget  *bar;
  gint64      since;
  guint       ticks;
  guint64     bytes_total;   /* what a copy or a move has to write, measured
                              * first in the worker; 0 while unknown */
  gdouble     shown_fraction;
} Job;

static const gchar *
job_title (JobKind kind)
{
  switch (kind)
    {
    case JOB_COPY:
    case JOB_SYNC:
      return _("Copying");
    case JOB_MOVE:
      return _("Moving");
    case JOB_FETCH:
      return _("Taking out of the archive");
    case JOB_TRASH:
      return _("Moving to the wastebasket");
    case JOB_EMPTY_TRASH:
      return _("Emptying the wastebasket");
    default:
      return _("Deleting");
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

  if (job->kind == JOB_EMPTY_TRASH)
    mc_op_empty_trash (&job->context, &job->error);
  /* A copy, or a move that may become one: how much there is to write,
   * for a bar that says how far it is. */
  if (job->kind == JOB_COPY || job->kind == JOB_MOVE ||
      job->kind == JOB_SYNC)
    {
      guint64 total = 0;

      for (i = 0; i < job->items->len; i++)
        {
          const McEntry *item = g_ptr_array_index (job->items, i);
          McDirSize      size = { 0 };

          if (!item->is_dir || item->is_symlink)
            total += item->size;
          else if (mc_dir_size (item->uri, &size, job->context.cancellable, NULL))
            total += size.bytes;
        }
      g_mutex_lock (&job->lock);
      job->bytes_total = total;
      g_mutex_unlock (&job->lock);
    }
  mc_op_begin (&job->context);
  for (i = 0; i < job->items->len && job->error == NULL; i++)
    {
      job->stopped_at = i;
      const McEntry *item = g_ptr_array_index (job->items, i);
      const gchar   *name = job->names != NULL
                                ? g_ptr_array_index (job->names, i)
                                : job->new_name;

      switch (job->kind)
        {
        case JOB_COPY:
          mc_op_copy (item->uri, job->dst_dir, name, &job->context,
                      &job->error);
          break;
        case JOB_MOVE:
          mc_op_move (item->uri, job->dst_dir, name, &job->context,
                      &job->error);
          break;
        case JOB_DELETE:
          mc_op_delete (item->uri, &job->context, &job->error);
          break;
        case JOB_TRASH:
          mc_op_trash (item->uri, &job->context, &job->error);
          break;
        case JOB_SYNC:
          mc_sync_copy_run (g_ptr_array_index (job->copies, i), &job->context,
                            &job->error);
          break;
        case JOB_FETCH:
          job->copy = mc_local_copy_make (item, job->context.cancellable,
                                          &job->error);
          break;
        case JOB_EMPTY_TRASH:
          break;
        }
    }
  mc_op_end (&job->context, job->error == NULL,
             job->error == NULL ? &job->error : NULL);

  g_mutex_lock (&job->lock);
  job->finished = TRUE;
  g_mutex_unlock (&job->lock);
  return NULL;
}

static void
job_free (Job *job)
{
  g_ptr_array_unref (job->items);
  if (job->then_free != NULL)
    job->then_free (job->then_data);
  g_clear_pointer (&job->copies, g_ptr_array_unref);
  g_object_unref (job->context.cancellable);
  g_clear_error (&job->error);
  g_mutex_clear (&job->lock);
  g_free (job->current);
  g_free (job->dst_dir);
  g_free (job->new_name);
  g_clear_pointer (&job->names, g_ptr_array_unref);
  g_free (job);
}

/* Only joined jobs reach here: counts and errors can no longer change. */
static void log_job_result_general (Job *job);

static void
log_job_result (Job *job)
{
  if (job->kind == JOB_FETCH)
    {
      if (job->error != NULL)
        log_activity (job->w, _("Error — Not taken out of the archive: %s"),
                      job->error->message);
      return;
    }
  if (job->kind == JOB_EMPTY_TRASH)
    {
      if (job->error != NULL)
        log_activity (job->w, _("Error — Emptying the wastebasket stopped: %s "
                      "(%u deleted)"), job->error->message,
                      job->context.files_done);
      else
        log_activity (job->w, _("Emptied the wastebasket: %u %s deleted for good"),
                      job->context.files_done,
                      job->context.files_done == 1 ? _("item") : _("items"));
      return;
    }
  if (job->kind == JOB_SYNC)
    {
      if (job->error != NULL)
        log_activity (job->w, _("Error — Making the folders equal stopped: %s "
                      "(%u copied)"), job->error->message,
                      job->context.files_done);
      else if (job->context.files_skipped > 0)
        log_activity (job->w, _("Made the two folders equal: %u %s copied, %u "
                      "left alone, changed since the comparison"),
                      job->context.files_done,
                      job->context.files_done == 1 ? _("file") : _("files"),
                      job->context.files_skipped);
      else
        log_activity (job->w, _("Made the two folders equal: %u %s copied"),
                      job->context.files_done,
                      job->context.files_done == 1 ? _("file") : _("files"));
      return;
    }
  if (job->kind == JOB_TRASH && job->error == NULL)
    {
      const McEntry *first = g_ptr_array_index (job->items, 0);
      gchar *parent = mc_vfs_for_uri (first->uri)->get_parent (first->uri);
      gchar *shown = parent != NULL
          ? mc_vfs_for_uri (parent)->display_name (parent)
          : g_strdup (first->uri);

      log_activity (job->w, _("Moved %u %s from %s to the wastebasket"),
                    job->items->len, job->items->len == 1 ? _("item") : _("items"),
                    shown);
      g_free (shown);
      g_free (parent);
      return;
    }
  log_job_result_general (job);
}

static void
log_job_result_general (Job *job)
{
  const gchar *verb = job->kind == JOB_COPY ? _("Copied")
                      : job->kind == JOB_MOVE ? _("Moved") : _("Deleted");
  const McEntry *first = g_ptr_array_index (job->items, 0);
  gchar *uri = job->dst_dir != NULL
      ? (job->new_name != NULL
          ? mc_vfs_for_uri (job->dst_dir)->get_child (job->dst_dir, job->new_name)
          : g_strdup (job->dst_dir))
      : mc_vfs_for_uri (first->uri)->get_parent (first->uri);
  gchar *shown = uri != NULL ? mc_vfs_for_uri (uri)->display_name (uri)
                              : g_strdup (first->uri);
  const gchar *where = job->kind == JOB_DELETE || job->kind == JOB_TRASH
                          ? _("from") : _("to");

  if (job->error != NULL)
    log_activity (job->w, _("%s — %s %s %s stopped: %s (%u completed, %u skipped)"),
                  g_error_matches (job->error, G_IO_ERROR, G_IO_ERROR_CANCELLED)
                      ? _("Cancelled") : _("Error"),
                  job_title (job->kind), where, shown, job->error->message,
                  job->context.files_done, job->context.files_skipped);
  else if (job->context.files_skipped > 0)
    log_activity (job->w, _("%s %s %s finished: %u completed, %u skipped"),
                  job_title (job->kind), where, shown,
                  job->context.files_done, job->context.files_skipped);
  else
    log_activity (job->w, "%s %u %s %s %s", verb, job->items->len,
                  job->items->len == 1 ? _("item") : _("items"), where, shown);
  g_free (shown);
  g_free (uri);
}

static Job *job_new   (McWindow *w, JobKind kind, GPtrArray *items);
static void job_begin (Job *job);
static void job_start (McWindow *w, JobKind kind, GPtrArray *items,
                       const gchar *dst_dir, const gchar *new_name,
                       GPtrArray *names, gboolean overwrite);

/* Some items could not go to the wastebasket (there is none where they
 * are): asks whether to delete them, and those after them, for good. */
static void
offer_delete_for_good (McWindow *w, Job *job)
{
  const McEntry *item = g_ptr_array_index (job->items, job->stopped_at);
  guint          left = job->items->len - job->stopped_at;
  gchar         *name = g_filename_display_name (item->name);
  gchar         *question = left == 1
      ? g_strdup_printf (_("“%s” cannot go to the wastebasket. Delete it for good?"),
                         name)
      : g_strdup_printf (_("“%s” and %u more cannot go to the wastebasket. "
                         "Delete them for good?"), name, left - 1);
  gchar         *detail = g_strdup_printf (_("%s. Deleted for good, they "
                                           "cannot be brought back."),
                                           job->error->message);

  if (ask_choice (w, "delete", question, NULL, detail,
                  _("Delete for Good"), GTK_RESPONSE_YES,
                  _("Cancel"), GTK_RESPONSE_CANCEL, NULL) == GTK_RESPONSE_YES)
    {
      GPtrArray *rest = g_ptr_array_new_with_free_func (
          (GDestroyNotify) mc_entry_free);
      guint      i;

      for (i = job->stopped_at; i < job->items->len; i++)
        g_ptr_array_add (rest, mc_entry_copy (g_ptr_array_index (job->items, i)));
      job_start (w, JOB_DELETE, rest, NULL, NULL, NULL, FALSE);
    }
  g_free (detail);
  g_free (question);
  g_free (name);
}

static void
undo_free (gpointer data)
{
  Undo *undo = data;

  g_clear_pointer (&undo->uris, g_ptr_array_unref);
  g_clear_pointer (&undo->renames, g_ptr_array_unref);
  g_free (undo->folder);
  g_free (undo);
}

static void
remember (McWindow *w, Undo *undo)
{
  g_queue_push_head (&w->undos, undo);
  if (g_queue_get_length (&w->undos) > UNDO_LIMIT)
    undo_free (g_queue_pop_tail (&w->undos));
}

/* The wastebasket was emptied: only the names can still go back. */
static void
forget_trashed (McWindow *w)
{
  GList *l = w->undos.head;

  while (l != NULL)
    {
      GList *next = l->next;
      Undo  *undo = l->data;

      if (undo->uris != NULL)
        {
          undo_free (undo);
          g_queue_delete_link (&w->undos, l);
        }
      l = next;
    }
}

/* What did go to the wastebasket can come back with Ctrl+Z: also when the
 * job stopped half way. Emptied, there is nothing to go back to. */
static void
remember_trashed (Job *job)
{
  McWindow *w = job->w;

  if (job->kind == JOB_EMPTY_TRASH && job->error == NULL)
    forget_trashed (w);
  if (job->kind == JOB_TRASH && job->context.files_done > 0)
    {
      Undo *trashed = g_new0 (Undo, 1);
      guint i;

      trashed->since = job->since;
      trashed->uris = g_ptr_array_new_with_free_func (g_free);
      for (i = 0; i < job->context.files_done; i++)
        {
          const McEntry *item = g_ptr_array_index (job->items, i);

          g_ptr_array_add (trashed->uris, g_strdup (item->uri));
        }
      remember (w, trashed);
    }
}

static void
job_finish (Job *job)
{
  McWindow *w = job->w;

  g_thread_join (job->thread);
  log_job_result (job);
  remember_trashed (job);
  if (job->kind == JOB_TRASH || job->kind == JOB_EMPTY_TRASH)
    count_trash (w);
  gtk_widget_destroy (job->dialog);
  w->busy = FALSE;
  reload_both (w);
  update_commands (w);

  if (job->kind == JOB_TRASH &&
      g_error_matches (job->error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
    offer_delete_for_good (w, job);
  else if (job->error != NULL &&
      !g_error_matches (job->error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    show_error_dialog (w, _("The operation stopped"), job->error->message);
  if (job->copy != NULL)
    {
      g_ptr_array_add (w->copies, job->copy);
      job->then (w, job->copy, job->then_data);
    }
  job_free (job);
}

/* The tests: what the bar shows, at each tick. */
static void (*job_observer) (gdouble fraction, const gchar *text);

void
mc_window_set_job_observer (void (*observer) (gdouble fraction,
                                              const gchar *text))
{
  job_observer = observer;
}

/* Ten times a second: what the worker is doing, and whether it is done. */
static gboolean
job_tick (gpointer user_data)
{
  Job     *job = user_data;
  gchar   *current, *amount;
  gboolean finished;
  guint64  total, done;
  gdouble  fraction;

  g_mutex_lock (&job->lock);
  current = g_strdup (job->current);
  finished = job->finished;
  total = job->bytes_total;
  g_mutex_unlock (&job->lock);
  /* Written by the worker without the lock, only ever growing. */
  done = __atomic_load_n (&job->context.bytes_done, __ATOMIC_RELAXED);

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
  amount = mc_op_describe_progress (done, total, &fraction);
  /* A move inside one disk writes nothing (it is a rename): no bytes, a
   * bar that pulses. */
  if (amount != NULL && done > 0)
    {
      /* Never backwards: a skipped file is not taken off. */
      if (fraction < job->shown_fraction)
        fraction = job->shown_fraction;
      job->shown_fraction = fraction;
      gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (job->bar), fraction);
      gtk_progress_bar_set_text (GTK_PROGRESS_BAR (job->bar), amount);
      gtk_progress_bar_set_show_text (GTK_PROGRESS_BAR (job->bar), TRUE);
      if (job_observer != NULL)
        job_observer (fraction, amount);
    }
  else
    gtk_progress_bar_pulse (GTK_PROGRESS_BAR (job->bar));
  g_free (amount);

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
  gtk_label_set_text (GTK_LABEL (job->label), _("Stopping…"));
}

static gboolean
on_job_delete_event (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  on_job_response (GTK_DIALOG (widget), GTK_RESPONSE_CANCEL, user_data);
  return TRUE;        /* it closes when the worker has stopped */
}

/* Takes ownership of `items`. */
static Job *
job_new (McWindow *w, JobKind kind, GPtrArray *items)
{
  Job       *job = g_new0 (Job, 1);
  GtkWidget *content;

  job->w = w;
  job->kind = kind;
  job->since = g_get_real_time () / G_USEC_PER_SEC;
  job->items = items;
  job->context.cancellable = g_cancellable_new ();
  job->context.progress = job_progress;
  job->context.user_data = job;
  g_mutex_init (&job->lock);

  job->dialog = gtk_dialog_new_with_buttons (
      job_title (kind), GTK_WINDOW (w->window),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      _("_Stop"), GTK_RESPONSE_CANCEL, NULL);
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
  return job;
}

static void
job_begin (Job *job)
{
  McWindow *w = job->w;

  w->busy = TRUE;
  update_commands (w);
  job->thread = g_thread_new ("mc-job", job_thread, job);
  g_timeout_add (100, job_tick, job);
}

/* Takes ownership of `items`. */
static void
job_start (McWindow *w, JobKind kind, GPtrArray *items, const gchar *dst_dir,
           const gchar *new_name, GPtrArray *names, gboolean overwrite)
{
  Job *job = job_new (w, kind, items);

  job->dst_dir = g_strdup (dst_dir);
  job->new_name = g_strdup (new_name);
  job->names = names;
  job->context.overwrite = overwrite;
  job_begin (job);
}

/* TRUE if `entry` is in an archive: a copy of it is made on this disk, and
 * given to `then`. Otherwise nothing is done, not even with `data`. */
static gboolean
fetch_first (McWindow *w, const McEntry *entry, WithFile then, gpointer data,
             GDestroyNotify free_data)
{
  GPtrArray *items;
  Job       *job;

  if (!mc_local_copy_needed (entry) || w->busy)
    return FALSE;
  items = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  g_ptr_array_add (items, mc_entry_copy (entry));
  job = job_new (w, JOB_FETCH, items);
  job->then = then;
  job->then_data = data;
  job->then_free = free_data;
  job_begin (job);
  return TRUE;
}

/* A small change, made at once; but in an archive, which is written again
 * whole, from a thread, with the window alive. */
typedef struct {
  void     (*work) (gpointer data);
  gpointer   data;
  GMainLoop *loop;
  GtkWidget *dialog;
  GtkWidget *bar;
  guint      ticks;
} Waiting;

static gboolean
waiting_over (gpointer user_data)
{
  g_main_loop_quit (((Waiting *) user_data)->loop);
  return G_SOURCE_REMOVE;
}

static gpointer
waiting_thread (gpointer user_data)
{
  Waiting *waiting = user_data;

  waiting->work (waiting->data);
  g_idle_add (waiting_over, waiting);
  return NULL;
}

static gboolean
waiting_tick (gpointer user_data)
{
  Waiting *waiting = user_data;

  gtk_progress_bar_pulse (GTK_PROGRESS_BAR (waiting->bar));
  if (++waiting->ticks == 4)
    gtk_widget_show (waiting->dialog);
  return G_SOURCE_CONTINUE;
}

static void
do_change (McWindow *w, const gchar *uri, void (*work) (gpointer data),
           gpointer data)
{
  Waiting   waiting = { work, data };
  GtkWidget *content, *label;
  GThread   *thread;
  guint      timer;

  if (mc_vfs_get_batch (mc_vfs_for_uri (uri)) == NULL)
    {
      work (data);
      return;
    }
  w->busy = TRUE;
  update_commands (w);
  waiting.loop = g_main_loop_new (NULL, FALSE);
  waiting.dialog = gtk_dialog_new ();
  gtk_window_set_title (GTK_WINDOW (waiting.dialog), _("Archive"));
  gtk_window_set_transient_for (GTK_WINDOW (waiting.dialog),
                                GTK_WINDOW (w->window));
  gtk_window_set_modal (GTK_WINDOW (waiting.dialog), TRUE);
  g_signal_connect (waiting.dialog, "delete-event", G_CALLBACK (gtk_true),
                    NULL);
  content = gtk_dialog_get_content_area (GTK_DIALOG (waiting.dialog));
  g_object_set (content, "margin", 12, "spacing", 8, NULL);
  label = gtk_label_new (_("Writing the archive…"));
  waiting.bar = gtk_progress_bar_new ();
  gtk_widget_set_size_request (waiting.bar, 420, -1);
  gtk_box_pack_start (GTK_BOX (content), label, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (content), waiting.bar, FALSE, FALSE, 0);
  gtk_widget_show_all (content);
  timer = g_timeout_add (100, waiting_tick, &waiting);
  thread = g_thread_new ("mc-change", waiting_thread, &waiting);
  g_main_loop_run (waiting.loop);
  g_thread_join (thread);
  g_source_remove (timer);
  gtk_widget_destroy (waiting.dialog);
  g_main_loop_unref (waiting.loop);
  w->busy = FALSE;
  update_commands (w);
}

typedef struct {
  enum { NEW_FOLDER, NEW_FILE, RENAME_ONE, RENAME_MANY } what;
  const gchar *uri;             /* of the folder; for RENAME_ONE, of the item */
  const gchar *name;
  GPtrArray   *steps;
  gboolean     ok;
  GError      *error;
} Change;

static void
make_change (gpointer data)
{
  Change *c = data;

  switch (c->what)
    {
    case NEW_FOLDER:
      c->ok = mc_op_make_directory (c->uri, c->name, &c->error);
      break;
    case NEW_FILE:
      c->ok = mc_op_create_file (c->uri, c->name, &c->error);
      break;
    case RENAME_ONE:
      c->ok = mc_op_rename (c->uri, c->name, &c->error);
      break;
    case RENAME_MANY:
      c->ok = mc_rename_apply (c->uri, c->steps, &c->error);
      break;
    }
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

/* ---- what is asked about, in a line ---------------------------------------- */

/* The small line under the question. What is in the folders is counted while
 * it is read. */
typedef struct {
  McSheet      *sheet;          /* not to be touched once cancelled */
  GCancellable *cancellable;
  gchar        *names;          /* "a.txt, b.txt and 3 more", or NULL */
  gchar        *from;           /* "from Desktop", or NULL */
  GPtrArray    *folders;        /* still to count: URIs */
  guint         next;
  guint         dirs, files;
  guint64       bytes;
  gboolean      partial;        /* something could not be read */
} About;

static void
about_free (About *a)
{
  g_object_unref (a->cancellable);
  g_free (a->names);
  g_free (a->from);
  g_ptr_array_unref (a->folders);
  g_free (a);
}

static void
join (GString *text, const gchar *part)
{
  if (part != NULL)
    g_string_append_printf (text, "%s%s", text->len > 0 ? " · " : "", part);
}

static gchar *
plural (guint n, const gchar *one, const gchar *many)
{
  return g_strdup_printf ("%u %s", n, n == 1 ? one : many);
}

static void
about_show (About *a)
{
  GString *text = g_string_new (a->names);
  gboolean counted = a->next >= a->folders->len;

  if (a->folders->len > 0 && counted)
    {
      gchar *dirs = plural (a->dirs, _("folder"), _("folders"));
      gchar *files = plural (a->files, _("file"), _("files"));
      gchar *both = g_strdup_printf ("%s, %s", dirs, files);

      join (text, both);
      g_free (both);
      g_free (files);
      g_free (dirs);
    }
  if (counted)
    {
      gchar *size = g_format_size (a->bytes);
      gchar *known = g_strconcat (a->partial ? _("at least ") : "", size, NULL);

      join (text, known);
      g_free (known);
      g_free (size);
    }
  else
    join (text, _("counting…"));
  join (text, a->from);
  mc_sheet_set_detail (a->sheet, text->str);
  g_string_free (text, TRUE);
}

static void
about_counted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  About    *a = user_data;
  McDirSize size = { 0 };

  if (!mc_dir_size_finish (result, &size, NULL))
    a->partial = TRUE;
  if (g_cancellable_is_cancelled (a->cancellable))
    {
      about_free (a);
      return;
    }
  a->bytes += size.bytes;
  a->files += size.files;
  a->dirs += size.dirs;
  if (size.unreadable > 0)
    a->partial = TRUE;
  a->next++;
  about_show (a);
  if (a->next < a->folders->len)
    mc_dir_size_async (g_ptr_array_index (a->folders, a->next),
                       a->cancellable, about_counted, a);
  else
    about_free (a);
}

/* Starts telling, under the title of `sheet`, what `items` are; to be
 * cancelled, and dropped, when the sheet closes. */
static GCancellable *
tell_about (McSheet *sheet, const GPtrArray *items, gboolean names,
            const gchar *from)
{
  About        *a = g_new0 (About, 1);
  GCancellable *cancellable = g_cancellable_new ();
  guint         i;

  a->sheet = sheet;
  a->cancellable = g_object_ref (cancellable);
  a->from = g_strdup (from);
  a->folders = g_ptr_array_new_with_free_func (g_free);
  for (i = 0; i < items->len; i++)
    {
      const McEntry *item = g_ptr_array_index (items, i);

      if (item->is_dir && !item->is_symlink)
        {
          a->dirs++;
          g_ptr_array_add (a->folders, g_strdup (item->uri));
        }
      else
        {
          a->files++;
          a->bytes += item->size;
        }
    }
  if (names && items->len > 1)
    {
      GString *text = g_string_new (NULL);

      for (i = 0; i < items->len && i < 3; i++)
        {
          const McEntry *item = g_ptr_array_index (items, i);
          gchar         *name = g_filename_display_name (item->name);

          g_string_append_printf (text, "%s%s", i > 0 ? ", " : "", name);
          g_free (name);
        }
      if (items->len > 3)
        g_string_append_printf (text, _(" and %u more"), items->len - 3);
      a->names = g_string_free (text, FALSE);
    }
  about_show (a);
  if (a->folders->len > 0)
    mc_dir_size_async (g_ptr_array_index (a->folders, 0), a->cancellable,
                       about_counted, a);
  else
    about_free (a);
  return cancellable;
}

/* The same of all there is in a folder, which is not counted itself. */
static GCancellable *
tell_about_inside (McSheet *sheet, const gchar *uri)
{
  About        *a = g_new0 (About, 1);
  GCancellable *cancellable = g_cancellable_new ();

  a->sheet = sheet;
  a->cancellable = g_object_ref (cancellable);
  a->folders = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (a->folders, g_strdup (uri));
  about_show (a);
  mc_dir_size_async (uri, a->cancellable, about_counted, a);
  return cancellable;
}

static void
stop_telling (GCancellable *cancellable)
{
  g_cancellable_cancel (cancellable);
  g_object_unref (cancellable);
}

/* The last part of a location: "Desktop". */
static gchar *
folder_name (const gchar *uri)
{
  gchar *path = mc_vfs_for_uri (uri)->display_name (uri);
  gchar *name = g_path_get_basename (path);

  g_free (path);
  return name;
}

/* "Copy “a.txt”", "Copy 3 items"; `end` closes the sentence. */
static gchar *
title_for (const gchar *verb, const GPtrArray *items, const gchar *end)
{
  const McEntry *first = g_ptr_array_index (items, 0);
  gchar         *name, *title;

  if (items->len > 1)
    return g_strdup_printf (_("%s %u items%s"), verb, items->len, end);
  name = g_filename_display_name (first->name);
  title = g_strdup_printf ("%s “%s”%s", verb, name, end);
  g_free (name);
  return title;
}

/* ---- sheets of the plugins, and passwords ------------------------------- */

McSheet *
mc_window_sheet_new (GtkWidget *window, const gchar *icon, const gchar *title)
{
  McWindow *w = get_data (window);

  if (w == NULL || gtk_widget_in_destruction (window) || is_asking (w))
    return NULL;
  return sheet_new (w, icon, title, NULL);
}

void
mc_window_describe (McSheet *sheet, const McSelection *selection)
{
  GPtrArray *items = g_ptr_array_new ();
  gchar     *folder = folder_name (selection->directory_uri);
  gchar     *from = g_strdup_printf (_("from %s"), folder);
  guint      i;

  for (i = 0; i < selection->n_entries; i++)
    g_ptr_array_add (items, (gpointer) selection->entries[i]);
  /* It stops when the sheet goes. */
  g_signal_connect_swapped (mc_sheet_get_widget (sheet), "destroy",
                            G_CALLBACK (stop_telling),
                            tell_about (sheet, items, FALSE, from));
  g_free (from);
  g_free (folder);
  g_ptr_array_unref (items);
}

gchar *
mc_window_other_location (GtkWidget *window)
{
  McWindow *w = get_data (window);

  /* With one panel, what a plugin makes "in the other one" stays here. */
  return w != NULL ? g_strdup (mc_panel_get_location (
                         one_panel () ? active_panel (w) : other_panel (w)))
                   : NULL;
}

typedef struct {
  const McVfsLock *lock;
  const gchar     *uri;
  GtkWidget       *entry;
  GMainLoop       *loop;
  GCancellable    *cancellable;
  gchar           *password;    /* NULL: only the names */
  gboolean         right;
  GError          *error;
} Unlocking;

static gboolean
unlock_tried (gpointer user_data)
{
  g_main_loop_quit (((Unlocking *) user_data)->loop);
  return G_SOURCE_REMOVE;
}

static gpointer
unlock_thread (gpointer user_data)
{
  Unlocking *u = user_data;

  u->right = u->lock->unlock (u->uri, u->password, u->cancellable, &u->error);
  g_idle_add (unlock_tried, u);
  return NULL;
}

/* It can take a moment, or more if what is read to know is large: the window
 * stays alive, and Cancel stops it. */
static gboolean
check_password (McSheet *sheet, gpointer user_data)
{
  Unlocking *u = user_data;
  GtkWidget *paper = g_object_ref (mc_sheet_get_widget (sheet));
  GtkWidget *entry = g_object_ref (u->entry);
  GThread   *thread;

  u->password = mc_sheet_get_given (sheet) == GTK_RESPONSE_OK
      ? g_strdup (gtk_entry_get_text (GTK_ENTRY (entry))) : NULL;
  u->cancellable = g_cancellable_new ();
  u->loop = g_main_loop_new (NULL, FALSE);
  mc_sheet_set_note (sheet, _("Trying it…"), FALSE);
  g_object_set (entry, "editable", FALSE, NULL);
  mc_sheet_set_stop (sheet, (McSheetStop) g_cancellable_cancel,
                     u->cancellable);
  g_signal_connect_swapped (paper, "destroy",
                            G_CALLBACK (g_cancellable_cancel), u->cancellable);
  thread = g_thread_new ("mc-unlock", unlock_thread, u);
  g_main_loop_run (u->loop);
  g_thread_join (thread);
  mc_sheet_set_stop (sheet, NULL, NULL);
  g_signal_handlers_disconnect_by_data (paper, u->cancellable);
  /* The window may have gone meanwhile, with all that was in it. */
  if (!gtk_widget_in_destruction (paper) &&
      gtk_widget_get_parent (paper) != NULL)
    {
      g_object_set (entry, "editable", TRUE, NULL);
      if (!u->right)
        {
          gtk_widget_grab_focus (entry);      /* all of it selected */
          mc_sheet_set_note (sheet, u->error != NULL &&
                                 !g_cancellable_is_cancelled (u->cancellable)
                             ? u->error->message : NULL, TRUE);
        }
    }
  g_object_unref (paper);
  g_object_unref (entry);
  g_clear_error (&u->error);
  g_clear_pointer (&u->password, g_free);
  g_main_loop_unref (u->loop);
  g_object_unref (u->cancellable);
  return u->right;
}

static void
on_password_typed (GtkEditable *entry, gpointer user_data)
{
  McSheet *sheet = user_data;

  mc_sheet_set_note (sheet, _("Remembered only until the program is closed"),
                     FALSE);
  mc_sheet_allow (sheet, *gtk_entry_get_text (GTK_ENTRY (entry)) != '\0');
}

/* The name of the archive `uri` is in: the top of its provider. */
static gchar *
name_of_top (const gchar *uri)
{
  const McVfs *vfs = mc_vfs_for_uri (uri);
  gchar       *at = g_strdup (uri), *up, *name;

  while ((up = vfs->get_parent (at)) != NULL && mc_vfs_for_uri (up) == vfs)
    {
      g_free (at);
      at = up;
    }
  g_free (up);
  name = folder_name (at);
  g_free (at);
  return name;
}

/* "me@server" */
static gchar *
server_name (const gchar *uri)
{
  const gchar *start = strstr (uri, "://") + 3;

  return g_strndup (start, strcspn (start, "/"));
}

gboolean
mc_window_unlock (GtkWidget *window, const gchar *uri, gboolean contents)
{
  McWindow  *w = get_data (window);
  Unlocking  u = { mc_vfs_get_lock (uri), uri };
  McSheet   *sheet;
  GtkWidget *box;
  gchar     *name, *title;
  gboolean   names, open;

  if (u.lock == NULL)
    return TRUE;
  if (w == NULL || gtk_widget_in_destruction (window) || is_asking (w))
    return FALSE;
  names = u.lock->state (uri) == MC_LOCK_CONTENTS;
  name = g_str_has_prefix (uri, "sftp://") ? server_name (uri)
                                           : name_of_top (uri);
  title = g_strdup_printf (_("“%s” asks for a password"), name);
  sheet = sheet_new (w, "lock", title,
                     g_str_has_prefix (uri, "sftp://")
                         ? _("of the server or, where a key was chosen, of the key")
                     : names ? _("without it only the names of the files can be seen")
                           : _("the names of the files are hidden too"));
  u.entry = mc_sheet_password_new (sheet, &box);
  gtk_widget_set_name (u.entry, "sheet-password");
  mc_sheet_add_field (sheet, _("Password"), box);
  mc_sheet_add_answer (sheet, _("Cancel"), GTK_RESPONSE_CANCEL);
  if (names && !contents)
    mc_sheet_add_answer (sheet, _("Names Only"), GTK_RESPONSE_NO);
  mc_sheet_add_answer (sheet, _("Open"), GTK_RESPONSE_OK);
  mc_sheet_set_check (sheet, check_password, &u);
  g_signal_connect (u.entry, "changed", G_CALLBACK (on_password_typed), sheet);
  on_password_typed (GTK_EDITABLE (u.entry), sheet);
  open = mc_sheet_run (sheet, u.entry) != GTK_RESPONSE_CANCEL;
  mc_sheet_free (sheet);
  g_free (title);
  g_free (name);
  return open;
}

/* Delete or wastebasket: whether to go on. */
static gboolean
ask_removal (McWindow *w, const GPtrArray *items, const gchar *question,
             const gchar *text, gboolean for_good)
{
  McSheet      *sheet = sheet_new (w, "delete", question, NULL);
  GCancellable *telling = tell_about (sheet, items, TRUE, NULL);
  gint          response;

  mc_sheet_set_note (sheet, text, FALSE);
  if (for_good)
    mc_sheet_add_answer (sheet, _("Delete for Good"), GTK_RESPONSE_YES);
  mc_sheet_add_answer (sheet, _("Cancel"), GTK_RESPONSE_CANCEL);
  if (!for_good)
    mc_sheet_add_answer (sheet, _("Move to Wastebasket"), GTK_RESPONSE_YES);
  response = mc_sheet_run (sheet, NULL);
  stop_telling (telling);
  mc_sheet_free (sheet);
  return response == GTK_RESPONSE_YES;
}

/* ---- copy and move ----------------------------------------------------------- */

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
                           _("The destination is not an existing folder"));
      return FALSE;
    }
  mc_entry_free (parent_entry);
  *dst_dir = parent;
  *new_name = uri_basename (dest_uri);
  return TRUE;
}

/* Do both panels show the same folder? */
static gboolean
same_folder (McWindow *w)
{
  const gchar *here = mc_panel_get_location (active_panel (w));
  const gchar *there = mc_panel_get_location (other_panel (w));

  return here != NULL && g_strcmp0 (here, there) == 0;
}

/* "report (copy).txt", then "report (copy 2).txt"...: free in `dir`. A
 * folder, or a name whose only dot starts it (".bashrc"), keeps all of it
 * before " (copy)". */
static gchar *
copy_name (const gchar *dir, const gchar *name, gboolean is_dir)
{
  const gchar *dot = is_dir ? NULL : strrchr (name, '.');
  gchar       *stem, *candidate = NULL;
  const gchar *extension;
  gint         n;

  if (dot == NULL || dot == name)
    dot = name + strlen (name);
  stem = g_strndup (name, dot - name);
  extension = dot;
  for (n = 1;; n++)
    {
      g_free (candidate);
      candidate = n == 1
          ? g_strdup_printf (_("%s (copy)%s"), stem, extension)
          : g_strdup_printf (_("%s (copy %d)%s"), stem, n, extension);
      if (!mc_op_exists (dir, candidate))
        break;
    }
  g_free (stem);
  return candidate;
}

/* Copies or moves `items` (taken) into `dst_dir`, a single one under
 * `new_name` if not NULL: refused onto itself, asked once about what is
 * already there. F5 and F6 come here, and what is dropped on a panel.
 * `names` (taken, or NULL) has a name for each item instead, NULL for its
 * own: what is pasted beside its original. */
static void
start_transfer_named (McWindow *w, GPtrArray *items, const gchar *dst_dir,
                      const gchar *new_name, GPtrArray *names, gboolean move)
{
  gboolean overwrite = FALSE;
  guint    conflicts = 0;
  guint    i;

  /* Never onto itself: "overwrite" would destroy what is being copied. */
  for (i = 0; i < items->len; i++)
      {
        const McEntry *item = g_ptr_array_index (items, i);
        gchar         *from = mc_vfs_for_uri (item->uri)->get_parent (item->uri);
        gboolean       same = g_strcmp0 (from, dst_dir) == 0;
        const gchar   *to = names != NULL ? g_ptr_array_index (names, i)
                                          : new_name;

        g_free (from);
        if (same && g_strcmp0 (to != NULL ? to : item->name, item->name) == 0)
          {
            gchar *name = g_filename_display_name (item->name);
            gchar *text = g_strdup_printf (
                _("“%s” would go onto itself: give it another name."), name);

            show_error (w, move ? _("Cannot move") : _("Cannot copy"), text);
            g_free (text);
            g_free (name);
            g_ptr_array_unref (items);
            g_clear_pointer (&names, g_ptr_array_unref);
            return;
          }
      }

  /* Asked once, before starting, for everything that is already there. */
  for (i = 0; i < items->len; i++)
    {
      const McEntry *item = g_ptr_array_index (items, i);
      const gchar   *to = names != NULL ? g_ptr_array_index (names, i)
                                        : new_name;

      if (mc_op_exists (dst_dir, to != NULL ? to : item->name))
        conflicts++;
    }
  if (conflicts > 0)
    {
      gchar *question = g_strdup_printf (
          conflicts == 1 ? _("%u item is already in the destination")
                         : _("%u items are already in the destination"),
          conflicts);
      gint   response = ask_choice (
          w, move ? "move" : "copy", question, NULL,
          _("Folders of the same name are merged. Files of the same name "
          "can be skipped or overwritten: what is overwritten does not go "
          "to the wastebasket."),
          _("Cancel"), GTK_RESPONSE_CANCEL,
          _("Overwrite"), GTK_RESPONSE_YES,
          _("Skip"), GTK_RESPONSE_NO, NULL);

      g_free (question);
      if (response != GTK_RESPONSE_YES && response != GTK_RESPONSE_NO)
        {
          g_ptr_array_unref (items);
          g_clear_pointer (&names, g_ptr_array_unref);
          return;
        }
      overwrite = response == GTK_RESPONSE_YES;
    }

  job_start (w, move ? JOB_MOVE : JOB_COPY, items, dst_dir, new_name, names,
             overwrite);
}

static void
start_transfer (McWindow *w, GPtrArray *items, const gchar *dst_dir,
                const gchar *new_name, gboolean move)
{
  start_transfer_named (w, items, dst_dir, new_name, NULL, move);
}

/* Files dropped on a panel: copied (moved with Shift) there, with the
 * questions of F5 and F6, but no destination to type. A drop on the folder
 * they are in does nothing. */
static void
on_dropped (McPanel *panel, const gchar *const *uris, const gchar *dest_uri,
            gboolean move, gpointer user_data)
{
  McWindow  *w = user_data;
  GPtrArray *items = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  guint      i;
  gboolean   all_here = TRUE;

  if (w->busy || is_asking (w))
    {
      g_ptr_array_unref (items);
      return;
    }
  for (i = 0; uris[i] != NULL; i++)
    {
      const McVfs *vfs = mc_vfs_for_uri (uris[i]);
      McEntry     *entry = vfs->stat (uris[i], NULL, NULL);
      gchar       *parent;

      if (entry == NULL)
        continue;
      parent = vfs->get_parent (entry->uri);
      if (g_strcmp0 (parent, dest_uri) != 0 && g_strcmp0 (entry->uri, dest_uri) != 0)
        all_here = FALSE;
      g_free (parent);
      /* A folder is not dropped into itself. */
      if (g_strcmp0 (entry->uri, dest_uri) == 0)
        mc_entry_free (entry);
      else
        g_ptr_array_add (items, entry);
    }
  if (items->len == 0 || all_here)
    {
      g_ptr_array_unref (items);
      return;
    }
  start_transfer (w, items, dest_uri, NULL, move);
}

/* ---- the clipboard ------------------------------------------------------ */

/* Ctrl+C, Ctrl+X and Ctrl+V, as in the file managers with one panel: what
 * is copied goes where one pastes it, whichever panel that is, in this
 * program or in another. The files are on the clipboard the way Nautilus
 * and the others put them: "x-special/gnome-copied-files" ("copy" or "cut",
 * then a location per line), a list of locations, and their paths as
 * text. */
#define CLIP_FILES "x-special/gnome-copied-files"
#define CLIP_KEY   "mc-clip"

enum { CLIP_AS_FILES, CLIP_AS_URIS, CLIP_AS_TEXT };

typedef struct {
  gchar  **uris;
  gboolean cut;
} ClipFiles;

static void
clip_files_free (gpointer data)
{
  ClipFiles *files = data;

  g_strfreev (files->uris);
  g_free (files);
}

static void
on_clip_get (GtkClipboard *clipboard, GtkSelectionData *selection,
             guint info, gpointer owner)
{
  ClipFiles *files = g_object_get_data (owner, CLIP_KEY);
  GString   *text;
  guint      i;

  if (files == NULL)
    return;
  switch (info)
    {
    case CLIP_AS_FILES:
      text = g_string_new (files->cut ? "cut" : "copy");
      for (i = 0; files->uris[i] != NULL; i++)
        g_string_append_printf (text, "\n%s", files->uris[i]);
      gtk_selection_data_set (selection, gdk_atom_intern_static_string (CLIP_FILES),
                              8, (const guchar *) text->str, text->len);
      g_string_free (text, TRUE);
      break;

    case CLIP_AS_URIS:
      gtk_selection_data_set_uris (selection, files->uris);
      break;

    default:
      text = g_string_new (NULL);
      for (i = 0; files->uris[i] != NULL; i++)
        {
          gchar *path = g_filename_from_uri (files->uris[i], NULL, NULL);

          if (i > 0)
            g_string_append_c (text, '\n');
          g_string_append (text, path != NULL ? path : files->uris[i]);
          g_free (path);
        }
      gtk_selection_data_set_text (selection, text->str, text->len);
      g_string_free (text, TRUE);
      break;
    }
}

static void
on_clip_clear (GtkClipboard *clipboard, gpointer owner)
{
  g_object_set_data (owner, CLIP_KEY, NULL);
}

/* `files` (taken) on the clipboard, in the name of this window. */
static gboolean
clip_own (McWindow *w, ClipFiles *files)
{
  GtkClipboard   *clipboard = gtk_widget_get_clipboard (w->window,
                                                        GDK_SELECTION_CLIPBOARD);
  GtkTargetList  *list = gtk_target_list_new (NULL, 0);
  GtkTargetEntry *targets;
  gint            n_targets;
  gboolean        owned;

  gtk_target_list_add (list, gdk_atom_intern_static_string (CLIP_FILES), 0,
                       CLIP_AS_FILES);
  gtk_target_list_add_uri_targets (list, CLIP_AS_URIS);
  gtk_target_list_add_text_targets (list, CLIP_AS_TEXT);
  targets = gtk_target_table_new_from_list (list, &n_targets);
  /* What was there before is cleared by this call: ours is set after. */
  owned = gtk_clipboard_set_with_owner (clipboard, targets, n_targets,
                                        on_clip_get, on_clip_clear,
                                        G_OBJECT (w->window));
  if (owned)
    g_object_set_data_full (G_OBJECT (w->window), CLIP_KEY, files,
                            clip_files_free);
  else
    clip_files_free (files);
  gtk_target_table_free (targets, n_targets);
  gtk_target_list_unref (list);
  return owned;
}

/* The marked items, or the one at the cursor, to the clipboard. */
static void
clip_take (McWindow *w, gboolean cut)
{
  GPtrArray *items = mc_panel_get_selection (active_panel (w));
  ClipFiles *files;
  guint      i;

  if (items->len == 0)
    {
      g_ptr_array_unref (items);
      return;
    }
  files = g_new0 (ClipFiles, 1);
  files->cut = cut;
  files->uris = g_new0 (gchar *, items->len + 1);
  for (i = 0; i < items->len; i++)
    files->uris[i] = g_strdup (((const McEntry *) g_ptr_array_index (items, i))->uri);

  if (clip_own (w, files))
    {
      if (cut)
        notify (w, GTK_MESSAGE_INFO,
                items->len == 1
                    ? _("%u item cut: Ctrl+V moves it to the folder you paste it in")
                    : _("%u items cut: Ctrl+V moves them to the folder you paste them in"),
                items->len);
      else
        notify (w, GTK_MESSAGE_INFO,
                items->len == 1
                    ? _("%u item copied: Ctrl+V pastes it in the folder you are in")
                    : _("%u items copied: Ctrl+V pastes them in the folder you are in"),
                items->len);
    }
  g_ptr_array_unref (items);
}

/* Into the folder of the active panel. A copy pasted where the original
 * is becomes "name (copy)"; something cut and pasted where it is stays. */
static void
clip_paste_uris (McWindow *w, gchar **uris, const gchar *dest, gboolean cut)
{
  GPtrArray   *items = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  gboolean     all_here = TRUE;
  GPtrArray   *names = NULL;
  guint        i;

  if (dest == NULL || w->busy || is_asking (w))
    {
      g_ptr_array_unref (items);
      return;
    }
  for (i = 0; uris != NULL && uris[i] != NULL; i++)
    {
      const McVfs *vfs;
      McEntry     *entry;
      gchar       *parent;

      if (uris[i][0] == '\0')
        continue;
      vfs = mc_vfs_for_uri (uris[i]);
      entry = vfs->stat (uris[i], NULL, NULL);
      if (entry == NULL)
        continue;
      /* A folder is not pasted into itself. */
      if (g_strcmp0 (entry->uri, dest) == 0)
        {
          mc_entry_free (entry);
          continue;
        }
      parent = vfs->get_parent (entry->uri);
      if (g_strcmp0 (parent, dest) != 0)
        all_here = FALSE;
      g_free (parent);
      g_ptr_array_add (items, entry);
    }
  if (items->len == 0)
    {
      notify (w, GTK_MESSAGE_WARNING, "%s",
              _("Nothing to paste: copy some files first (Ctrl+C), here or "
                "in another file manager"));
      g_ptr_array_unref (items);
      return;
    }
  if (all_here && cut)
    {
      g_ptr_array_unref (items);     /* already where they are */
      return;
    }
  /* A copy pasted beside its original: "name (copy)", for each of them. */
  if (!cut)
    for (i = 0; i < items->len; i++)
      {
        const McEntry *item = g_ptr_array_index (items, i);
        gchar         *parent = mc_vfs_for_uri (item->uri)->get_parent (item->uri);

        if (g_strcmp0 (parent, dest) == 0)
          {
            if (names == NULL)
              {
                names = g_ptr_array_new_with_free_func (g_free);
                g_ptr_array_set_size (names, items->len);
              }
            g_ptr_array_index (names, i) = copy_name (dest, item->name,
                                                      item->is_dir);
          }
        g_free (parent);
      }
  start_transfer_named (w, items, dest, NULL, names, cut);
}

/* A paste asked and not answered yet: where to (the folder one was in
 * when Ctrl+V was pressed, a copy: the panel may go elsewhere meanwhile)
 * and the window, forgotten if it is closed before the answer. */
typedef struct {
  GtkWidget *window;      /* NULL once destroyed */
  gchar     *dest;
} PasteRequest;

static void
on_paste_window_destroyed (GtkWidget *window, gpointer data)
{
  PasteRequest *r = data;

  r->window = NULL;
}

static McWindow *
paste_request_window (PasteRequest *r)
{
  return r->window != NULL ? get_data (r->window) : NULL;
}

static void
paste_request_free (PasteRequest *r)
{
  if (r->window != NULL)
    g_signal_handlers_disconnect_by_data (r->window, r);
  g_free (r->dest);
  g_free (r);
}

static void
on_clip_uris (GtkClipboard *clipboard, gchar **uris, gpointer data)
{
  PasteRequest *r = data;
  McWindow     *w = paste_request_window (r);

  if (w != NULL)
    clip_paste_uris (w, uris, r->dest, FALSE);
  paste_request_free (r);
}

static void
on_clip_files (GtkClipboard *clipboard, GtkSelectionData *selection,
               gpointer data)
{
  PasteRequest *r = data;
  McWindow     *w = paste_request_window (r);
  gint          length = gtk_selection_data_get_length (selection);

  if (w == NULL)
    {
      paste_request_free (r);
      return;
    }
  if (length > 0)
    {
      gchar  *text = g_strndup ((const gchar *) gtk_selection_data_get_data (selection),
                                length);
      gchar **lines = g_strsplit_set (text, "\r\n", -1);

      if (lines[0] != NULL)
        clip_paste_uris (w, lines + 1, r->dest,
                         g_strcmp0 (lines[0], "cut") == 0);
      g_strfreev (lines);
      g_free (text);
      paste_request_free (r);
      return;
    }
  /* A program that only says which files: they are copied. */
  gtk_clipboard_request_uris (clipboard, on_clip_uris, r);
}

static void
on_clip_copy (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  clip_take (user_data, FALSE);
}

static void
on_clip_cut (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  clip_take (user_data, TRUE);
}

static void
on_clip_paste (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow     *w = user_data;
  const gchar  *here = mc_panel_get_location (active_panel (w));
  PasteRequest *r;

  if (here == NULL)
    return;
  r = g_new0 (PasteRequest, 1);
  r->window = w->window;
  r->dest = g_strdup (here);
  g_signal_connect (w->window, "destroy",
                    G_CALLBACK (on_paste_window_destroyed), r);
  gtk_clipboard_request_contents (
      gtk_widget_get_clipboard (w->window, GDK_SELECTION_CLIPBOARD),
      gdk_atom_intern_static_string (CLIP_FILES), on_clip_files, r);
}

/* The question of F5 and F6: where to, and for one thing under which name. */
typedef struct {
  McWindow     *w;
  McSheet      *sheet;
  McPathBar    *bar;
  GtkWidget    *to;             /* the entry of `bar` */
  GtkWidget    *name;           /* NULL for more than one */
  GPtrArray    *items;
  gboolean      move;
  gboolean      alone;          /* one panel: no folder is proposed */
  gchar        *proposed;       /* the name at first */
  gchar        *dst_dir;        /* what was decided */
  gchar        *new_name;
  GCancellable *room;           /* asking how much is free there */
  guint         room_timer;
} Destination;

static void
on_room_known (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Destination *d = user_data;
  GError      *error = NULL;
  GFileInfo   *info = g_file_query_filesystem_info_finish (G_FILE (source),
                                                           result, &error);

  /* Asked again since, or closed: nothing to touch. */
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      g_error_free (error);
      return;
    }
  g_clear_error (&error);
  if (info != NULL &&
      g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE))
    {
      gchar *size = g_format_size (g_file_info_get_attribute_uint64 (
          info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE));
      gchar *text = g_strdup_printf (_("%s free there"), size);

      mc_sheet_set_note (d->sheet, text, FALSE);
      g_free (text);
      g_free (size);
    }
  g_clear_object (&info);
}

static gboolean
ask_room (gpointer user_data)
{
  Destination *d = user_data;
  const gchar *text = gtk_entry_get_text (GTK_ENTRY (d->to));
  GFile       *file;

  d->room_timer = 0;
  if (!g_path_is_absolute (text))
    return G_SOURCE_REMOVE;
  d->room = g_cancellable_new ();
  file = g_file_new_for_path (text);
  g_file_query_filesystem_info_async (file, G_FILE_ATTRIBUTE_FILESYSTEM_FREE,
                                      G_PRIORITY_DEFAULT, d->room,
                                      on_room_known, d);
  g_object_unref (file);
  return G_SOURCE_REMOVE;
}

static void
forget_room (Destination *d)
{
  if (d->room_timer != 0)
    g_source_remove (d->room_timer);
  d->room_timer = 0;
  if (d->room != NULL)
    g_cancellable_cancel (d->room);
  g_clear_object (&d->room);
}

/* Is there anything but blanks in it? */
static gboolean
is_filled (GtkWidget *entry)
{
  gchar   *text = g_strstrip (g_strdup (gtk_entry_get_text (GTK_ENTRY (entry))));
  gboolean filled = *text != '\0';

  g_free (text);
  return filled;
}

/* With one panel, no folder and another name: a copy beside the original. */
static gboolean
is_renamed (const Destination *d)
{
  return d->alone && d->name != NULL && !is_filled (d->to) &&
         is_filled (d->name) &&
         g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (d->name)), d->proposed) != 0;
}

static void
on_destination_changed (GtkEditable *editable, gpointer user_data)
{
  Destination *d = user_data;

  forget_room (d);
  mc_sheet_set_note (d->sheet, NULL, FALSE);
  mc_sheet_allow (d->sheet, (is_filled (d->to) || is_renamed (d)) &&
                                (d->name == NULL || is_filled (d->name)));
  d->room_timer = g_timeout_add (200, ask_room, d);
}

/* Why `name` cannot be one; NULL if it can. */
static const gchar *
wrong_name (const gchar *name)
{
  if (strchr (name, '/') != NULL)
    return _("A name cannot have “/” in it");
  if (g_str_equal (name, ".") || g_str_equal (name, ".."))
    return _("This name is taken by the system");
  return NULL;
}

static gchar *
stripped_text (GtkWidget *entry)
{
  return g_strstrip (g_strdup (gtk_entry_get_text (GTK_ENTRY (entry))));
}

/* A folder that exists, and the name beside it; or, for one thing, a whole
 * path with a new name at the end, the field of the name left as it was. */
static gboolean
check_destination (McSheet *sheet, gpointer user_data)
{
  Destination   *d = user_data;
  const McEntry *first = g_ptr_array_index (d->items, 0);
  gchar         *uri = is_renamed (d)
      ? g_strdup (mc_panel_get_location (active_panel (d->w)))
      : mc_vfs_uri_from_input (gtk_entry_get_text (GTK_ENTRY (d->to)));
  gchar         *name = d->name != NULL ? stripped_text (d->name) : NULL;
  gchar         *own_name = g_filename_display_name (first->name);
  gchar         *from = mc_vfs_for_uri (first->uri)->get_parent (first->uri);
  const gchar   *wrong = name != NULL ? wrong_name (name) : NULL;
  GError        *error = NULL;

  g_clear_pointer (&d->dst_dir, g_free);
  g_clear_pointer (&d->new_name, g_free);
  if (wrong == NULL &&
      (uri == NULL || !resolve_destination (uri, d->items->len, &d->dst_dir,
                                            &d->new_name, &error)))
    wrong = _("There is no such folder");
  else if (wrong == NULL && d->new_name != NULL &&
           !g_str_equal (name, d->proposed))
    wrong = _("There is no such folder");
  if (wrong == NULL && d->new_name == NULL && name != NULL &&
      !g_str_equal (name, own_name))
    d->new_name = g_filename_from_utf8 (name, -1, NULL, NULL, NULL);
  if (wrong == NULL && g_strcmp0 (from, d->dst_dir) == 0 &&
      (d->new_name == NULL || g_str_equal (d->new_name, first->name)))
    wrong = d->name != NULL ? _("It is there already: give it another name")
                            : _("They are there already");
  if (wrong != NULL)
    {
      forget_room (d);
      mc_sheet_set_note (sheet, wrong, TRUE);
    }
  g_clear_error (&error);
  g_free (from);
  g_free (own_name);
  g_free (name);
  g_free (uri);
  return wrong == NULL;
}

/* The part of a name to type over: not the extension. */
static void
select_stem (GtkWidget *entry, gboolean is_dir)
{
  const gchar *text = gtk_entry_get_text (GTK_ENTRY (entry));
  const gchar *dot = is_dir ? NULL : strrchr (text, '.');

  gtk_editable_select_region (GTK_EDITABLE (entry), 0,
                              dot == NULL || dot == text
                                  ? -1
                                  : (gint) g_utf8_pointer_to_offset (text, dot));
}

static void
on_place_chosen (const gchar *uri, const gchar *select_uri, gpointer user_data)
{
  Destination *d = user_data;

  mc_path_bar_set_text (d->bar, uri);
  on_destination_changed (NULL, d);
}

static void
on_place_ignored (gpointer user_data)
{
}

static void
on_place_done (gpointer user_data)
{
  Destination *d = user_data;

  gtk_entry_grab_focus_without_selecting (GTK_ENTRY (d->to));
  gtk_editable_set_position (GTK_EDITABLE (d->to), -1);
}

static const GPtrArray *
on_place_bookmarks (gpointer user_data)
{
  Destination *d = user_data;

  return d->w->bookmarks;
}

static void
on_chip_clicked (GtkButton *chip, gpointer user_data)
{
  Destination *d = user_data;

  on_place_chosen (g_object_get_data (G_OBJECT (chip), "uri"), NULL, d);
  on_place_done (d);
}

#define CHIPS 3

/* The folders seen lately, to go to with a click; not the two on show. */
static GtkWidget *
recent_chips (Destination *d)
{
  const GPtrArray *recent = mc_recent_list ();
  const gchar     *here = mc_panel_get_location (active_panel (d->w));
  const gchar     *there = one_panel ()
      ? here : mc_panel_get_location (other_panel (d->w));
  GtkWidget       *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget       *title = gtk_label_new (_("Recent"));
  guint            i, n = 0;

  gtk_widget_set_name (row, "sheet-recent");
  gtk_style_context_add_class (gtk_widget_get_style_context (row), "mc-chips");
  gtk_style_context_add_class (gtk_widget_get_style_context (title),
                               "mc-sheet-label");
  gtk_box_pack_start (GTK_BOX (row), title, FALSE, FALSE, 0);
  for (i = 0; i < recent->len && n < CHIPS; i++)
    {
      const gchar *uri = g_ptr_array_index (recent, i);
      gchar       *path = g_str_has_prefix (uri, "file://")
                              ? g_filename_from_uri (uri, NULL, NULL) : NULL;

      if (path != NULL && g_strcmp0 (uri, here) != 0 &&
          g_strcmp0 (uri, there) != 0 && !mc_panel_location_may_wait (uri) &&
          g_file_test (path, G_FILE_TEST_IS_DIR))
        {
          gchar     *shown = g_filename_display_name (path);
          gchar     *name = folder_name (uri);
          GtkWidget *label = gtk_label_new (name);
          GtkWidget *chip = gtk_button_new ();

          gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_MIDDLE);
          gtk_label_set_max_width_chars (GTK_LABEL (label), 18);
          gtk_container_add (GTK_CONTAINER (chip), label);
          gtk_widget_set_focus_on_click (chip, FALSE);   /* Tab gets there */
          gtk_widget_set_tooltip_text (chip, shown);
          g_object_set_data_full (G_OBJECT (chip), "uri", g_strdup (uri),
                                  g_free);
          g_signal_connect (chip, "clicked", G_CALLBACK (on_chip_clicked), d);
          gtk_box_pack_start (GTK_BOX (row), chip, FALSE, FALSE, 0);
          g_free (name);
          g_free (shown);
          n++;
        }
      g_free (path);
    }
  if (n > 0)
    return row;
  g_object_ref_sink (row);
  gtk_widget_destroy (row);
  g_object_unref (row);
  return NULL;
}

static void
transfer (McWindow *w, gboolean move)
{
  Destination    d = { w };
  /* With one panel there is no folder in sight to propose: the question
   * is left empty, and waits for one to be written or chosen. This one would
   * look as if the copy were to be made here. */
  gboolean       alone = one_panel ();
  const gchar   *dst_location = mc_panel_get_location (
      alone ? active_panel (w) : other_panel (w));
  const McEntry *first;
  GCancellable  *telling;
  GtkWidget     *chips;
  gboolean       beside = !alone && same_folder (w), go;
  gchar         *title, *folder, *from;
  McPathBarCallbacks callbacks = {
    on_place_chosen, on_place_ignored, on_place_done, on_place_bookmarks,
    NULL, &d
  };

  if (is_asking (w))
    return;
  d.items = mc_panel_get_selection (active_panel (w));
  d.move = move;
  d.alone = alone;
  if (d.items->len == 0 || dst_location == NULL)
    {
      g_ptr_array_unref (d.items);
      return;
    }

  first = g_ptr_array_index (d.items, 0);
  title = title_for (move ? _("Move") : _("Copy"), d.items, "");
  folder = folder_name (mc_panel_get_location (active_panel (w)));
  from = g_strdup_printf (_("from %s"), folder);
  d.sheet = sheet_new (w, move ? "move" : "copy", title, NULL);
  telling = tell_about (d.sheet, d.items, FALSE, from);
  g_free (from);
  g_free (folder);
  g_free (title);

  d.bar = mc_path_bar_new_field (&callbacks);
  d.to = mc_path_bar_get_entry (d.bar);
  gtk_widget_set_name (d.to, "sheet-to");
  mc_path_bar_set_show_hidden (d.bar, settings_get ()->show_hidden);
  mc_path_bar_set_text (d.bar, dst_location);      /* Browse starts there */
  if (alone)
    {
      gtk_entry_set_text (GTK_ENTRY (d.to), "");
      gtk_entry_set_placeholder_text (GTK_ENTRY (d.to),
                                      _("Another folder: write it or choose it"));
    }
  mc_sheet_add_field (d.sheet, _("To"), mc_path_bar_get_widget (d.bar));
  chips = recent_chips (&d);
  if (chips != NULL)
    gtk_box_pack_start (GTK_BOX (mc_sheet_get_body (d.sheet)), chips, FALSE,
                        FALSE, 0);
  if (d.items->len == 1)
    {
      /* A copy beside the original: under another name, proposed. */
      gchar *name = beside ? copy_name (dst_location, first->name,
                                        first->is_dir)
                           : g_strdup (first->name);

      d.proposed = g_filename_display_name (name);
      d.name = mc_sheet_add_entry (d.sheet, _("Name"), d.proposed);
      gtk_widget_set_name (d.name, "sheet-name");
      if (beside)
        select_stem (d.name, first->is_dir);
      g_signal_connect (d.name, "changed",
                        G_CALLBACK (on_destination_changed), &d);
      g_free (name);
    }
  mc_sheet_add_answer (d.sheet, _("Cancel"), GTK_RESPONSE_CANCEL);
  mc_sheet_add_answer (d.sheet, move ? _("Move") : _("Copy"), GTK_RESPONSE_OK);
  mc_sheet_set_check (d.sheet, check_destination, &d);
  g_signal_connect (d.to, "changed", G_CALLBACK (on_destination_changed), &d);
  g_signal_connect_swapped (d.to, "activate", G_CALLBACK (mc_sheet_accept),
                            d.sheet);
  gtk_editable_select_region (GTK_EDITABLE (d.to), 0, -1);
  if (alone)
    mc_sheet_allow (d.sheet, FALSE);
  ask_room (&d);

  go = mc_sheet_run (d.sheet, beside && d.name != NULL ? d.name : d.to)
       == GTK_RESPONSE_OK;
  g_signal_handlers_disconnect_by_data (d.to, &d);
  forget_room (&d);
  stop_telling (telling);
  mc_path_bar_free (d.bar);
  mc_sheet_free (d.sheet);

  if (go)
    start_transfer (w, d.items, d.dst_dir, d.new_name, move);
  else
    g_ptr_array_unref (d.items);
  g_free (d.dst_dir);
  g_free (d.new_name);
  g_free (d.proposed);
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

/* The question before deleting for good. */
static void
delete_for_good (McWindow *w, GPtrArray *items)
{
  gchar *question;

  if (items->len == 1)
    {
      const McEntry *item = g_ptr_array_index (items, 0);
      gchar         *name = g_filename_display_name (item->name);

      question = g_strdup_printf (
          item->is_dir && !item->is_symlink
              ? _("Delete the folder “%s” and everything in it for good?")
              : _("Delete “%s” for good?"),
          name);
      g_free (name);
    }
  else
    question = g_strdup_printf (_("Delete %u items for good?"), items->len);

  if (ask_removal (w, items, question,
                   _("Not to the wastebasket: they cannot be brought back."),
                   TRUE))
    job_start (w, JOB_DELETE, items, NULL, NULL, NULL, FALSE);
  else
    g_ptr_array_unref (items);
  g_free (question);
}

/* The question before the wastebasket: what goes there can be put back,
 * but a key pressed by mistake on a run of marked rows should not take
 * them away unseen. Enter says yes, as in Total Commander. */
static void
move_to_wastebasket (McWindow *w, GPtrArray *items)
{
  gchar *question;

  if (items->len == 1)
    {
      const McEntry *item = g_ptr_array_index (items, 0);
      gchar         *name = g_filename_display_name (item->name);

      question = g_strdup_printf (
          item->is_dir && !item->is_symlink
              ? _("Move the folder “%s” and everything in it to the wastebasket?")
              : _("Move “%s” to the wastebasket?"),
          name);
      g_free (name);
    }
  else
    question = g_strdup_printf (_("Move %u items to the wastebasket?"),
                                items->len);

  if (ask_removal (w, items, question,
                   items->len == 1 ? _("Ctrl+Z puts it back.")
                                   : _("Ctrl+Z puts them back."), FALSE))
    job_start (w, JOB_TRASH, items, NULL, NULL, NULL, FALSE);
  else
    g_ptr_array_unref (items);
  g_free (question);
}

/* F8 and Delete: to the wastebasket, after asking. In the wastebasket
 * itself, delete for good, after asking. */
static void
on_delete (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow  *w = user_data;
  GPtrArray *items;

  if (w->busy)
    return;
  items = mc_panel_get_selection (active_panel (w));
  if (items->len == 0)
    {
      g_ptr_array_unref (items);
      return;
    }
  /* An archive has no wastebasket. */
  if (mc_op_in_trash (mc_panel_get_location (active_panel (w))) ||
      mc_vfs_for_uri (((const McEntry *) g_ptr_array_index (items, 0))->uri)
          != mc_vfs_gio ())
    delete_for_good (w, items);
  else
    move_to_wastebasket (w, items);
}

/* Shift+F8 and Shift+Delete. */
static void
on_delete_for_good (GSimpleAction *action, GVariant *parameter,
                    gpointer user_data)
{
  McWindow  *w = user_data;
  GPtrArray *items;

  if (w->busy)
    return;
  items = mc_panel_get_selection (active_panel (w));
  if (items->len == 0)
    g_ptr_array_unref (items);
  else
    delete_for_good (w, items);
}

/* In the wastebasket: the selected items go back where they were. */
static void
on_restore (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow  *w = user_data;
  GPtrArray *items;
  GString   *failed = g_string_new (NULL);
  gchar     *last = NULL;
  guint      i, done = 0;

  if (w->busy || !mc_op_in_trash (mc_panel_get_location (active_panel (w))))
    return;
  items = mc_panel_get_selection (active_panel (w));
  for (i = 0; i < items->len; i++)
    {
      const McEntry *item = g_ptr_array_index (items, i);
      GError        *error = NULL;
      gchar         *restored = NULL;

      if (mc_op_restore (item->uri, &restored, &error))
        {
          done++;
          g_free (last);
          last = restored;
        }
      else
        {
          gchar *name = g_filename_display_name (item->name);

          g_string_append_printf (failed, "%s%s: %s", failed->len ? "\n" : "",
                                  name, error->message);
          log_activity (w, _("Error — Restoring “%s” failed: %s"), name,
                        error->message);
          g_free (name);
          g_error_free (error);
        }
    }
  if (done > 0)
    {
      gchar *shown = g_filename_from_uri (last, NULL, NULL);

      log_activity (w, _("Put back %u %s from the wastebasket%s%s"), done,
                    done == 1 ? _("item") : _("items"), done == 1 ? ": " : "",
                    done == 1 && shown != NULL ? shown : "");
      g_free (shown);
    }
  reload_both (w);
  if (failed->len > 0)
    show_error_dialog (w, _("Not everything could be put back"), failed->str);
  g_string_free (failed, TRUE);
  g_free (last);
  g_ptr_array_unref (items);
}

/* The cursor on the item at `uri`, in the panels that show its folder.
 * FALSE if none does. */
static gboolean
show_in_panels (McWindow *w, const gchar *uri)
{
  GFile   *file = g_file_new_for_uri (uri);
  GFile   *folder = g_file_get_parent (file);
  gchar   *name = g_file_get_basename (file);
  gboolean shown = FALSE;
  gint     i;

  for (i = 0; i < 2 && folder != NULL; i++)
    {
      const gchar *here = mc_panel_get_location (w->panels[i]);
      GFile       *at = here != NULL ? g_file_new_for_uri (here) : NULL;

      if (at != NULL && g_file_equal (at, folder))
        {
          mc_panel_select_name (w->panels[i], name);
          shown = TRUE;
        }
      g_clear_object (&at);
    }
  g_free (name);
  g_clear_object (&folder);
  g_object_unref (file);
  return shown;
}

/* The new names given to many files at once, taken back. TRUE if there is
 * nothing left to take back: not when a place is taken, or the folder cannot
 * be written now, which may change. */
static gboolean
undo_renames (McWindow *w, Undo *undo)
{
  GError *error = NULL;
  guint   changes, problems;
  gboolean over = TRUE;

  Change  change = { RENAME_MANY, undo->folder, NULL, undo->renames };

  mc_rename_count (undo->renames, &changes, &problems);
  do_change (w, undo->folder, make_change, &change);
  error = change.error;
  if (change.ok)
    log_activity (w, _("Took back the names of %u %s"), changes,
                  changes == 1 ? _("item") : _("items"));
  else
    {
      GPtrArray *rest = mc_rename_remaining (undo->folder, undo->renames);

      over = rest->len == 0;
      g_ptr_array_unref (undo->renames);
      undo->renames = rest;
    }
  reload_both (w);
  if (error != NULL)
    {
      log_activity (w, _("Error — Taking back the names stopped: %s"),
                    error->message);
      show_error_dialog (w, _("The names could not be taken back"),
                         error->message);
      g_error_free (error);
    }
  else if (undo->renames->len > 0)
    {
      const McRenameStep *step = g_ptr_array_index (undo->renames, 0);
      gchar *uri = mc_vfs_for_uri (undo->folder)->get_child (undo->folder,
                                                             step->to);

      if (!show_in_panels (w, uri))
        notify (w, GTK_MESSAGE_INFO, _("Took back the names of %u %s"), changes,
                changes == 1 ? _("item") : _("items"));
      g_free (uri);
    }
  return over;
}

/* Ctrl+Z in a panel: the last move to the wastebasket is undone, then the
 * one before. What finds its place taken stays to be undone: pressing it
 * again, with the place free, puts it back. */
static void
on_undo_delete (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow     *w = user_data;
  Undo         *trashed;
  McTrashIndex *index;
  GString      *failed;
  gchar        *first = NULL;
  guint         i = 0, done = 0;

  if (w->busy || g_queue_is_empty (&w->undos))
    return;
  trashed = g_queue_peek_head (&w->undos);
  if (trashed->renames != NULL)
    {
      if (undo_renames (w, trashed))
        {
          g_queue_remove (&w->undos, trashed);
          undo_free (trashed);
        }
      update_commands (w);
      return;
    }
  index = mc_trash_index_new (trashed->uris, trashed->since);
  failed = g_string_new (NULL);
  while (i < trashed->uris->len)
    {
      const gchar *uri = g_ptr_array_index (trashed->uris, i);
      GError      *error = NULL;

      if (mc_op_untrash (index, uri, &error))
        {
          done++;
          if (first == NULL)
            first = g_strdup (uri);
        }
      else
        {
          gboolean again = !g_error_matches (error, G_IO_ERROR,
                                             G_IO_ERROR_NOT_FOUND);

          g_string_append_printf (failed, "%s%s", failed->len ? "\n" : "",
                                  error->message);
          log_activity (w, _("Error — Putting back from the wastebasket: %s"),
                        error->message);
          g_error_free (error);
          if (again)
            {
              i++;
              continue;
            }
        }
      g_ptr_array_remove_index (trashed->uris, i);
    }
  mc_trash_index_free (index);
  if (trashed->uris->len == 0)
    undo_free (g_queue_pop_head (&w->undos));

  reload_both (w);
  if (done > 0)
    {
      gchar *path = g_filename_from_uri (first, NULL, NULL);
      gchar *shown = g_filename_display_name (path);

      log_activity (w, _("Put back %u %s from the wastebasket%s%s"), done,
                    done == 1 ? _("item") : _("items"), done == 1 ? ": " : "",
                    done == 1 ? shown : "");
      if (!show_in_panels (w, first))
        notify (w, GTK_MESSAGE_INFO, done == 1
                    ? _("Put back “%s”") : _("Put back “%s” and what went with it"),
                shown);
      g_free (shown);
      g_free (path);
    }
  update_commands (w);
  if (failed->len > 0)
    show_error_dialog (w, _("Not everything could be put back"), failed->str);
  g_string_free (failed, TRUE);
  g_free (first);
}

static void
on_empty_trash (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow     *w = user_data;
  McSheet      *sheet;
  GCancellable *telling;
  gint          response;

  if (w->busy)
    return;
  sheet = sheet_new (w, "delete", _("Empty the wastebasket?"), NULL);
  sheet_add_text (sheet, _("Everything in it is deleted for good: it cannot be "
                           "brought back."));
  mc_sheet_add_answer (sheet, _("Empty"), GTK_RESPONSE_YES);
  mc_sheet_add_answer (sheet, _("Cancel"), GTK_RESPONSE_CANCEL);
  telling = tell_about_inside (sheet, "trash:///");
  response = mc_sheet_run (sheet, NULL);
  stop_telling (telling);
  mc_sheet_free (sheet);
  if (response == GTK_RESPONSE_YES)
    job_start (w, JOB_EMPTY_TRASH,
               g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free),
               NULL, NULL, NULL, FALSE);
}

static void
on_go_trash (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow *w = user_data;

#ifdef G_OS_WIN32
  GError *error = NULL;

  if (!mc_shell_open_recycle_bin (&error))
    show_error (w, _("Recycle Bin"), error->message);
  g_clear_error (&error);
#else
  if (mc_op_trash_browsable ())
    {
      mc_panel_set_location (active_panel (w), "trash:///");
      mc_panel_grab_focus (active_panel (w));
    }
#endif
}

#ifdef G_OS_WIN32
/* The window that Windows has for it: sharing, security, versions. */
static void
on_windows_properties (GSimpleAction *action, GVariant *parameter,
                       gpointer user_data)
{
  McWindow    *w = user_data;
  McPanel     *panel = active_panel (w);
  GPtrArray   *items = mc_panel_get_selection (panel);
  GPtrArray   *paths = g_ptr_array_new_with_free_func (g_free);
  const gchar *here = mc_panel_get_location (panel);
  GError      *error = NULL;
  guint        i;

  for (i = 0; i < MAX (items->len, 1); i++)
    {
      const gchar *uri = items->len > 0
                             ? ((McEntry *) items->pdata[i])->uri : here;
      gchar       *path = uri != NULL
                             ? g_filename_from_uri (uri, NULL, NULL) : NULL;

      if (path != NULL)
        g_ptr_array_add (paths, path);
    }
  if (paths->len == 0)
    show_error (w, _("No properties to show"),
                _("Windows knows only the files of its disks"));
  else if (!mc_shell_properties (paths, &error))
    show_error (w, _("No properties to show"), error->message);
  g_clear_error (&error);
  g_ptr_array_unref (paths);
  g_ptr_array_unref (items);
}
#endif

/* Ctrl+M: new names for the marked files, all at once. */
static void
on_multi_rename (GSimpleAction *action, GVariant *parameter,
                 gpointer user_data)
{
  McWindow  *w = user_data;
  McPanel   *panel = active_panel (w);
  GPtrArray *items, *steps;
  gchar     *folder;
  GError    *error = NULL;
  guint      changes, problems, i;

  if (w->busy || mc_panel_get_location (panel) == NULL)
    return;
  items = mc_panel_get_selection (panel);
  folder = g_strdup (mc_panel_get_location (panel));
  if (items->len == 0)
    steps = NULL;
  else
    {
      /* A copy: the panel may read its folder again meanwhile. */
      const GPtrArray *here = mc_panel_get_entries (panel);
      GPtrArray       *all = g_ptr_array_new_with_free_func (
          (GDestroyNotify) mc_entry_free);

      for (i = 0; i < here->len; i++)
        g_ptr_array_add (all, mc_entry_copy (g_ptr_array_index (here, i)));
      steps = mc_rename_dialog_run (GTK_WINDOW (w->window), items, all);
      g_ptr_array_unref (all);
    }
  if (steps != NULL)
    {
      GPtrArray *back;
      gchar     *shown = mc_vfs_for_uri (folder)->display_name (folder);

      Change     change = { RENAME_MANY, folder, NULL, steps };

      do_change (w, folder, make_change, &change);
      error = change.error;
      back = mc_rename_reverse (steps);
      mc_rename_count (back, &changes, &problems);
      if (changes > 0)
        log_activity (w, _("Renamed %u %s in %s"), changes,
                      changes == 1 ? _("item") : _("items"), shown);
      reload_both (w);
      if (back->len > 0)
        {
          Undo *undo = g_new0 (Undo, 1);

          undo->folder = g_strdup (folder);
          mc_panel_select_name (panel, ((McRenameStep *) g_ptr_array_index (
              back, 0))->from);
          undo->renames = g_ptr_array_ref (back);
          remember (w, undo);
        }
      update_commands (w);
      if (error != NULL)
        {
          log_activity (w, _("Error — Renaming stopped: %s"), error->message);
          show_error_dialog (w, back->len > 0 ? _("Not every file was renamed")
                                              : _("No file was renamed"),
                             error->message);
          g_error_free (error);
        }
      g_free (shown);
      g_ptr_array_unref (back);
      g_ptr_array_unref (steps);
    }
  g_free (folder);
  g_ptr_array_unref (items);
}

/* What differs between the two panels, and the copies chosen there. */
static void
on_compare (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow    *w = user_data;
  gchar       *left, *right;
  GPtrArray   *copies;

  if (w->busy || mc_panel_get_location (w->panels[0]) == NULL ||
      mc_panel_get_location (w->panels[1]) == NULL)
    return;
  /* Of our own: a panel can go elsewhere while the dialog is open, sent by
   * another program ("show in the folder"). */
  left = g_strdup (mc_panel_get_location (w->panels[0]));
  right = g_strdup (mc_panel_get_location (w->panels[1]));
  copies = mc_sync_dialog_run (GTK_WINDOW (w->window), left, right,
                               settings_get ()->show_hidden);
  g_free (left);
  g_free (right);
  if (copies != NULL && copies->len > 0)
    {
      GPtrArray *items = g_ptr_array_new_with_free_func (
          (GDestroyNotify) mc_entry_free);
      Job       *job;
      guint      i;

      for (i = 0; i < copies->len; i++)
        g_ptr_array_add (items, mc_entry_copy (
            ((McSyncCopy *) g_ptr_array_index (copies, i))->item));
      job = job_new (w, JOB_SYNC, items);
      job->copies = g_steal_pointer (&copies);
      job_begin (job);
    }
  g_clear_pointer (&copies, g_ptr_array_unref);
}

/* Alt+F7: find files under the active panel's folder. */
static void
on_search_go (const gchar *uri, gpointer user_data)
{
  McWindow *w = user_data;

  gtk_window_present (GTK_WINDOW (w->window));
  mc_window_show_location (w->window, -1, uri, TRUE, FALSE);
}

static void open_with_default (McWindow *w, const McEntry *entry);

static void
on_search_open (const McEntry *entry, gpointer user_data)
{
  McWindow *w = user_data;
  gchar    *inside = entry->is_dir ? g_strdup (entry->uri)
                                   : mc_vfs_enter (entry);

  if (inside != NULL)
    {
      gtk_window_present (GTK_WINDOW (w->window));
      mc_panel_set_location (active_panel (w), inside);
      mc_panel_grab_focus (active_panel (w));
    }
  else
    open_with_default (w, entry);
  g_free (inside);
}

gpointer
mc_window_get_search (GtkWidget *window)
{
  static const McSearchActions actions = { on_search_go, on_search_open };
  McWindow *w = get_data (window);

  if (w->search == NULL)
    w->search = mc_search_dialog_new (GTK_WINDOW (w->window), &actions, w);
  return w->search;
}

/* Ctrl+T and Ctrl+W: the tabs of the active panel. */
static void
on_new_tab (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McPanel *panel = active_panel (user_data);

  mc_panel_add_tab (panel, NULL, FALSE);
  mc_panel_grab_focus (panel);
}

static void
on_close_tab (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McPanel *panel = active_panel (user_data);

  mc_panel_close_tab (panel, mc_panel_get_tab (panel));
  mc_panel_grab_focus (panel);
}

/* Ctrl+F: only some of the files of the active panel. */
static void
on_filter (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  mc_panel_edit_filter (active_panel (user_data));
}

static void
on_find (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow    *w = user_data;
  const gchar *here = mc_panel_get_location (active_panel (w));

  if (here != NULL)
    mc_search_dialog_show (mc_window_get_search (w->window), here,
                           settings_get ()->show_hidden);
}

/* F1: all the keys. */
static void
on_shortcuts (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  mc_shortcuts_show (GTK_WINDOW (((McWindow *) user_data)->window));
}

/* F7 and Shift+F4: something new in the active panel's folder. */
/* A name asked for, tried as soon as it is given: what is wrong with it is
 * told in the sheet, which stays. */
typedef struct {
  McWindow    *w;
  GtkWidget   *entry;
  Change      *change;
  const gchar *failure;         /* "Cannot rename", for the log */
  const gchar *old_name;        /* nothing to do if it stays so; or NULL */
  gchar       *name;            /* the one that was good */
} Naming;

static void
on_name_changed (GtkEditable *editable, gpointer user_data)
{
  McSheet *sheet = user_data;

  mc_sheet_set_note (sheet, NULL, FALSE);
  mc_sheet_allow (sheet, is_filled (GTK_WIDGET (editable)));
}

static gboolean
try_name (McSheet *sheet, gpointer user_data)
{
  Naming      *n = user_data;
  const gchar *wrong;

  g_free (n->name);
  n->name = stripped_text (n->entry);
  if (*n->name == '\0')
    return FALSE;
  if (g_strcmp0 (n->name, n->old_name) == 0)
    return TRUE;
  wrong = wrong_name (n->name);
  if (wrong != NULL)
    {
      mc_sheet_set_note (sheet, wrong, TRUE);
      return FALSE;
    }
  n->change->name = n->name;
  do_change (n->w, n->change->uri, make_change, n->change);
  if (n->change->ok)
    return TRUE;
  log_activity (n->w, _("Error — %s: %s"), n->failure, n->change->error->message);
  mc_sheet_set_note (
      sheet,
      g_error_matches (n->change->error, G_IO_ERROR, G_IO_ERROR_EXISTS)
          ? _("There is already one with this name")
          : n->change->error->message,
      TRUE);
  g_clear_error (&n->change->error);
  return FALSE;
}

/* Returns the name that was given and done, to be freed, or NULL. */
static gchar *
ask_name (McWindow *w, const gchar *icon, const gchar *title,
          const gchar *detail, const gchar *label, const gchar *answer,
          const gchar *failure, const gchar *old_name, gboolean is_dir,
          Change *change)
{
  McSheet *sheet = sheet_new (w, icon, title, detail);
  Naming   n = { w, NULL, change, failure, old_name, NULL };
  gint     response;

  n.entry = mc_sheet_add_entry (sheet, label, old_name);
  gtk_widget_set_name (n.entry, "sheet-name");
  select_stem (n.entry, is_dir);
  mc_sheet_add_answer (sheet, _("Cancel"), GTK_RESPONSE_CANCEL);
  mc_sheet_add_answer (sheet, answer, GTK_RESPONSE_OK);
  mc_sheet_allow (sheet, old_name != NULL);
  g_signal_connect (n.entry, "changed", G_CALLBACK (on_name_changed), sheet);
  mc_sheet_set_check (sheet, try_name, &n);
  response = mc_sheet_run (sheet, n.entry);
  mc_sheet_free (sheet);
  if (response != GTK_RESPONSE_OK)
    g_clear_pointer (&n.name, g_free);
  return n.name;
}

static void
create_item (McWindow *w, gboolean folder)
{
  gchar *location = g_strdup (mc_panel_get_location (active_panel (w)));
  gchar *name, *shown, *where;
  Change change = { folder ? NEW_FOLDER : NEW_FILE };

  if (w->busy || location == NULL || is_asking (w))
    {
      g_free (location);
      return;
    }
  change.uri = location;
  shown = mc_vfs_for_uri (location)->display_name (location);
  where = g_strdup_printf (_("in %s"), shown);
  name = ask_name (w, folder ? "new-folder" : "edit",
                   folder ? _("New folder") : _("New file"), where, _("Name"), _("Create"),
                   folder ? _("Cannot create the folder")
                          : _("Cannot create the file"),
                   NULL, folder, &change);
  if (name != NULL)
    {
      log_activity (w, _("Created %s “%s” in %s"), folder ? _("folder") : _("file"),
                    name, shown);
      reload_both (w);
      mc_panel_select_name (active_panel (w), name);
    }
  g_free (name);
  g_free (where);
  g_free (shown);
  g_free (location);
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
  gchar         *old_name, *new_name, *shown, *title, *folder, *where;
  Change         change = { RENAME_ONE };

  if (w->busy || is_asking (w))
    return;
  items = mc_panel_get_selection (active_panel (w));
  if (items->len != 1)
    {
      if (items->len > 1)
        show_error (w, _("Items are renamed one at a time"), NULL);
      g_ptr_array_unref (items);
      return;
    }
  item = g_ptr_array_index (items, 0);

  old_name = g_filename_display_name (item->name);
  change.uri = item->uri;
  shown = mc_vfs_for_uri (item->uri)->display_name (item->uri);
  title = title_for (_("Rename"), items, "");
  folder = g_path_get_dirname (shown);
  where = g_strdup_printf (_("in %s"), folder);
  new_name = ask_name (w, "rename", title, where, _("New name"), _("Rename"),
                       _("Cannot rename"), old_name,
                       item->is_dir && !item->is_symlink, &change);
  if (new_name != NULL && !g_str_equal (new_name, old_name))
    {
      log_activity (w, _("Renamed %s to “%s”"), shown, new_name);
      reload_both (w);
      mc_panel_select_name (active_panel (w), new_name);
    }
  g_free (where);
  g_free (folder);
  g_free (title);
  g_free (shown);
  g_free (new_name);
  g_free (old_name);
  g_ptr_array_unref (items);
}

/* A file of this computer is handed over as a file, anything else as a
 * location. For the programs of a desktop it is the same thing; Windows
 * starts its packaged ones (Notepad, Photos) without the document when it
 * is given as a location. */
static gboolean
real_open_with (GAppInfo *app, const gchar *uri, GError **error)
{
  GAppLaunchContext *context = mc_app_launch_context ();
  GFile             *file = g_file_new_for_uri (uri);
  GList             *one;
  gboolean           ok;

  if (g_file_is_native (file))
    {
      one = g_list_prepend (NULL, file);
      ok = g_app_info_launch (app, one, context, error);
    }
  else
    {
      one = g_list_prepend (NULL, (gpointer) uri);
      ok = g_app_info_launch_uris (app, one, context, error);
    }
  g_list_free (one);
  g_object_unref (file);
  g_object_unref (context);
  return ok;
}

#ifdef G_OS_WIN32
/* A console program started by one that has no console: Windows gives it a
 * window of its own only this way. */
static gboolean
open_console (gchar **argv, const gchar *cwd, GError **error)
{
  GString   *text = g_string_new (NULL);
  gunichar2 *program, *arguments, *dir;
  gboolean   ok;
  guint      i;

  for (i = 1; argv[i] != NULL; i++)
    {
      gchar *quoted = mc_terminal_quote (argv[i]);

      g_string_append_printf (text, "%s%s", i > 1 ? " " : "", quoted);
      g_free (quoted);
    }
  program = g_utf8_to_utf16 (argv[0], -1, NULL, NULL, NULL);
  arguments = g_utf8_to_utf16 (text->str, -1, NULL, NULL, NULL);
  dir = g_utf8_to_utf16 (cwd, -1, NULL, NULL, NULL);
  ok = (INT_PTR) ShellExecuteW (NULL, L"open", (LPCWSTR) program,
                                (LPCWSTR) arguments, (LPCWSTR) dir,
                                SW_SHOWNORMAL) > 32;
  if (!ok)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                 _("Windows could not start “%s”"), argv[0]);
  g_free (program);
  g_free (arguments);
  g_free (dir);
  g_string_free (text, TRUE);
  return ok;
}
#endif

/* `cwd`: the folder a terminal opens in; NULL for the other programs. */
static gboolean
real_spawn (gchar **argv, const gchar *cwd, GError **error)
{
#ifdef G_OS_WIN32
  if (cwd != NULL)
    return open_console (argv, cwd, error);
#endif
  gchar  **env = mc_app_child_environ ();
  gboolean ok = g_spawn_async (cwd, argv, env, G_SPAWN_SEARCH_PATH, NULL,
                               NULL, NULL, error);

  g_strfreev (env);
  return ok;
}

void
mc_window_set_launch_hooks (const McLaunchHooks *hooks)
{
  if (hooks != NULL)
    launch_hooks = *hooks;
  else
    {
      launch_hooks.open_with = NULL;
      launch_hooks.spawn = NULL;
    }
}

/* Opens a file with the program the desktop associates to its type, and
 * says which: that program may already be open somewhere else, and the
 * file shows there. */
/* The type of the file itself, asked now. The listing's quick guess, by
 * the name only and without following links, would take a link to a text
 * for a link, and a text without extension for unknown bytes. Remote files
 * keep that guess: reading them here would make the window wait. */
static gchar *
content_type_of (const McEntry *entry)
{
  GFile *file = g_file_new_for_uri (entry->uri);
  gchar *type = NULL;

  if (g_file_is_native (file))
    {
      GFileInfo *info = g_file_query_info (
          file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
          G_FILE_QUERY_INFO_NONE, NULL, NULL);

      if (info != NULL)
        {
          type = g_strdup (g_file_info_get_content_type (info));
          g_object_unref (info);
        }
    }
  g_object_unref (file);
  return type != NULL ? type : g_strdup (mc_entry_get_content_type (entry));
}

static void
say_it_is_a_copy (McWindow *w, const McEntry *entry)
{
  gchar *name = g_filename_display_name (entry->name);

  notify (w, GTK_MESSAGE_INFO,
          g_str_has_prefix (entry->uri, "sftp://")
              ? _("A copy of “%s” is open, only to be read: to change it, copy "
                  "it to this computer")
              : _("A copy of “%s” is open, only to be read: to "
                  "change it, copy it out of the archive"), name);
  g_free (name);
}


static void
open_the_copy (McWindow *w, const McEntry *entry, gpointer data)
{
  open_with_default (w, entry);
}

static void
open_with_default (McWindow *w, const McEntry *entry)
{
  gchar       *type;
  GAppInfo    *app;
  gchar       *name = g_filename_display_name (entry->name);
  GError      *error = NULL;
  gboolean     ok;

  if (fetch_first (w, entry, open_the_copy, NULL, NULL))
    {
      g_free (name);
      return;
    }
  type = content_type_of (entry);
  app = g_app_info_get_default_for_type (type, FALSE);
  if (app == NULL)
    {
      gchar *description = g_content_type_get_description (type);

      notify (w, GTK_MESSAGE_WARNING, _("No program is set to open “%s” (%s)"),
              name, description);
      g_free (description);
      g_free (name);
      g_free (type);
      return;
    }
  g_free (type);
  ok = launch_hooks.open_with != NULL
           ? launch_hooks.open_with (app, entry->uri, &error)
           : real_open_with (app, entry->uri, &error);
  if (ok)
    mc_remote_used (entry->uri);
  if (ok && is_a_copy (w, entry))
    say_it_is_a_copy (w, entry);
  else if (ok)
    notify (w, GTK_MESSAGE_INFO, _("Opening “%s” with %s"), name,
            g_app_info_get_display_name (app));
  else
    {
      notify (w, GTK_MESSAGE_ERROR, _("Cannot open “%s” with %s: %s"), name,
              g_app_info_get_display_name (app), error->message);
      g_error_free (error);
    }
  g_object_unref (app);
  g_free (name);
}

static void open_entry_with (McWindow *w, const McEntry *entry, GAppInfo *app);

static void
open_the_copy_with (McWindow *w, const McEntry *entry, gpointer app)
{
  open_entry_with (w, entry, app);
}

/* Launches `app` on the file at the cursor, and says so. */
static void
open_entry_with (McWindow *w, const McEntry *entry, GAppInfo *app)
{
  gchar   *name;
  GError  *error = NULL;
  gboolean ok;

  g_object_ref (app);
  if (fetch_first (w, entry, open_the_copy_with, app, g_object_unref))
    return;
  g_object_unref (app);
  name = g_filename_display_name (entry->name);
  ok = launch_hooks.open_with != NULL
                    ? launch_hooks.open_with (app, entry->uri, &error)
                    : real_open_with (app, entry->uri, &error);
  if (ok)
    mc_remote_used (entry->uri);
  if (ok && is_a_copy (w, entry))
    say_it_is_a_copy (w, entry);
  else if (ok)
    notify (w, GTK_MESSAGE_INFO, _("Opening “%s” with %s"), name,
            g_app_info_get_display_name (app));
  else
    {
      show_error (w, _("Cannot open the file"), error->message);
      g_error_free (error);
    }
  g_free (name);
}

/* The programs that say they open this file's type, the default first. */
static GList *
programs_for (const McEntry *entry)
{
  gchar *type = content_type_of (entry);
  GList *apps = g_app_info_get_recommended_for_type (type);

  g_free (type);
  return apps;
}

/* "Open With" › a program, by its id ("org.gnome.eog.desktop"). */
static void
on_open_with (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow      *w = user_data;
  const McEntry *entry = mc_panel_get_cursor_entry (active_panel (w));
  const gchar   *id = g_variant_get_string (parameter, NULL);
  GList         *apps, *l;
  GAppInfo      *found = NULL;

  if (entry == NULL)
    return;
  apps = g_app_info_get_all ();
  for (l = apps; l != NULL && found == NULL; l = l->next)
    if (g_strcmp0 (g_app_info_get_id (l->data), id) == 0)
      found = g_object_ref (l->data);
  g_list_free_full (apps, g_object_unref);
  if (found == NULL)
    {
      notify (w, GTK_MESSAGE_WARNING, _("The program “%s” is not installed"), id);
      return;
    }
  open_entry_with (w, entry, found);
  g_object_unref (found);
}

/* "Open With" › Other Application…: the desktop's own chooser. */
static void
on_open_with_other (GSimpleAction *action, GVariant *parameter,
                    gpointer user_data)
{
  McWindow      *w = user_data;
  const McEntry *entry = mc_panel_get_cursor_entry (active_panel (w));
  McEntry       *copy;
  gchar         *type;
  GtkWidget     *dialog;

  if (entry == NULL)
    return;
  copy = mc_entry_copy (entry);
  type = content_type_of (entry);
  dialog = gtk_app_chooser_dialog_new_for_content_type (GTK_WINDOW (w->window),
                                       GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                       type);
  g_free (type);
  gtk_widget_set_name (dialog, "open-with-dialog");
  if (gtk_dialog_run (GTK_DIALOG (dialog)) == GTK_RESPONSE_OK)
    {
      GAppInfo *app = gtk_app_chooser_get_app_info (GTK_APP_CHOOSER (dialog));

      if (app != NULL)
        {
          open_entry_with (w, copy, app);
          g_object_unref (app);
        }
    }
  gtk_widget_destroy (dialog);
  mc_entry_free (copy);
}

/* F3, Open: a folder (or an archive a plugin reads) is entered, ".." goes
 * up, a file goes to its program. */
static void
on_view (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow      *w = user_data;
  McPanel       *panel = active_panel (w);
  const McEntry *at = mc_panel_get_cursor_entry (panel);
  McEntry       *entry;
  gchar         *inside;

  if (at == NULL)
    {
      mc_panel_go_up (panel);
      return;
    }
  entry = mc_entry_copy (at);     /* the panel's goes if it changes folder */
  inside = entry->is_dir ? g_strdup (entry->uri) : mc_vfs_enter (entry);
  if (inside != NULL)
    mc_panel_set_location (panel, inside);
  else
    open_with_default (w, entry);
  g_free (inside);
  mc_entry_free (entry);
}

static void edit_entry (McWindow *w, const McEntry *at, gpointer data);

/* F4: the editor of the settings, which is given the path of a local file
 * and the location of any other. Without that program, the default one. */
static void
on_edit (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow      *w = user_data;
  const McEntry *at = mc_panel_get_cursor_entry (active_panel (w));

  if (at == NULL || at->is_dir)
    notify (w, GTK_MESSAGE_WARNING, "%s", why_not_edit (w));
  else if (!fetch_first (w, at, edit_entry, NULL, NULL))
    edit_entry (w, at, NULL);
}

static void
edit_entry (McWindow *w, const McEntry *at, gpointer data)
{
  McEntry     *entry = mc_entry_copy (at);
  const gchar *editor = settings_get ()->editor;
  gchar       *program;

  program = editor != NULL ? g_find_program_in_path (editor) : NULL;
  if (program == NULL)
    open_with_default (w, entry);
  else
    {
      GFile  *file = g_file_new_for_uri (entry->uri);
      gchar  *path = g_file_get_path (file);
      gchar  *argv[] = { program, path != NULL ? path : entry->uri, NULL };
      GError *error = NULL;

      gchar  *name = g_filename_display_name (entry->name);
      gboolean ok = launch_hooks.spawn != NULL
                        ? launch_hooks.spawn (argv, NULL, &error)
                        : real_spawn (argv, NULL, &error);

      if (ok)
        mc_remote_used (entry->uri);
      if (ok && is_a_copy (w, entry))
        say_it_is_a_copy (w, entry);
      else if (ok)
        notify (w, GTK_MESSAGE_INFO, _("Editing “%s” with %s"), name, editor);
      else
        {
          show_error (w, _("Cannot start the editor"), error->message);
          g_error_free (error);
        }
      g_free (name);
      g_free (path);
      g_object_unref (file);
      g_free (program);
    }
  mc_entry_free (entry);
}

/* A terminal in the folder `here`; on a server, a shell of the server. */
static void
open_terminal (McWindow *w, const gchar *here)
{
  GFile       *file = here != NULL && mc_vfs_for_uri (here) == mc_vfs_gio ()
      ? g_file_new_for_uri (here) : NULL;
  gboolean     remote = here != NULL && g_str_has_prefix (here, "sftp://");
  gchar       *dir = file != NULL && !remote ? g_file_get_path (file) : NULL;
  gchar       *server = remote ? g_strdup (here)
                        : dir != NULL ? mc_terminal_mounted_from (dir) : NULL;
  gchar      **argv = NULL;
  GError      *error = NULL;

  g_clear_object (&file);
  if (server != NULL)
    {
      gchar  *ini = g_build_filename (g_get_user_config_dir (),
                                      "manzolo-commander", "ssh-places.ini",
                                      NULL);
      gchar  *key = mc_terminal_saved_key (ini, server);
      gchar **ssh = mc_terminal_ssh (server, key);

      g_free (key);
      g_free (ini);
      g_free (server);
      if (ssh == NULL)
        {
          notify (w, GTK_MESSAGE_WARNING,
                  _("A terminal on a server needs the program ssh"));
          g_free (dir);
          return;
        }
      argv = mc_terminal_command_running (settings_get ()->terminal,
                                          (const gchar *const *) ssh);
      g_strfreev (ssh);
      g_free (dir);
      dir = g_strdup (g_get_home_dir ());
    }
  else if (dir == NULL)
    {
      notify (w, GTK_MESSAGE_WARNING,
              _("A terminal opens in the folders of the disks and of the SSH servers: this is not one"));
      return;
    }
  else
    argv = mc_terminal_command (settings_get ()->terminal, dir);
  if (argv == NULL)
    show_error (w, _("No terminal was found"),
                _("Name one in Edit › Preferences…, under Programs."));
  else if (!(launch_hooks.spawn != NULL
                 ? launch_hooks.spawn (argv, dir, &error)
                 : real_spawn (argv, dir, &error)))
    {
      show_error (w, _("Cannot start the terminal"), error->message);
      g_error_free (error);
    }
  g_strfreev (argv);
  g_free (dir);
}

/* ---- leaving a server ---------------------------------------------------- */

typedef struct {
  GtkWidget *window;            /* NULL: closed meanwhile */
  gchar     *name;
} Leaving;

static gboolean
leave_server (const gchar *root, gpointer user_data)
{
  Leaving *l = user_data;

  return l->window == NULL || mc_window_leave_location (l->window, root);
}

static void
on_server_left (const GError *error, gpointer user_data)
{
  Leaving  *l = user_data;
  McWindow *w = l->window != NULL ? get_data (l->window) : NULL;

  if (w != NULL && error == NULL)
    notify (w, GTK_MESSAGE_INFO, _("Disconnected from %s"), l->name);
  else if (w != NULL && !g_error_matches (error, G_IO_ERROR,
                                          G_IO_ERROR_FAILED_HANDLED))
    show_error (w, _("The connection stays open"), error->message);
  g_clear_weak_pointer (&l->window);
  g_free (l->name);
  g_free (l);
}

static void
disconnect_panel (McWindow *w, McPanel *panel)
{
  const gchar     *here = mc_panel_get_location (panel);
  gchar           *root = mc_remote_root (here);
  GMountOperation *operation;
  Leaving         *l;

  if (root == NULL)
    return;
  if (w->busy)
    {
      notify (w, GTK_MESSAGE_WARNING, "%s",
              _("Wait for the operation in progress to end"));
      g_free (root);
      return;
    }
  l = g_new0 (Leaving, 1);
  g_set_weak_pointer (&l->window, w->window);
  if (g_str_has_prefix (root, "file:"))
    {
      gchar *path = g_filename_from_uri (root, NULL, NULL);

      l->name = g_filename_display_basename (path);
      g_free (path);
    }
  else
    {
      l->name = g_strdup (strstr (root, "://") + 3);
      l->name[strlen (l->name) - 1] = '\0';     /* the "/" at the end */
    }
  operation = gtk_mount_operation_new (GTK_WINDOW (w->window));
  mc_remote_disconnect (here, operation, leave_server, on_server_left, l);
  g_object_unref (operation);
  g_free (root);
}

static void
on_disconnect (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  disconnect_panel (user_data, active_panel (user_data));
}

static void
on_panel_disconnect (McPanel *panel, gpointer user_data)
{
  disconnect_panel (user_data, panel);
}

/* Shift+F12: a terminal of its own, in the folder of the active panel. */
static void
on_terminal (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  open_terminal (user_data, mc_panel_get_location (active_panel (user_data)));
}

/* The folder at the cursor, not ".."; or NULL. */
static const McEntry *
folder_at_cursor (McPanel *panel)
{
  const McEntry *entry = mc_panel_get_cursor_entry (panel);

  return entry != NULL && entry->is_dir && !g_str_equal (entry->name, "..")
             ? entry : NULL;
}

/* In the menu of a folder: in that one. */
static void
on_terminal_in (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McPanel       *panel = active_panel (user_data);
  const McEntry *entry = folder_at_cursor (panel);

  open_terminal (user_data, entry != NULL ? entry->uri
                                          : mc_panel_get_location (panel));
}

/* ---- the terminal under the panels (F12) --------------------------------- */

static void
set_shell_state (McWindow *w, gboolean shown)
{
  GAction *action = g_action_map_lookup_action (G_ACTION_MAP (w->window),
                                                "shell");

  g_simple_action_set_state (G_SIMPLE_ACTION (action),
                             g_variant_new_boolean (shown));
}

#ifdef G_OS_UNIX
static const gchar *
user_shell (void)
{
  const gchar *shell = g_getenv ("SHELL");

  return shell != NULL && g_path_is_absolute (shell) ? shell : "/bin/sh";
}

/* The folder of the active panel as the shell knows it: a path on this
 * computer. NULL for an archive, the wastebasket, a server. */
static gchar *
shell_folder_of (McWindow *w)
{
  const gchar *here = mc_panel_get_location (active_panel (w));
  GFile       *file = here != NULL && mc_vfs_for_uri (here) == mc_vfs_gio ()
                      && g_str_has_prefix (here, "file://")
      ? g_file_new_for_uri (here) : NULL;
  gchar       *dir = file != NULL ? g_file_get_path (file) : NULL;

  g_clear_object (&file);
  if (dir != NULL && !g_file_test (dir, G_FILE_TEST_IS_DIR))
    g_clear_pointer (&dir, g_free);
  return dir;
}

static gboolean
shell_shown (McWindow *w)
{
  return w->shell != NULL &&
         gtk_widget_get_visible (mc_shell_pane_get_widget (w->shell));
}

/* The shell goes where the active panel is, while the keyboard is in the
 * panels: with the focus in the terminal its folder is the user's business.
 * Asked once for each folder, so that a "cd" typed by hand is not undone by
 * the next move of the cursor. */
static void
shell_follow (McWindow *w)
{
  gchar *dir;

  if (!shell_shown (w) || mc_shell_pane_has_focus (w->shell))
    return;
  dir = shell_folder_of (w);
  if (dir != NULL && g_strcmp0 (dir, w->shell_followed) != 0)
    {
      mc_shell_pane_go_to (w->shell, dir);
      g_free (w->shell_followed);
      w->shell_followed = g_strdup (dir);
    }
  g_free (dir);
}

static void
set_shell_shown (McWindow *w, gboolean shown)
{
  gtk_widget_set_visible (mc_shell_pane_get_widget (w->shell), shown);
  set_shell_state (w, shown);
  if (shown)
    mc_shell_pane_grab_focus (w->shell);
  else
    mc_panel_grab_focus (active_panel (w));
}

/* "exit", or a shell that did not start: the panels have the window back. */
static void
on_shell_ended (const GError *error, gpointer user_data)
{
  McWindow *w = user_data;

  g_clear_pointer (&w->shell_followed, g_free);
  if (shell_shown (w))
    set_shell_shown (w, FALSE);
  if (error != NULL)
    notify (w, GTK_MESSAGE_ERROR, "%s", error->message);
}

/* Shows the terminal, with a shell in the folder of the active panel. FALSE
 * where there is no VTE. */
static gboolean
show_shell (McWindow *w)
{
  gchar *dir = shell_folder_of (w);

  if (w->shell == NULL)
    {
      gint height = gtk_widget_get_allocated_height (w->shell_split);

      w->shell = mc_shell_pane_new ("win.shell", on_shell_ended, w);
      if (w->shell == NULL)
        {
          g_free (dir);
          return FALSE;
        }
      gtk_paned_pack2 (GTK_PANED (w->shell_split),
                       mc_shell_pane_get_widget (w->shell), FALSE, FALSE);
      /* A third of the window, and no more than a dozen lines: the file
       * lists are what the window is for. */
      gtk_paned_set_position (GTK_PANED (w->shell_split),
                              height - MIN (height / 3, 260));
    }
  if (!mc_shell_pane_is_running (w->shell))
    mc_shell_pane_start (w->shell, user_shell (),
                         dir != NULL ? dir : g_get_home_dir ());
  else if (dir != NULL)
    mc_shell_pane_go_to (w->shell, dir);
  g_free (w->shell_followed);
  w->shell_followed = dir;
  set_shell_shown (w, TRUE);
  return TRUE;
}

/* With the focus in the terminal every key is its own, Ctrl+C and Tab
 * included, but for the few that act on it. F12 with the terminal open and
 * the focus in the panels goes to it: it hides it from inside. */
static gboolean
shell_key (McWindow *w, GdkEventKey *event)
{
  static const gchar *const kept[] = { "shell", "terminal", "fullscreen" };
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (w->window));
  guint           state = event->state & gtk_accelerator_get_default_mod_mask ();
  guint           key = gdk_keyval_to_lower (event->keyval);
  gsize           i;

  if (!shell_shown (w))
    return FALSE;
  if (!mc_shell_pane_has_focus (w->shell))
    {
      if (key != GDK_KEY_F12 || state != 0)
        return FALSE;
      mc_shell_pane_grab_focus (w->shell);
      return TRUE;
    }
  for (i = 0; app != NULL && i < G_N_ELEMENTS (kept); i++)
    {
      gchar   *action = g_strconcat ("win.", kept[i], NULL);
      gchar  **accels = gtk_application_get_accels_for_action (app, action);
      gboolean its = FALSE;
      gsize    j;

      for (j = 0; accels[j] != NULL; j++)
        {
          guint           accel_key;
          GdkModifierType accel_state;

          gtk_accelerator_parse (accels[j], &accel_key, &accel_state);
          its |= accel_key != 0 && accel_key == key && accel_state == state;
        }
      g_strfreev (accels);
      g_free (action);
      if (its)
        {
          g_action_group_activate_action (G_ACTION_GROUP (w->window), kept[i],
                                          NULL);
          return TRUE;
        }
    }
  if (state == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && key == GDK_KEY_c)
    mc_shell_pane_copy (w->shell);
  else if (state == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && key == GDK_KEY_v)
    mc_shell_pane_paste (w->shell);
  /* Back to the panels, the terminal left open. */
  else if (state == GDK_CONTROL_MASK
           && (event->keyval == GDK_KEY_Tab
               || event->keyval == GDK_KEY_ISO_Left_Tab))
    mc_panel_grab_focus (active_panel (w));
  else
    gtk_window_propagate_key_event (GTK_WINDOW (w->window), event);
  return TRUE;
}
#endif

/* F12: the terminal under the panels, shown or hidden; its shell goes on
 * while it is hidden. Where it cannot be (no VTE library, Windows) the key
 * opens the terminal of the desktop, as it always did. */
static void
on_shell_changed (GSimpleAction *action, GVariant *state, gpointer user_data)
{
  McWindow *w = user_data;

#ifdef G_OS_UNIX
  if (!g_variant_get_boolean (state))
    {
      if (w->shell != NULL)
        set_shell_shown (w, FALSE);
      return;
    }
  if (show_shell (w))
    return;
#endif
  set_shell_state (w, FALSE);
  if (g_variant_get_boolean (state))
    open_terminal (w, mc_panel_get_location (active_panel (w)));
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
on_go_back (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow *w = user_data;

  mc_panel_go_back (active_panel (w));
}

static void
on_go_forward (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McWindow *w = user_data;

  mc_panel_go_forward (active_panel (w));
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

static void
on_browse (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  mc_panel_browse (active_panel (user_data));
}

static void
on_recent_folders (GSimpleAction *action, GVariant *parameter,
                   gpointer user_data)
{
  mc_panel_show_recent (active_panel (user_data));
}

static void
on_clear_recent_folders (GSimpleAction *action, GVariant *parameter,
                         gpointer user_data)
{
  mc_recent_clear ();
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

/* Alt+Enter: the item under the cursor or, on "..", the folder shown. */
static void
on_properties (GSimpleAction *action, GVariant *parameter,
               gpointer user_data)
{
  McWindow      *w = user_data;
  McPanel       *panel = active_panel (w);
  const McEntry *at = mc_panel_get_cursor_entry (panel);
  const gchar   *here = mc_panel_get_location (panel);
  McEntry       *folder = NULL;
  McDirSize      size;
  gboolean       measured = FALSE;

  if (at == NULL && here != NULL)
    {
      GError *error = NULL;

      folder = mc_vfs_for_uri (here)->stat (here, NULL, &error);
      if (folder == NULL)
        {
          show_error (w, _("No properties to show"),
                      error != NULL ? error->message : NULL);
          g_clear_error (&error);
          return;
        }
      at = folder;
    }
  if (at == NULL)
    return;
  if (folder == NULL)
    measured = mc_panel_get_folder_size (panel, at->name, &size);
  mc_properties_show (GTK_WINDOW (w->window), at, measured ? &size : NULL);
  mc_entry_free (folder);
}

/* Ctrl+Space: what the folders hold, in the Size column. */
static void
on_folder_size (GSimpleAction *action, GVariant *parameter,
                gpointer user_data)
{
  McWindow *w = user_data;

  if (mc_panel_measure_folders (active_panel (w)) == 0)
    notify (w, GTK_MESSAGE_INFO, "%s",
            _("No folder to measure: put the cursor on one, or mark some"));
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

/* ---- the preview ------------------------------------------------------- */

/* The lines round the preview on `side`, for this entry; NULL or "..":
 * nothing in particular. */
static void
describe_preview (McWindow *w, gint side, const McEntry *entry)
{
  gboolean   file = entry != NULL && g_strcmp0 (entry->name, "..") != 0;
  gchar     *type, *kind, *title, *size, *when, *details;
  GDateTime *date;

  if (!file)
    {
      gtk_label_set_text (GTK_LABEL (w->preview_kind[side]), _("Preview"));
      gtk_label_set_text (GTK_LABEL (w->preview_file[side]), "");
      gtk_label_set_text (GTK_LABEL (w->preview_details[side]), "");
      return;
    }
  type = mc_entry_get_content_type (entry);
  kind = g_content_type_get_description (type);
  title = g_strdup_printf (_("Preview — %s"), kind);
  size = entry->is_dir ? g_strdup ("") : g_format_size (entry->size);
  date = entry->mtime > 0 ? g_date_time_new_from_unix_local (entry->mtime)
                          : NULL;
  when = mc_date_text (entry->mtime > 0 ? entry->mtime : 0,
                       settings_get ()->dates, NULL);
  details = g_strconcat (size, *size != '\0' && *when != '\0' ? ", " : "",
                         when, NULL);
  gtk_label_set_text (GTK_LABEL (w->preview_kind[side]), title);
  gtk_label_set_text (GTK_LABEL (w->preview_file[side]), entry->name);
  gtk_label_set_text (GTK_LABEL (w->preview_details[side]), details);
  if (date != NULL)
    g_date_time_unref (date);
  g_free (type);
  g_free (kind);
  g_free (title);
  g_free (size);
  g_free (when);
  g_free (details);
}

static GtkWidget *
line_label (const gchar *style_class)
{
  GtkWidget *label = gtk_label_new ("");

  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_MIDDLE);
  if (style_class != NULL)
    gtk_style_context_add_class (gtk_widget_get_style_context (label),
                                 style_class);
  return label;
}

static GtkWidget *
full_button (void)
{
  GtkWidget *button = gtk_button_new_from_icon_name ("view-fullscreen-symbolic",
                                                     GTK_ICON_SIZE_MENU);

  gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
  gtk_widget_set_can_focus (button, FALSE);
  gtk_widget_set_tooltip_text (button, _("On the whole screen, and back "
                                       "(Shift+F11, or a double click)"));
  gtk_actionable_set_action_name (GTK_ACTIONABLE (button), "win.full-preview");
  return button;
}

/* The preview in the place of a panel, made as one: line by line it goes on
 * where the other panel stops. */
static GtkWidget *
build_side_preview (McWindow *w, gint side)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *kind = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *name = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *close = gtk_button_new_from_icon_name ("window-close-symbolic",
                                                    GTK_ICON_SIZE_MENU);

  gtk_style_context_add_class (gtk_widget_get_style_context (box), "mc-panel");
  gtk_style_context_add_class (gtk_widget_get_style_context (kind), "mc-disk");
  gtk_style_context_add_class (gtk_widget_get_style_context (name), "mc-path");
  w->preview_kind[side] = line_label (NULL);
  w->preview_file[side] = line_label (NULL);
  w->preview_details[side] = line_label ("mc-status");
  gtk_widget_set_can_focus (close, FALSE);
  gtk_widget_set_tooltip_text (close, _("Close the preview (F9)"));
  gtk_actionable_set_action_name (GTK_ACTIONABLE (close), "app.preview");

  gtk_box_pack_start (GTK_BOX (kind), w->preview_kind[side], TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (name),
                      gtk_image_new_from_icon_name ("text-x-generic-symbolic",
                                                    GTK_ICON_SIZE_MENU),
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (name), w->preview_file[side], TRUE, TRUE, 0);
  gtk_box_pack_end (GTK_BOX (name), close, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (name), full_button (), FALSE, FALSE, 0);
  w->preview_close[side] = close;
  gtk_box_pack_start (GTK_BOX (box), kind, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), name, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), mc_preview_get_widget (w->previews[side]),
                      TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), w->preview_details[side], FALSE, FALSE, 0);
  return box;
}

/* The box shows the entry, and its header says which one. */
static void
show_in_preview_box (McWindow *w, const McEntry *entry)
{
  gtk_label_set_text (GTK_LABEL (w->preview_name),
                      entry != NULL && g_strcmp0 (entry->name, "..") != 0
                          ? entry->name : "");
  mc_preview_show (w->preview_box, entry);
}

static void
update_preview_box (McWindow *w)
{
  Settings *s = settings_get ();

  if (!s->preview_box || s->preview)
    {
      gtk_widget_hide (w->preview_frame);
      if (w->preview_box != NULL)
        {
          /* Cancel the delayed load as well as releasing its content. */
          gtk_widget_destroy (mc_preview_get_widget (w->preview_box));
          mc_preview_free (w->preview_box);
          w->preview_box = NULL;
        }
      return;
    }

  if (w->preview_box == NULL)
    {
      w->preview_box = mc_preview_new ();
      mc_preview_set_passive (w->preview_box);
      gtk_container_add (GTK_CONTAINER (w->preview_viewport),
                          mc_preview_get_widget (w->preview_box));
      w->restore_preview_height = TRUE;
      gtk_widget_show_all (w->preview_viewport);
      gtk_widget_show (w->preview_frame);
    }
  show_in_preview_box (w, mc_panel_get_cursor_entry (active_panel (w)));
}

static void
on_preview_split_allocated (GtkWidget *widget, GtkAllocation *allocation,
                            gpointer user_data)
{
  McWindow *w = user_data;
  Settings *s = settings_get ();

  if (w->preview_box == NULL || w->full)
    return;
  if (w->restore_preview_height)
    {
      /* Restore a height, not a fraction of the window: extra space goes
       * to the file lists when the window grows. Use the actual allocation
       * so that the divider's theme-dependent size is accounted for. */
      gint height = s->preview_box_height;

      /* Until its divider is dragged the box takes two fifths of the
       * space: enough to read a page in. */
      if (height <= 0)
        height = allocation->height * MC_PREVIEW_BOX_SHARE;
      gtk_paned_set_position (GTK_PANED (widget),
                              MAX (0, gtk_paned_get_position (
                                          GTK_PANED (widget)) +
                                      gtk_widget_get_allocated_height (
                                          w->preview_frame) -
                                      height));
      w->restore_preview_height = FALSE;
    }
  else
    s->preview_box_height = gtk_widget_get_allocated_height (w->preview_frame);
}

static GtkWidget *
build_preview_split (McWindow *w, GtkWidget *panels)
{
  GtkWidget *scroller = gtk_scrolled_window_new (NULL, NULL);

  /* The viewport keeps a tall plugin widget or fallback card from
   * imposing its minimum height on the two file lists. */
  gtk_widget_set_can_focus (scroller, FALSE);
  w->preview_viewport = gtk_viewport_new (NULL, NULL);
  gtk_viewport_set_shadow_type (GTK_VIEWPORT (w->preview_viewport),
                                GTK_SHADOW_NONE);
  gtk_container_add (GTK_CONTAINER (scroller), w->preview_viewport);
  w->preview_frame = gtk_frame_new (NULL);
  gtk_style_context_add_class (gtk_widget_get_style_context (w->preview_frame),
                               "mc-inset");
  gtk_style_context_add_class (gtk_widget_get_style_context (w->preview_frame),
                               "mc-preview-frame");
  /* A header: "Preview", the file shown, and a button that closes the box
   * (as Shift+F9). */
  {
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *title = gtk_label_new (_("Preview"));
    GtkWidget *close = gtk_button_new_from_icon_name ("window-close-symbolic",
                                                      GTK_ICON_SIZE_MENU);

    gtk_style_context_add_class (gtk_widget_get_style_context (head),
                                 "mc-preview-head");
    gtk_style_context_add_class (gtk_widget_get_style_context (title),
                                 "mc-preview-title");
    w->preview_name = gtk_label_new ("");
    gtk_widget_set_name (w->preview_name, "preview-name");
    gtk_style_context_add_class (gtk_widget_get_style_context (w->preview_name),
                                 "mc-preview-name");
    gtk_label_set_xalign (GTK_LABEL (w->preview_name), 0.0);
    gtk_label_set_ellipsize (GTK_LABEL (w->preview_name),
                             PANGO_ELLIPSIZE_MIDDLE);
    gtk_button_set_relief (GTK_BUTTON (close), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus (close, FALSE);
    gtk_widget_set_tooltip_text (close, _("Close the preview box (Shift+F9)"));
    gtk_actionable_set_action_name (GTK_ACTIONABLE (close), "app.preview-box");
    gtk_box_pack_start (GTK_BOX (head), title, FALSE, FALSE, 0);
    gtk_box_pack_start (GTK_BOX (head), w->preview_name, TRUE, TRUE, 0);
    gtk_box_pack_end (GTK_BOX (head), close, FALSE, FALSE, 0);
    gtk_box_pack_end (GTK_BOX (head), full_button (), FALSE, FALSE, 0);
    w->preview_close[2] = close;
    gtk_box_pack_start (GTK_BOX (box), head, FALSE, FALSE, 0);
    gtk_box_pack_start (GTK_BOX (box), scroller, TRUE, TRUE, 0);
    gtk_container_add (GTK_CONTAINER (w->preview_frame), box);
    gtk_widget_show_all (box);
  }
  gtk_widget_set_size_request (w->preview_frame, -1, 80);
  gtk_widget_show_all (scroller);
  gtk_widget_set_no_show_all (w->preview_frame, TRUE);

  w->preview_split = gtk_paned_new (GTK_ORIENTATION_VERTICAL);
  gtk_widget_set_can_focus (w->preview_split, FALSE);
  gtk_paned_pack1 (GTK_PANED (w->preview_split), panels, TRUE, FALSE);
  gtk_paned_pack2 (GTK_PANED (w->preview_split), w->preview_frame,
                   FALSE, FALSE);
  g_signal_connect (w->preview_split, "size-allocate",
                    G_CALLBACK (on_preview_split_allocated), w);
  return w->preview_split;
}

static void
update_preview (McWindow *w)
{
  gboolean on = settings_get ()->preview;
  gint     i;

  update_preview_box (w);
  for (i = 0; i < 2; i++)
    {
      gboolean shows_preview = on && i != w->active;

      gtk_stack_set_visible_child_name (GTK_STACK (w->sides[i]),
                                        shows_preview ? "preview" : "panel");
      if (shows_preview)
        {
          const McEntry *entry = mc_panel_get_cursor_entry (
              w->panels[w->active]);

          describe_preview (w, i, entry);
          mc_preview_show_now (w->previews[i], entry);
        }
      else
        mc_preview_show_now (w->previews[i], NULL);
    }
}

static void update_place_here (McWindow *w);

static void
on_cursor_moved (McPanel *panel, gpointer user_data)
{
  McWindow *w = user_data;
  gint      other = w->active == 0 ? 1 : 0;

  if (settings_get ()->preview && panel == w->panels[w->active])
    {
      describe_preview (w, other, mc_panel_get_cursor_entry (panel));
      mc_preview_show (w->previews[other], mc_panel_get_cursor_entry (panel));
    }
  else if (w->preview_box != NULL && panel == w->panels[w->active])
    show_in_preview_box (w, mc_panel_get_cursor_entry (panel));
#ifdef G_OS_UNIX
  /* A folder just entered puts the cursor on its first line. */
  if (panel == w->panels[w->active])
    shell_follow (w);
#endif
  if (panel == w->panels[w->active])
    update_place_here (w);
  update_commands (w);
}

static void
on_marks_changed (McPanel *panel, gpointer user_data)
{
  update_commands (user_data);
}

/* ---- bookmarks ---------------------------------------------------------- */

static void rebuild_bookmark_bar (McWindow *w);
static void rebuild_drive_bar (McWindow *w);
static gboolean side_shown (McWindow *w, gint i);
static void apply_bars_setting (McWindow *w);
static gboolean is_fullscreen (GtkWidget *window);
static void on_drive_eject (GSimpleAction *a, GVariant *p, gpointer d);
static void on_drive_unmount (GSimpleAction *a, GVariant *p, gpointer d);
static void on_drive_open (GSimpleAction *a, GVariant *p, gpointer d);
static void on_drive_mount (GSimpleAction *a, GVariant *p, gpointer d);
static void on_drive_power_off (GSimpleAction *a, GVariant *p, gpointer d);
static void on_drive_open_tab (GSimpleAction *a, GVariant *p, gpointer d);
static void on_drive_open_other (GSimpleAction *a, GVariant *p, gpointer d);
static void on_mount_removed (GVolumeMonitor *monitor, GMount *mount,
                              gpointer user_data);

static void
save_bookmarks (McWindow *w)
{
  gchar  *path = mc_bookmarks_default_path ();
  GError *error = NULL;

  if (!mc_bookmarks_save (w->bookmarks, path, &error))
    {
      show_error (w, _("Cannot save the bookmarks"), error->message);
      g_error_free (error);
    }
  g_free (path);
}

static void
on_icon_chosen (GtkFlowBox *box, GtkFlowBoxChild *child, gpointer user_data)
{
  g_object_set_data_full (G_OBJECT (box), "mc-icon",
                          g_strdup (g_object_get_data (G_OBJECT (child),
                                                       "mc-icon")),
                          g_free);
}

/* The dialog of a bookmark: its name, its location and its icon, chosen
 * from a grid. Returns a new bookmark, or NULL if cancelled. */
static McBookmark *
edit_bookmark (McWindow *w, const gchar *title, const McBookmark *initial)
{
  const gchar *const *icons = mc_bookmarks_icon_choices ();
  GtkWidget  *dialog, *content, *grid, *name, *location, *flow, *label;
  McBookmark *result = NULL;
  guint       i;

  dialog = gtk_dialog_new_with_buttons (
      title, GTK_WINDOW (w->window),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      _("_Cancel"), GTK_RESPONSE_CANCEL, _("_Save"), GTK_RESPONSE_OK, NULL);
  gtk_dialog_set_default_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
  content = gtk_dialog_get_content_area (GTK_DIALOG (dialog));
  g_object_set (content, "margin", 12, "spacing", 8, NULL);

  grid = gtk_grid_new ();
  gtk_grid_set_row_spacing (GTK_GRID (grid), 6);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 8);
  name = gtk_entry_new ();
  gtk_entry_set_text (GTK_ENTRY (name), initial->name);
  gtk_entry_set_activates_default (GTK_ENTRY (name), TRUE);
  gtk_widget_set_hexpand (name, TRUE);
  location = gtk_entry_new ();
  gtk_entry_set_text (GTK_ENTRY (location), initial->uri);
  gtk_entry_set_activates_default (GTK_ENTRY (location), TRUE);
  label = gtk_label_new_with_mnemonic (_("_Name"));
  gtk_label_set_mnemonic_widget (GTK_LABEL (label), name);
  gtk_label_set_xalign (GTK_LABEL (label), 1.0);
  gtk_grid_attach (GTK_GRID (grid), label, 0, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), name, 1, 0, 1, 1);
  label = gtk_label_new_with_mnemonic (_("_Location"));
  gtk_label_set_mnemonic_widget (GTK_LABEL (label), location);
  gtk_label_set_xalign (GTK_LABEL (label), 1.0);
  gtk_grid_attach (GTK_GRID (grid), label, 0, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), location, 1, 1, 1, 1);
  gtk_box_pack_start (GTK_BOX (content), grid, FALSE, FALSE, 0);

  label = gtk_label_new (_("Icon"));
  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_box_pack_start (GTK_BOX (content), label, FALSE, FALSE, 0);
  flow = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow),
                                   GTK_SELECTION_SINGLE);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 11);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 11);
  g_object_set_data_full (G_OBJECT (flow), "mc-icon",
                          g_strdup (initial->icon), g_free);
  for (i = 0; icons[i] != NULL; i++)
    {
      GtkWidget *image = gtk_image_new_from_icon_name (icons[i],
                                                       GTK_ICON_SIZE_DND);
      GtkWidget *child = gtk_flow_box_child_new ();

      gtk_image_set_pixel_size (GTK_IMAGE (image), 32);
      gtk_widget_set_tooltip_text (child, icons[i]);
      gtk_container_add (GTK_CONTAINER (child), image);
      g_object_set_data (G_OBJECT (child), "mc-icon", (gpointer) icons[i]);
      gtk_container_add (GTK_CONTAINER (flow), child);
      if (g_strcmp0 (icons[i], initial->icon) == 0)
        gtk_flow_box_select_child (GTK_FLOW_BOX (flow),
                                   GTK_FLOW_BOX_CHILD (child));
    }
  g_signal_connect (flow, "child-activated", G_CALLBACK (on_icon_chosen),
                    NULL);
  gtk_box_pack_start (GTK_BOX (content), flow, FALSE, FALSE, 0);
  gtk_widget_show_all (content);

  while (gtk_dialog_run (GTK_DIALOG (dialog)) == GTK_RESPONSE_OK)
    {
      GList       *selected = gtk_flow_box_get_selected_children (
          GTK_FLOW_BOX (flow));
      const gchar *icon = selected != NULL
          ? g_object_get_data (selected->data, "mc-icon")
          : g_object_get_data (G_OBJECT (flow), "mc-icon");
      gchar       *text = g_strstrip (g_strdup (
          gtk_entry_get_text (GTK_ENTRY (name))));
      gchar       *uri = mc_vfs_uri_from_input (
          gtk_entry_get_text (GTK_ENTRY (location)));

      g_list_free (selected);
      if (*text != '\0' && uri != NULL)
        result = mc_bookmark_new (text, uri, icon);
      g_free (text);
      g_free (uri);
      if (result != NULL)
        break;
      gtk_widget_error_bell (dialog);
    }
  gtk_widget_destroy (dialog);
  return result;
}

static void
on_add_bookmark (GSimpleAction *action, GVariant *parameter,
                 gpointer user_data)
{
  McWindow    *w = user_data;
  const gchar *uri = mc_panel_get_location (active_panel (w));
  const McVfs *vfs;
  McBookmark  *initial, *made;
  gchar       *shown;

  if (uri == NULL)
    return;
  vfs = mc_vfs_for_uri (uri);
  shown = vfs->display_name (uri);
  initial = mc_bookmark_new (NULL, uri, "folder");
  initial->name = g_path_get_basename (shown);
  if (g_str_equal (initial->name, "/") || g_str_equal (initial->name, "."))
    {
      g_free (initial->name);
      initial->name = g_strdup (shown);
    }
  g_free (shown);

  made = edit_bookmark (w, _("New Bookmark"), initial);
  mc_bookmark_free (initial);
  if (made == NULL)
    return;
  g_ptr_array_add (w->bookmarks, made);
  save_bookmarks (w);
  rebuild_bookmark_bar (w);
}

/* ---- the preview on the whole screen (Shift+F11) --------------------------- */

static void apply_bars_setting (McWindow *w);

/* Everything but the preview goes, or comes back. The preview itself does not
 * move: a video goes on playing. */
static void
show_around_preview (McWindow *w)
{
  Settings *s = settings_get ();
  gboolean  whole = !w->full;
  gint      i;

  gtk_application_window_set_show_menubar (GTK_APPLICATION_WINDOW (w->window),
                                           whole);
  apply_bars_setting (w);
  apply_activity_setting (w);
  gtk_widget_set_visible (w->panels_paned, whole || s->preview);
  for (i = 0; i < 2; i++)
    {
      gtk_widget_set_visible (w->sides[i],
                              whole ? side_shown (w, i) : i != w->active);
      gtk_widget_set_visible (gtk_widget_get_parent (w->preview_kind[i]), whole);
      gtk_widget_set_visible (w->preview_details[i], whole);
    }
  for (i = 0; i < 3; i++)
    {
      gtk_actionable_set_action_name (GTK_ACTIONABLE (w->preview_close[i]),
                                      w->full ? "win.full-preview"
                                      : i == 2 ? "app.preview-box"
                                               : "app.preview");
      gtk_widget_set_tooltip_text (w->preview_close[i],
                                   w->full ? _("Back to the panels (Esc)")
                                   : i == 2 ? _("Close the preview box (Shift+F9)")
                                            : _("Close the preview (F9)"));
    }
}

static void
set_full_preview (McWindow *w, gboolean on)
{
  Settings     *s = settings_get ();
  GActionGroup *app = G_ACTION_GROUP (
      gtk_window_get_application (GTK_WINDOW (w->window)));

  if (on == w->full)
    return;
  if (on)
    {
      w->full_opened = !s->preview && !s->preview_box;
      if (w->full_opened)
        g_action_group_change_action_state (app, "preview",
                                            g_variant_new_boolean (TRUE));
      w->full_was = is_fullscreen (w->window);
      w->full = TRUE;
      show_around_preview (w);
      gtk_window_fullscreen (GTK_WINDOW (w->window));
    }
  else
    {
      w->full = FALSE;
      w->restore_preview_height = TRUE;
      show_around_preview (w);
      if (!w->full_was)
        gtk_window_unfullscreen (GTK_WINDOW (w->window));
      if (w->full_opened && s->preview)
        g_action_group_change_action_state (app, "preview",
                                            g_variant_new_boolean (FALSE));
      mc_panel_grab_focus (active_panel (w));
    }
  g_simple_action_set_state (
      G_SIMPLE_ACTION (g_action_map_lookup_action (G_ACTION_MAP (w->window),
                                                   "full-preview")),
      g_variant_new_boolean (on));
}

static void
on_full_preview_changed (GSimpleAction *action, GVariant *state,
                         gpointer user_data)
{
  set_full_preview (user_data, g_variant_get_boolean (state));
}

/* Alt opens the menus; not behind a question, nor with only the preview on
 * the screen. In the terminal it is for what runs there. */
static gboolean
may_open_menus (gpointer user_data)
{
  McWindow *w = user_data;

#ifdef G_OS_UNIX
  if (shell_shown (w) && mc_shell_pane_has_focus (w->shell))
    return FALSE;
#endif
  return !is_asking (w) && !w->full;
}

/* With the panels out of sight no key may act on their files: only those of
 * the preview, those that leave, and Quit. */
static gboolean
on_window_key (GtkWidget *widget, GdkEventKey *event,
                        gpointer user_data)
{
  McWindow  *w = user_data;
  McPreview *preview;
  gboolean   control = (event->state & GDK_CONTROL_MASK) != 0;

  /* A question takes the keyboard whole: no command starts behind it. */
  if (is_asking (w))
    {
      mc_sheet_key (mc_sheet_shown (GTK_OVERLAY (w->stage)), event);
      return TRUE;
    }
#ifdef G_OS_UNIX
  if (shell_key (w, event))
    return TRUE;
#endif
  if (!w->full)
    return place_key (w, event);
  preview = settings_get ()->preview ? w->previews[1 - w->active]
                                     : w->preview_box;
  if (event->keyval == GDK_KEY_Escape)
    {
      set_full_preview (w, FALSE);
      return TRUE;
    }
  if (control && (event->keyval == GDK_KEY_Right
                  || event->keyval == GDK_KEY_Left))
    {
      mc_panel_step_file (active_panel (w), event->keyval == GDK_KEY_Right);
      return TRUE;
    }
  if (preview != NULL && !control && mc_preview_key (preview, event))
    return TRUE;
  return !(event->keyval == GDK_KEY_F9 || event->keyval == GDK_KEY_F10
           || event->keyval == GDK_KEY_F11
           || (control && gdk_keyval_to_lower (event->keyval) == GDK_KEY_q));
}

/* ---- the whole screen (F11) ---------------------------------------------- */

static void
on_fullscreen_changed (GSimpleAction *action, GVariant *state,
                       gpointer user_data)
{
  GtkWindow *window = GTK_WINDOW (((McWindow *) user_data)->window);

  /* The state follows the window (on_window_state): asked, not set. */
  if (g_variant_get_boolean (state))
    gtk_window_fullscreen (window);
  else
    gtk_window_unfullscreen (window);
}

/* Back to the window: what other programs changed in the folders shown
 * appears. Local folders only: a network folder could keep the window
 * waiting; Ctrl+R reads those. */
static gboolean on_away_check (gpointer user_data);

/* Where the focus went is looked at a moment later: the window that takes
 * it gets it after the one that gives it up has let it go. */
static void
schedule_away_check (McWindow *w)
{
  if (w->away_check == 0)
    w->away_check = g_timeout_add (100, on_away_check, w);
}

static void
on_away_window_active (GObject *other, GParamSpec *pspec, gpointer user_data)
{
  if (!gtk_window_is_active (GTK_WINDOW (other)))
    schedule_away_check (user_data);
}

static void
on_away_window_unmap (GtkWidget *other, gpointer user_data)
{
  schedule_away_check (user_data);
}

static void
stop_watching_away (McWindow *w)
{
  if (w->away_window != NULL)
    {
      g_signal_handlers_disconnect_by_func (w->away_window,
                                            on_away_window_active, w);
      g_signal_handlers_disconnect_by_func (w->away_window,
                                            on_away_window_unmap, w);
      g_object_remove_weak_pointer (G_OBJECT (w->away_window),
                                    (gpointer *) &w->away_window);
      w->away_window = NULL;
    }
}

/* Is one of this program's windows, other than the main one, in front?
 * Then the person is still here: watched until it lets the focus go. */
static void
check_where_focus_is (McWindow *w)
{
  GList *toplevels = gtk_window_list_toplevels ();
  GList *l;

  stop_watching_away (w);
  if (gtk_window_is_active (GTK_WINDOW (w->window)))
    {
      g_list_free (toplevels);
      return;
    }
  w->away_inside = FALSE;
  for (l = toplevels; l != NULL; l = l->next)
    if (l->data != w->window && gtk_window_is_active (l->data))
      {
        w->away_inside = TRUE;
        w->away_window = l->data;
        g_object_add_weak_pointer (G_OBJECT (w->away_window),
                                   (gpointer *) &w->away_window);
        g_signal_connect (w->away_window, "notify::is-active",
                          G_CALLBACK (on_away_window_active), w);
        g_signal_connect (w->away_window, "unmap",
                          G_CALLBACK (on_away_window_unmap), w);
        break;
      }
  g_list_free (toplevels);
}

static gboolean
on_away_check (gpointer user_data)
{
  McWindow *w = user_data;

  w->away_check = 0;
  check_where_focus_is (w);
  return G_SOURCE_REMOVE;
}

/* Back to the window: both panels read again, in case another program
 * changed them; not when the focus only went to a window of this one. */
static void
on_active_changed (GObject *window, GParamSpec *pspec, gpointer user_data)
{
  McWindow *w = user_data;
  gint      i;

  if (!gtk_window_is_active (GTK_WINDOW (window)))
    {
      schedule_away_check (w);
      return;
    }
  if (w->away_check != 0)
    {
      g_source_remove (w->away_check);
      w->away_check = 0;
      check_where_focus_is (w);
    }
  stop_watching_away (w);
  if (w->away_inside)
    {
      w->away_inside = FALSE;
      return;
    }
  if (w->busy)
    return;
  w->focus_refreshes++;
  for (i = 0; i < 2; i++)
    {
      /* In a worker thread: a network place that is slow to answer does
       * not hold the window coming back. */
      if (mc_panel_get_location (w->panels[i]) != NULL)
        mc_panel_refresh_in_background (w->panels[i]);
    }
}

guint
mc_window_get_focus_refreshes (GtkWidget *window)
{
  McWindow *w = get_data (window);

  return w != NULL ? w->focus_refreshes : 0;
}

/* The check in the menu says what the window is, also when the desktop
 * changed it. */
static gboolean
on_window_state (GtkWidget *widget, GdkEventWindowState *event,
                 gpointer user_data)
{
  GAction *action = g_action_map_lookup_action (G_ACTION_MAP (widget),
                                                "fullscreen");

  if (action != NULL &&
      (event->changed_mask & GDK_WINDOW_STATE_FULLSCREEN) != 0)
    g_simple_action_set_state (
        G_SIMPLE_ACTION (action),
        g_variant_new_boolean (
            (event->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0));
  /* The desktop took the whole screen back. */
  if ((event->changed_mask & GDK_WINDOW_STATE_FULLSCREEN) != 0
      && (event->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) == 0
      && get_data (widget) != NULL)
    set_full_preview (get_data (widget), FALSE);
  return FALSE;
}

static gboolean
is_fullscreen (GtkWidget *window)
{
  GdkWindow *gdk = gtk_widget_get_window (window);

  return gdk != NULL &&
         (gdk_window_get_state (gdk) & GDK_WINDOW_STATE_FULLSCREEN) != 0;
}

static const GActionEntry window_actions[] = {
  { "add-bookmark", on_add_bookmark },
  { "fullscreen", NULL, NULL, "false", on_fullscreen_changed },
  { "full-preview", NULL, NULL, "false", on_full_preview_changed },
  { "view", on_view },
  { "edit", on_edit },
  { "copy", on_copy },
  { "move", on_move },
  { "make-directory", on_make_directory },
  { "new-file", on_new_file },
  { "rename", on_rename },
  { "delete", on_delete },
  { "open-with", on_open_with, "s" },
  { "open-with-other", on_open_with_other },
  { "drive-eject", on_drive_eject, "u" },
  { "drive-unmount", on_drive_unmount, "u" },
  { "drive-open", on_drive_open, "u" },
  { "drive-mount", on_drive_mount, "u" },
  { "drive-power-off", on_drive_power_off, "u" },
  { "drive-open-tab", on_drive_open_tab, "u" },
  { "drive-open-other", on_drive_open_other, "u" },
  { "delete-for-good", on_delete_for_good },
  { "restore", on_restore },
  { "multi-rename", on_multi_rename },
  { "undo-delete", on_undo_delete },
  { "find", on_find },
  { "shortcuts", on_shortcuts },
  { "terminal", on_terminal },
  { "shell", NULL, NULL, "false", on_shell_changed },
  { "terminal-in", on_terminal_in },
  { "new-tab", on_new_tab },
  { "close-tab", on_close_tab },
  { "compare", on_compare },
  { "filter", on_filter },
  { "empty-trash", on_empty_trash },
  { "go-trash", on_go_trash },
  { "refresh", on_refresh },
  { "go-up", on_go_up },
  { "go-home", on_go_home },
  { "go-back", on_go_back },
  { "go-forward", on_go_forward },
  { "focus-path", on_focus_path },
  { "browse", on_browse },
  { "disconnect", on_disconnect },
  { "recent-folders", on_recent_folders },
  { "clear-recent-folders", on_clear_recent_folders },
  { "swap", on_swap },
  { "same-folder", on_same_folder },
  { "select-all", on_select_all },
  { "clip-copy", on_clip_copy },
  { "clip-cut", on_clip_cut },
  { "clip-paste", on_clip_paste },
  { "properties", on_properties },
#ifdef G_OS_WIN32
  { "windows-properties", on_windows_properties },
#endif
  { "folder-size", on_folder_size },
  { "plugin-action", on_plugin_action, "s" },
};

/* ---- which commands make sense now ------------------------------------- */

static const gchar *
why_not_edit (McWindow *w)
{
  const McEntry *at = mc_panel_get_cursor_entry (active_panel (w));
  static gchar   text[512];
  gchar         *name;

  if (at == NULL)
    return _("Nothing to edit here: the cursor is on “..”");
  name = g_filename_display_name (at->name);
  g_snprintf (text, sizeof text, _("F4 edits files: “%s” is a folder"), name);
  g_free (name);
  return text;
}

/* Why the wastebasket cannot be shown, where it cannot: NULL where it can.
 * On Windows it is shown, and emptied, by Windows. */
static const gchar *
trash_why (void)
{
  if (mc_op_trash_browsable ())
    return NULL;
#ifdef G_OS_WIN32
  return _("The Recycle Bin is emptied from its own window: Go › "
           "Wastebasket opens it");
#else
  return _("The wastebasket cannot be opened here (GVfs is not installed)");
#endif
}

static const gchar *
empty_trash_why (McWindow *w)
{
  const gchar *why = trash_why ();

  if (w->busy)
    return _("Wait for the operation in progress to end");
  if (why == NULL && w->trash_empty)
    return _("The wastebasket is empty");
  return why;
}

/* Turns a window command on or off; off, `why` says why, in the tooltip
 * of its icon and in a notice if its key is pressed all the same. */
static void
set_command (McWindow *w, const gchar *name, const gchar *why)
{
  GAction *action = g_action_map_lookup_action (G_ACTION_MAP (w->window),
                                                name);
  gchar   *full = g_strconcat ("win.", name, NULL);
  GList   *items, *l;

  g_simple_action_set_enabled (G_SIMPLE_ACTION (action), why == NULL);
  if (why != NULL)
    g_hash_table_replace (w->why_not, (gpointer) g_action_get_name (action),
                          g_strdup (why));
  else
    g_hash_table_remove (w->why_not, g_action_get_name (action));

  items = gtk_container_get_children (GTK_CONTAINER (w->toolbar));
  for (l = items; l != NULL; l = l->next)
    if (GTK_IS_ACTIONABLE (l->data) &&
        g_strcmp0 (gtk_actionable_get_action_name (l->data), full) == 0)
      {
        const gchar *label = g_object_get_data (l->data, "mc-label");
        gchar       *tip = why != NULL ? g_strdup_printf ("%s\n%s", label, why)
                                       : g_strdup (label);

        gtk_tool_item_set_tooltip_text (l->data, tip);
        g_free (tip);
      }
  g_list_free (items);
  g_free (full);
}

/* A name as a menu shows it: not too long, and with "_" as itself, not as
 * the letter to press. */
static gchar *
name_in_menu (const gchar *name)
{
  gchar  *start = g_utf8_strlen (name, -1) > 32 ? g_utf8_substring (name, 0, 31)
                                                : NULL;
  gchar  *all = start != NULL ? g_strconcat (start, "…", NULL)
                              : g_strdup (name);
  gchar **parts = g_strsplit (all, "_", -1);
  gchar  *safe = g_strjoinv ("__", parts);

  g_strfreev (parts);
  g_free (all);
  g_free (start);
  return safe;
}

/* "_Undo: Put Back “a.txt”": what Ctrl+Z would do, for the menu. */
static gchar *
undo_label (McWindow *w)
{
  const Undo *undo = g_queue_peek_head (&w->undos);
  gchar      *path, *name, *safe, *label;

  if (undo == NULL)
    return NULL;
  if (undo->renames != NULL)
    return undo->renames->len == 1
        ? g_strdup (_("_Undo: Take Back the Name of 1 File"))
        : g_strdup_printf (_("_Undo: Take Back the Names of %u Files"),
                           undo->renames->len);
  if (undo->uris->len != 1)
    return g_strdup_printf (_("_Undo: Put Back %u Items"), undo->uris->len);
  path = g_filename_from_uri (g_ptr_array_index (undo->uris, 0), NULL, NULL);
  if (path == NULL)
    return NULL;
  name = g_filename_display_basename (path);
  safe = name_in_menu (name);
  label = g_strdup_printf (_("_Undo: Put Back “%s”"), safe);
  g_free (safe);
  g_free (name);
  g_free (path);
  return label;
}

static void
update_commands (McWindow *w)
{
  McPanel       *panel = active_panel (w);
  GPtrArray     *items;
  const McEntry *at;
  const gchar   *here, *there;
  const gchar   *busy = _("Wait for the operation in progress to end");
  const gchar   *transfer_why = NULL, *item_why = NULL, *edit_why = NULL;
  const gchar   *move_why = NULL;
  const gchar   *alone_why = _("There is one panel only: Panels › One Panel "
                               "(Ctrl+P) brings the other one back");

  if (w->toolbar == NULL || w->why_not == NULL)
    return;                   /* still being built */
  items = mc_panel_get_selection (panel);
  at = mc_panel_get_cursor_entry (panel);
  here = mc_panel_get_location (panel);
  there = mc_panel_get_location (other_panel (w));
  /* In the wastebasket F8 cannot send things there: it deletes them. */
  if (w->key_bar != NULL)
    {
      if (mc_op_in_trash (here))
        set_key_words (w, "win.delete", _("F8 Delete"), _("F8 Delete for Good"));
      else
        set_key_words (w, "win.delete", _("F8 Trash"),
                       _("F8 Move to Wastebasket"));
    }

  if (w->busy)
    transfer_why = item_why = busy;
  else if (items->len == 0)
    transfer_why = item_why = _("Nothing to act on: “..” is not an item");
  else if (one_panel ())
    ;                         /* F5 and F6 ask where to */
  else if (there == NULL)
    transfer_why = _("The other panel shows no folder");
  else if (g_strcmp0 (here, there) == 0)
    {
      /* One item can be copied beside itself, under another name; moved,
       * it would only be renamed (F2). */
      transfer_why = _("Both panels show the same folder: open another one on "
                     "the other side to copy or move there");
      move_why = items->len == 1
                     ? _("Both panels show the same folder: to give it another "
                       "name, use Rename (F2)")
                     : transfer_why;
      if (items->len == 1)
        transfer_why = NULL;
    }
  if (at == NULL || at->is_dir)
    edit_why = why_not_edit (w);

  set_command (w, "copy", transfer_why);
  set_command (w, "move", move_why != NULL ? move_why : transfer_why);
  set_command (w, "rename", item_why);
  set_command (w, "clip-copy", item_why);
  set_command (w, "clip-cut", item_why);
  set_command (w, "multi-rename", item_why);
  set_command (w, "delete", item_why);
  set_command (w, "delete-for-good", item_why);
  set_command (w, "restore",
               item_why != NULL ? item_why
               : !mc_op_in_trash (here)
                   ? _("Restore puts back what is in the wastebasket: open it "
                     "first (Go › Wastebasket)")
                   : NULL);
  set_command (w, "undo-delete",
               w->busy ? busy
               : g_queue_is_empty (&w->undos)
                   ? _("Nothing to undo: no file was moved to the wastebasket, "
                     "nor many renamed at once, from this window")
                   : NULL);
  {
    gchar *label = undo_label (w);

    mc_app_set_undo_label (label);
    g_free (label);
  }
  set_command (w, "swap", one_panel () ? alone_why : NULL);
  set_command (w, "same-folder", one_panel () ? alone_why : NULL);
  set_command (w, "compare",
               w->busy ? busy
               : one_panel () ? alone_why
               : same_folder (w)
                   ? _("Both panels show the same folder: nothing to compare")
                   : NULL);
  set_command (w, "empty-trash", empty_trash_why (w));
#ifndef G_OS_WIN32
  set_command (w, "go-trash", trash_why ());
#endif
  {
    gchar *server = mc_remote_root (here);

    set_command (w, "disconnect",
                 w->busy ? busy
                 : server == NULL ? _("This folder is not on a server") : NULL);
    g_free (server);
  }
  set_command (w, "edit", edit_why);
  set_command (w, "close-tab",
               mc_panel_get_n_tabs (panel) > 1
                   ? NULL : _("The last tab stays: Ctrl+T opens another one"));
  set_command (w, "go-back", mc_panel_can_go_back (panel)
                                 ? NULL : _("Nothing to go back to"));
  set_command (w, "go-forward", mc_panel_can_go_forward (panel)
                                    ? NULL : _("Nothing to go forward to"));
  g_ptr_array_unref (items);
}

/* A key of a command that is off: say why, instead of nothing at all. */
static gboolean
explain_key (McWindow *w, GdkEventKey *event)
{
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (w->window));
  guint           mods = event->state & gtk_accelerator_get_default_mod_mask ();
  GHashTableIter  iter;
  gpointer        name, why;

  if (app == NULL)
    return FALSE;
  g_hash_table_iter_init (&iter, w->why_not);
  while (g_hash_table_iter_next (&iter, &name, &why))
    {
      gchar  *full = g_strconcat ("win.", (const gchar *) name, NULL);
      gchar **accels = gtk_application_get_accels_for_action (app, full);
      gsize   i;
      gboolean match = FALSE;

      for (i = 0; accels[i] != NULL && !match; i++)
        {
          guint           key;
          GdkModifierType accel_mods;

          gtk_accelerator_parse (accels[i], &key, &accel_mods);
          match = key != 0 && gdk_keyval_to_lower (event->keyval) == key &&
                  mods == accel_mods;
        }
      g_strfreev (accels);
      g_free (full);
      if (match)
        {
          notify (w, GTK_MESSAGE_WARNING, "%s", (const gchar *) why);
          return TRUE;
        }
    }
  return FALSE;
}

/* The bar of notices, hidden until there is something to say. */
static GtkWidget *
build_notice (McWindow *w)
{
  GtkWidget *content;

  w->notice = gtk_revealer_new ();
  gtk_revealer_set_transition_type (GTK_REVEALER (w->notice),
                                    GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
  w->notice_bar = gtk_info_bar_new ();
  gtk_info_bar_set_show_close_button (GTK_INFO_BAR (w->notice_bar), TRUE);
  w->notice_label = gtk_label_new ("");
  gtk_label_set_xalign (GTK_LABEL (w->notice_label), 0.0);
  gtk_label_set_line_wrap (GTK_LABEL (w->notice_label), TRUE);
  content = gtk_info_bar_get_content_area (GTK_INFO_BAR (w->notice_bar));
  gtk_container_add (GTK_CONTAINER (content), w->notice_label);
  gtk_container_add (GTK_CONTAINER (w->notice), w->notice_bar);
  g_signal_connect (w->notice_bar, "response",
                    G_CALLBACK (on_notice_response), w);
  return w->notice;
}

/* ---- what the panels ask ------------------------------------------------ */

static void
on_panel_focused (McPanel *panel, gpointer user_data)
{
  McWindow *w = user_data;

  w->active = panel == w->panels[1] ? 1 : 0;
  mc_panel_set_active (w->panels[0], w->active == 0);
  mc_panel_set_active (w->panels[1], w->active == 1);
  if (settings_get ()->single_panel && w->places != NULL)
    apply_bars_setting (w);
  if (w->sides[0] != NULL)
    update_preview (w);
#ifdef G_OS_UNIX
  shell_follow (w);
#endif
  update_place_here (w);
  update_commands (w);
}

/* The keyboard goes to the column of the places, or comes back: one place at
 * a time looks as the one the next key acts on. */
static void
on_focus_moved (GtkWindow *window, GtkWidget *focus, gpointer user_data)
{
  McWindow *w = user_data;

  if (w->places == NULL || w->panels[w->active] == NULL || focus == NULL)
    return;
  mc_panel_set_active (w->panels[w->active],
                       !gtk_widget_is_ancestor (focus, w->places));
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

  if (explain_key (w, event))
    return TRUE;

  /* Ctrl with + and -: the large icons larger and smaller; with 0, as they
   * were at first. */
  if (mc_panel_get_icons (panel) &&
      (event->state & gtk_accelerator_get_default_mod_mask ()
           & ~GDK_SHIFT_MASK) == GDK_CONTROL_MASK)
    {
      static const gint sizes[] = { 48, 64, 96, 128 };
      gint              now = mc_panel_get_icon_size (panel), next = 0;
      guint             i;

      for (i = 0; i < G_N_ELEMENTS (sizes); i++)
        if (sizes[i] == now)
          break;
      switch (event->keyval)
        {
        case GDK_KEY_plus: case GDK_KEY_KP_Add: case GDK_KEY_equal:
          next = sizes[MIN (i + 1, G_N_ELEMENTS (sizes) - 1)];
          break;
        case GDK_KEY_minus: case GDK_KEY_KP_Subtract:
          next = sizes[i == 0 || i >= G_N_ELEMENTS (sizes) ? 0 : i - 1];
          break;
        case GDK_KEY_0: case GDK_KEY_KP_0:
          next = 64;
          break;
        default:
          break;
        }
      if (next != 0)
        {
          settings_get ()->icon_size = next;
          mc_panel_set_icon_size (w->panels[0], next);
          mc_panel_set_icon_size (w->panels[1], next);
          return TRUE;
        }
    }

  switch (event->keyval)
    {
    case GDK_KEY_Tab:
    case GDK_KEY_ISO_Left_Tab:
      /* One panel, whatever stands beside it: to the column and back. */
      if (one_panel ())
        {
          focus_places (w);
          return TRUE;
        }
      /* With the preview on, the other panel comes back and this one
       * gives its place to the preview. */
      gtk_stack_set_visible_child_name (
          GTK_STACK (w->sides[w->active == 0 ? 1 : 0]), "panel");
      mc_panel_grab_focus (other_panel (w));
      return TRUE;

    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete:
      g_action_group_activate_action (
          G_ACTION_GROUP (w->window),
          (event->state & GDK_SHIFT_MASK) != 0 ? "delete-for-good" : "delete",
          NULL);
      return TRUE;

    /* Here and not among the shortcuts of the window: in a field one is
     * typing in, Ctrl+Z must not move files. */
    case GDK_KEY_z:
    case GDK_KEY_Z:
      if ((event->state & gtk_accelerator_get_default_mod_mask ()) !=
          GDK_CONTROL_MASK)
        return FALSE;
      if (g_action_group_get_action_enabled (G_ACTION_GROUP (w->window),
                                             "undo-delete"))
        g_action_group_activate_action (G_ACTION_GROUP (w->window),
                                        "undo-delete", NULL);
      else
        notify (w, GTK_MESSAGE_WARNING, "%s",
                (const gchar *) g_hash_table_lookup (w->why_not,
                                                     "undo-delete"));
      return TRUE;

    /* The clipboard, here for the same reason: in a field these keys
     * copy and paste its text. */
    case GDK_KEY_c:
    case GDK_KEY_C:
    case GDK_KEY_x:
    case GDK_KEY_X:
    case GDK_KEY_v:
    case GDK_KEY_V:
      {
        guint        key = gdk_keyval_to_lower (event->keyval);
        const gchar *name = key == GDK_KEY_c ? "clip-copy"
                          : key == GDK_KEY_x ? "clip-cut" : "clip-paste";

        if ((event->state & gtk_accelerator_get_default_mod_mask ()) !=
            GDK_CONTROL_MASK)
          return FALSE;
        if (g_action_group_get_action_enabled (G_ACTION_GROUP (w->window), name))
          g_action_group_activate_action (G_ACTION_GROUP (w->window), name, NULL);
        else
          notify (w, GTK_MESSAGE_WARNING, "%s",
                  (const gchar *) g_hash_table_lookup (w->why_not, name));
        return TRUE;
      }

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

static GMenu *context_model (McWindow *w, McPanel *panel);

static void
on_context_menu (McPanel *panel, const GdkEvent *event, gpointer user_data)
{
  McWindow *w = user_data;
  GMenu    *menu = context_model (w, panel);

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
    {
      GdkRectangle place;
      GtkWidget   *list = mc_panel_get_cursor_place (panel, &place);

      /* Under the row, or over it where there is no room. */
      gtk_menu_popup_at_rect (GTK_MENU (w->context_menu),
                              gtk_widget_get_window (list), &place,
                              GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST,
                              NULL);
    }
}

GMenuModel *
mc_window_get_context_model (GtkWidget *window)
{
  McWindow *w = get_data (window);

  return G_MENU_MODEL (context_model (w, active_panel (w)));
}

/* What the right button offers on the row at the cursor of `panel`. */
static GMenu *
context_model (McWindow *w, McPanel *panel)
{
  const GPtrArray *actions = mc_plugins_get_actions ();
  GMenu           *menu = g_menu_new ();
  GMenu           *section;
  guint            i;

  section = g_menu_new ();
  g_menu_append (section, _("Open"), "win.view");
  g_menu_append (section, _("Edit"), "win.edit");
  {
    const McEntry *at = mc_panel_get_cursor_entry (panel);

    if (at != NULL && !at->is_dir)
      {
        GMenu *with = g_menu_new ();
        GList *apps = programs_for (at), *l;
        guint  n = 0;

        for (l = apps; l != NULL && n < 10; l = l->next, n++)
          {
            GMenuItem *item = g_menu_item_new (
                g_app_info_get_display_name (l->data), NULL);

            g_menu_item_set_action_and_target (item, "win.open-with", "s",
                                               g_app_info_get_id (l->data));
            if (g_app_info_get_icon (l->data) != NULL)
              g_menu_item_set_icon (item, g_app_info_get_icon (l->data));
            g_menu_append_item (with, item);
            g_object_unref (item);
          }
        g_list_free_full (apps, g_object_unref);
        g_menu_append (with, _("Other Application…"), "win.open-with-other");
        g_menu_append_submenu (section, _("Open With"), G_MENU_MODEL (with));
        g_object_unref (with);
      }
  }
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  section = g_menu_new ();
  g_menu_append (section, _("Copy…"), "win.copy");
  g_menu_append (section, _("Move…"), "win.move");
  g_menu_append (section, _("Rename…"), "win.rename");
  if (mc_op_in_trash (mc_panel_get_location (panel)))
    {
      g_menu_append (section, _("Restore"), "win.restore");
      g_menu_append (section, _("Delete for Good…"), "win.delete-for-good");
    }
  else
    {
      g_menu_append (section, _("Move to Wastebasket"), "win.delete");
      g_menu_append (section, _("Delete for Good…"), "win.delete-for-good");
    }
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  section = g_menu_new ();
  {
    static const struct { const gchar *label, *action, *accel; } rows[] = {
      { N_ ("Cut"), "win.clip-cut", "<Primary>x" },
      { N_ ("Copy"), "win.clip-copy", "<Primary>c" },
      { N_ ("Paste Here"), "win.clip-paste", "<Primary>v" },
    };

    for (i = 0; i < G_N_ELEMENTS (rows); i++)
      {
        GMenuItem *item = g_menu_item_new (_(rows[i].label), rows[i].action);

        g_menu_item_set_attribute (item, "accel", "s", rows[i].accel);
        g_menu_append_item (section, item);
        g_object_unref (item);
      }
  }
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  section = g_menu_new ();
  g_menu_append (section, _("New Folder…"), "win.make-directory");
  g_menu_append (section, _("New File…"), "win.new-file");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  section = g_menu_new ();
  {
    const McEntry *folder = folder_at_cursor (panel);

    /* Two places, two names: only the first is that of F12, shown beside. */
    if (folder == NULL)
      g_menu_append (section, _("Terminal Here"), "win.terminal");
    else
      {
        gchar *name = g_filename_display_name (folder->name);
        gchar *shown = name_in_menu (name);
        gchar *label = g_strdup_printf (_("Terminal in “%s”"), shown);

        g_menu_append (section, label, "win.terminal-in");
        g_free (label);
        g_free (shown);
        g_free (name);
      }
  }
  g_menu_append (section, _("Folder Size"), "win.folder-size");
  g_menu_append (section, _("Properties"), "win.properties");
#ifdef G_OS_WIN32
  g_menu_append (section, _("Windows Properties"), "win.windows-properties");
#endif
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  /* What the plugins offer for this selection. */
  section = g_menu_new ();
  for (i = 0; i < actions->len; i++)
    {
      const McAction *action = g_ptr_array_index (actions, i);

      if (with_selection (w, action, FALSE))
        {
          GMenuItem *item = g_menu_item_new (_(action->label), NULL);

          g_menu_item_set_action_and_target (item, "win.plugin-action", "s",
                                             action->id);
          g_menu_append_item (section, item);
          g_object_unref (item);
        }
    }
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);
  return menu;
}

/* ---- the window --------------------------------------------------------- */

static gboolean is_fullscreen       (GtkWidget *window);
static void     drive_requests_pass (McWindow *w, McWindow *heir);

static void
mc_window_free (gpointer data)
{
  McWindow *w = data;

  if (w->away_check != 0)
    g_source_remove (w->away_check);
  stop_watching_away (w);
  mc_search_dialog_free (w->search);
  drop_context_menu (w);
  mc_recent_flush ();
  mc_panel_free (w->panels[0]);
  mc_panel_free (w->panels[1]);
  mc_preview_free (w->previews[0]);
  mc_preview_free (w->previews[1]);
  mc_preview_free (w->preview_box);
  stop_activity_timer (w);
  mc_activity_free (w->activity);
  g_ptr_array_unref (w->bookmarks);
  if (w->monitor != NULL)
    {
      g_signal_handlers_disconnect_by_data (w->monitor, w);
      g_object_unref (w->monitor);
    }
  if (w->drives != NULL)
    g_ptr_array_unref (w->drives);
  if (w->notice_timer != 0)
    g_source_remove (w->notice_timer);
  g_queue_clear_full (&w->undos, undo_free);
  g_ptr_array_unref (w->copies);
  drive_requests_pass (w, NULL);
  g_ptr_array_unref (w->requests);
  g_hash_table_unref (w->why_not);
  g_free (w->places_here);
  if (w->trash_badge != NULL)
    g_object_remove_weak_pointer (G_OBJECT (w->trash_badge),
                                  (gpointer *) &w->trash_badge);
  if (w->trash_monitor != NULL)
    {
      g_signal_handlers_disconnect_by_data (w->trash_monitor, w);
      g_file_monitor_cancel (w->trash_monitor);
      g_object_unref (w->trash_monitor);
    }
  g_free (w);
}

/* What the settings keep of the window: its size, and where the panels are. */
static void
remember_state (McWindow *w)
{
  Settings *settings = settings_get ();

  /* The size to come back to: not the screen's. */
  if (!gtk_window_is_maximized (GTK_WINDOW (w->window)) &&
      !is_fullscreen (w->window))
    gtk_window_get_size (GTK_WINDOW (w->window), &settings->width,
                         &settings->height);
  if (w->places != NULL && gtk_widget_get_visible (w->places))
    settings->places_width = gtk_paned_get_position (
        GTK_PANED (w->places_split));
  g_free (settings->left);
  g_free (settings->right);
  settings->left = g_strdup (mc_panel_get_location (w->panels[0]));
  settings->right = g_strdup (mc_panel_get_location (w->panels[1]));
  g_strfreev (settings->left_tabs);
  g_strfreev (settings->right_tabs);
  settings->left_tabs = mc_panel_get_tabs (w->panels[0]);
  settings->right_tabs = mc_panel_get_tabs (w->panels[1]);
  settings->left_tab = mc_panel_get_tab (w->panels[0]);
  settings->right_tab = mc_panel_get_tab (w->panels[1]);
}

static gboolean
on_delete_event (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  McWindow *w = user_data;

  /* Closing the window while it asks is taking back the command. */
  if (is_asking (w))
    {
      mc_sheet_respond (mc_sheet_shown (GTK_OVERLAY (w->stage)),
                        GTK_RESPONSE_CANCEL);
      return TRUE;
    }
  /* A job in progress has its own way to be stopped. */
  if (w->busy)
    return TRUE;
#ifdef G_OS_UNIX
  /* A command still running in the terminal would end with the window:
   * said once, with the terminal in sight; closing again closes. */
  if (w->shell != NULL && mc_shell_pane_is_busy (w->shell) && !w->shell_warned)
    {
      w->shell_warned = TRUE;
      if (!shell_shown (w))
        set_shell_shown (w, TRUE);
      notify (w, GTK_MESSAGE_WARNING,
              _("A command is still running in the terminal: closing the "
                "window stops it. Close again to do so."));
      return TRUE;
    }
#endif

  remember_state (w);
  return FALSE;
}

/* ---- the toolbar ------------------------------------------------------- */

/* The icons of the toolbar are the program's own, one set drawn on the same
 * grid with the same line: taken from a theme, they came from several
 * hands. They are SVG in three colours, which are replaced here by those of
 * the theme in use: the text's for the lines, the base's for the paper and
 * the selection's for what the command does. */
static gchar *
hex_colour (const GdkRGBA *c)
{
  return g_strdup_printf ("#%02x%02x%02x", (guint) (c->red * 255 + 0.5),
                          (guint) (c->green * 255 + 0.5),
                          (guint) (c->blue * 255 + 0.5));
}

static gchar *
tool_icon_source (const gchar *name)
{
  gchar       *installed = mc_installed_path (
      TOOLBAR_ICONS_DIR, "share/manzolo-commander/icons/toolbar");
  const gchar *dirs[] = { installed, SOURCE_TOOLBAR_ICONS_DIR };
  gchar       *file = g_strconcat (name, ".svg", NULL);
  gchar       *text = NULL;
  gsize        i;

  for (i = 0; text == NULL && i < G_N_ELEMENTS (dirs); i++)
    {
      gchar *path = g_build_filename (dirs[i], file, NULL);

      g_file_get_contents (path, &text, NULL, NULL);
      g_free (path);
    }
  g_free (file);
  g_free (installed);
  return text;
}

/* The three colours of the drawing replaced in one go. One after the other,
 * lines that become white (Yaru dark, in a window without the focus) would
 * then be taken for the white of the paper and vanish into it. */
static GString *
recolour (const gchar *svg, const gchar *const *drawn, gchar **hex)
{
  GString *text = g_string_new (NULL);
  gsize    i;

  while (*svg != '\0')
    {
      for (i = 0; i < 3; i++)
        if (g_str_has_prefix (svg, drawn[i]))
          break;
      if (i < 3)
        {
          g_string_append (text, hex[i]);
          svg += strlen (drawn[i]);
        }
      else
        g_string_append_c (text, *svg++);
    }
  return text;
}

static void
paint_tool_icon (GtkWidget *image)
{
  static const gchar *const drawn[] = { "#2e3436", "#ffffff", "#3584e4" };
  GtkStyleContext *context = gtk_widget_get_style_context (image);
  const gchar     *name = g_object_get_data (G_OBJECT (image), "mc-icon");
  GdkRGBA          colours[3];
  gchar           *hex[3], *key, *svg;
  gint             scale = gtk_widget_get_scale_factor (image);
  gsize            i;

  gtk_style_context_get_color (context, GTK_STATE_FLAG_NORMAL, &colours[0]);
  if (!gtk_style_context_lookup_color (context, "theme_base_color",
                                       &colours[1]))
    gdk_rgba_parse (&colours[1], drawn[1]);
  /* A theme can fade the text with transparency: a drawing has none. */
  colours[0].red += (colours[1].red - colours[0].red) * (1 - colours[0].alpha);
  colours[0].green +=
      (colours[1].green - colours[0].green) * (1 - colours[0].alpha);
  colours[0].blue +=
      (colours[1].blue - colours[0].blue) * (1 - colours[0].alpha);
  if (!gtk_style_context_lookup_color (context, "theme_selected_bg_color",
                                       &colours[2]))
    gdk_rgba_parse (&colours[2], drawn[2]);
  /* On a dark theme the selection's colour is too deep for a thin line. */
  if (colours[0].red + colours[0].green + colours[0].blue > 1.5)
    {
      colours[2].red += (1 - colours[2].red) * 0.45;
      colours[2].green += (1 - colours[2].green) * 0.45;
      colours[2].blue += (1 - colours[2].blue) * 0.45;
      /* Pure white lines look thicker than they are. */
      colours[0].red += (colours[1].red - colours[0].red) * 0.18;
      colours[0].green += (colours[1].green - colours[0].green) * 0.18;
      colours[0].blue += (colours[1].blue - colours[0].blue) * 0.18;
    }
  for (i = 0; i < 3; i++)
    hex[i] = hex_colour (&colours[i]);
  key = g_strdup_printf ("%s %s %s %d", hex[0], hex[1], hex[2], scale);

  /* Painted again only when the theme or the scale changed. */
  if (g_strcmp0 (key, g_object_get_data (G_OBJECT (image), "mc-painted")) != 0
      && (svg = tool_icon_source (name)) != NULL)
    {
      GString      *text = recolour (svg, drawn, hex);
      GInputStream *in;
      GdkPixbuf    *pixbuf;

      in = g_memory_input_stream_new_from_data (text->str, text->len, NULL);
      pixbuf = gdk_pixbuf_new_from_stream_at_scale (
          in, MC_TOOL_ICON_SIZE * scale, MC_TOOL_ICON_SIZE * scale, TRUE,
          NULL, NULL);
      g_object_unref (in);
      g_string_free (text, TRUE);
      g_free (svg);
      if (pixbuf != NULL)
        {
          cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf (
              pixbuf, scale, gtk_widget_get_window (image));

          g_object_set_data_full (G_OBJECT (image), "mc-painted",
                                  g_strdup (key), g_free);
          gtk_image_set_from_surface (GTK_IMAGE (image), surface);
          cairo_surface_destroy (surface);
          g_object_unref (pixbuf);
        }
    }
  for (i = 0; i < 3; i++)
    g_free (hex[i]);
  g_free (key);
}

static void
on_tool_icon_scale (GObject *image, GParamSpec *pspec, gpointer user_data)
{
  paint_tool_icon (GTK_WIDGET (image));
}

/* The commands used most, as icons. */
static void (*menu_observer) (GtkWidget *menu);

void
mc_window_set_menu_observer (void (*observer) (GtkWidget *menu))
{
  menu_observer = observer;
}

/* The right button on the toolbar: the bars, and which buttons. */
static gboolean
on_toolbar_menu (GtkToolbar *toolbar, gint x, gint y, gint button,
                 gpointer user_data)
{
  McWindow   *w = user_data;
  GMenuModel *model = tool_bars_menu ();

  drop_context_menu (w);
  w->context_menu = g_object_ref_sink (gtk_menu_new_from_model (model));
  g_object_unref (model);
  gtk_menu_attach_to_widget (GTK_MENU (w->context_menu), w->window, NULL);
  if (menu_observer != NULL)
    menu_observer (w->context_menu);
  else
    gtk_menu_popup_at_pointer (GTK_MENU (w->context_menu), NULL);
  return TRUE;
}

/* The buttons one has chosen, and the lines between the groups that are
 * left. With none there is no bar: View > Bars brings it back. */
static void
apply_toolbar_setting (McWindow *w)
{
  gboolean some[N_TOOL_GROUPS] = { FALSE }, any = FALSE;
  GList   *items, *l;
  gsize    i;

  if (w->toolbar == NULL)
    return;
  for (i = 0; i < n_tool_items; i++)
    if (tool_item_shown (&tool_items[i]))
      some[tool_items[i].group] = any = TRUE;
  items = gtk_container_get_children (GTK_CONTAINER (w->toolbar));
  for (l = items; l != NULL; l = l->next)
    {
      const ToolItem *tool = g_object_get_data (l->data, "mc-tool");
      gboolean        show = FALSE;

      if (tool != NULL)
        show = tool_item_shown (tool);
      else
        {
          gint group = GPOINTER_TO_INT (g_object_get_data (l->data,
                                                           "mc-before"));
          gint before;

          for (before = 0; before < group; before++)
            show |= some[before];
          show = (show || group == TOOLS_VIEW) && some[group];
        }
      gtk_widget_set_visible (l->data, show);
    }
  g_list_free (items);
  gtk_widget_set_visible (w->toolbar, any && !w->full);
}

static GtkWidget *
build_toolbar (McWindow *w)
{
  GtkWidget *toolbar = gtk_toolbar_new ();
  gsize      i;

  gtk_toolbar_set_style (GTK_TOOLBAR (toolbar), GTK_TOOLBAR_ICONS);
  gtk_style_context_add_class (gtk_widget_get_style_context (toolbar),
                               "mc-toolbar");
  for (i = 0; i < n_tool_items; i++)
    {
      GtkToolItem *item;

      if (i > 0 && tool_items[i].group != tool_items[i - 1].group)
        {
          /* Before what one sees, all the room there is: it goes to the
           * right end. */
          item = gtk_separator_tool_item_new ();
          g_object_set_data (G_OBJECT (item), "mc-before",
                             GINT_TO_POINTER (tool_items[i].group));
          if (tool_items[i].group == TOOLS_VIEW)
            {
              gtk_separator_tool_item_set_draw (GTK_SEPARATOR_TOOL_ITEM (item),
                                                FALSE);
              gtk_tool_item_set_expand (item, TRUE);
            }
          gtk_toolbar_insert (GTK_TOOLBAR (toolbar), item, -1);
        }
        {
          GtkWidget *image = gtk_image_new ();

          item = tool_items[i].toggle ? gtk_toggle_tool_button_new ()
                                 : gtk_tool_button_new (NULL, NULL);
          gtk_tool_button_set_label (GTK_TOOL_BUTTON (item),
                                     _(tool_items[i].tip));
          gtk_widget_set_name (image, tool_items[i].icon);
          gtk_widget_set_size_request (image, MC_TOOL_ICON_SIZE,
                                       MC_TOOL_ICON_SIZE);
          g_object_set_data (G_OBJECT (image), "mc-icon",
                             (gpointer) tool_items[i].icon);
          g_signal_connect (image, "style-updated",
                            G_CALLBACK (paint_tool_icon), NULL);
          g_signal_connect (image, "notify::scale-factor",
                            G_CALLBACK (on_tool_icon_scale), NULL);
          gtk_tool_button_set_icon_widget (GTK_TOOL_BUTTON (item), image);
          paint_tool_icon (image);
          gtk_tool_item_set_tooltip_text (item, _(tool_items[i].tip));
          /* The tooltip says it again, with why the command is off. */
          g_object_set_data (G_OBJECT (item), "mc-label",
                             (gpointer) _(tool_items[i].tip));
          g_object_set_data (G_OBJECT (item), "mc-tool",
                             (gpointer) &tool_items[i]);
          gtk_actionable_set_action_name (GTK_ACTIONABLE (item),
                                          tool_items[i].action);
          /* The keyboard focus stays in the panels. */
          gtk_widget_set_can_focus (gtk_bin_get_child (GTK_BIN (item)),
                                    FALSE);
        }
      gtk_toolbar_insert (GTK_TOOLBAR (toolbar), item, -1);
    }
  g_signal_connect (toolbar, "popup-context-menu",
                    G_CALLBACK (on_toolbar_menu), w);
  return toolbar;
}

/* The bar of bookmarks: a click takes the active panel there; the right
 * button edits, moves or removes one. */
static void
on_bookmark_clicked (GtkButton *button, gpointer user_data)
{
  McWindow   *w = user_data;
  guint       i = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (button),
                                                       "mc-index"));
  McBookmark *b;

  if (i >= w->bookmarks->len)
    return;
  b = g_ptr_array_index (w->bookmarks, i);
  mc_panel_set_location (active_panel (w), b->uri);
  mc_panel_grab_focus (active_panel (w));
}

typedef enum { BM_EDIT, BM_LEFT, BM_RIGHT, BM_REMOVE } BookmarkCommand;

static void
on_bookmark_command (GtkMenuItem *item, gpointer user_data)
{
  McWindow       *w = user_data;
  guint           i = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (item),
                                                           "mc-index"));
  BookmarkCommand command = GPOINTER_TO_INT (g_object_get_data (
      G_OBJECT (item), "mc-command"));
  McBookmark     *made;

  if (i >= w->bookmarks->len)
    return;
  switch (command)
    {
    case BM_EDIT:
      made = edit_bookmark (w, _("Edit Bookmark"),
                            g_ptr_array_index (w->bookmarks, i));
      if (made == NULL)
        return;
      mc_bookmark_free (w->bookmarks->pdata[i]);
      w->bookmarks->pdata[i] = made;
      break;
    case BM_LEFT:
      if (i == 0)
        return;
      mc_bookmarks_move (w->bookmarks, i, i - 1);
      break;
    case BM_RIGHT:
      mc_bookmarks_move (w->bookmarks, i, i + 1);
      break;
    case BM_REMOVE:
      g_ptr_array_remove_index (w->bookmarks, i);
      break;
    }
  save_bookmarks (w);
  rebuild_bookmark_bar (w);
}

/* The menu of a bookmark, a disk or the wastebasket: where the mouse is, or
 * under the row when it was asked for with a key (`event` NULL). */
typedef gboolean (*PlaceMenu) (GtkWidget *button, GdkEventButton *event,
                               gpointer window);

static void
popup_place_menu (McWindow *w, GtkWidget *button, GdkEventButton *event)
{
  if (menu_observer != NULL)
    menu_observer (w->context_menu);
  else if (event != NULL)
    gtk_menu_popup_at_pointer (GTK_MENU (w->context_menu), (GdkEvent *) event);
  else
    gtk_menu_popup_at_widget (GTK_MENU (w->context_menu), button,
                              GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST,
                              NULL);
}

static void
set_place_menu (McWindow *w, GtkWidget *button, PlaceMenu menu)
{
  g_object_set_data (G_OBJECT (button), "mc-place-menu", (gpointer) menu);
  g_signal_connect (button, "button-press-event", G_CALLBACK (menu), w);
}

static gboolean
on_bookmark_button_press (GtkWidget *button, GdkEventButton *event,
                          gpointer user_data)
{
  static const struct {
    const gchar    *label;
    BookmarkCommand command;
  } commands[] = {
    { N_ ("_Edit…"), BM_EDIT },
    { N_ ("Move _Left"), BM_LEFT },
    { N_ ("Move _Right"), BM_RIGHT },
    { N_ ("_Remove"), BM_REMOVE },
  };
  McWindow  *w = user_data;
  GtkWidget *menu;
  gsize      i;

  if (event != NULL && (event->type != GDK_BUTTON_PRESS ||
                        event->button != GDK_BUTTON_SECONDARY))
    return FALSE;
  drop_context_menu (w);
  menu = gtk_menu_new ();
  for (i = 0; i < G_N_ELEMENTS (commands); i++)
    {
      /* In the column at the side the bookmarks stand one over the other. */
      gboolean     column = gtk_widget_get_parent (button) == w->places_box;
      const gchar *label = column && commands[i].command == BM_LEFT
                               ? N_ ("Move _Up")
                           : column && commands[i].command == BM_RIGHT
                               ? N_ ("Move _Down")
                               : commands[i].label;
      GtkWidget *item = gtk_menu_item_new_with_mnemonic (_(label));

      g_object_set_data (G_OBJECT (item), "mc-index",
                         g_object_get_data (G_OBJECT (button), "mc-index"));
      g_object_set_data (G_OBJECT (item), "mc-command",
                         GINT_TO_POINTER (commands[i].command));
      g_signal_connect (item, "activate", G_CALLBACK (on_bookmark_command), w);
      gtk_menu_shell_append (GTK_MENU_SHELL (menu), item);
    }
  gtk_widget_show_all (menu);
  gtk_menu_attach_to_widget (GTK_MENU (menu), w->window, NULL);
  w->context_menu = g_object_ref_sink (menu);   /* drop_context_menu()'s */
  popup_place_menu (w, button, event);
  return TRUE;
}

/* ---- disks and places --------------------------------------------------- */

/* Where the list of drives comes from: GIO's monitor, or the tests'. */
static GPtrArray *(*drives_source) (void) = mc_drives_list;

void
mc_window_set_drives_source (GPtrArray *(*source) (void))
{
  drives_source = source != NULL ? source : mc_drives_list;
}

static McDrive *
drive_of (McWindow *w, GObject *widget)
{
  guint i = GPOINTER_TO_UINT (g_object_get_data (widget, "mc-drive"));

  return w->drives != NULL && i < w->drives->len
             ? g_ptr_array_index (w->drives, i) : NULL;
}

static void
go_to_drive (McWindow *w, const McDrive *drive)
{
  gchar *uri = mc_drive_get_uri (drive);

  if (uri != NULL)
    {
      mc_panel_set_location (active_panel (w), uri);
      mc_panel_grab_focus (active_panel (w));
    }
  g_free (uri);
}

/* A mount or an eject under way. It can last longer than the window. */
typedef struct {
  McWindow *w;                  /* NULL: closed meanwhile */
  gchar    *name;
  gboolean  stay;               /* mounted, and the panel stays where it is */
  gchar    *power;              /* the disk to power off, once unmounted */
  GPtrArray *mounts;            /* GMount*, still to unmount before that */
} DriveRequest;

static DriveRequest *
drive_request_new (McWindow *w, const McDrive *drive)
{
  DriveRequest *r = g_new0 (DriveRequest, 1);

  r->w = w;
  r->name = g_strdup (drive->name);
  g_ptr_array_add (w->requests, r);
  return r;
}

/* All those of `w` go on for `heir`, which may be NULL. */
static void
drive_requests_pass (McWindow *w, McWindow *heir)
{
  guint i;

  for (i = 0; i < w->requests->len; i++)
    {
      DriveRequest *r = g_ptr_array_index (w->requests, i);

      r->w = heir;
      if (heir != NULL)
        g_ptr_array_add (heir->requests, r);
    }
  g_ptr_array_set_size (w->requests, 0);
}

static void
drive_request_free (DriveRequest *r)
{
  if (r->w != NULL)
    g_ptr_array_remove (r->w->requests, r);
  g_clear_pointer (&r->mounts, g_ptr_array_unref);
  g_free (r->power);
  g_free (r->name);
  g_free (r);
}

/* A panel showing what is on a drive that goes away goes home, rather than
 * showing a folder that is not there. */
static void
leave_drive (McWindow *w, const McDrive *drive)
{
  gint i;

  for (i = 0; i < 2; i++)
    if (mc_drive_contains (drive, mc_panel_get_location (w->panels[i])))
      {
        gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);

        mc_panel_set_location (w->panels[i], home);
        g_free (home);
      }
}

static void
on_mount_removed (GVolumeMonitor *monitor, GMount *mount, gpointer user_data)
{
  McWindow *w = user_data;
  McDrive   gone = { NULL, NULL, NULL, mount };

  leave_drive (w, &gone);
  rebuild_drive_bar (w);
}

static void
on_volume_mounted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DriveRequest *r = user_data;
  GError       *error = NULL;

  if (!g_volume_mount_finish (G_VOLUME (source), result, &error))
    {
      if (r->w != NULL &&
          !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED))
        show_error (r->w, _("Cannot open the drive"), error->message);
      g_error_free (error);
    }
  else if (r->w != NULL)
    {
      GMount *mount = g_volume_get_mount (G_VOLUME (source));

      if (mount != NULL)
        {
          McDrive drive = { NULL, NULL, NULL, mount };

          log_activity (r->w, _("Mounted “%s”"), r->name);
          if (!r->stay)
            go_to_drive (r->w, &drive);
          g_object_unref (mount);
        }
      rebuild_drive_bar (r->w);
    }
  drive_request_free (r);
}

/* The active panel shows what is on the drive, mounted first if it is not;
 * `stay`: mounted only, the panel stays where it is. */
static void
open_drive (McWindow *w, McDrive *drive, gboolean stay)
{
  if (drive->mount != NULL)
    {
      if (!stay)
        go_to_drive (w, drive);
    }
  else if (drive->volume != NULL)
    {
      DriveRequest    *r = drive_request_new (w, drive);
      GMountOperation *op = gtk_mount_operation_new (GTK_WINDOW (w->window));

      r->stay = stay;
      g_volume_mount (drive->volume, G_MOUNT_MOUNT_NONE, op, NULL,
                      on_volume_mounted, r);
      g_object_unref (op);
    }
}

static void
on_drive_clicked (GtkButton *button, gpointer user_data)
{
  McWindow *w = user_data;
  McDrive  *drive = drive_of (w, G_OBJECT (button));

  if (drive != NULL)
    open_drive (w, drive, FALSE);
}

static McDrive *
drive_at (McWindow *w, guint index)
{
  return w->drives != NULL && index < w->drives->len
             ? g_ptr_array_index (w->drives, index) : NULL;
}

static void
on_drive_open (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McDrive *drive = drive_at (user_data, g_variant_get_uint32 (parameter));

  if (drive != NULL)
    open_drive (user_data, drive, FALSE);
}

/* What is on a mounted drive, in a tab of its own of the active panel. */
static void
on_drive_open_tab (GSimpleAction *action, GVariant *parameter,
                   gpointer user_data)
{
  McWindow *w = user_data;
  McDrive  *drive = drive_at (w, g_variant_get_uint32 (parameter));
  gchar    *uri = drive != NULL ? mc_drive_get_uri (drive) : NULL;

  if (uri != NULL)
    {
      mc_panel_add_tab (active_panel (w), uri, FALSE);
      mc_panel_grab_focus (active_panel (w));
    }
  g_free (uri);
}

/* The same, in the panel that is not the active one, which stays so. */
static void
on_drive_open_other (GSimpleAction *action, GVariant *parameter,
                     gpointer user_data)
{
  McWindow *w = user_data;
  McDrive  *drive = drive_at (w, g_variant_get_uint32 (parameter));
  gchar    *uri = drive != NULL ? mc_drive_get_uri (drive) : NULL;

  if (uri != NULL && !settings_get ()->single_panel)
    mc_panel_set_location (other_panel (w), uri);
  g_free (uri);
}

static void
on_drive_mount (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  McDrive *drive = drive_at (user_data, g_variant_get_uint32 (parameter));

  if (drive != NULL && mc_drive_can_mount (drive))
    open_drive (user_data, drive, TRUE);
}

/* Powering a disk off: its partitions are unmounted one after the other,
 * then the disk is told. The first that cannot be unmounted stops it. */
static void power_off_step (DriveRequest *r);

static void
power_off_failed (DriveRequest *r, GError *error)
{
  if (r->w != NULL &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED))
    {
      show_error (r->w, _("Cannot power the disk off"), error->message);
      log_activity (r->w, _("Error — “%s” is still on: %s"), r->name,
                    error->message);
    }
  g_error_free (error);
  if (r->w != NULL)
    rebuild_drive_bar (r->w);
  drive_request_free (r);
}

static void
on_power_unmounted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DriveRequest *r = user_data;
  GError       *error = NULL;

  if (g_mount_unmount_with_operation_finish (G_MOUNT (source), result, &error))
    power_off_step (r);
  else
    power_off_failed (r, error);
}

static void
on_powered_off (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DriveRequest *r = user_data;
  GError       *error = NULL;

  if (!mc_drive_power_off_finish (result, &error))
    {
      power_off_failed (r, error);
      return;
    }
  if (r->w != NULL)
    {
      log_activity (r->w, _("Powered off “%s”: it can be unplugged"), r->name);
      rebuild_drive_bar (r->w);
    }
  drive_request_free (r);
}

static void
power_off_step (DriveRequest *r)
{
  if (r->mounts->len > 0)
    {
      GMount          *mount = g_object_ref (g_ptr_array_index (r->mounts, 0));
      GMountOperation *op = gtk_mount_operation_new (
          r->w != NULL ? GTK_WINDOW (r->w->window) : NULL);

      g_ptr_array_remove_index (r->mounts, 0);
      g_mount_unmount_with_operation (mount, G_MOUNT_UNMOUNT_NONE, op, NULL,
                                      on_power_unmounted, r);
      g_object_unref (op);
      g_object_unref (mount);
    }
  else
    mc_drive_power_off (r->power, on_powered_off, r);
}

static void
on_drive_power_off (GSimpleAction *action, GVariant *parameter,
                    gpointer user_data)
{
  McWindow     *w = user_data;
  McDrive      *drive = drive_at (w, g_variant_get_uint32 (parameter));
  gchar        *id = drive != NULL ? mc_drive_power_id (drive) : NULL;
  DriveRequest *r;
  guint         i;

  if (id == NULL)
    return;
  r = drive_request_new (w, drive);
  g_free (r->name);
  r->name = mc_drive_power_name (drive);
  r->power = id;
  r->mounts = g_ptr_array_new_with_free_func (g_object_unref);
  /* every partition of that disk goes with it */
  for (i = 0; i < w->drives->len; i++)
    {
      McDrive *other = g_ptr_array_index (w->drives, i);
      gchar   *its = other->mount != NULL ? mc_drive_power_id (other) : NULL;

      if (g_strcmp0 (its, id) == 0)
        {
          leave_drive (w, other);
          g_ptr_array_add (r->mounts, g_object_ref (other->mount));
        }
      g_free (its);
    }
  power_off_step (r);
}

static void
on_drive_gone (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DriveRequest *r = user_data;
  GError       *error = NULL;
  gboolean      ok;
  const gchar  *verb;

  if (G_IS_MOUNT (source))
    {
      ok = g_object_get_data (G_OBJECT (source), "mc-eject") != NULL
               ? g_mount_eject_with_operation_finish (G_MOUNT (source), result, &error)
               : g_mount_unmount_with_operation_finish (G_MOUNT (source), result, &error);
      verb = g_object_get_data (G_OBJECT (source), "mc-eject") != NULL
                 ? _("Ejected") : _("Unmounted");
      g_object_set_data (G_OBJECT (source), "mc-eject", NULL);
    }
  else
    {
      ok = g_volume_eject_with_operation_finish (G_VOLUME (source), result, &error);
      verb = _("Ejected");
    }
  if (r->w == NULL)
    g_clear_error (&error);
  else if (ok)
    log_activity (r->w, _("%s “%s”: it can be taken out"), verb, r->name);
  else
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED))
        {
          show_error (r->w, _("Cannot take the drive away"), error->message);
          log_activity (r->w, _("Error — “%s” is still there: %s"), r->name,
                        error->message);
        }
      g_error_free (error);
    }
  if (r->w != NULL)
    rebuild_drive_bar (r->w);
  drive_request_free (r);
}

/* Eject or unmount the drive at `index` of the bar. */
static void
take_drive_away (McWindow *w, guint index, gboolean eject)
{
  McDrive         *drive;
  DriveRequest    *r;
  GMountOperation *op;

  if (w->drives == NULL || index >= w->drives->len)
    return;
  drive = g_ptr_array_index (w->drives, index);
  if (eject ? !mc_drive_can_eject (drive) : !mc_drive_can_unmount (drive))
    return;
  r = drive_request_new (w, drive);
  op = gtk_mount_operation_new (GTK_WINDOW (w->window));
  leave_drive (w, drive);
  if (eject && drive->mount != NULL)
    {
      g_object_set_data (G_OBJECT (drive->mount), "mc-eject", GINT_TO_POINTER (1));
      g_mount_eject_with_operation (drive->mount, G_MOUNT_UNMOUNT_NONE, op,
                                    NULL, on_drive_gone, r);
    }
  else if (eject)
    g_volume_eject_with_operation (drive->volume, G_MOUNT_UNMOUNT_NONE, op,
                                   NULL, on_drive_gone, r);
  else
    g_mount_unmount_with_operation (drive->mount, G_MOUNT_UNMOUNT_NONE, op,
                                    NULL, on_drive_gone, r);
  g_object_unref (op);
}

static void
on_drive_eject (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  take_drive_away (user_data, g_variant_get_uint32 (parameter), TRUE);
}

static void
on_drive_unmount (GSimpleAction *action, GVariant *parameter,
                  gpointer user_data)
{
  take_drive_away (user_data, g_variant_get_uint32 (parameter), FALSE);
}

static void
append_drive_item (GMenu *menu, const gchar *label, const gchar *icon_name,
                   const gchar *action, guint index)
{
  GMenuItem *item = g_menu_item_new (label, NULL);
  GIcon     *icon = g_themed_icon_new (icon_name);

  g_menu_item_set_icon (item, icon);
  g_object_unref (icon);
  g_menu_item_set_action_and_target (item, action, "u", index);
  g_menu_append_item (menu, item);
  g_object_unref (item);
}

/* What the right button offers on the drive at `index`: to open it always,
 * then what that drive can do. */
static GMenu *
drive_menu (McWindow *w, guint index)
{
  McDrive *drive = drive_at (w, index);
  GMenu   *menu = g_menu_new (), *section;
  gchar   *power, *device, *title;

  if (drive == NULL)
    return menu;
  /* On top, which disk it is and where the system has it:
   * "Samsung PSSD T7 · /dev/sdd3" */
  device = mc_drive_get_device (drive);
  title = drive->disk_name != NULL && device != NULL
              ? g_strdup_printf ("%s · %s", drive->disk_name, device)
              : g_strdup (drive->disk_name != NULL ? drive->disk_name : device);
  section = g_menu_new ();
  append_drive_item (section, _("_Open"), "folder-open-symbolic",
                     "win.drive-open", index);
  if (drive->mount != NULL)
    {
      append_drive_item (section, _("Open in a New _Tab"), "tab-new-symbolic",
                         "win.drive-open-tab", index);
      if (!settings_get ()->single_panel)
        append_drive_item (section, _("Open in the Other _Panel"),
                           "go-next-symbolic", "win.drive-open-other", index);
    }
  if (mc_drive_can_mount (drive))
    append_drive_item (section, _("_Mount"), "drive-harddisk-symbolic",
                       "win.drive-mount", index);
  g_menu_append_section (menu, title, G_MENU_MODEL (section));
  g_object_unref (section);
  g_free (title);
  g_free (device);

  section = g_menu_new ();
  if (mc_drive_can_unmount (drive))
    append_drive_item (section, _("_Unmount"), "media-playback-stop-symbolic",
                       "win.drive-unmount", index);
  if (mc_drive_can_eject (drive))
    append_drive_item (section, _("_Eject"), "media-eject-symbolic",
                       "win.drive-eject", index);
  power = mc_drive_power_id (drive);
  if (power != NULL)
    {
      /* the name of the whole disk: its other partitions go too; an
       * underscore in it is not a key */
      gchar  *name = mc_drive_power_name (drive);
      gchar **parts = g_strsplit (name, "_", -1);
      gchar  *plain = g_strjoinv ("__", parts);
      gchar  *label = g_strdup_printf (_("_Power Off “%s”, to Unplug It"),
                                       plain);

      append_drive_item (section, label, "system-shutdown-symbolic",
                         "win.drive-power-off", index);
      g_free (label);
      g_free (plain);
      g_strfreev (parts);
      g_free (name);
      g_free (power);
    }
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);
  return menu;
}

GMenuModel *
mc_window_get_drive_menu (GtkWidget *window, guint index)
{
  return G_MENU_MODEL (drive_menu (get_data (window), index));
}

/* The right button on a drive: what can be done with it. */
static gboolean
on_drive_button_press (GtkWidget *button, GdkEventButton *event,
                       gpointer user_data)
{
  McWindow  *w = user_data;
  McDrive   *drive = drive_of (w, G_OBJECT (button));
  guint      index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (button),
                                                          "mc-drive"));
  GMenu     *menu;

  if (drive == NULL ||
      (event != NULL && (event->type != GDK_BUTTON_PRESS ||
                         event->button != GDK_BUTTON_SECONDARY)))
    return FALSE;
  menu = drive_menu (w, index);
  drop_context_menu (w);
  w->context_menu = gtk_menu_new_from_model (G_MENU_MODEL (menu));
  g_object_ref_sink (w->context_menu);
  g_object_unref (menu);
  gtk_menu_attach_to_widget (GTK_MENU (w->context_menu), w->window, NULL);
  popup_place_menu (w, button, event);
  return TRUE;
}

/* Is an icon of the program's own folder there? Looked up for real:
 * gtk_icon_theme_has_icon() only knows the icons of the themes. */
static gboolean
has_own_icon (const gchar *name)
{
  GtkIconInfo *info = gtk_icon_theme_lookup_icon (gtk_icon_theme_get_default (),
                                                  name, 16, 0);

  if (info == NULL)
    return FALSE;
  g_object_unref (info);
  return TRUE;
}

/* What a button of the disk `i` does and says, in the bar and in the
 * column alike. */
static void
wire_drive_button (McWindow *w, GtkWidget *button, guint i)
{
  McDrive   *drive = g_ptr_array_index (w->drives, i);
  gchar     *uri = mc_drive_get_uri (drive);
  gchar     *what = uri != NULL
      ? g_strdup_printf (_("%s — the right button for what can be done with it"), uri)
      : g_strdup (_("Not mounted yet: a click mounts and opens it"));
  /* which disk it is a part of, on a line of its own */
  gchar     *on = drive->disk_name != NULL
      ? g_strdup_printf (_("On the disk “%s”"), drive->disk_name) : NULL;
  gchar     *tip = on != NULL ? g_strconcat (what, "\n", on, NULL)
                              : g_strdup (what);

  gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
  gtk_widget_set_tooltip_text (button, tip);
  g_object_set_data (G_OBJECT (button), "mc-drive", GUINT_TO_POINTER (i));
  g_signal_connect (button, "clicked", G_CALLBACK (on_drive_clicked), w);
  set_place_menu (w, button, on_drive_button_press);
  g_free (tip);
  g_free (what);
  g_free (on);
  g_free (uri);
}

/* The picture of a disk: the program's own of the kind (USB, NVMe...),
 * alone: beside the theme's names the theme would win, and it draws them
 * all alike. The theme's own for a kind that is not known. May be NULL. */
static GIcon *
drive_icon (const McDrive *drive)
{
  const gchar *own = mc_drive_kind_icon_name (drive->kind);

  return own != NULL && has_own_icon (own)
             ? g_themed_icon_new (own)
             : drive->icon != NULL ? g_object_ref (drive->icon) : NULL;
}

/* The button of the disk `i` of w->drives, for the bar. */
static GtkWidget *
drive_button (McWindow *w, guint i)
{
  McDrive   *drive = g_ptr_array_index (w->drives, i);
  GtkWidget *button = gtk_button_new_with_label (drive->name);
  GIcon     *icon = drive_icon (drive);
  if (icon != NULL)
    {
      gtk_button_set_image (GTK_BUTTON (button),
                            gtk_image_new_from_gicon (icon,
                                                      GTK_ICON_SIZE_SMALL_TOOLBAR));
      g_object_unref (icon);
    }
  gtk_button_set_always_show_image (GTK_BUTTON (button), TRUE);
  wire_drive_button (w, button, i);
  gtk_widget_set_can_focus (button, FALSE);
  return button;
}

static void rebuild_places (McWindow *w);

static void
rebuild_drive_bar (McWindow *w)
{
  GList *children = gtk_container_get_children (GTK_CONTAINER (w->drive_bar));
  GList *l;
  guint  i;

  for (l = children; l != NULL; l = l->next)
    gtk_widget_destroy (l->data);
  g_list_free (children);
  if (w->drives != NULL)
    g_ptr_array_unref (w->drives);
  w->drives = drives_source ();

  /* The parts of one disk in a frame of their own, its name in front. */
  for (i = 0; i < w->drives->len; i++)
    {
      McDrive   *drive = g_ptr_array_index (w->drives, i);
      guint      parts = mc_drives_on_same_disk (w->drives, i), j;
      GtkWidget *group, *name;

      if (parts < 2)
        {
          gtk_box_pack_start (GTK_BOX (w->drive_bar), drive_button (w, i),
                              FALSE, FALSE, 0);
          continue;
        }
      group = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_style_context_add_class (gtk_widget_get_style_context (group),
                                   "mc-drive-group");
      name = gtk_label_new (drive->disk_name);
      gtk_style_context_add_class (gtk_widget_get_style_context (name),
                                   "mc-drive-group-name");
      gtk_box_pack_start (GTK_BOX (group), name, FALSE, FALSE, 0);
      for (j = 0; j < parts; j++)
        gtk_box_pack_start (GTK_BOX (group), drive_button (w, i + j), FALSE,
                            FALSE, 0);
      gtk_box_pack_start (GTK_BOX (w->drive_bar), group, FALSE, FALSE, 0);
      i += parts - 1;
    }
  gtk_widget_show_all (w->drive_bar);
  rebuild_places (w);
  if (w->bars != NULL)
    apply_bars_setting (w);
}

void
mc_window_refresh_drives (GtkWidget *window)
{
  McWindow *w = get_data (window);

  if (w != NULL)
    rebuild_drive_bar (w);
}

/* A bar that does not fit scrolls sideways: with the wheel (up and down
 * turned into left and right) or the keyboard. */
static gboolean
on_bar_scroll (GtkWidget *scroller, GdkEventScroll *event, gpointer unused)
{
  GtkAdjustment *h = gtk_scrolled_window_get_hadjustment (
      GTK_SCROLLED_WINDOW (scroller));
  gdouble        step = 60.0, delta = 0.0;
  gdouble        dx, dy;

  switch (event->direction)
    {
    case GDK_SCROLL_UP:
    case GDK_SCROLL_LEFT:
      delta = -step;
      break;
    case GDK_SCROLL_DOWN:
    case GDK_SCROLL_RIGHT:
      delta = step;
      break;
    case GDK_SCROLL_SMOOTH:
      gdk_event_get_scroll_deltas ((GdkEvent *) event, &dx, &dy);
      delta = (ABS (dx) > ABS (dy) ? dx : dy) * step;
      break;
    default:
      return FALSE;
    }
  gtk_adjustment_set_value (h, gtk_adjustment_get_value (h) + delta);
  return TRUE;
}

static GtkWidget *
bar_scroller (GtkWidget *bar)
{
  GtkWidget *scroller = gtk_scrolled_window_new (NULL, NULL);

  /* Scrolled, but with no bar of its own: a thin one would lie over the
   * buttons and look as if it cut them. The wheel moves it, and the
   * keyboard brings the button with the focus into sight. */
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_container_set_focus_hadjustment (
      GTK_CONTAINER (bar),
      gtk_scrolled_window_get_hadjustment (GTK_SCROLLED_WINDOW (scroller)));
  gtk_widget_add_events (scroller, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
  g_signal_connect (scroller, "scroll-event", G_CALLBACK (on_bar_scroll), NULL);
  gtk_container_add (GTK_CONTAINER (scroller), bar);
  return scroller;
}

/* The arrows at the sides of a bar: each shown only when there is more
 * to see on its side, so a bar that fits has none, and one at its start
 * has only the right one. A click moves it by most of its width. */
typedef struct {
  GtkAdjustment *h;
  GtkWidget     *left;
  GtkWidget     *right;
  guint          idle;
} BarArrows;

static gboolean
update_bar_arrows (gpointer data)
{
  BarArrows *a = data;
  gdouble    value = gtk_adjustment_get_value (a->h);
  gdouble    end = gtk_adjustment_get_upper (a->h) -
                   gtk_adjustment_get_page_size (a->h);

  a->idle = 0;
  /* Each arrow only while there is more on its side: at the start of the
   * bar there is no arrow before the first button. */
  gtk_widget_set_visible (a->left, value > 0.5);
  gtk_widget_set_visible (a->right, value < end - 0.5);
  return G_SOURCE_REMOVE;
}

/* Also called while the bar is being laid out: the arrows change next. */
static void
on_bar_adjustment (GtkAdjustment *h, gpointer data)
{
  BarArrows *a = data;

  if (a->idle == 0)
    a->idle = g_idle_add (update_bar_arrows, a);
}

static void
bar_arrows_free (gpointer data)
{
  BarArrows *a = data;

  if (a->idle != 0)
    g_source_remove (a->idle);
  g_signal_handlers_disconnect_by_data (a->h, a);
  g_object_unref (a->h);
  g_free (a);
}

static void
on_bar_arrow_clicked (GtkButton *button, gpointer data)
{
  BarArrows *a = data;
  gdouble    step = MAX (gtk_adjustment_get_page_size (a->h) * 0.8, 60.0);

  if (GTK_WIDGET (button) == a->left)
    step = -step;
  gtk_adjustment_set_value (a->h, gtk_adjustment_get_value (a->h) + step);
}

static GtkWidget *
bar_arrow (const gchar *icon, const gchar *name, BarArrows *a)
{
  GtkWidget *button = gtk_button_new_from_icon_name (icon, GTK_ICON_SIZE_MENU);

  gtk_widget_set_name (button, name);
  gtk_widget_set_can_focus (button, FALSE);
  gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
  gtk_style_context_add_class (gtk_widget_get_style_context (button),
                               "mc-bar-arrow");
  gtk_widget_set_no_show_all (button, TRUE);
  g_signal_connect (button, "clicked", G_CALLBACK (on_bar_arrow_clicked), a);
  return button;
}

/* The divider of the bars and the panels' one move together. */
static void
on_divider_moved (GObject *divider, GParamSpec *pspec, gpointer other)
{
  gint position = gtk_paned_get_position (GTK_PANED (divider));

  if (gtk_paned_get_position (GTK_PANED (other)) != position)
    gtk_paned_set_position (GTK_PANED (other), position);
}

static GtkWidget *
bar_strip (GtkWidget *scroller, const gchar *prefix)
{
  GtkWidget *strip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  BarArrows *a = g_new0 (BarArrows, 1);
  gchar     *name;

  a->h = g_object_ref (gtk_scrolled_window_get_hadjustment (
      GTK_SCROLLED_WINDOW (scroller)));
  name = g_strconcat (prefix, "-left", NULL);
  a->left = bar_arrow ("pan-start-symbolic", name, a);
  g_free (name);
  name = g_strconcat (prefix, "-right", NULL);
  a->right = bar_arrow ("pan-end-symbolic", name, a);
  g_free (name);
  name = g_strconcat (prefix, "-strip", NULL);
  gtk_widget_set_name (strip, name);
  g_free (name);

  gtk_box_pack_start (GTK_BOX (strip), a->left, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (strip), scroller, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (strip), a->right, FALSE, FALSE, 0);
  g_signal_connect (a->h, "changed", G_CALLBACK (on_bar_adjustment), a);
  g_signal_connect (a->h, "value-changed", G_CALLBACK (on_bar_adjustment), a);
  g_object_set_data_full (G_OBJECT (strip), "mc-bar-arrows", a, bar_arrows_free);
  return strip;
}

/* With one panel only (View > One Panel), the other side is there just
 * while it shows the preview. */
static gboolean
side_shown (McWindow *w, gint i)
{
  Settings *s = settings_get ();

  return !s->single_panel || i == w->active || s->preview;
}

/* View > Bookmarks Bar and Disks Bar: over the two panels, or in the
 * column beside the one panel. */
static void
apply_bars_setting (McWindow *w)
{
  Settings *s = settings_get ();
  gboolean  disks = s->drive_bar && w->drives != NULL && w->drives->len > 0;
  gboolean  in_column;          /* the keyboard was there */
  gint      i;

  /* Large icons are for the one panel: two side by side stay lists. */
  for (i = 0; i < 2; i++)
    if (w->panels[i] != NULL)
      {
        mc_panel_set_icon_size (w->panels[i], s->icon_size);
        mc_panel_set_icons (w->panels[i], s->single_panel && s->icons_view);
      }
  /* and so is their command: off with two, and its icon says why */
  {
    GAction *icons = g_action_map_lookup_action (
        G_ACTION_MAP (g_application_get_default ()), "icons-view");
    GList   *items = w->toolbar != NULL
        ? gtk_container_get_children (GTK_CONTAINER (w->toolbar)) : NULL;
    GList   *l;

    if (icons != NULL)
      g_simple_action_set_enabled (G_SIMPLE_ACTION (icons), s->single_panel);
    for (l = items; l != NULL; l = l->next)
      if (GTK_IS_ACTIONABLE (l->data) &&
          g_strcmp0 (gtk_actionable_get_action_name (l->data),
                     "app.icons-view") == 0)
        {
          const gchar *label = g_object_get_data (l->data, "mc-label");
          gchar       *tip = s->single_panel
              ? g_strdup (label)
              : g_strdup_printf ("%s\n%s", label,
                                 _("With one panel only (Ctrl+P)"));

          gtk_tool_item_set_tooltip_text (l->data, tip);
          g_free (tip);
        }
    g_list_free (items);
  }
  gtk_widget_set_visible (w->bookmark_strip, s->bookmark_bar);
  gtk_widget_set_visible (w->drive_strip, disks);
  gtk_widget_set_visible (w->bars,
                          !w->full && !s->single_panel
                              && (s->bookmark_bar || disks));
  apply_toolbar_setting (w);
  if (w->key_bar != NULL)
    gtk_widget_set_visible (w->key_bar, !w->full && s->key_bar);
  if (w->places == NULL)
    return;
  {
    GtkWidget *focus = gtk_window_get_focus (GTK_WINDOW (w->window));

    in_column = focus != NULL && gtk_widget_is_ancestor (focus, w->places);
  }
  gtk_widget_set_visible (w->places,
                          !w->full && s->single_panel
                              && (s->bookmark_bar || disks));
  if (!w->full)
    for (i = 0; i < 2; i++)
      gtk_widget_set_visible (w->sides[i], side_shown (w, i));
  if (in_column && !gtk_widget_get_visible (w->places))
    mc_panel_grab_focus (active_panel (w));
}

/* Is the wastebasket a place to go to, here? */
static gboolean
trash_is_a_place (void)
{
#ifdef G_OS_WIN32
  return TRUE;
#else
  return mc_op_trash_browsable ();
#endif
}

static gboolean
trash_is_bookmarked (McWindow *w)
{
  guint i;

  for (i = 0; w->bookmarks != NULL && i < w->bookmarks->len; i++)
    {
      McBookmark *b = g_ptr_array_index (w->bookmarks, i);

      if (b->uri != NULL && g_str_has_prefix (b->uri, "trash:"))
        return TRUE;
    }
  return FALSE;
}

/* The button of the bookmark `i`, for the bar. */
static GtkWidget *
bookmark_button (McWindow *w, guint i)
{
  McBookmark *b = g_ptr_array_index (w->bookmarks, i);
  GtkWidget  *button = gtk_button_new_with_label (b->name);

  gtk_button_set_image (GTK_BUTTON (button),
                        gtk_image_new_from_icon_name (
                            b->icon, GTK_ICON_SIZE_SMALL_TOOLBAR));
  gtk_button_set_always_show_image (GTK_BUTTON (button), TRUE);
  gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
  gtk_widget_set_can_focus (button, FALSE);
  gtk_widget_set_tooltip_text (button, b->uri);
  g_object_set_data (G_OBJECT (button), "mc-index", GUINT_TO_POINTER (i));
  g_signal_connect (button, "clicked", G_CALLBACK (on_bookmark_clicked), w);
  g_signal_connect (button, "button-press-event",
                    G_CALLBACK (on_bookmark_button_press), w);
  return button;
}

static gboolean on_trash_button_press (GtkWidget *button,
                                       GdkEventButton *event,
                                       gpointer user_data);

static void
rebuild_bookmark_bar (McWindow *w)
{
  GList *children = gtk_container_get_children (
      GTK_CONTAINER (w->bookmark_bar));
  GList *l;
  guint  i;

  for (l = children; l != NULL; l = l->next)
    gtk_widget_destroy (l->data);
  g_list_free (children);

  for (i = 0; i < w->bookmarks->len; i++)
    gtk_box_pack_start (GTK_BOX (w->bookmark_bar), bookmark_button (w, i),
                        FALSE, FALSE, 0);
  /* The wastebasket is always there, also for who saved the bookmarks
   * before it was one of them. */
  if (trash_is_a_place () && !trash_is_bookmarked (w))
    {
      GtkWidget *button = gtk_button_new_with_label (_("Wastebasket"));

      gtk_button_set_image (GTK_BUTTON (button),
                            gtk_image_new_from_icon_name (
                                "user-trash", GTK_ICON_SIZE_SMALL_TOOLBAR));
      gtk_button_set_always_show_image (GTK_BUTTON (button), TRUE);
      gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
      gtk_widget_set_can_focus (button, FALSE);
      gtk_actionable_set_action_name (GTK_ACTIONABLE (button), "win.go-trash");
      g_signal_connect (button, "button-press-event",
                        G_CALLBACK (on_trash_button_press), w);
      gtk_box_pack_start (GTK_BOX (w->bookmark_bar), button, FALSE, FALSE, 0);
    }
  gtk_widget_show_all (w->bookmark_bar);
  rebuild_places (w);
}

/* ---- the places at the side of the one panel ----------------------------- */

static void
add_places_title (McWindow *w, const gchar *text)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_style_context_add_class (gtk_widget_get_style_context (label),
                               "mc-places-title");
  gtk_box_pack_start (GTK_BOX (w->places_box), label, FALSE, FALSE, 0);
}

static GtkWidget *
place_label (const gchar *text, const gchar *css_class)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  if (css_class != NULL)
    gtk_style_context_add_class (gtk_widget_get_style_context (label),
                                 css_class);
  return label;
}

/* The outline of an icon, where the theme has one: in the column a
 * desktop, a download folder and a music folder are told apart, and the
 * coloured folders of many themes are all alike. */
static GtkWidget *
place_image (const gchar *name)
{
  gchar     *outline = g_str_has_suffix (name, "-symbolic")
                           ? g_strdup (name)
                           : g_strconcat (name, "-symbolic", NULL);
  GtkWidget *image = gtk_image_new_from_icon_name (
      gtk_icon_theme_has_icon (gtk_icon_theme_get_default (), outline)
          ? outline : name,
      GTK_ICON_SIZE_MENU);

  g_free (outline);
  return image;
}

/* A row of the column: a flat button as wide as the column, which the
 * tests and the mark of "you are here" find by "mc-place" (its name). */
static GtkWidget *
place_row (const gchar *name, GtkWidget *content)
{
  GtkWidget *button = gtk_button_new ();

  gtk_container_add (GTK_CONTAINER (button), content);
  gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
  /* with Tab; a click leaves the keyboard where it is */
  gtk_widget_set_focus_on_click (button, FALSE);
  g_object_set_data_full (G_OBJECT (button), "mc-place", g_strdup (name),
                          g_free);
  return button;
}

/* icon | name ............ what is at the end (may be NULL) */
static GtkWidget *
place_line (GtkWidget *image, const gchar *name, GtkWidget *end)
{
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 9);

  gtk_box_pack_start (GTK_BOX (line), image, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (line), place_label (name, NULL), TRUE, TRUE, 0);
  if (end != NULL)
    gtk_box_pack_end (GTK_BOX (line), end, FALSE, FALSE, 0);
  return line;
}

/* How full a disk is, known a moment later: its thin bar appears then,
 * and under it how much room is left. */
static void
on_place_room (GObject *source, GAsyncResult *result, gpointer bar)
{
  GFileInfo *info = g_file_query_filesystem_info_finish (G_FILE (source),
                                                         result, NULL);

  if (info != NULL &&
      g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE) &&
      g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE))
    {
      guint64 size = g_file_info_get_attribute_uint64 (
          info, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE);
      guint64 room = g_file_info_get_attribute_uint64 (
          info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE);

      /* The column may have been made again meanwhile: the bar is gone. */
      if (size > 0 && room <= size && gtk_widget_get_parent (bar) != NULL)
        {
          GtkWidget *caption = g_object_get_data (bar, "mc-caption");
          gdouble    full = 1.0 - (gdouble) room / (gdouble) size;
          gchar     *free_text = g_format_size (room);
          gchar     *whole = g_format_size (size);
          gchar     *text = g_strdup_printf (_("%s free of %s"), free_text, whole);

          gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (bar), full);
          /* nearly full: the bar says so with its colour */
          if (full > 0.90)
            gtk_style_context_add_class (gtk_widget_get_style_context (bar),
                                         "mc-full");
          gtk_widget_show (bar);
          if (caption != NULL)
            {
              gtk_label_set_text (GTK_LABEL (caption), text);
              gtk_widget_show (caption);
            }
          g_free (text);
          g_free (whole);
          g_free (free_text);
        }
    }
  g_clear_object (&info);
  g_object_unref (bar);
}

/* Mounted as a folder of this computer, not a server, a phone or a camera
 * reached through GVfs. */
static gboolean
drive_is_local (const McDrive *drive)
{
  gchar   *uri = mc_drive_get_uri (drive);
  gboolean local = uri != NULL && g_str_has_prefix (uri, "file:");

  g_free (uri);
  return local;
}

/* The small button that unmounts shows under the mouse only. Row and button
 * stand side by side, each with its own enter and leave: going from one to
 * the other the leave comes first, so the button stays. */
static gboolean
on_unmount_crossing (GtkWidget *widget, GdkEventCrossing *event,
                     gpointer unmount)
{
  gtk_widget_set_opacity (unmount, event->type == GDK_ENTER_NOTIFY ? 1.0 : 0.0);
  return FALSE;
}

/* `row` with the button that unmounts the drive `i` over its right end. Not
 * inside it: a button within a button does not get the clicks. It does not
 * ask: a click on the row mounts again. */
static GtkWidget *
with_unmount_button (GtkWidget *row, const McDrive *drive, guint i)
{
  GtkWidget *overlay = gtk_overlay_new ();
  GtkWidget *unmount = gtk_button_new_from_icon_name (
      "media-playback-stop-symbolic", GTK_ICON_SIZE_MENU);
  gchar     *tip = g_strdup_printf (_("Unmount “%s”"), drive->name);

  gtk_widget_set_name (unmount, "drive-unmount");
  gtk_widget_set_can_focus (unmount, FALSE);
  gtk_button_set_relief (GTK_BUTTON (unmount), GTK_RELIEF_NONE);
  gtk_widget_set_halign (unmount, GTK_ALIGN_END);
  gtk_widget_set_valign (unmount, GTK_ALIGN_START);
  gtk_widget_set_tooltip_text (unmount, tip);
  gtk_widget_set_opacity (unmount, 0.0);
  gtk_style_context_add_class (gtk_widget_get_style_context (unmount),
                               "mc-unmount");
  gtk_actionable_set_action_target_value (GTK_ACTIONABLE (unmount),
                                          g_variant_new_uint32 (i));
  gtk_actionable_set_action_name (GTK_ACTIONABLE (unmount),
                                  "win.drive-unmount");
  g_signal_connect (row, "enter-notify-event",
                    G_CALLBACK (on_unmount_crossing), unmount);
  g_signal_connect (row, "leave-notify-event",
                    G_CALLBACK (on_unmount_crossing), unmount);
  g_signal_connect (unmount, "enter-notify-event",
                    G_CALLBACK (on_unmount_crossing), unmount);
  g_signal_connect (unmount, "leave-notify-event",
                    G_CALLBACK (on_unmount_crossing), unmount);
  gtk_container_add (GTK_CONTAINER (overlay), row);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), unmount);
  g_free (tip);
  return overlay;
}

/* The row of the disk `i`: its name, how full it is and how much room is
 * left; "Not mounted" for one that is not. `front` stands before the name:
 * the picture of the disk, or the dot of a part of one. */
static GtkWidget *
drive_row (McWindow *w, guint i, GtkWidget *front, gboolean part)
{
  McDrive   *drive = g_ptr_array_index (w->drives, i);
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 9);
  GtkWidget *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *name = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *caption = place_label (NULL, "mc-place-caption");
  GtkWidget *button;

  gtk_widget_set_valign (front, GTK_ALIGN_START);
  gtk_box_pack_start (GTK_BOX (line), front, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (name),
                      place_label (drive->name, "mc-place-strong"), TRUE, TRUE,
                      0);
  gtk_box_pack_start (GTK_BOX (text), name, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (line), text, TRUE, TRUE, 0);
  button = place_row (drive->name, line);
  wire_drive_button (w, button, i);

  /* Only for what is mounted on this computer: asking a server may wait. */
  if (drive->mount != NULL && drive_is_local (drive))
    {
      GtkWidget *bar = gtk_progress_bar_new ();
      GFile     *root = g_mount_get_root (drive->mount);

      gtk_widget_set_no_show_all (bar, TRUE);
      gtk_widget_set_no_show_all (caption, TRUE);
      g_object_set_data (G_OBJECT (bar), "mc-caption", caption);
      gtk_box_pack_start (GTK_BOX (text), bar, FALSE, FALSE, 0);
      g_file_query_filesystem_info_async (
          root,
          G_FILE_ATTRIBUTE_FILESYSTEM_SIZE ","
          G_FILE_ATTRIBUTE_FILESYSTEM_FREE,
          G_PRIORITY_DEFAULT, NULL, on_place_room, g_object_ref (bar));
      g_object_unref (root);
    }
  else if (drive->mount == NULL)
    {
      /* under its disk the empty dot says it already, once for each */
      if (part)
        gtk_widget_set_no_show_all (caption, TRUE);
      else
        gtk_label_set_text (GTK_LABEL (caption), _("Not mounted"));
      gtk_style_context_add_class (gtk_widget_get_style_context (button),
                                   "mc-off");
    }
  else
    gtk_widget_set_no_show_all (caption, TRUE);
  gtk_box_pack_start (GTK_BOX (text), caption, FALSE, FALSE, 0);
  if (!mc_drive_can_unmount (drive))
    return button;
  /* a long name ends before the button, not under it */
  gtk_widget_set_margin_end (name, 20);
  return with_unmount_button (button, drive, i);
}

static GtkWidget *
drive_image (const McDrive *drive)
{
  GIcon     *icon = drive_icon (drive);
  GtkWidget *image = icon != NULL
      ? gtk_image_new_from_gicon (icon, GTK_ICON_SIZE_MENU)
      : gtk_image_new_from_icon_name ("drive-harddisk-symbolic",
                                      GTK_ICON_SIZE_MENU);

  g_clear_object (&icon);
  return image;
}

/* The button that sends a whole disk away is small and next to what one
 * clicks all day: it asks first, with Cancel as the answer of Enter. */
static void
on_disk_away_clicked (GtkButton *button, gpointer user_data)
{
  McWindow    *w = user_data;
  guint        index = GPOINTER_TO_UINT (
      g_object_get_data (G_OBJECT (button), "mc-drive"));
  const gchar *action = g_object_get_data (G_OBJECT (button), "mc-away-action");
  gboolean     power = g_strcmp0 (action, "drive-power-off") == 0;
  McDrive     *drive = drive_at (w, index);
  GString     *mounted = g_string_new (NULL);
  gchar       *question, *text;
  guint        i;

  if (drive == NULL)
    {
      g_string_free (mounted, TRUE);
      return;
    }
  for (i = 0; i < w->drives->len; i++)
    {
      McDrive *other = g_ptr_array_index (w->drives, i);

      if (other->mount != NULL &&
          g_strcmp0 (other->disk_name, drive->disk_name) == 0)
        {
          if (mounted->len > 0)
            g_string_append (mounted, ", ");
          g_string_append (mounted, other->name);
        }
    }
  question = g_strdup_printf (power ? _("Power off “%s”?") : _("Eject “%s”?"),
                              drive->disk_name);
  text = mounted->len > 0
      ? g_strdup_printf (_("What is mounted of it is unmounted first (now: "
                           "%s). Then the disk can be unplugged."),
                         mounted->str)
      : g_strdup (_("Nothing of it is mounted. Then the disk can be "
                    "unplugged."));
  if (ask_choice (w, NULL, question, NULL, text,
                  power ? _("Power Off") : _("Eject"), GTK_RESPONSE_YES,
                  _("Cancel"), GTK_RESPONSE_CANCEL, NULL) == GTK_RESPONSE_YES)
    g_action_group_activate_action (G_ACTION_GROUP (w->window), action,
                                    g_variant_new_uint32 (index));
  g_free (question);
  g_free (text);
  g_string_free (mounted, TRUE);
}

/* The same with a key, on the name of the disk. */
static gboolean
on_disk_head_menu (GtkWidget *toggle, GdkEventButton *event, gpointer user_data)
{
  McWindow  *w = user_data;
  GtkWidget *away = g_object_get_data (G_OBJECT (toggle), "mc-away");
  GtkWidget *item;
  gchar     *label;

  if (away == NULL ||
      (event != NULL && (event->type != GDK_BUTTON_PRESS ||
                         event->button != GDK_BUTTON_SECONDARY)))
    return FALSE;
  if (g_strcmp0 (g_object_get_data (G_OBJECT (away), "mc-away-action"),
                 "drive-power-off") == 0)
    {
      gchar **parts = g_strsplit (g_object_get_data (G_OBJECT (toggle),
                                                     "mc-place"), "_", -1);
      gchar  *plain = g_strjoinv ("__", parts);

      label = g_strdup_printf (_("_Power Off “%s”, to Unplug It"), plain);
      g_free (plain);
      g_strfreev (parts);
    }
  else
    label = g_strdup (_("_Eject"));
  drop_context_menu (w);
  w->context_menu = g_object_ref_sink (gtk_menu_new ());
  item = gtk_menu_item_new_with_mnemonic (label);
  g_signal_connect_object (item, "activate", G_CALLBACK (gtk_button_clicked),
                           away, G_CONNECT_SWAPPED);
  gtk_menu_shell_append (GTK_MENU_SHELL (w->context_menu), item);
  gtk_widget_show_all (w->context_menu);
  gtk_menu_attach_to_widget (GTK_MENU (w->context_menu), w->window, NULL);
  popup_place_menu (w, toggle, event);
  g_free (label);
  return TRUE;
}

/* A disk one is not working on can be closed: its name stays, its parts
 * go. Remembered by the name of the disk, also when it is unplugged. */
static gboolean
disk_is_closed (const gchar *disk_name)
{
  gchar **closed = settings_get ()->closed_disks;

  return disk_name != NULL && closed != NULL &&
         g_strv_contains ((const gchar *const *) closed, disk_name);
}

static void rebuild_places (McWindow *w);

static void
on_disk_toggled (GtkButton *button, gpointer user_data)
{
  Settings    *s = settings_get ();
  const gchar *name = g_object_get_data (G_OBJECT (button), "mc-place");
  GPtrArray   *kept = g_ptr_array_new ();
  gboolean     was = disk_is_closed (name);
  guint        i;

  for (i = 0; s->closed_disks != NULL && s->closed_disks[i] != NULL; i++)
    if (g_strcmp0 (s->closed_disks[i], name) != 0)
      g_ptr_array_add (kept, g_strdup (s->closed_disks[i]));
  if (!was)
    g_ptr_array_add (kept, g_strdup (name));
  g_ptr_array_add (kept, NULL);
  g_strfreev (s->closed_disks);
  s->closed_disks = (gchar **) g_ptr_array_free (kept, FALSE);
  rebuild_places (user_data);
}

/* A disk with several parts, as one thing: its name and how many of its
 * parts are mounted, one button that sends the whole disk away, then its
 * parts, a full dot for a mounted one and an empty one for the others. */
static GtkWidget *
disk_card (McWindow *w, guint first, guint parts)
{
  McDrive   *drive = g_ptr_array_index (w->drives, first);
  GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 9);
  GtkWidget *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *image = drive_image (drive);
  gboolean   closed = disk_is_closed (drive->disk_name);
  GtkWidget *arrow = gtk_image_new_from_icon_name (
      closed ? "pan-end-symbolic" : "pan-down-symbolic", GTK_ICON_SIZE_MENU);
  GtkWidget *toggle;
  gchar     *power = mc_drive_power_id (drive);
  gchar     *about, *tip;
  guint      mounted = 0, j, eject = parts;

  for (j = 0; j < parts; j++)
    {
      McDrive *part = g_ptr_array_index (w->drives, first + j);

      if (part->mount != NULL)
        mounted++;
      if (eject == parts && mc_drive_can_eject (part))
        eject = j;
    }
  gtk_style_context_add_class (gtk_widget_get_style_context (card),
                               "mc-disk-card");
  gtk_style_context_add_class (gtk_widget_get_style_context (head),
                               "mc-disk-card-head");
  gtk_widget_set_valign (image, GTK_ALIGN_CENTER);
  gtk_box_pack_start (GTK_BOX (line), image, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (text),
                      place_label (drive->disk_name, "mc-place-strong"),
                      FALSE, FALSE, 0);
  /* short: beside it there is the button, and the column is narrow */
  about = g_strdup_printf (_("%u of %u mounted"), mounted, parts);
  {
    /* the arrow beside the caption: beside the name it would cut it */
    GtkWidget *under = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 3);

    gtk_box_pack_start (GTK_BOX (under),
                        place_label (about, "mc-place-caption"), FALSE, FALSE,
                        0);
    gtk_style_context_add_class (gtk_widget_get_style_context (arrow),
                                 "mc-disk-arrow");
    gtk_box_pack_start (GTK_BOX (under), arrow, FALSE, FALSE, 0);
    gtk_box_pack_start (GTK_BOX (text), under, FALSE, FALSE, 0);
  }
  g_free (about);
  gtk_box_pack_start (GTK_BOX (line), text, TRUE, TRUE, 0);
  /* a row like the others: a click closes the disk, or opens it again */
  toggle = place_row (drive->disk_name, line);
  gtk_widget_set_name (toggle, "disk-toggle");
  /* the whole name, where the column cuts it */
  tip = g_strdup_printf (closed ? _("%s — a click shows its partitions")
                                : _("%s — a click hides its partitions"),
                         drive->disk_name);
  gtk_widget_set_tooltip_text (toggle, tip);
  g_free (tip);
  g_signal_connect (toggle, "clicked", G_CALLBACK (on_disk_toggled), w);
  gtk_box_pack_start (GTK_BOX (head), toggle, TRUE, TRUE, 0);
  if (closed)
    {
      /* "you are here" goes to the disk when its parts are not shown */
      g_object_set_data (G_OBJECT (toggle), "mc-disk-first",
                         GUINT_TO_POINTER (first + 1));
      g_object_set_data (G_OBJECT (toggle), "mc-disk-parts",
                         GUINT_TO_POINTER (parts));
    }
  if (power != NULL || eject < parts)
    {
      GtkWidget *away = gtk_button_new_from_icon_name ("media-eject-symbolic",
                                                       GTK_ICON_SIZE_MENU);
      gchar     *tip = power != NULL
          ? g_strdup_printf (_("Power off “%s”, to unplug it: all its parts "
                               "are unmounted first"), drive->disk_name)
          : g_strdup_printf (_("Eject “%s”"), drive->disk_name);

      gtk_widget_set_name (away, "disk-away");
      gtk_widget_set_can_focus (away, FALSE);
      gtk_button_set_relief (GTK_BUTTON (away), GTK_RELIEF_NONE);
      gtk_widget_set_valign (away, GTK_ALIGN_START);
      gtk_widget_set_tooltip_text (away, tip);
      gtk_style_context_add_class (gtk_widget_get_style_context (away),
                                   "mc-eject");
      g_object_set_data (G_OBJECT (away), "mc-drive",
                         GUINT_TO_POINTER (power != NULL ? first
                                                         : first + eject));
      g_object_set_data (G_OBJECT (away), "mc-away-action",
                         power != NULL ? "drive-power-off" : "drive-eject");
      g_signal_connect (away, "clicked", G_CALLBACK (on_disk_away_clicked), w);
      g_object_set_data (G_OBJECT (toggle), "mc-away", away);
      set_place_menu (w, toggle, on_disk_head_menu);
      gtk_box_pack_end (GTK_BOX (head), away, FALSE, FALSE, 0);
      g_free (tip);
    }
  g_free (power);
  gtk_box_pack_start (GTK_BOX (card), head, FALSE, FALSE, 0);
  for (j = 0; j < parts && !closed; j++)
    {
      McDrive   *part = g_ptr_array_index (w->drives, first + j);
      GtkWidget *dot = gtk_label_new (part->mount != NULL ? "●" : "○");

      gtk_style_context_add_class (gtk_widget_get_style_context (dot),
                                   "mc-place-dot");
      gtk_box_pack_start (GTK_BOX (card), drive_row (w, first + j, dot, TRUE),
                          FALSE, FALSE, 0);
    }
  return card;
}

/* ---- the wastebasket, a place of the column ------------------------------ */

static void
on_trash_changed (GFileMonitor *monitor, GFile *file, GFile *other,
                  GFileMonitorEvent event, gpointer user_data)
{
  count_trash (user_data);
}

static void
on_trash_counted (GObject *source, GAsyncResult *result, gpointer window)
{
  GFileInfo *info = g_file_query_info_finish (G_FILE (source), result, NULL);
  McWindow  *w = get_data (window);
  gboolean   full = TRUE;            /* not known: it can be tried */

  /* closed meanwhile */
  if (w == NULL || gtk_bin_get_child (GTK_BIN (window)) == NULL)
    {
      g_clear_object (&info);
      g_object_unref (window);
      return;
    }
  if (info != NULL &&
      g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_TRASH_ITEM_COUNT))
    full = g_file_info_get_attribute_uint32 (
        info, G_FILE_ATTRIBUTE_TRASH_ITEM_COUNT) > 0;
  w->trash_empty = !full;
  set_command (w, "empty-trash", empty_trash_why (w));
  /* Only now: GVfs has answered, and is not waited for. What changed between
   * the count and this is counted again. */
  if (info != NULL && w->trash_monitor == NULL)
    {
      w->trash_monitor = g_file_monitor_directory (
          G_FILE (source), G_FILE_MONITOR_NONE, NULL, NULL);
      if (w->trash_monitor != NULL)
        {
          g_signal_connect (w->trash_monitor, "changed",
                            G_CALLBACK (on_trash_changed), w);
          count_trash (w);
        }
    }

  if (info != NULL && w->trash_badge != NULL)
    {
      GtkWidget   *image = w->trash_badge;
      const gchar *name = full ? "user-trash-full-symbolic"
                               : "user-trash-symbolic";

      if (!gtk_icon_theme_has_icon (gtk_icon_theme_get_default (), name))
        name = full ? "user-trash-full" : "user-trash";
      gtk_image_set_from_icon_name (GTK_IMAGE (image), name, GTK_ICON_SIZE_MENU);
      /* for the tests, and for who cannot tell the two pictures apart */
      g_object_set_data (G_OBJECT (image), "mc-trash-full",
                         GINT_TO_POINTER (full));
      gtk_widget_set_tooltip_text (image, full ? _("It holds something")
                                               : _("It is empty"));
    }
  g_clear_object (&info);
  g_object_unref (window);
}

/* Empty or not: the picture of the wastebasket says it, and there is nothing
 * to empty. */
static void
count_trash (McWindow *w)
{
  GFile *trash;

  if (!mc_op_trash_browsable ())
    return;
  trash = g_file_new_for_uri ("trash:///");
  g_file_query_info_async (trash, G_FILE_ATTRIBUTE_TRASH_ITEM_COUNT,
                           G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT, NULL,
                           on_trash_counted, g_object_ref (w->window));
  g_object_unref (trash);
}

/* The right button on the wastebasket, in the column and in the bar: open
 * it, or empty it without looking for the command in the File menu. */
static gboolean
on_trash_button_press (GtkWidget *button, GdkEventButton *event,
                       gpointer user_data)
{
  static const struct {
    const gchar *label;
    const gchar *action;
  } commands[] = {
    { N_ ("_Open"), "win.go-trash" },
    { N_ ("Empt_y Wastebasket…"), "win.empty-trash" },
  };
  McWindow  *w = user_data;
  GtkWidget *menu;
  gsize      i;

  if (event != NULL && (event->type != GDK_BUTTON_PRESS ||
                        event->button != GDK_BUTTON_SECONDARY))
    return FALSE;
  drop_context_menu (w);
  menu = gtk_menu_new ();
  for (i = 0; i < G_N_ELEMENTS (commands); i++)
    {
      GtkWidget *item = gtk_menu_item_new_with_mnemonic (_(commands[i].label));

      gtk_actionable_set_action_name (GTK_ACTIONABLE (item),
                                      commands[i].action);
      gtk_menu_shell_append (GTK_MENU_SHELL (menu), item);
    }
  gtk_widget_show_all (menu);
  gtk_menu_attach_to_widget (GTK_MENU (menu), w->window, NULL);
  w->context_menu = g_object_ref_sink (menu);   /* drop_context_menu()'s */
  popup_place_menu (w, button, event);
  return TRUE;
}

static GtkWidget *
trash_row (McWindow *w)
{
  GtkWidget *badge = place_image ("user-trash");
  GtkWidget *button = place_row (
      _("Wastebasket"), place_line (badge, _("Wastebasket"), NULL));

  gtk_widget_set_name (badge, "trash-picture");
  gtk_widget_set_tooltip_text (
      button, _("What was deleted and can still be put back; the right "
                "button empties it"));
  set_place_menu (w, button, on_trash_button_press);
  g_object_set_data (G_OBJECT (button), "mc-place-trash", GINT_TO_POINTER (1));
  gtk_actionable_set_action_name (GTK_ACTIONABLE (button), "win.go-trash");
  if (w->trash_badge != NULL)
    g_object_remove_weak_pointer (G_OBJECT (w->trash_badge),
                                  (gpointer *) &w->trash_badge);
  w->trash_badge = badge;
  g_object_add_weak_pointer (G_OBJECT (badge), (gpointer *) &w->trash_badge);
  count_trash (w);
  return button;
}

/* ---- "you are here": the row of the folder the panel is in --------------- */

typedef struct {
  McWindow    *w;
  const gchar *uri;
  GFile       *here;
  GtkWidget   *row;
  gint         rank;
} PlaceSearch;

/* A bookmark of that very folder first, then the wastebasket, then the
 * disk the folder is on. */
static void
find_place_here (GtkWidget *widget, gpointer data)
{
  PlaceSearch *s = data;

  if (GTK_IS_BUTTON (widget) && g_object_get_data (G_OBJECT (widget), "mc-place"))
    {
      const gchar *uri = g_object_get_data (G_OBJECT (widget), "mc-place-uri");
      gint         rank = 0;

      if (uri != NULL)
        {
          GFile *file = g_file_new_for_uri (uri);

          rank = g_file_equal (file, s->here) ? 3 : 0;
          g_object_unref (file);
        }
      else if (g_object_get_data (G_OBJECT (widget), "mc-place-trash"))
        rank = g_str_has_prefix (s->uri, "trash:") ? 2 : 0;
      else if (g_object_get_data (G_OBJECT (widget), "mc-disk-first"))
        {
          guint first = GPOINTER_TO_UINT (
              g_object_get_data (G_OBJECT (widget), "mc-disk-first")) - 1;
          guint parts = GPOINTER_TO_UINT (
              g_object_get_data (G_OBJECT (widget), "mc-disk-parts"));
          guint j;

          for (j = first; j < first + parts && j < s->w->drives->len; j++)
            if (mc_drive_contains (g_ptr_array_index (s->w->drives, j), s->uri))
              rank = 1;
        }
      else if (g_object_get_data (G_OBJECT (widget), "mc-drive") == NULL &&
               gtk_widget_get_name (widget) != NULL &&
               g_str_equal (gtk_widget_get_name (widget), "disk-toggle"))
        rank = 0;   /* an open disk: its parts answer */
      else
        {
          McDrive *drive = drive_of (s->w, G_OBJECT (widget));

          rank = drive != NULL && mc_drive_contains (drive, s->uri) ? 1 : 0;
        }
      if (rank > s->rank)
        {
          s->rank = rank;
          s->row = widget;
        }
    }
  else if (GTK_IS_CONTAINER (widget))
    gtk_container_foreach (GTK_CONTAINER (widget), find_place_here, s);
}

static void
mark_place_here (GtkWidget *widget, gpointer row)
{
  if (GTK_IS_BUTTON (widget) && g_object_get_data (G_OBJECT (widget), "mc-place"))
    {
      GtkStyleContext *style = gtk_widget_get_style_context (widget);

      if (widget == row)
        gtk_style_context_add_class (style, "mc-here");
      else
        gtk_style_context_remove_class (style, "mc-here");
    }
  else if (GTK_IS_CONTAINER (widget))
    gtk_container_foreach (GTK_CONTAINER (widget), mark_place_here, row);
}

/* Called as the cursor moves: it does something only in another folder. */
static void
update_place_here (McWindow *w)
{
  const gchar *uri;
  PlaceSearch  s = { w, NULL, NULL, NULL, 0 };

  if (w->places_box == NULL || !settings_get ()->single_panel ||
      w->panels[w->active] == NULL)
    return;
  uri = mc_panel_get_location (w->panels[w->active]);
  if (uri == NULL || g_strcmp0 (uri, w->places_here) == 0)
    return;
  g_free (w->places_here);
  w->places_here = g_strdup (uri);
  s.uri = uri;
  s.here = g_file_new_for_uri (uri);
  find_place_here (w->places_box, &s);
  mark_place_here (w->places_box, s.row);
  g_object_unref (s.here);
}

/* ---- the column with the keyboard ------------------------------------------ */

static void
add_place_row (GtkWidget *widget, gpointer rows)
{
  if (GTK_IS_BUTTON (widget) &&
      g_object_get_data (G_OBJECT (widget), "mc-place") != NULL)
    g_ptr_array_add (rows, widget);
  else if (GTK_IS_CONTAINER (widget))
    gtk_container_foreach (GTK_CONTAINER (widget), add_place_row, rows);
}

/* The rows one can stand on, from the top. */
static GPtrArray *
place_rows (McWindow *w)
{
  GPtrArray *rows = g_ptr_array_new ();

  if (w->places_box != NULL)
    add_place_row (w->places_box, rows);
  return rows;
}

/* The row the keyboard is on, -1 if it is elsewhere. */
static gint
focused_place (McWindow *w, const GPtrArray *rows)
{
  GtkWidget *focus = gtk_window_get_focus (GTK_WINDOW (w->window));
  guint      i;

  for (i = 0; i < rows->len; i++)
    if (g_ptr_array_index (rows, i) == focus)
      return (gint) i;
  return -1;
}

/* Into the column: on the place the panel is in, or on the first one.
 * FALSE when there is no column, or nothing in it. */
static gboolean
focus_places (McWindow *w)
{
  GPtrArray *rows;
  guint      i, at = 0;
  gboolean   some;

  if (w->places == NULL || !gtk_widget_get_mapped (w->places))
    return FALSE;
  rows = place_rows (w);
  some = rows->len > 0;
  for (i = 0; i < rows->len; i++)
    if (gtk_style_context_has_class (
            gtk_widget_get_style_context (g_ptr_array_index (rows, i)),
            "mc-here"))
      at = i;
  if (some)
    gtk_widget_grab_focus (g_ptr_array_index (rows, at));
  g_ptr_array_unref (rows);
  return some;
}

static gboolean
is_command_key (guint keyval)
{
  return keyval >= GDK_KEY_F2 && keyval <= GDK_KEY_F8;
}

/* A key pressed with the keyboard in the column; FALSE if it is not there,
 * or the key is not for it. */
static gboolean
place_key (McWindow *w, GdkEventKey *event)
{
  GPtrArray *rows;
  GtkWidget *row;
  guint      mods = event->state & gtk_accelerator_get_default_mod_mask ();
  gint       at, next;

  if (w->places == NULL || !gtk_widget_get_mapped (w->places))
    return FALSE;
  rows = place_rows (w);
  at = next = focused_place (w, rows);
  if (at < 0)
    {
      g_ptr_array_unref (rows);
      return FALSE;
    }
  row = g_ptr_array_index (rows, at);
  if (event->keyval == GDK_KEY_Menu ||
      (event->keyval == GDK_KEY_F10 && mods == GDK_SHIFT_MASK))
    {
      PlaceMenu menu = (PlaceMenu) g_object_get_data (G_OBJECT (row),
                                                      "mc-place-menu");

      if (menu != NULL)
        menu (row, NULL, w);
      g_ptr_array_unref (rows);
      return TRUE;
    }
  /* These act on the file at the cursor of the panel: not from here, where
   * one is looking at something else. */
  if (is_command_key (event->keyval) && (mods & ~GDK_SHIFT_MASK) == 0)
    {
      g_ptr_array_unref (rows);
      return TRUE;
    }
  if ((mods & ~GDK_SHIFT_MASK) != 0)
    {
      g_ptr_array_unref (rows);
      return FALSE;
    }
  switch (event->keyval)
    {
    case GDK_KEY_Up: case GDK_KEY_KP_Up:
      next = MAX (at - 1, 0);
      break;
    case GDK_KEY_Down: case GDK_KEY_KP_Down:
      next = MIN (at + 1, (gint) rows->len - 1);
      break;
    case GDK_KEY_Home: case GDK_KEY_KP_Home:
      next = 0;
      break;
    case GDK_KEY_End: case GDK_KEY_KP_End:
      next = (gint) rows->len - 1;
      break;
    case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: case GDK_KEY_Escape:
      mc_panel_grab_focus (active_panel (w));
      break;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_space:
      {
        /* the name of a disk opens and closes it, and one stays there */
        gboolean stays = g_strcmp0 (gtk_widget_get_name (row),
                                    "disk-toggle") == 0;

        gtk_button_clicked (GTK_BUTTON (row));
        if (!stays && !is_asking (w))
          mc_panel_grab_focus (active_panel (w));
        break;
      }
    default:
      g_ptr_array_unref (rows);
      return FALSE;
    }
  if (next != at)
    gtk_widget_grab_focus (g_ptr_array_index (rows, next));
  g_ptr_array_unref (rows);
  return TRUE;
}

/* The column: the bookmarks and the wastebasket, then the disks, each
 * under its title. What View > Bookmarks Bar and Disks Bar hide is not
 * here either. */
static void
rebuild_places (McWindow *w)
{
  Settings *s = settings_get ();
  GList    *children, *l;
  GPtrArray *rows;
  gchar    *on = NULL;
  guint     i;
  gint      at;

  if (w->places_box == NULL)
    return;
  /* A disk plugged in meanwhile does not take the keyboard away. */
  rows = place_rows (w);
  at = focused_place (w, rows);
  if (at >= 0)
    on = g_strdup (g_object_get_data (
        G_OBJECT (g_ptr_array_index (rows, at)), "mc-place"));
  g_ptr_array_unref (rows);
  children = gtk_container_get_children (GTK_CONTAINER (w->places_box));
  for (l = children; l != NULL; l = l->next)
    gtk_widget_destroy (l->data);
  g_list_free (children);
  g_clear_pointer (&w->places_here, g_free);

  if (s->bookmark_bar && w->bookmarks != NULL)
    {
      add_places_title (w, _("Bookmarks"));
      for (i = 0; i < w->bookmarks->len; i++)
        {
          McBookmark *b = g_ptr_array_index (w->bookmarks, i);
          GtkWidget  *button;

          /* the wastebasket has its own row, under the others */
          if (b->uri != NULL && g_str_has_prefix (b->uri, "trash:") &&
              trash_is_a_place ())
            continue;
          button = place_row (b->name,
                              place_line (place_image (b->icon), b->name, NULL));
          gtk_widget_set_tooltip_text (button, b->uri);
          g_object_set_data (G_OBJECT (button), "mc-index", GUINT_TO_POINTER (i));
          g_object_set_data_full (G_OBJECT (button), "mc-place-uri",
                                  g_strdup (b->uri), g_free);
          g_signal_connect (button, "clicked",
                            G_CALLBACK (on_bookmark_clicked), w);
          set_place_menu (w, button, on_bookmark_button_press);
          gtk_box_pack_start (GTK_BOX (w->places_box), button, FALSE, FALSE, 0);
        }
      if (trash_is_a_place ())
        gtk_box_pack_start (GTK_BOX (w->places_box), trash_row (w), FALSE,
                            FALSE, 0);
    }
  if (s->drive_bar && w->drives != NULL && w->drives->len > 0)
    {
      if (s->bookmark_bar && w->bookmarks != NULL)
        gtk_box_pack_start (GTK_BOX (w->places_box),
                            gtk_separator_new (GTK_ORIENTATION_HORIZONTAL),
                            FALSE, FALSE, 0);
      add_places_title (w, _("Disks"));
      for (i = 0; i < w->drives->len; i++)
        {
          guint parts = mc_drives_on_same_disk (w->drives, i);

          if (parts > 1)
            {
              gtk_box_pack_start (GTK_BOX (w->places_box),
                                  disk_card (w, i, parts), FALSE, FALSE, 0);
              i += parts - 1;
            }
          else
            gtk_box_pack_start (
                GTK_BOX (w->places_box),
                drive_row (w, i, drive_image (g_ptr_array_index (w->drives, i)),
                           FALSE),
                FALSE, FALSE, 0);
        }
    }
  gtk_widget_show_all (w->places_box);
  update_place_here (w);
  if (at >= 0)
    {
      /* the same name, or else what took its place */
      rows = place_rows (w);
      if (rows->len == 0)
        mc_panel_grab_focus (active_panel (w));
      else
        {
          guint to = MIN ((guint) at, rows->len - 1);

          for (i = 0; i < rows->len; i++)
            if (g_strcmp0 (g_object_get_data (
                               G_OBJECT (g_ptr_array_index (rows, i)),
                               "mc-place"), on) == 0)
              {
                to = i;
                break;
              }
          gtk_widget_grab_focus (g_ptr_array_index (rows, to));
        }
      g_ptr_array_unref (rows);
      g_free (on);
    }
}

static GtkWidget *
build_places (McWindow *w)
{
  w->places = gtk_scrolled_window_new (NULL, NULL);
  gtk_widget_set_name (w->places, "places");
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (w->places),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request (w->places, 80, -1);
  w->places_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_name (w->places_box, "places-box");
  gtk_style_context_add_class (gtk_widget_get_style_context (w->places_box),
                               "mc-places");
  gtk_container_add (GTK_CONTAINER (w->places), w->places_box);
  /* the row the keyboard goes to comes in sight */
  gtk_container_set_focus_vadjustment (
      GTK_CONTAINER (w->places_box),
      gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (w->places)));
  gtk_widget_set_no_show_all (w->places, TRUE);
  return w->places;
}

/* What a key needs to have its name beside it, whichever way it is now. */
static gint
key_width (GtkWidget *button)
{
  GtkWidget *row = gtk_bin_get_child (GTK_BIN (button));
  GList     *parts = gtk_container_get_children (GTK_CONTAINER (row));
  GList     *l;
  gint       around, inside, wide = gtk_box_get_spacing (GTK_BOX (row));

  gtk_widget_get_preferred_width (button, NULL, &around);
  gtk_widget_get_preferred_width (row, NULL, &inside);
  for (l = parts; l != NULL; l = l->next)
    {
      gint natural;

      gtk_widget_get_preferred_width (l->data, NULL, &natural);
      wide += natural;
    }
  g_list_free (parts);
  return wide + around - inside;
}

/* Where the names do not fit beside their keys they go under them: cut, they
 * would say nothing. */
static gboolean
fit_key_bar (gpointer box)
{
  GList         *buttons = gtk_container_get_children (GTK_CONTAINER (box));
  GList         *l;
  GtkOrientation way;
  gint           needed = 0;

  g_object_set_data (box, "mc-fit", NULL);
  for (l = buttons; l != NULL; l = l->next)
    needed += key_width (l->data);
  way = needed > gtk_widget_get_allocated_width (box)
            ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL;
  for (l = buttons; l != NULL; l = l->next)
    gtk_orientable_set_orientation (
        GTK_ORIENTABLE (gtk_bin_get_child (GTK_BIN (l->data))), way);
  if (way == GTK_ORIENTATION_VERTICAL)
    gtk_style_context_add_class (gtk_widget_get_style_context (box),
                                 "mc-stacked");
  else
    gtk_style_context_remove_class (gtk_widget_get_style_context (box),
                                    "mc-stacked");
  g_list_free (buttons);
  return G_SOURCE_REMOVE;
}

static void
on_key_bar_allocated (GtkWidget *box, GdkRectangle *place, gpointer user_data)
{
  /* Not from here: what changes its size while sizes are given out is not
   * heard. */
  if (g_object_get_data (G_OBJECT (box), "mc-fit") != NULL)
    return;
  g_object_set_data (G_OBJECT (box), "mc-fit", GINT_TO_POINTER (1));
  g_idle_add_full (GDK_PRIORITY_REDRAW - 1, fit_key_bar, g_object_ref (box),
                   g_object_unref);
}

/* The name of a key and, in its tooltip, the whole of it. */
static void
set_key_words (McWindow *w, const gchar *action, const gchar *label,
               const gchar *tip)
{
  GList *buttons = gtk_container_get_children (GTK_CONTAINER (w->key_bar));
  GList *l;

  for (l = buttons; l != NULL; l = l->next)
    if (g_strcmp0 (gtk_actionable_get_action_name (l->data), action) == 0)
      {
        gtk_label_set_text (g_object_get_data (l->data, "mc-word"),
                            strchr (label, ' ') + 1);
        gtk_widget_set_tooltip_text (l->data, tip);
      }
  g_list_free (buttons);
}

/* The row of function keys at the bottom, as in Midnight Commander. */
static GtkWidget *
build_key_bar (void)
{
  static const struct {
    const gchar *label;         /* short, to be read whole */
    const gchar *action;
    const gchar *tip;           /* NULL: the label says it all */
  } keys[] = {
    { N_ ("F2 Rename"), "win.rename" },
    { N_ ("F3 Open"), "win.view" },
    { N_ ("F4 Edit"), "win.edit" },
    { N_ ("F5 Copy"), "win.copy" },
    { N_ ("F6 Move"), "win.move" },
    { N_ ("F7 Folder"), "win.make-directory", N_ ("F7 New Folder") },
    { N_ ("F8 Trash"), "win.delete", N_ ("F8 Move to Wastebasket") },
    { N_ ("F10 Quit"), "app.quit" },
    { N_ ("F12 Terminal"), "win.shell" },
  };
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gsize      i;

  gtk_style_context_add_class (gtk_widget_get_style_context (box),
                               "mc-keybar");
  g_signal_connect (box, "size-allocate", G_CALLBACK (on_key_bar_allocated),
                    NULL);
  for (i = 0; i < G_N_ELEMENTS (keys); i++)
    {
      GtkWidget   *button = gtk_button_new ();
      GtkWidget   *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 5);
      const gchar *text = _(keys[i].label);
      const gchar *space = strchr (text, ' ');
      gchar       *key = g_strndup (text, space - text);
      GtkWidget   *cap = gtk_label_new (key);
      GtkWidget   *word = gtk_label_new (space + 1);

      /* "F5" on a key cap, "Copy" beside it: the key is what the eye
       * looks for. */
      gtk_style_context_add_class (gtk_widget_get_style_context (cap), "mc-key");
      gtk_label_set_ellipsize (GTK_LABEL (word), PANGO_ELLIPSIZE_END);
      gtk_box_pack_start (GTK_BOX (row), cap, FALSE, FALSE, 0);
      gtk_box_pack_start (GTK_BOX (row), word, FALSE, FALSE, 0);
      /* Each pair in the middle of its cell, as on Total Commander's
       * button bar; a longer name has a wider cell. */
      gtk_widget_set_halign (row, GTK_ALIGN_CENTER);
      gtk_container_add (GTK_CONTAINER (button), row);
      gtk_widget_set_tooltip_text (button, keys[i].tip != NULL
                                               ? _(keys[i].tip) : text);
      g_object_set_data (G_OBJECT (button), "mc-word", word);
      g_free (key);

      gtk_actionable_set_action_name (GTK_ACTIONABLE (button), keys[i].action);
      gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
      /* The keyboard focus stays in the panels. */
      gtk_widget_set_can_focus (button, FALSE);
      gtk_box_pack_start (GTK_BOX (box), button, TRUE, TRUE, 0);
    }
  return box;
}

/* F5 and F6 by their names: with two panels they send to the other one,
 * with one they ask where to. The keys at the bottom and the tooltips of
 * the toolbar say which. */
static void
apply_transfer_wording (McWindow *w)
{
  gboolean alone = one_panel ();
  const struct {
    const gchar *action, *key, *tip;
  } names[] = {
    { "win.copy", alone ? _("F5 Copy to…") : _("F5 Copy"),
      alone ? _("Copy to another folder (F5)")
            : _("Copy to the other panel (F5)") },
    { "win.move", alone ? _("F6 Move to…") : _("F6 Move"),
      alone ? _("Move to another folder (F6)")
            : _("Move to the other panel (F6)") },
  };
  GList *bars[2], *l;
  gsize  i, b;

  if (w->key_bar == NULL || w->toolbar == NULL)
    return;
  bars[0] = gtk_container_get_children (GTK_CONTAINER (w->key_bar));
  bars[1] = gtk_container_get_children (GTK_CONTAINER (w->toolbar));
  for (b = 0; b < 2; b++)
    for (l = bars[b]; l != NULL; l = l->next)
      for (i = 0; i < G_N_ELEMENTS (names); i++)
        {
          GtkWidget *word = g_object_get_data (l->data, "mc-word");

          if (!GTK_IS_ACTIONABLE (l->data) ||
              g_strcmp0 (gtk_actionable_get_action_name (l->data),
                         names[i].action) != 0)
            continue;
          if (word != NULL)
            {
              gtk_label_set_text (GTK_LABEL (word),
                                  strchr (names[i].key, ' ') + 1);
              gtk_widget_set_tooltip_text (l->data, names[i].key);
            }
          else
            /* update_commands() puts it in the tooltip, with why not. */
            g_object_set_data (l->data, "mc-label", (gpointer) names[i].tip);
        }
  g_list_free (bars[0]);
  g_list_free (bars[1]);
  /* While the window is being built its end does it. */
  if (gtk_widget_get_realized (w->window))
    update_commands (w);
}

static void
on_panel_note (McPanel *panel, const gchar *message, gpointer user_data)
{
  McWindow *w = user_data;

  mc_window_log_activity (w->window, message);
}

static void
open_initial (McWindow *w, McPanel *panel, const gchar *uri)
{
  /* A folder of last time that may not answer (a server that is off, a
   * network that is not there) must not keep the window from opening:
   * the panel starts at home and goes there when the answer comes. */
  if (uri != NULL && mc_panel_location_may_wait (uri))
    {
      gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);

      mc_panel_set_location (panel, home);
      g_free (home);
      mc_panel_open_in_background (panel, uri);
      return;
    }
  if (uri != NULL)
    mc_panel_set_location (panel, uri);

  /* The folder of last time may be gone: home, and a word in the log. */
  if (mc_panel_get_location (panel) == NULL)
    {
      gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);

      mc_panel_set_location (panel, home);
      if (uri != NULL)
        log_activity (w, _("Could not open %s: the panel shows %s instead"),
                      uri, home);
      g_free (home);
    }
}

static const GPtrArray *
on_panel_bookmarks (McPanel *panel, gpointer user_data)
{
  McWindow *w = user_data;

  return w->bookmarks;
}

static gboolean
on_panel_locked (McPanel *panel, const gchar *uri, gpointer user_data)
{
  return mc_window_unlock (((McWindow *) user_data)->window, uri, FALSE);
}

GtkWidget *
mc_window_new (GtkApplication *app)
{
  static const McPanelCallbacks callbacks_template = {
    on_file_activated, on_panel_focused, on_context_menu, on_panel_key,
    on_cursor_moved, on_marks_changed, on_dropped, on_panel_note,
    on_panel_bookmarks, on_panel_locked, on_panel_disconnect, NULL
  };
  McWindow        *w = g_new0 (McWindow, 1);
  Settings        *settings = settings_get ();
  McPanelCallbacks callbacks = callbacks_template;
  GtkWidget       *box, *under, *paned, *scroller;
  gchar           *path;
  gint             i;

  w->copies = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_local_copy_drop);
  w->requests = g_ptr_array_new ();
  w->window = gtk_application_window_new (app);
  g_object_set_data_full (G_OBJECT (w->window), WINDOW_DATA_KEY, w,
                          mc_window_free);
  gtk_window_set_title (GTK_WINDOW (w->window), "Manzolo Commander");
  gtk_window_set_default_size (GTK_WINDOW (w->window), settings->width,
                               settings->height);

  callbacks.user_data = w;
  w->panels[0] = mc_panel_new (&callbacks);
  w->panels[1] = mc_panel_new (&callbacks);
  for (i = 0; i < 2; i++)
    {
      w->previews[i] = mc_preview_new ();
      w->sides[i] = gtk_stack_new ();
      gtk_stack_add_named (GTK_STACK (w->sides[i]),
                           mc_panel_get_widget (w->panels[i]), "panel");
      gtk_stack_add_named (GTK_STACK (w->sides[i]),
                           build_side_preview (w, i), "preview");
    }

  paned = gtk_paned_new (GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_name (paned, "panels");
  w->panels_paned = paned;
  gtk_paned_pack1 (GTK_PANED (paned), w->sides[0], TRUE, FALSE);
  gtk_paned_pack2 (GTK_PANED (paned), w->sides[1], TRUE, FALSE);

  path = mc_bookmarks_default_path ();
  w->bookmarks = mc_bookmarks_load (path);
  if (w->bookmarks == NULL)
    w->bookmarks = mc_bookmarks_defaults ();
  g_free (path);
  w->bookmark_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (w->bookmark_bar),
                               "mc-bookmarks");
  /* Two bars on one row, each scrolling by itself (the wheel, or the
   * keyboard, or the arrows at its sides): the disks right after the bookmarks, or at
   * the left when the bookmarks are hidden; no gap between them. */
  w->drive_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (w->drive_bar),
                               "mc-bookmarks");
  gtk_widget_set_name (w->drive_bar, "drive-bar");
  w->bookmark_scroller = bar_scroller (w->bookmark_bar);
  w->drive_scroller = bar_scroller (w->drive_bar);
  gtk_scrolled_window_set_propagate_natural_width (
      GTK_SCROLLED_WINDOW (w->drive_scroller), TRUE);
  gtk_scrolled_window_set_propagate_natural_width (
      GTK_SCROLLED_WINDOW (w->bookmark_scroller), TRUE);
  gtk_widget_set_name (w->bookmark_scroller, "bookmark-scroller");
  gtk_widget_set_name (w->drive_scroller, "drive-scroller");
  /* The bookmarks over the left panel, the disks over the right one, split
   * where the panels are: the row is a divider of its own that follows
   * theirs (and moves it, if dragged). The one left alone takes all. */
  w->bars = gtk_paned_new (GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_name (w->bars, "bars");
  w->bookmark_strip = bar_strip (w->bookmark_scroller, "bookmark");
  w->drive_strip = bar_strip (w->drive_scroller, "drive");
  gtk_paned_pack1 (GTK_PANED (w->bars), w->bookmark_strip, TRUE, TRUE);
  gtk_paned_pack2 (GTK_PANED (w->bars), w->drive_strip, TRUE, TRUE);
  g_signal_connect (paned, "notify::position",
                    G_CALLBACK (on_divider_moved), w->bars);
  g_signal_connect (w->bars, "notify::position",
                    G_CALLBACK (on_divider_moved), paned);
  scroller = w->bars;
  rebuild_bookmark_bar (w);
  w->monitor = g_volume_monitor_get ();
  g_signal_connect_swapped (w->monitor, "volume-added",
                            G_CALLBACK (rebuild_drive_bar), w);
  g_signal_connect_swapped (w->monitor, "volume-removed",
                            G_CALLBACK (rebuild_drive_bar), w);
  g_signal_connect_swapped (w->monitor, "volume-changed",
                            G_CALLBACK (rebuild_drive_bar), w);
  g_signal_connect_swapped (w->monitor, "mount-added",
                            G_CALLBACK (rebuild_drive_bar), w);
  g_signal_connect_swapped (w->monitor, "mount-changed",
                            G_CALLBACK (rebuild_drive_bar), w);
  g_signal_connect (w->monitor, "mount-removed",
                    G_CALLBACK (on_mount_removed), w);
  rebuild_drive_bar (w);
  gtk_paned_set_position (GTK_PANED (paned), settings->width / 2);

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  w->why_not = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, g_free);
  w->toolbar = build_toolbar (w);
  gtk_box_pack_start (GTK_BOX (box), w->toolbar, FALSE, FALSE, 0);
  /* Under the toolbar, where the questions come down: see sheet.h. */
  under = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_pack_start (GTK_BOX (under), scroller, FALSE, FALSE, 0);
  /* The column of the places, for one panel only, at the left of all. */
  w->places_split = gtk_paned_new (GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_name (w->places_split, "places-split");
  gtk_paned_pack1 (GTK_PANED (w->places_split), build_places (w), FALSE, FALSE);
  gtk_paned_pack2 (GTK_PANED (w->places_split), build_preview_split (w, paned),
                   TRUE, FALSE);
  gtk_paned_set_position (GTK_PANED (w->places_split), settings->places_width);
  rebuild_places (w);
  /* ...and under all of it the terminal, when asked for (F12). */
  w->shell_split = gtk_paned_new (GTK_ORIENTATION_VERTICAL);
  gtk_widget_set_name (w->shell_split, "shell-split");
  gtk_widget_set_can_focus (w->shell_split, FALSE);
  gtk_paned_pack1 (GTK_PANED (w->shell_split), w->places_split, TRUE, FALSE);
  gtk_box_pack_start (GTK_BOX (under), w->shell_split, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (under), build_activity (w), FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (under), build_notice (w), FALSE, FALSE, 0);
  w->stage = gtk_overlay_new ();
  gtk_widget_set_name (w->stage, "stage");
  gtk_container_add (GTK_CONTAINER (w->stage), under);
  gtk_box_pack_start (GTK_BOX (box), w->stage, TRUE, TRUE, 0);
  w->key_bar = build_key_bar ();
  gtk_widget_set_name (w->key_bar, "key-bar");
  gtk_box_pack_start (GTK_BOX (box), w->key_bar, FALSE, FALSE, 0);
  gtk_container_add (GTK_CONTAINER (w->window), box);

  g_action_map_add_action_entries (G_ACTION_MAP (w->window), window_actions,
                                   G_N_ELEMENTS (window_actions), w);
  g_signal_connect (w->window, "window-state-event",
                    G_CALLBACK (on_window_state), NULL);
  mc_alt_menu_attach (w->window, may_open_menus, w);
  g_signal_connect (w->window, "key-press-event",
                    G_CALLBACK (on_window_key), w);
  g_signal_connect (w->window, "delete-event", G_CALLBACK (on_delete_event),
                    w);
  g_signal_connect_after (w->window, "set-focus",
                          G_CALLBACK (on_focus_moved), w);
  g_signal_connect (w->window, "notify::is-active",
                    G_CALLBACK (on_active_changed), w);

  mc_window_apply_settings (w->window);
  if (settings->left_tabs != NULL)
    mc_panel_set_tabs (w->panels[0], (const gchar *const *) settings->left_tabs,
                       settings->left_tab);
  if (settings->right_tabs != NULL)
    mc_panel_set_tabs (w->panels[1],
                       (const gchar *const *) settings->right_tabs,
                       settings->right_tab);
  open_initial (w, w->panels[0], settings->left);
  open_initial (w, w->panels[1], settings->right);

  gtk_widget_show_all (box);
  apply_bars_setting (w);       /* show_all has shown them all */
  mc_panel_grab_focus (w->panels[0]);
  on_panel_focused (w->panels[0], w);
  update_commands (w);
  count_trash (w);
  return w->window;
}

void
mc_window_apply_settings (GtkWidget *window)
{
  McWindow *w = get_data (window);

  if (w == NULL)
    return;
  apply_activity_setting (w);
  rebuild_places (w);
  apply_bars_setting (w);
  apply_transfer_wording (w);
  /* The panel that stays must be the one with the keyboard. */
  if (settings_get ()->single_panel && !w->full &&
      gtk_widget_get_realized (w->window))
    mc_panel_grab_focus (active_panel (w));
  mc_panel_set_show_hidden (w->panels[0], settings_get ()->show_hidden);
  mc_panel_set_show_hidden (w->panels[1], settings_get ()->show_hidden);
  mc_panel_set_dates (w->panels[0], settings_get ()->dates);
  mc_panel_set_dates (w->panels[1], settings_get ()->dates);
  for (gint i = 0; i < 2; i++)
    mc_panel_set_columns (w->panels[i], settings_get ()->column_ext,
                          settings_get ()->column_size,
                          settings_get ()->column_date,
                          settings_get ()->column_mode);
  if (w->sides[0] != NULL)
    update_preview (w);
  if (w->full && !settings_get ()->preview && !settings_get ()->preview_box)
    set_full_preview (w, FALSE);
  else if (w->full)
    show_around_preview (w);
}

guint
mc_window_get_n_bookmarks (GtkWidget *window)
{
  McWindow *w = get_data (window);

  return w != NULL ? w->bookmarks->len : 0;
}

gpointer
mc_window_get_preview (GtkWidget *window, gint side)
{
  McWindow *w = get_data (window);

  return w != NULL && (side == 0 || side == 1) ? w->previews[side] : NULL;
}

gpointer
mc_window_get_shell (GtkWidget *window)
{
#ifdef G_OS_UNIX
  McWindow *w = get_data (window);

  return w != NULL ? w->shell : NULL;
#else
  return NULL;
#endif
}

gpointer
mc_window_get_preview_box (GtkWidget *window)
{
  McWindow *w = get_data (window);

  return w != NULL ? w->preview_box : NULL;
}

void
mc_window_refresh (GtkWidget *window)
{
  McWindow *w = get_data (window);

  if (w != NULL)
    reload_both (w);
}

void
mc_window_show_location (GtkWidget *window, gint side, const gchar *uri,
                         gboolean item, gboolean properties)
{
  McWindow *w = get_data (window);
  McPanel  *panel;

  if (w == NULL || uri == NULL)
    return;
  panel = side < 0 ? active_panel (w) : w->panels[side == 1 ? 1 : 0];
  if (item)
    {
      GFile *file = g_file_new_for_uri (uri);
      GFile *parent = g_file_get_parent (file);

      if (parent != NULL)
        {
          gchar *dir = g_file_get_uri (parent);
          gchar *name = g_file_get_basename (file);

          mc_panel_set_location (panel, dir);
          mc_panel_select_name (panel, name);
          g_free (name);
          g_free (dir);
          g_object_unref (parent);
        }
      else
        mc_panel_set_location (panel, uri);
      g_object_unref (file);
    }
  else
    mc_panel_set_location (panel, uri);
  mc_panel_grab_focus (panel);
  if (item && properties)
    g_action_group_activate_action (G_ACTION_GROUP (w->window), "properties",
                                    NULL);
}

gpointer
mc_window_get_panel (GtkWidget *window, gint side)
{
  McWindow *w = get_data (window);

  return w != NULL ? w->panels[side == 1 ? 1 : 0] : NULL;
}

const gchar *
mc_window_get_notice (GtkWidget *window)
{
  McWindow *w = get_data (window);

  if (w == NULL || !gtk_revealer_get_reveal_child (GTK_REVEALER (w->notice)))
    return NULL;
  return gtk_label_get_text (GTK_LABEL (w->notice_label));
}

gboolean
mc_window_can_replace (GtkWidget *window)
{
  McWindow *w = get_data (window);

  if (!w->busy && !is_asking (w) &&
      g_object_get_data (G_OBJECT (window), MC_WINDOW_JOBS_KEY) == NULL)
    return TRUE;
  notify (w, GTK_MESSAGE_INFO, "%s",
          _("Wait for the operation in progress to end"));
  return FALSE;
}

GtkWidget *
mc_window_replace (GtkWidget *old)
{
  McWindow  *before = get_data (old), *w;
  GtkWidget *window;
  gint       active = before->active;
  gboolean   maximized = gtk_window_is_maximized (GTK_WINDOW (old));

  remember_state (before);
  window = mc_window_new (gtk_window_get_application (GTK_WINDOW (old)));
  w = get_data (window);
  /* What Ctrl+Z can still take back. */
  {
    GQueue none = w->undos;

    w->undos = before->undos;
    before->undos = none;
    update_commands (w);
  }
  /* What came out of an archive and is open in some program, or on its way
   * there; and the drives that are still going. */
  {
    GPtrArray *none = w->copies;

    w->copies = before->copies;
    before->copies = none;
  }
  drive_requests_pass (before, w);
  /* The files on the clipboard, if they are this window's: the new one
   * answers for them from now on. */
  {
    ClipFiles *files = g_object_steal_data (G_OBJECT (old), CLIP_KEY);

    if (files != NULL)
      clip_own (w, files);
  }
  if (maximized)
    gtk_window_maximize (GTK_WINDOW (window));
  mc_panel_grab_focus (w->panels[active]);
  on_panel_focused (w->panels[active], w);
  gtk_window_present (GTK_WINDOW (window));
  gtk_widget_destroy (old);
  return window;
}

gboolean
mc_window_is_busy (GtkWidget *window)
{
  McWindow *w = get_data (window);

  return w != NULL && w->busy;
}

/* Is `uri` the folder `root`, or in it? GIO cannot tell of the places of the
 * plugins. */
static gboolean
is_in_location (const gchar *uri, const gchar *root)
{
  GFile   *file, *top;
  gboolean in;
  gsize    n = strlen (root);

  if (mc_vfs_for_uri (uri) != mc_vfs_gio ())
    {
      while (n > 0 && root[n - 1] == '/')
        n--;
      return strncmp (uri, root, n) == 0 &&
             (uri[n] == '\0' || uri[n] == '/');
    }
  file = g_file_new_for_uri (uri);
  top = g_file_new_for_uri (root);
  in = g_file_equal (file, top) || g_file_has_prefix (file, top);
  g_object_unref (top);
  g_object_unref (file);
  return in;
}

/* Plugins unmount only after panels have left the location. */
gboolean
mc_window_leave_location (GtkWidget *window, const gchar *uri)
{
  McWindow *w = get_data (window);
  guint     i;

  if (w == NULL || w->busy || uri == NULL)
    return FALSE;
  for (i = 0; i < 2; i++)
    if (is_in_location (mc_panel_get_location (w->panels[i]), uri))
      {
        gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);

        mc_panel_set_location (w->panels[i], home);
        g_free (home);
        if (is_in_location (mc_panel_get_location (w->panels[i]), uri))
          return FALSE;
      }
  return TRUE;
}
