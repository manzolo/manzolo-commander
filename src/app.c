/* app.c - the application: its actions, its menu bar and its shortcuts. */
#include "app.h"

#include "plugin.h"
#include "settings.h"
#include "vfs.h"
#include "window.h"

#ifndef APP_ID
#define APP_ID "it.manzolo.Commander"
#endif
#ifndef APP_VERSION
#define APP_VERSION "dev"
#endif

static const gchar STYLE[] =
    /* The path bar of the active panel stands out. */
    ".mc-panel .mc-path { opacity: 0.6; }"
    ".mc-panel.mc-active .mc-path { opacity: 1; font-weight: bold; }"
    /* And so does its cursor: the other panel's is only a shade. */
    ".mc-panel:not(.mc-active) treeview.view:selected {"
    "  background-color: alpha(@theme_selected_bg_color, 0.25);"
    "  color: @theme_fg_color; }"
    ".mc-error { color: @error_color; }"
    ".mc-keybar button { padding: 3px 4px; border-radius: 0; }";

static GtkApplication *the_app;

static GtkWidget *
main_window (GtkApplication *app)
{
  GList *windows = gtk_application_get_windows (app);

  return windows != NULL ? GTK_WIDGET (windows->data) : NULL;
}

/* ---- settings ----------------------------------------------------------- */

static void
apply_dark_theme (void)
{
  g_object_set (gtk_settings_get_default (),
                "gtk-application-prefer-dark-theme",
                settings_get ()->dark_theme, NULL);
}

/* The setting behind each check item of the "Visualizza" menu. */
static gboolean *
toggle_setting (const gchar *action_name)
{
  Settings *s = settings_get ();

  if (g_str_equal (action_name, "show-hidden"))
    return &s->show_hidden;
  if (g_str_equal (action_name, "dark-theme"))
    return &s->dark_theme;
  return NULL;
}

static void
on_toggle_changed (GSimpleAction *action, GVariant *state, gpointer user_data)
{
  gboolean  *setting = toggle_setting (g_action_get_name (G_ACTION (action)));
  GtkWidget *window = main_window (user_data);

  if (setting == NULL)
    return;
  *setting = g_variant_get_boolean (state);
  g_simple_action_set_state (action, state);

  apply_dark_theme ();
  if (window != NULL)
    mc_window_apply_settings (window);
}

/* ---- application actions ------------------------------------------------ */

static void
on_quit (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  GtkWidget *window = main_window (user_data);

  /* Through the window, so that it saves its state, and refuses while a
   * copy is running. */
  if (window != NULL)
    gtk_window_close (GTK_WINDOW (window));
}

static void
on_plugins (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  const GPtrArray *plugins = mc_plugins_get_all ();
  GString         *text = g_string_new (NULL);
  GtkWidget       *dialog;
  guint            i;

  for (i = 0; i < plugins->len; i++)
    {
      const McPlugin *plugin = g_ptr_array_index (plugins, i);

      g_string_append_printf (text, "%s %s — %s\n%s\n\n", plugin->name,
                              plugin->version, plugin->description,
                              plugin->path);
    }
  if (plugins->len == 0)
    g_string_append (text, "Nessun plugin caricato.");

  dialog = gtk_message_dialog_new (
      GTK_WINDOW (main_window (user_data)),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_INFO,
      GTK_BUTTONS_CLOSE, "Plugin caricati");
  gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog),
                                            "%s", text->str);
  gtk_dialog_run (GTK_DIALOG (dialog));
  gtk_widget_destroy (dialog);
  g_string_free (text, TRUE);
}

static void
on_about (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  gtk_show_about_dialog (GTK_WINDOW (main_window (user_data)),
                         "program-name", "Manzolo Commander",
                         "version", APP_VERSION,
                         "comments",
                         "Un gestore di file a due pannelli, leggero ed "
                         "estendibile con i plugin",
                         "copyright", "© 2026 Andrea Manzi",
                         "license-type", GTK_LICENSE_MIT_X11,
                         "logo-icon-name", APP_ID,
                         NULL);
}

static const GActionEntry app_actions[] = {
  { "quit", on_quit },
  { "plugins", on_plugins },
  { "about", on_about },
  { "show-hidden", NULL, NULL, "false", on_toggle_changed },
  { "dark-theme", NULL, NULL, "false", on_toggle_changed },
};

/* ---- menu bar and shortcuts --------------------------------------------- */

typedef struct {
  const gchar *label;     /* NULL starts a new section (a separator) */
  const gchar *action;
} MenuItem;

static void
append_submenu (GMenu *bar, const gchar *label, const MenuItem *items,
                gsize n_items)
{
  GMenu *menu = g_menu_new ();
  GMenu *section = g_menu_new ();
  gsize  i;

  for (i = 0; i < n_items; i++)
    {
      if (items[i].label != NULL)
        {
          g_menu_append (section, items[i].label, items[i].action);
          continue;
        }
      g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
      g_object_unref (section);
      section = g_menu_new ();
    }
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  g_menu_append_submenu (bar, label, G_MENU_MODEL (menu));
  g_object_unref (menu);
}

