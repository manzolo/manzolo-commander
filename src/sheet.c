/* sheet.c - a question asked inside the window. See sheet.h. */
#include "sheet.h"
#include "i18n.h"

#include <string.h>

#define SHEET_DATA_KEY "mc-sheet"

struct _McSheet {
  GtkOverlay *host;
  GtkWidget  *veil;             /* over everything: it takes the clicks */
  GtkWidget  *revealer;
  GtkWidget  *paper;
  GtkWidget  *detail;
  GtkWidget  *body;
  GtkWidget  *note;
  GtkWidget  *answers;
  GtkWidget  *by_default;
  GMainLoop  *loop;             /* while it runs */
  gboolean    answered;         /* about to close */
  gboolean    checking;         /* what was given, not answered yet */
  McSheetCheck check;
  gpointer    check_data;
  McSheetStop stop;             /* the check, if it can be */
  gpointer    stop_data;
  gboolean    given_up;         /* Cancel, while it was checking */
  gint        response;
};

static GtkWidget *
styled (GtkWidget *widget, const gchar *style_class)
{
  gtk_style_context_add_class (gtk_widget_get_style_context (widget),
                               style_class);
  return widget;
}

static GtkWidget *
line (const gchar *text, const gchar *style_class)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  return styled (label, style_class);
}

McSheet *
mc_sheet_new (GtkOverlay *host, GtkWidget *icon, const gchar *title,
              const gchar *detail)
{
  McSheet   *s = g_new0 (McSheet, 1);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *words = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *foot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *shown = line (title, "mc-sheet-title");

  s->host = g_object_ref (host);
  s->veil = styled (gtk_event_box_new (), "mc-veil");
  g_object_ref_sink (s->veil);
  s->paper = styled (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), "mc-sheet");
  s->revealer = gtk_revealer_new ();
  gtk_revealer_set_transition_duration (GTK_REVEALER (s->revealer), 140);
  gtk_widget_set_halign (s->revealer, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (s->revealer, GTK_ALIGN_START);
  gtk_container_add (GTK_CONTAINER (s->revealer), s->paper);
  gtk_container_add (GTK_CONTAINER (s->veil), s->revealer);

  /* A long name wraps, and never makes it wider than the window. */
  gtk_widget_set_name (shown, "sheet-title");
  gtk_label_set_line_wrap (GTK_LABEL (shown), TRUE);
  gtk_label_set_line_wrap_mode (GTK_LABEL (shown), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars (GTK_LABEL (shown), 52);
  s->detail = line (detail, "mc-sheet-detail");
  gtk_widget_set_name (s->detail, "sheet-detail");
  gtk_label_set_ellipsize (GTK_LABEL (s->detail), PANGO_ELLIPSIZE_MIDDLE);
  gtk_box_pack_start (GTK_BOX (words), shown, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (words), s->detail, FALSE, FALSE, 0);
  gtk_widget_set_valign (words, GTK_ALIGN_CENTER);
  if (icon != NULL)
    gtk_box_pack_start (GTK_BOX (head), icon, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (head), words, TRUE, TRUE, 0);
  styled (head, "mc-sheet-head");

  s->body = styled (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0),
                    "mc-sheet-body");
  s->note = line (NULL, "mc-sheet-detail");
  gtk_label_set_line_wrap (GTK_LABEL (s->note), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (s->note), 34);
  s->answers = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_valign (s->answers, GTK_ALIGN_CENTER);
  gtk_box_pack_start (GTK_BOX (foot), s->note, TRUE, TRUE, 0);
  gtk_box_pack_end (GTK_BOX (foot), s->answers, FALSE, FALSE, 0);
  styled (foot, "mc-sheet-foot");

  gtk_box_pack_start (GTK_BOX (s->paper), head, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (s->paper), s->body, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (s->paper), foot, FALSE, FALSE, 0);
  gtk_widget_set_size_request (s->paper, 670, -1);
  return s;
}

void
mc_sheet_free (McSheet *s)
{
  gtk_widget_destroy (s->veil);
  g_object_unref (s->veil);
  g_object_unref (s->host);
  g_free (s);
}

GtkWidget *
mc_sheet_get_body (McSheet *s)
{
  return s->body;
}

GtkWidget *
mc_sheet_get_widget (McSheet *s)
{
  return s->paper;
}

