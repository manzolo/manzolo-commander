/* preferences.c - the Preferences window. See preferences.h. */
#include "preferences.h"

#include "accents.h"
#include "dates.h"
#include "i18n.h"
#include "settings.h"
#include "toolitems.h"
#include "window.h"

static GtkWidget *open_dialog;      /* NULL while closed */

#define CHOICE_ACTION "preferences-action"

/* ---- the parts of a page ------------------------------------------------- */

static GtkWidget *
add_page (GtkWidget *pages, const gchar *title)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);

  g_object_set (box, "margin", 16, "margin-bottom", 4, NULL);
  gtk_notebook_append_page (GTK_NOTEBOOK (pages), box,
                            gtk_label_new_with_mnemonic (title));
  return box;
}

/* A group of choices: its title, and under it a column for them. */
static GtkWidget *
add_section (GtkWidget *page, const gchar *text)
{
  GtkWidget *title = gtk_label_new (NULL);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gchar     *markup = g_markup_printf_escaped ("<b>%s</b>", text);

  gtk_label_set_markup (GTK_LABEL (title), markup);
  gtk_label_set_xalign (GTK_LABEL (title), 0.0);
  g_free (markup);
  g_object_set (column, "margin-start", 12, "margin-bottom", 12, NULL);
  gtk_box_pack_start (GTK_BOX (page), title, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (page), column, FALSE, FALSE, 0);
  return column;
}

/* A choice in its section; under it, smaller words (or NULL) that say what it
 * means, `indent` pixels in. */
static void
add_choice (GtkWidget *section, GtkWidget *choice, const gchar *meaning,
            gint indent)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *words;

  gtk_box_pack_start (GTK_BOX (box), choice, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (section), box, FALSE, FALSE, 0);
  if (meaning == NULL)
    return;
  words = gtk_label_new (meaning);
  gtk_label_set_line_wrap (GTK_LABEL (words), TRUE);
  /* A least width too: a label that wraps would otherwise ask for a few
   * words per line, and the window would grow tall. */
  gtk_label_set_width_chars (GTK_LABEL (words), 44);
  gtk_label_set_max_width_chars (GTK_LABEL (words), 52);
  gtk_label_set_xalign (GTK_LABEL (words), 0.0);
  gtk_style_context_add_class (gtk_widget_get_style_context (words),
                               "dim-label");
  g_object_set (words, "margin-start", indent, NULL);
  gtk_box_pack_start (GTK_BOX (box), words, FALSE, FALSE, 0);
}

/* A check box that is an action of the program: it follows the action's
 * state, from wherever it is changed. `meaning` may be NULL. */
static void
add_check (GtkWidget *section, const gchar *label, const gchar *meaning,
           const gchar *action)
{
  GtkWidget *check = gtk_check_button_new_with_mnemonic (label);

  gtk_actionable_set_action_name (GTK_ACTIONABLE (check), action);
  add_choice (section, check, meaning, 26);
}

/* A label on the left, what is chosen on the right: as wide in every row of
 * the window (`names` and `values`), so that they stand in columns. */
static void
add_row (GtkWidget *section, const gchar *label, GtkWidget *value,
         const gchar *meaning, GtkSizeGroup *names, GtkSizeGroup *values)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *words = gtk_label_new_with_mnemonic (label);

  gtk_label_set_mnemonic_widget (GTK_LABEL (words), value);
  gtk_label_set_xalign (GTK_LABEL (words), 0.0);
  gtk_size_group_add_widget (names, words);
  gtk_size_group_add_widget (values, value);
  gtk_box_pack_start (GTK_BOX (row), words, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), value, FALSE, FALSE, 0);
  add_choice (section, row, meaning, 0);
}

/* ---- a choice among a few words ------------------------------------------ */

/* The box says what the action's state is. */
static void
show_state (GtkWidget *combo, GActionGroup *app)
{
  GVariant *state = g_action_group_get_action_state (
      app, g_object_get_data (G_OBJECT (combo), CHOICE_ACTION));

  gtk_combo_box_set_active_id (GTK_COMBO_BOX (combo),
                               g_variant_get_string (state, NULL));
  g_variant_unref (state);
}

