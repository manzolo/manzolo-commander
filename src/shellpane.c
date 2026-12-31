/* shellpane.c - see shellpane.h. */
#include "shellpane.h"

#ifdef G_OS_UNIX

#include <gmodule.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "i18n.h"

/* A prompt is taken as ready when nothing more is written for this long;
 * a shell that writes nothing at all is not waited for forever. */
#define PROMPT_QUIET_MS 250
#define PROMPT_MOST_MS  3000
#define SCROLLBACK      10000

struct _McShellPane {
  GtkWidget       *box, *view;
  McShellPaneEnded ended;
  gpointer         user_data;
  gboolean         starting;    /* asked for, no answer yet */
  GPid             pid;         /* 0: no shell */
  gboolean         ready;       /* the first prompt was seen */
  guint            ready_timer;
  gchar           *waiting;     /* a folder to go to when ready */
  gboolean         gone;        /* destroyed: only the memory is left */
};

/* ---- the library --------------------------------------------------------- */

/* As in <vte/vte.h>, with GtkWidget for VteTerminal: nothing of VTE is
 * needed to build. These have been the same since VTE 0.50. */
typedef void (*SpawnDone) (GtkWidget *view, GPid pid, GError *error,
                           gpointer user_data);
static struct {
  GtkWidget *(*new_) (void);
  void (*spawn_async) (GtkWidget *view, gint pty_flags, const gchar *folder,
                       gchar **argv, gchar **envv, GSpawnFlags flags,
                       GSpawnChildSetupFunc setup, gpointer setup_data,
                       GDestroyNotify setup_destroy, gint timeout,
                       GCancellable *cancellable, SpawnDone done,
                       gpointer user_data);
  void (*feed_child) (GtkWidget *view, const gchar *text, gssize length);
  void (*set_colors) (GtkWidget *view, const GdkRGBA *text,
                      const GdkRGBA *page, const GdkRGBA *palette,
                      gsize palette_size);
  void (*set_scrollback_lines) (GtkWidget *view, glong lines);
  void (*copy_clipboard_format) (GtkWidget *view, gint format);
  void (*paste_clipboard) (GtkWidget *view);
  gboolean (*get_has_selection) (GtkWidget *view);
  void (*reset) (GtkWidget *view, gboolean tabs, gboolean history);
  gpointer (*get_pty) (GtkWidget *view);
  gint (*pty_get_fd) (gpointer pty);
} vte;

gboolean
mc_shell_pane_available (void)
{
  static gint found = -1;
  const struct {
    const gchar *name;
    gpointer    *where;
  } symbols[] = {
    { "vte_terminal_new", (gpointer *) &vte.new_ },
    { "vte_terminal_spawn_async", (gpointer *) &vte.spawn_async },
    { "vte_terminal_feed_child", (gpointer *) &vte.feed_child },
    { "vte_terminal_set_colors", (gpointer *) &vte.set_colors },
    { "vte_terminal_set_scrollback_lines",
      (gpointer *) &vte.set_scrollback_lines },
    { "vte_terminal_copy_clipboard_format",
      (gpointer *) &vte.copy_clipboard_format },
    { "vte_terminal_paste_clipboard", (gpointer *) &vte.paste_clipboard },
    { "vte_terminal_get_has_selection",
      (gpointer *) &vte.get_has_selection },
    { "vte_terminal_reset", (gpointer *) &vte.reset },
    { "vte_terminal_get_pty", (gpointer *) &vte.get_pty },
    { "vte_pty_get_fd", (gpointer *) &vte.pty_get_fd },
  };
  GModule *module;
  gsize    i;

  if (found >= 0)
    return found;
  found = FALSE;
  /* MC_NO_VTE: as on a system without the library (the tests). */
  if (g_getenv ("MC_NO_VTE") != NULL)
    return FALSE;
  module = g_module_open ("libvte-2.91.so.0",
                          G_MODULE_BIND_LAZY | G_MODULE_BIND_LOCAL);
  if (module == NULL)
    return FALSE;
  /* Its types stay registered: it is never unloaded. */
  g_module_make_resident (module);
  for (i = 0; i < G_N_ELEMENTS (symbols); i++)
    if (!g_module_symbol (module, symbols[i].name, symbols[i].where))
      return FALSE;
  found = TRUE;
  return TRUE;
}

/* ---- the shell ----------------------------------------------------------- */

gchar *
mc_shell_pane_line_for (const gchar *folder)
{
  gchar *quoted = g_shell_quote (folder);
  /* A space before it: the shells that are told so (HISTCONTROL of bash,
   * HIST_IGNORE_SPACE of zsh) keep it out of the history. "--": a folder
   * may be called "-x". */
  gchar *line = g_strdup_printf (" cd -- %s\n", quoted);

  g_free (quoted);
  return line;
}