void
mc_sheet_set_detail (McSheet *s, const gchar *detail)
{
  gtk_label_set_text (GTK_LABEL (s->detail), detail);
}

void
mc_sheet_add_field (McSheet *s, const gchar *label, GtkWidget *field)
{
  gtk_box_pack_start (GTK_BOX (s->body), line (label, "mc-sheet-label"),
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (s->body), field, FALSE, FALSE, 0);
}

GtkWidget *
mc_sheet_add_entry (McSheet *s, const gchar *label, const gchar *text)
{
  GtkWidget *entry = gtk_entry_new ();

  gtk_entry_set_text (GTK_ENTRY (entry), text != NULL ? text : "");
  g_signal_connect_swapped (entry, "activate", G_CALLBACK (mc_sheet_accept), s);
  mc_sheet_add_field (s, label, entry);
  return entry;
}

GtkWidget *
mc_sheet_password_new (McSheet *s, GtkWidget **box)
{
  GtkWidget *entry = gtk_entry_new ();
  GtkWidget *reveal;

  gtk_entry_set_visibility (GTK_ENTRY (entry), FALSE);
  gtk_entry_set_input_purpose (GTK_ENTRY (entry), GTK_INPUT_PURPOSE_PASSWORD);
  gtk_entry_set_width_chars (GTK_ENTRY (entry), 10);
  g_signal_connect_swapped (entry, "activate", G_CALLBACK (mc_sheet_accept), s);
  if (box == NULL)
    {
      styled (entry, "mc-field");
      return entry;
    }
  *box = styled (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), "mc-field");
  reveal = styled (gtk_toggle_button_new_with_label (_("Show")), "mc-reveal");
  gtk_button_set_relief (GTK_BUTTON (reveal), GTK_RELIEF_NONE);
  gtk_widget_set_valign (reveal, GTK_ALIGN_CENTER);
  g_object_bind_property (reveal, "active", entry, "visibility",
                          G_BINDING_DEFAULT);
  gtk_box_pack_start (GTK_BOX (*box), entry, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (*box), reveal, FALSE, FALSE, 0);
  return entry;
}

void
mc_sheet_set_note (McSheet *s, const gchar *text, gboolean problem)
{
  GtkStyleContext *style = gtk_widget_get_style_context (s->note);

  gtk_label_set_text (GTK_LABEL (s->note), text != NULL ? text : "");
  if (problem)
    gtk_style_context_add_class (style, "mc-error");
  else
    gtk_style_context_remove_class (style, "mc-error");
}

const gchar *
mc_sheet_get_note (McSheet *s)
{
  return gtk_label_get_text (GTK_LABEL (s->note));
}

const gchar *
mc_sheet_get_problem (McSheet *s)
{
  return gtk_style_context_has_class (gtk_widget_get_style_context (s->note),
                                      "mc-error")
             ? mc_sheet_get_note (s) : NULL;
}

/* ---- the answers ----------------------------------------------------------- */

static void
on_answer_clicked (GtkButton *button, gpointer user_data)
{
  mc_sheet_respond (user_data, GPOINTER_TO_INT (
      g_object_get_data (G_OBJECT (button), "response")));
}

/* The look of an answer: red if it destroys something, the accent colour if
 * it is the default. */
static void
style_answer (GtkWidget *button, gboolean is_default)
{
  static const gchar *const destructive[] = {
    N_ ("Delete"), N_ ("Overwrite"), N_ ("Empty"), NULL
  };
  GtkStyleContext *style = gtk_widget_get_style_context (button);
  const gchar     *text = g_object_get_data (G_OBJECT (button), "text");
  guint            i;

  gtk_style_context_remove_class (style, GTK_STYLE_CLASS_SUGGESTED_ACTION);
  for (i = 0; destructive[i] != NULL; i++)
    if (g_str_has_prefix (text, _(destructive[i])))
      {
        gtk_style_context_add_class (style, GTK_STYLE_CLASS_DESTRUCTIVE_ACTION);
        return;
      }
  if (is_default && !g_str_equal (text, _("Cancel")))
    gtk_style_context_add_class (style, GTK_STYLE_CLASS_SUGGESTED_ACTION);
}

