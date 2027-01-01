/* altmenu.c - the menu bar with Alt. See altmenu.h. */
#include "altmenu.h"

typedef struct {
  GtkWidget  *window;
  GtkGesture *press;            /* a button of the mouse, anywhere */
  gboolean  (*may) (gpointer data);
  gpointer    data;
  gboolean    alone;            /* Alt is down, and nothing else was */
  gint64      since;            /* and from when, */
  gint        x, y;             /* with the mouse there */
} AltMenu;

/* Held longer it was for something else, or one thought better of it. */
#define TAP_US (700 * 1000)
#define STILL  6

/* Alt and the mouse move a window, or make it larger: the desktop takes that
 * for itself and the program is not told of the click. */
static void
mouse_at (GtkWidget *window, gint *x, gint *y)
{
  GdkSeat *seat = gdk_display_get_default_seat (gtk_widget_get_display (window));

  *x = *y = 0;
  if (seat != NULL && gdk_seat_get_pointer (seat) != NULL)
    gdk_device_get_position (gdk_seat_get_pointer (seat), NULL, x, y);
}

static void
find_menubar (GtkWidget *widget, gpointer data)
{
  GtkWidget **found = data;

  if (*found == NULL && GTK_IS_MENU_BAR (widget))
    *found = widget;
}

/* The program makes the bar again for another language: looked for each time.
 * It is a child of the window that only forall() tells of. */
static GtkWidget *
menubar_of (GtkWidget *window)
{
  GtkWidget *bar = NULL;

  gtk_container_forall (GTK_CONTAINER (window), find_menubar, &bar);
  return bar != NULL && gtk_widget_is_visible (bar) ? bar : NULL;
}

/* Alt of the right too; not AltGr, which writes letters. */
static gboolean
is_alt (const GdkEventKey *event)
{
  return event->keyval == GDK_KEY_Alt_L || event->keyval == GDK_KEY_Alt_R;
}

/* Alt again, with the menus open, closes them. */
static gboolean
on_menu_key (GtkWidget *shell, GdkEventKey *event, gpointer data)
{
  if (!is_alt (event))
    return FALSE;
  gtk_menu_shell_cancel (GTK_MENU_SHELL (data));
  return TRUE;
}

static void
hear_menus (GtkWidget *shell, GtkWidget *bar)
{
  GList *items = gtk_container_get_children (GTK_CONTAINER (shell)), *l;

  /* once for each, however often they are opened */
  g_signal_handlers_disconnect_by_func (shell, on_menu_key, bar);
  g_signal_connect (shell, "key-press-event", G_CALLBACK (on_menu_key), bar);
  for (l = items; l != NULL; l = l->next)
    {
      GtkWidget *menu = GTK_IS_MENU_ITEM (l->data)
                            ? gtk_menu_item_get_submenu (l->data) : NULL;

      if (menu != NULL)
        hear_menus (menu, bar);
    }
  g_list_free (items);
}

static gboolean
on_key_press (GtkWidget *window, GdkEventKey *event, gpointer data)
{
  AltMenu *a = data;

  /* Shift+Alt and the like change the keyboard, or belong to the desktop.
   * A key held down comes again and again: it is still alone. */
  a->alone = is_alt (event) &&
             (event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK |
                              GDK_SUPER_MASK | GDK_META_MASK |
                              GDK_BUTTON1_MASK | GDK_BUTTON2_MASK |
                              GDK_BUTTON3_MASK) &
              ~((event->state & GDK_MOD1_MASK) ? GDK_META_MASK : 0)) == 0 &&
             (a->alone || (event->state & GDK_MOD1_MASK) == 0);
  if (a->alone && (event->state & GDK_MOD1_MASK) == 0)
    {
      a->since = g_get_monotonic_time ();
      mouse_at (window, &a->x, &a->y);
    }
  return FALSE;
}

static gboolean
on_key_release (GtkWidget *window, GdkEventKey *event, gpointer data)
{
  AltMenu   *a = data;
  GtkWidget *bar;
  gint       x, y;

  if (!a->alone || !is_alt (event))
    return FALSE;
  a->alone = FALSE;
  mouse_at (window, &x, &y);
  if (g_get_monotonic_time () - a->since > TAP_US ||
      ABS (x - a->x) > STILL || ABS (y - a->y) > STILL)
    return FALSE;
  bar = menubar_of (window);
  if (bar == NULL || !a->may (a->data))
    return FALSE;
  hear_menus (bar, bar);
  gtk_menu_shell_select_first (GTK_MENU_SHELL (bar), FALSE);
  return TRUE;
}

/* Alt+Tab, or a click somewhere else: another window has the keys now. */
static gboolean
on_focus_out (GtkWidget *window, GdkEventFocus *event, gpointer data)
{
  ((AltMenu *) data)->alone = FALSE;
  return FALSE;
}

static void
on_mouse (GtkGesture *gesture, gint n, gdouble x, gdouble y, gpointer data)
{
  ((AltMenu *) data)->alone = FALSE;
  gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_DENIED);
}

static void
alt_menu_free (gpointer data, GObject *window)
{
  g_object_unref (((AltMenu *) data)->press);
  g_free (data);
}

void
mc_alt_menu_attach (GtkWidget *window, gboolean (*may) (gpointer data),
                    gpointer data)
{
  AltMenu *a = g_new0 (AltMenu, 1);

  a->window = window;
  a->may = may;
  a->data = data;
  a->press = gtk_gesture_multi_press_new (window);
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (a->press), 0);
  gtk_event_controller_set_propagation_phase (
      GTK_EVENT_CONTROLLER (a->press), GTK_PHASE_CAPTURE);
  g_signal_connect (a->press, "pressed", G_CALLBACK (on_mouse), a);
  g_signal_connect (window, "key-press-event", G_CALLBACK (on_key_press), a);
  g_signal_connect (window, "key-release-event", G_CALLBACK (on_key_release),
                    a);
  g_signal_connect (window, "focus-out-event", G_CALLBACK (on_focus_out), a);
  g_object_weak_ref (G_OBJECT (window), alt_menu_free, a);
}