static void
type_folder (McShellPane *p, const gchar *folder)
{
  gchar *line = mc_shell_pane_line_for (folder);

  vte.feed_child (p->view, line, -1);
  g_free (line);
}

static gboolean
on_ready (gpointer user_data)
{
  McShellPane *p = user_data;
  gchar       *folder = g_steal_pointer (&p->waiting);

  p->ready_timer = 0;
  p->ready = TRUE;
  if (folder != NULL)
    mc_shell_pane_go_to (p, folder);
  g_free (folder);
  return G_SOURCE_REMOVE;
}

static void
wait_for_prompt (McShellPane *p, guint ms)
{
  if (p->ready_timer != 0)
    g_source_remove (p->ready_timer);
  p->ready_timer = g_timeout_add (ms, on_ready, p);
}

static void
on_contents_changed (GtkWidget *view, gpointer user_data)
{
  McShellPane *p = user_data;

  if (p->pid != 0 && !p->ready)
    wait_for_prompt (p, PROMPT_QUIET_MS);
}

static void
forget_shell (McShellPane *p)
{
  if (p->ready_timer != 0)
    g_source_remove (p->ready_timer);
  p->ready_timer = 0;
  p->ready = FALSE;
  p->starting = FALSE;
  p->pid = 0;
  g_clear_pointer (&p->waiting, g_free);
}

static void
on_child_exited (GtkWidget *view, gint status, gpointer user_data)
{
  McShellPane *p = user_data;

  forget_shell (p);
  p->ended (NULL, p->user_data);
}

static void
on_spawned (GtkWidget *view, GPid pid, GError *error, gpointer user_data)
{
  McShellPane *p = user_data;

  /* Gone meanwhile; with no view, `p` too. */
  if (view == NULL || p->gone)
    return;
  if (error != NULL)
    {
      forget_shell (p);
      p->ended (error, p->user_data);
      return;
    }
  p->starting = FALSE;
  p->pid = pid;
  wait_for_prompt (p, PROMPT_MOST_MS);
}

void
mc_shell_pane_start (McShellPane *p, const gchar *shell, const gchar *folder)
{
  gchar  *argv[] = { (gchar *) shell, NULL };
  gchar **env;

  if (p->pid != 0 || p->starting)
    return;
  p->starting = TRUE;
  vte.reset (p->view, TRUE, TRUE);
  env = g_get_environ ();
  /* What the programs in it ask to know what the screen can do. */
  env = g_environ_setenv (env, "TERM", "xterm-256color", TRUE);
  vte.spawn_async (p->view, 0, folder, argv, env, G_SPAWN_DEFAULT, NULL,
                   NULL, NULL, -1, NULL, on_spawned, p);
  g_strfreev (env);
}

gboolean
mc_shell_pane_is_running (McShellPane *p)
{
  return p->pid != 0 || p->starting;
}

gboolean
mc_shell_pane_is_busy (McShellPane *p)
{
  gpointer pty = p->pid != 0 ? vte.get_pty (p->view) : NULL;
  pid_t    front = pty != NULL ? tcgetpgrp (vte.pty_get_fd (pty)) : -1;

  /* The shell leads its own group, in front when it is at the prompt. */
  return front > 0 && front != p->pid;
}

gchar *
mc_shell_pane_get_folder (McShellPane *p)
{
  gchar *link = g_strdup_printf ("/proc/%d/cwd", (gint) p->pid);
  gchar *folder = p->pid != 0 ? g_file_read_link (link, NULL) : NULL;

  g_free (link);
  return folder;
}

/* The two may differ by a symbolic link. */
static gboolean
same_folder (const gchar *now, const gchar *folder)
{
  gchar   *real = realpath (folder, NULL);
  gboolean same = g_strcmp0 (now, real != NULL ? real : folder) == 0;

  free (real);
  return same;
}

gboolean
mc_shell_pane_go_to (McShellPane *p, const gchar *folder)
{
  gchar   *now;
  gboolean there;

  if (folder == NULL || !mc_shell_pane_is_running (p))
    return FALSE;
  if (!p->ready)
    {
      /* The last one asked for is the one that counts. */
      g_free (p->waiting);
      p->waiting = g_strdup (folder);
      return TRUE;
    }
  if (mc_shell_pane_is_busy (p))
    return FALSE;
  now = mc_shell_pane_get_folder (p);
  there = now != NULL && same_folder (now, folder);
  g_free (now);
  if (there)
    return FALSE;
  type_folder (p, folder);
  return TRUE;
}