static void
on_chosen (GtkComboBox *combo, gpointer app)
{
  const gchar *action = g_object_get_data (G_OBJECT (combo), CHOICE_ACTION);
  const gchar *id = gtk_combo_box_get_active_id (combo);
  GVariant    *state = g_action_group_get_action_state (app, action);

  if (id != NULL && !g_str_equal (id, g_variant_get_string (state, NULL)))
    g_action_group_change_action_state (app, action,
                                        g_variant_new_string (id));
  g_variant_unref (state);
}

static void
on_state_changed (GActionGroup *app, const gchar *name, GVariant *state,
                  gpointer combo)
{
  show_state (combo, app);
}

static void
append_words (GtkWidget *combo, const gchar *id, const gchar *label)
{
  gchar **parts = g_strsplit (label, "_", -1);    /* no mnemonics here */
  gchar  *words = g_strjoinv (NULL, parts);

  gtk_combo_box_text_append (GTK_COMBO_BOX_TEXT (combo), id, words);
  g_free (words);
  g_strfreev (parts);
}

/* To be called when the words are in it. */
static void
follow_action (GtkWidget *combo, GtkApplication *app, const gchar *action)
{
  gchar *signal = g_strconcat ("action-state-changed::", action, NULL);

  gtk_widget_set_name (combo, action);
  g_object_set_data_full (G_OBJECT (combo), CHOICE_ACTION, g_strdup (action),
                          g_free);
  show_state (combo, G_ACTION_GROUP (app));
  g_signal_connect (combo, "changed", G_CALLBACK (on_chosen), app);
  g_signal_connect_object (app, signal, G_CALLBACK (on_state_changed), combo,
                           0);
  g_free (signal);
}

/* ---- the name of a program ----------------------------------------------- */

static void
on_editor_changed (GtkEditable *entry, gpointer user_data)
{
  gchar *text = g_strstrip (gtk_editable_get_chars (entry, 0, -1));

  g_free (settings_get ()->editor);
  settings_get ()->editor =
      g_strdup (*text != '\0' ? text : SETTINGS_DEFAULT_EDITOR);
  g_free (text);
}

static void
on_terminal_changed (GtkEditable *entry, gpointer user_data)
{
  gchar *text = g_strstrip (gtk_editable_get_chars (entry, 0, -1));

  g_free (settings_get ()->terminal);
  settings_get ()->terminal = *text != '\0' ? g_strdup (text) : NULL;
  g_free (text);
}

static GtkWidget *
program_entry (const gchar *name, const gchar *text, const gchar *when_empty,
               GCallback changed)
{
  GtkWidget *entry = gtk_entry_new ();

  gtk_widget_set_name (entry, name);
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), when_empty);
  if (text != NULL)
    gtk_entry_set_text (GTK_ENTRY (entry), text);
  g_signal_connect (entry, "changed", changed, NULL);
  return entry;
}

/* ---- the buttons of the toolbar ------------------------------------------ */

#define TOOL_COLUMNS 3

static void
on_tool_chosen (GtkToggleButton *check, gpointer item)
{
  tool_item_show (item, gtk_toggle_button_get_active (check));
  g_action_group_activate_action (
      G_ACTION_GROUP (g_application_get_default ()), "toolbar-changed", NULL);
}

static void
on_tools_restored (GtkButton *button, gpointer page)
{
  gsize i;

  for (i = 0; i < n_tool_items; i++)
    gtk_toggle_button_set_active (
        g_object_get_data (G_OBJECT (page), tool_items[i].icon),
        tool_items[i].usual);
}