static void
setup_menubar (GtkApplication *app)
{
  static const MenuItem file_items[] = {
    { "_Apri", "win.view" },
    { "_Modifica", "win.edit" },
    { NULL },
    { "_Copia…", "win.copy" },
    { "_Sposta…", "win.move" },
    { "_Rinomina…", "win.rename" },
    { "_Elimina…", "win.delete" },
    { NULL },
    { "Nuova car_tella…", "win.make-directory" },
    { "Nuovo _file…", "win.new-file" },
    { NULL },
    { "E_sci", "app.quit" },
  };
  static const MenuItem go_items[] = {
    { "Cartella _superiore", "win.go-up" },
    { "Cartella _personale", "win.go-home" },
    { "_Vai a…", "win.focus-path" },
    { NULL },
    { "S_cambia i pannelli", "win.swap" },
    { "Stessa cartella nell'_altro pannello", "win.same-folder" },
  };
  static const MenuItem view_items[] = {
    { "File _nascosti", "app.show-hidden" },
    { "_Tema scuro", "app.dark-theme" },
    { NULL },
    { "Seleziona t_utto", "win.select-all" },
    { "_Aggiorna", "win.refresh" },
  };
  static const MenuItem help_items[] = {
    { "_Plugin caricati", "app.plugins" },
    { "_Informazioni", "app.about" },
  };
  GMenu *bar = g_menu_new ();

  append_submenu (bar, "_File", file_items, G_N_ELEMENTS (file_items));
  append_submenu (bar, "_Vai", go_items, G_N_ELEMENTS (go_items));
  append_submenu (bar, "Vi_sualizza", view_items, G_N_ELEMENTS (view_items));
  append_submenu (bar, "A_iuto", help_items, G_N_ELEMENTS (help_items));

  gtk_application_set_menubar (app, G_MENU_MODEL (bar));
  g_object_unref (bar);
}

static void
setup_shortcuts (GtkApplication *app)
{
  /* The function keys are Midnight Commander's. Ctrl+A is not here: the
   * panels take it themselves, so that it still works in the path bar. */
  static const struct {
    const gchar *action;
    const gchar *accels[3];
  } shortcuts[] = {
    { "win.rename", { "F2", "<Shift>F6" } },
    { "win.view", { "F3" } },
    { "win.edit", { "F4" } },
    { "win.new-file", { "<Shift>F4" } },
    { "win.copy", { "F5" } },
    { "win.move", { "F6" } },
    { "win.make-directory", { "F7" } },
    { "win.delete", { "F8" } },
    { "app.quit", { "F10", "<Primary>q" } },
    { "app.show-hidden", { "<Primary>h" } },
    { "win.refresh", { "<Primary>r" } },
    { "win.focus-path", { "<Primary>l" } },
    { "win.swap", { "<Primary>u" } },
    { "win.same-folder", { "<Alt>i" } },
    { "win.go-up", { "<Alt>Up" } },
    { "win.go-home", { "<Alt>Home" } },
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (shortcuts); i++)
    gtk_application_set_accels_for_action (app, shortcuts[i].action,
                                           shortcuts[i].accels);
}

/* ---- application life --------------------------------------------------- */

/* What plugins get as "refresh_panels". */
static void
refresh_panels (void)
{
  GtkWidget *window = the_app != NULL ? main_window (the_app) : NULL;

  if (window != NULL)
    mc_window_refresh (window);
}

static void
on_startup (GApplication *app, gpointer user_data)
{
  static const gchar *const toggles[] = { "show-hidden", "dark-theme" };
  GtkCssProvider *css = gtk_css_provider_new ();
  gchar          *path = settings_default_path ();
  gsize           i;

  settings_load_from (settings_get (), path);
  g_free (path);

  the_app = GTK_APPLICATION (app);
  mc_vfs_init ();
  mc_plugins_set_refresh_func (refresh_panels);
  mc_plugins_load_default ();

  g_action_map_add_action_entries (G_ACTION_MAP (app), app_actions,
                                   G_N_ELEMENTS (app_actions), app);
  for (i = 0; i < G_N_ELEMENTS (toggles); i++)
    {
      GAction *action = g_action_map_lookup_action (G_ACTION_MAP (app),
                                                    toggles[i]);

      g_simple_action_set_state (
          G_SIMPLE_ACTION (action),
          g_variant_new_boolean (*toggle_setting (toggles[i])));
    }

  gtk_css_provider_load_from_data (css, STYLE, -1, NULL);
  gtk_style_context_add_provider_for_screen (
      gdk_screen_get_default (), GTK_STYLE_PROVIDER (css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref (css);

  /* F10 quits, as in Midnight Commander: GTK must not take it to open the
   * menu bar. */
  g_object_set (gtk_settings_get_default (), "gtk-menu-bar-accel", "", NULL);

  gtk_window_set_default_icon_name (APP_ID);
  apply_dark_theme ();
  setup_menubar (GTK_APPLICATION (app));
  setup_shortcuts (GTK_APPLICATION (app));
}

/* One window: starting the program again brings it to the front. */
static void
on_activate (GApplication *app, gpointer user_data)
{
  GtkWidget *window = main_window (GTK_APPLICATION (app));

  if (window == NULL)
    window = mc_window_new (GTK_APPLICATION (app));
  gtk_window_present (GTK_WINDOW (window));
}

static void
on_shutdown (GApplication *app, gpointer user_data)
{
  gchar *path = settings_default_path ();

  settings_save_to (settings_get (), path);
  g_free (path);
  the_app = NULL;
}

GtkApplication *
mc_app_new (GApplicationFlags flags)
{
  GtkApplication *app = gtk_application_new (APP_ID, flags);

  /* On Wayland a window is told apart by the name of its program: with
   * the application id there, docks and task bars find the menu entry and
   * the icon, which are named after it. */
  g_set_prgname (APP_ID);
  g_set_application_name ("Manzolo Commander");
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "shutdown", G_CALLBACK (on_shutdown), NULL);
  return app;
}