/* The key that gives it, written on the button. */
static void
show_key (GtkWidget *button, const gchar *key)
{
  GtkWidget *label = g_object_get_data (G_OBJECT (button), "key");

  gtk_label_set_text (GTK_LABEL (label), key);
  gtk_widget_set_visible (label, *key != '\0');
}

void
mc_sheet_add_answer (McSheet *s, const gchar *text, gint response)
{
  GtkWidget *button = gtk_button_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 7);
  GtkWidget *key = styled (gtk_label_new (""), "mc-sheet-key");

  gtk_box_pack_start (GTK_BOX (box), gtk_label_new (text), TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), key, FALSE, FALSE, 0);
  gtk_container_add (GTK_CONTAINER (button), box);
  gtk_widget_set_no_show_all (key, TRUE);
  g_object_set_data_full (G_OBJECT (button), "text", g_strdup (text), g_free);
  g_object_set_data (G_OBJECT (button), "response",
                     GINT_TO_POINTER (response));
  g_object_set_data (G_OBJECT (button), "key", key);
  g_signal_connect (button, "clicked", G_CALLBACK (on_answer_clicked), s);
  if (s->by_default != NULL)
    {
      style_answer (s->by_default, FALSE);
      show_key (s->by_default,
                mc_sheet_get_answer (s, GTK_RESPONSE_CANCEL) == s->by_default
                    ? _("Esc") : "");
    }
  s->by_default = button;
  style_answer (button, TRUE);
  show_key (button, _("Enter"));
  gtk_box_pack_start (GTK_BOX (s->answers), button, FALSE, FALSE, 0);
}

GtkWidget *
mc_sheet_get_answer (McSheet *s, gint response)
{
  GList     *all = gtk_container_get_children (GTK_CONTAINER (s->answers));
  GList     *l;
  GtkWidget *found = NULL;

  for (l = all; l != NULL && found == NULL; l = l->next)
    if (GPOINTER_TO_INT (g_object_get_data (l->data, "response")) == response)
      found = l->data;
  g_list_free (all);
  return found;
}

void
mc_sheet_allow (McSheet *s, gboolean allow)
{
  gtk_widget_set_sensitive (s->by_default, allow);
}

void
mc_sheet_set_check (McSheet *s, McSheetCheck check, gpointer user_data)
{
  s->check = check;
  s->check_data = user_data;
}

void
mc_sheet_set_stop (McSheet *s, McSheetStop stop, gpointer user_data)
{
  s->stop = stop;
  s->stop_data = user_data;
}

void
mc_sheet_respond (McSheet *s, gint response)
{
  gboolean good;

  /* The check may take its time with the window alive (an archive written
   * again): what is pressed meanwhile was not for it. */
  if (s->loop != NULL && s->checking && s->stop != NULL &&
      response == GTK_RESPONSE_CANCEL && !s->given_up)
    {
      s->given_up = TRUE;
      s->stop (s->stop_data);
    }
  if (s->loop == NULL || s->checking)
    return;
  if (response != GTK_RESPONSE_CANCEL && s->check != NULL)
    {
      s->checking = TRUE;
      s->given_up = FALSE;
      s->response = response;
      good = s->check (s, s->check_data);
      s->checking = FALSE;
      if (s->answered || (!good && !s->given_up))
        return;
      if (!good)
        response = GTK_RESPONSE_CANCEL;
    }
  s->response = response;
  s->answered = TRUE;
  g_main_loop_quit (s->loop);
}

gint
mc_sheet_get_given (McSheet *s)
{
  return s->response;
}

void
mc_sheet_accept (McSheet *s)
{
  if (gtk_widget_get_sensitive (s->by_default))
    on_answer_clicked (GTK_BUTTON (s->by_default), s);
}

/* ---- on show ------------------------------------------------------------------ */

McSheet *
mc_sheet_shown (GtkOverlay *host)
{
  McSheet *s = g_object_get_data (G_OBJECT (host), SHEET_DATA_KEY);

  return s != NULL && !s->answered ? s : NULL;
}

static void
on_veil_gone (GtkWidget *veil, gpointer user_data)
{
  McSheet *s = user_data;

  /* Not to be refused, not even during a check. */
  s->response = GTK_RESPONSE_CANCEL;
  s->answered = TRUE;
  g_main_loop_quit (s->loop);
}