static void
add_toolbar_page (GtkWidget *pages)
{
  GtkWidget *page = add_page (pages, _("_Toolbar"));
  GtkWidget *restore = gtk_button_new_with_mnemonic (_("_Restore the Usual Ones"));
  GtkWidget *grid = NULL;
  gint       n = 0;
  gsize      i;

  gtk_widget_set_name (page, "toolbar-page");
  for (i = 0; i < n_tool_items; i++)
    {
      const ToolItem *item = &tool_items[i];
      GtkWidget      *check = gtk_check_button_new ();
      GtkWidget      *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
      gchar          *name;

      if (i == 0 || item->group != tool_items[i - 1].group)
        {
          grid = gtk_grid_new ();
          gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
          gtk_grid_set_column_spacing (GTK_GRID (grid), 12);
          gtk_grid_set_row_spacing (GTK_GRID (grid), 4);
          gtk_box_pack_start (
              GTK_BOX (add_section (page, _(tool_group_title (item->group)))),
              grid, FALSE, FALSE, 0);
          /* as many columns in each, also where there is less to choose */
          for (n = 0; n < TOOL_COLUMNS; n++)
            gtk_grid_attach (GTK_GRID (grid),
                             gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), n,
                             0, 1, 1);
          n = 0;
        }
      gtk_box_pack_start (GTK_BOX (row), mc_window_tool_icon (item->icon),
                          FALSE, FALSE, 0);
      gtk_box_pack_start (GTK_BOX (row), gtk_label_new (_(item->name)), FALSE,
                          FALSE, 0);
      gtk_container_add (GTK_CONTAINER (check), row);
      name = g_strconcat ("tool-", item->icon, NULL);
      gtk_widget_set_name (check, name);
      g_free (name);
      gtk_widget_set_tooltip_text (check, _(item->tip));
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (check),
                                    tool_item_shown (item));
      g_signal_connect (check, "toggled", G_CALLBACK (on_tool_chosen),
                        (gpointer) item);
      g_object_set_data (G_OBJECT (page), item->icon, check);
      gtk_grid_attach (GTK_GRID (grid), check, n % TOOL_COLUMNS,
                       1 + n / TOOL_COLUMNS, 1, 1);
      n++;
    }
  gtk_widget_set_name (restore, "toolbar-restore");
  gtk_widget_set_halign (restore, GTK_ALIGN_START);
  g_signal_connect (restore, "clicked", G_CALLBACK (on_tools_restored), page);
  gtk_box_pack_start (GTK_BOX (page), restore, FALSE, FALSE, 0);
  g_object_set_data (G_OBJECT (open_dialog), "toolbar-page", page);
}

void
mc_preferences_show_toolbar (void)
{
  GtkWidget *page;

  if (open_dialog == NULL)
    return;
  page = g_object_get_data (G_OBJECT (open_dialog), "toolbar-page");
  gtk_notebook_set_current_page (
      GTK_NOTEBOOK (gtk_widget_get_parent (page)),
      gtk_notebook_page_num (GTK_NOTEBOOK (gtk_widget_get_parent (page)),
                             page));
}

/* ---- the window ---------------------------------------------------------- */

static void
refresh_choice (GtkWidget *widget, gpointer app)
{
  if (GTK_IS_COMBO_BOX (widget))
    {
      if (g_object_get_data (G_OBJECT (widget), CHOICE_ACTION) != NULL)
        show_state (widget, app);
    }
  else if (GTK_IS_CONTAINER (widget))
    gtk_container_foreach (GTK_CONTAINER (widget), refresh_choice, app);
}

void
mc_preferences_refresh (void)
{
  if (open_dialog != NULL)
    refresh_choice (open_dialog, g_application_get_default ());
}

gboolean
mc_preferences_are_open (void)
{
  return open_dialog != NULL;
}