/* ---- the widget ---------------------------------------------------------- */

static void
on_destroy (GtkWidget *view, gpointer user_data)
{
  McShellPane *p = user_data;

  p->gone = TRUE;
  g_signal_handlers_disconnect_by_data (view, p);
  forget_shell (p);
}

static void
shell_pane_free (gpointer data)
{
  g_free (data);
}

McShellPane *
mc_shell_pane_new (const gchar *close_action, McShellPaneEnded ended,
                   gpointer user_data)
{
  static const GdkRGBA text = { 0.87, 0.87, 0.87, 1 };
  static const GdkRGBA page = { 0x1c / 255.0, 0x1c / 255.0, 0x1f / 255.0, 1 };
  /* VTE's own blue is too dark to read on, or under, a prompt. */
  static const gchar *const colours[16] = {
    "#171421", "#d0393f", "#2fa66f", "#b5874f", "#4a86cf", "#b05cc6",
    "#2aa1b3", "#d0cfcc", "#6e6c74", "#f66151", "#33da7a", "#e9ad0c",
    "#6ba5ec", "#c98ad8", "#33c7de", "#ffffff"
  };
  GdkRGBA      palette[16];
  GtkWidget   *well, *side, *close;
  gsize        i;
  McShellPane *p;

  if (!mc_shell_pane_available ())
    return NULL;
  p = g_new0 (McShellPane, 1);
  p->ended = ended;
  p->user_data = user_data;
  p->view = vte.new_ ();
  gtk_widget_set_name (p->view, "shell-pane");
  /* Dark whatever the theme: the colours of prompts and programs are made
   * for that. */
  for (i = 0; i < G_N_ELEMENTS (palette); i++)
    gdk_rgba_parse (&palette[i], colours[i]);
  vte.set_colors (p->view, &text, &page, palette, G_N_ELEMENTS (palette));
  vte.set_scrollback_lines (p->view, SCROLLBACK);
  /* Set into the window: a dark well with room around it, which holds the
   * button and the scrollbar too. Its look is in app.c; the ground there
   * is `page`. */
  p->box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name (p->box, "shell-box");
  well = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_set_name (well, "shell-well");
  gtk_box_pack_start (GTK_BOX (p->box), well, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (well), p->view, TRUE, TRUE, 0);
  /* The close button over the scrollbar: no line of text is lost to it. It
   * does what F12 does, and the shell goes on. */
  side = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  close = gtk_button_new_from_icon_name ("window-close-symbolic",
                                         GTK_ICON_SIZE_MENU);
  gtk_widget_set_name (close, "shell-close");
  gtk_button_set_relief (GTK_BUTTON (close), GTK_RELIEF_NONE);
  gtk_widget_set_focus_on_click (close, FALSE);
  gtk_widget_set_can_focus (close, FALSE);
  gtk_widget_set_tooltip_text (close,
                               _("Hide the terminal: its shell goes on (F12)"));
  gtk_actionable_set_action_name (GTK_ACTIONABLE (close), close_action);
  gtk_box_pack_start (GTK_BOX (side), close, FALSE, FALSE, 0);
  gtk_box_pack_start (
      GTK_BOX (side),
      gtk_scrollbar_new (GTK_ORIENTATION_VERTICAL,
                         gtk_scrollable_get_vadjustment (
                             GTK_SCROLLABLE (p->view))),
      TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (well), side, FALSE, FALSE, 0);
  gtk_widget_set_size_request (p->box, -1, 90);
  gtk_widget_show_all (p->box);
  /* The memory goes with the view, after VTE's own callbacks. */
  g_object_set_data_full (G_OBJECT (p->view), "mc-shell-pane", p,
                          shell_pane_free);
  g_signal_connect (p->view, "contents-changed",
                    G_CALLBACK (on_contents_changed), p);
  g_signal_connect (p->view, "child-exited", G_CALLBACK (on_child_exited), p);
  g_signal_connect (p->view, "destroy", G_CALLBACK (on_destroy), p);
  return p;
}

GtkWidget *
mc_shell_pane_get_widget (McShellPane *p)
{
  return p->box;
}

void
mc_shell_pane_grab_focus (McShellPane *p)
{
  gtk_widget_grab_focus (p->view);
}

gboolean
mc_shell_pane_has_focus (McShellPane *p)
{
  return gtk_widget_is_focus (p->view);
}

void
mc_shell_pane_copy (McShellPane *p)
{
  if (vte.get_has_selection (p->view))
    vte.copy_clipboard_format (p->view, 1);     /* VTE_FORMAT_TEXT */
}

void
mc_shell_pane_paste (McShellPane *p)
{
  vte.paste_clipboard (p->view);
}

#endif