gint
mc_sheet_run (McSheet *s, GtkWidget *focus)
{
  GtkWidget *window = gtk_widget_get_toplevel (GTK_WIDGET (s->host));
  GtkWidget *before = gtk_window_get_focus (GTK_WINDOW (window));

  /* one at a time */
  if (g_object_get_data (G_OBJECT (s->host), SHEET_DATA_KEY) != NULL)
    return GTK_RESPONSE_CANCEL;
  if (before != NULL)
    g_object_add_weak_pointer (G_OBJECT (before), (gpointer *) &before);
  s->response = GTK_RESPONSE_CANCEL;
  s->answered = FALSE;
  s->loop = g_main_loop_new (NULL, FALSE);
  g_object_set_data (G_OBJECT (s->host), SHEET_DATA_KEY, s);
  g_signal_connect (s->veil, "destroy", G_CALLBACK (on_veil_gone), s);
  gtk_overlay_add_overlay (s->host, s->veil);
  gtk_widget_show_all (s->veil);
  gtk_revealer_set_reveal_child (GTK_REVEALER (s->revealer), TRUE);
  gtk_grab_add (s->veil);
  if (focus == NULL)
    focus = s->by_default;
  /* Ready for the keys that come at once, before it is first drawn. */
  gtk_widget_realize (focus);
  if (GTK_IS_ENTRY (focus))     /* what is selected in it stays as it is */
    gtk_entry_grab_focus_without_selecting (GTK_ENTRY (focus));
  else
    gtk_widget_grab_focus (focus);

  g_main_loop_run (s->loop);

  g_signal_handlers_disconnect_by_data (s->veil, s);
  gtk_grab_remove (s->veil);
  g_object_set_data (G_OBJECT (s->host), SHEET_DATA_KEY, NULL);
  g_clear_pointer (&s->loop, g_main_loop_unref);
  gtk_widget_hide (s->veil);
  if (before != NULL)
    {
      g_object_remove_weak_pointer (G_OBJECT (before), (gpointer *) &before);
      if (GTK_IS_ENTRY (before))
        gtk_entry_grab_focus_without_selecting (GTK_ENTRY (before));
      else
        gtk_widget_grab_focus (before);
    }
  return s->response;
}

/* Round and round, never out of the sheet. */
static void
move_focus (McSheet *s, GtkDirectionType way)
{
  if (!gtk_widget_child_focus (s->paper, way))
    gtk_widget_child_focus (s->paper, way);
}

void
mc_sheet_key (McSheet *s, GdkEventKey *event)
{
  GtkWindow *window = GTK_WINDOW (gtk_widget_get_toplevel (s->paper));
  GtkWidget *focus = gtk_window_get_focus (window);

  /* In the list that the arrow of a path opens: its keys, not the sheet's. */
  if (focus != NULL && !gtk_widget_is_ancestor (focus, s->paper))
    {
      gtk_window_propagate_key_event (window, event);
      return;
    }
  if (event->keyval == GDK_KEY_Escape)
    {
      mc_sheet_respond (s, GTK_RESPONSE_CANCEL);
      return;
    }
  /* One of a few to choose from: the arrows choose, Enter is for the sheet. */
  if (GTK_IS_RADIO_BUTTON (focus) &&
      (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter))
    {
      mc_sheet_accept (s);
      return;
    }
  if (GTK_IS_BUTTON (focus) &&
      (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter))
    {
      gtk_button_clicked (GTK_BUTTON (focus));
      return;
    }
  if (gtk_window_propagate_key_event (window, event))
    return;
  switch (event->keyval)
    {
    case GDK_KEY_Tab:
    case GDK_KEY_KP_Tab:
      move_focus (s, GTK_DIR_TAB_FORWARD);
      break;
    case GDK_KEY_ISO_Left_Tab:
      move_focus (s, GTK_DIR_TAB_BACKWARD);
      break;
    case GDK_KEY_Left:
      move_focus (s, GTK_DIR_LEFT);
      break;
    case GDK_KEY_Right:
      move_focus (s, GTK_DIR_RIGHT);
      break;
    case GDK_KEY_Up:
      move_focus (s, GTK_DIR_UP);
      break;
    case GDK_KEY_Down:
      move_focus (s, GTK_DIR_DOWN);
      break;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
      mc_sheet_accept (s);
      break;
    default:
      break;
    }
}