void
mc_preferences_show (GtkApplication *app, GtkWindow *parent)
{
  GtkWidget    *pages, *page, *part, *widget;
  GtkSizeGroup *names, *values;
  guint         i;

  if (open_dialog != NULL)
    {
      gtk_window_present (GTK_WINDOW (open_dialog));
      return;
    }
  open_dialog = gtk_dialog_new_with_buttons (
      _("Preferences"), parent, GTK_DIALOG_DESTROY_WITH_PARENT, _("_Close"),
      GTK_RESPONSE_CLOSE, NULL);
  gtk_widget_set_name (open_dialog, "preferences");
  pages = gtk_notebook_new ();
  names = gtk_size_group_new (GTK_SIZE_GROUP_HORIZONTAL);
  values = gtk_size_group_new (GTK_SIZE_GROUP_HORIZONTAL);
  /* The check boxes are the program's actions: "app." must reach them. Not
   * gtk_window_set_application(): then this would count as a main window. */
  gtk_widget_insert_action_group (open_dialog, "app", G_ACTION_GROUP (app));

  page = add_page (pages, _("_Appearance"));
  part = add_section (page, _("Theme"));
  widget = gtk_combo_box_text_new ();
  for (i = 0; i < mc_n_accents; i++)
    append_words (widget, mc_accents[i].id, _(mc_accents[i].label));
  follow_action (widget, app, "colours");
  add_row (part, _("C_olours"), widget, NULL, names, values);
  add_check (part, _("_Dark Theme"), NULL, "app.dark-theme");
  add_check (part, _("_Manzolo Icons"),
             _("Instead of the desktop's, when they are installed."),
             "app.manzolo-icons");
  part = add_section (page, _("Language"));
  /* Each in its own words, whatever the one of now. */
  widget = gtk_combo_box_text_new ();
  append_words (widget, "en", "English");
  append_words (widget, "it", "Italiano");
  follow_action (widget, app, "language");
  add_row (part, _("_Language"), widget, NULL, names, values);

  /* The View menu has these too. */
  page = add_page (pages, _("_Panels"));
  part = add_section (page, _("Files"));
  add_check (part, _("_Hidden Files"), NULL, "app.show-hidden");
  part = add_section (page, _("Columns"));
  add_check (part, _("_Ext"), NULL, "app.column-ext");
  add_check (part, _("_Size"), NULL, "app.column-size");
  add_check (part, _("_Modified"), NULL, "app.column-modified");
  add_check (part, _("_Permissions"), NULL, "app.column-permissions");
  widget = gtk_combo_box_text_new ();
  for (i = 0; i < mc_n_date_styles; i++)
    append_words (widget, mc_date_styles[i].id, _(mc_date_styles[i].label));
  follow_action (widget, app, "dates");
  add_row (part, _("_Dates"), widget,
           _("How Modified is written: in numbers, with the month in "
             "words, or the near days by name."), names, values);
  part = add_section (page, _("Around the panels"));
  add_check (part, _("Book_marks Bar"), NULL, "app.bookmark-bar");
  add_check (part, _("Dis_ks Bar"), NULL, "app.drive-bar");
  add_check (part, _("Function Ke_ys Bar"),
             _("The keys work all the same when it is hidden."),
             "app.key-bar");
  add_check (part, _("Preview _Below the Panels"), NULL, "app.preview-box");
  add_check (part, _("Activity _Log"),
             _("What was copied, moved and deleted, in a strip at the "
               "bottom."),
             "app.activity-log");

  add_toolbar_page (pages);

  page = add_page (pages, _("P_rograms"));
  part = add_section (page, _("Started from here"));
  widget = program_entry ("editor", settings_get ()->editor,
                          SETTINGS_DEFAULT_EDITOR,
                          G_CALLBACK (on_editor_changed));
  add_row (part, _("_Editor (F4)"), widget,
           _("The name of a program. If it is not installed, F4 opens the "
             "file with its usual program."), names, values);
  widget = program_entry ("terminal", settings_get ()->terminal,
                          _("The desktop's"),
                          G_CALLBACK (on_terminal_changed));
  add_row (part, _("_Terminal (Shift+F12)"), widget,
           _("The command that starts it. Empty: the desktop's terminal."),
           names, values);
  g_object_unref (names);
  g_object_unref (values);

  g_object_set (pages, "margin", 8, NULL);
  gtk_box_pack_start (
      GTK_BOX (gtk_dialog_get_content_area (GTK_DIALOG (open_dialog))), pages,
      TRUE, TRUE, 0);
  g_signal_connect (open_dialog, "response", G_CALLBACK (gtk_widget_destroy),
                    NULL);
  g_signal_connect (open_dialog, "destroy",
                    G_CALLBACK (gtk_widget_destroyed), &open_dialog);
  gtk_window_set_position (GTK_WINDOW (open_dialog),
                           GTK_WIN_POS_CENTER_ON_PARENT);
  gtk_widget_show_all (open_dialog);
}
