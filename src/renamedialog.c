/* renamedialog.c - the window that renames many files at once. See
 * renamedialog.h. */
#include "renamedialog.h"
#include "i18n.h"

enum { COL_FROM, COL_TO, COL_NOTE, COL_BOLD, N_COLS };

typedef struct {
  const GPtrArray *entries;
  const GPtrArray *folder;
  GtkWidget       *dialog;
  GtkWidget       *name;
  GtkWidget       *extension;
  GtkWidget       *find;
  GtkWidget       *replace;
  GtkWidget       *regex;
  GtkWidget       *match_case;
  GtkWidget       *letters;
  GtkWidget       *start;
  GtkWidget       *step;
  GtkWidget       *digits;
  GtkListStore    *store;
  GtkWidget       *status;
  GPtrArray       *steps;       /* as the rules are now; NULL: wrong rules */
} Dialog;

static const gchar *
text_of (GtkWidget *entry)
{
  return gtk_entry_get_text (GTK_ENTRY (entry));
}

static gboolean
is_on (GtkWidget *check)
{
  return gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (check));
}

/* Any rule changed: the plan is made again and shown. */
static void
update (Dialog *d)
{
  McRenameRules rules = {
    text_of (d->name), text_of (d->extension), text_of (d->find),
    text_of (d->replace), is_on (d->regex), is_on (d->match_case),
    (McCase) gtk_combo_box_get_active (GTK_COMBO_BOX (d->letters)),
    gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (d->start)),
    gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (d->step)),
    gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (d->digits))
  };
  GtkStyleContext *context = gtk_widget_get_style_context (d->status);
  GError          *error = NULL;
  guint            changes = 0, problems = 0, i;
  gchar           *text;

  g_clear_pointer (&d->steps, g_ptr_array_unref);
  d->steps = mc_rename_plan (d->entries, d->folder, &rules, &error);
  gtk_list_store_clear (d->store);
  for (i = 0; d->steps != NULL && i < d->steps->len; i++)
    {
      const McRenameStep *step = g_ptr_array_index (d->steps, i);
      gchar              *from = g_filename_display_name (step->from);
      gchar              *to = g_filename_display_name (step->to);

      gtk_list_store_insert_with_values (
          d->store, NULL, -1, COL_FROM, from, COL_TO, to, COL_NOTE,
          step->problem, COL_BOLD,
          g_strcmp0 (step->from, step->to) != 0 ? PANGO_WEIGHT_BOLD
                                                : PANGO_WEIGHT_NORMAL,
          -1);
      g_free (from);
      g_free (to);
    }
  if (d->steps != NULL)
    mc_rename_count (d->steps, &changes, &problems);
  if (error != NULL)
    text = g_strdup (error->message);
  else if (problems > 0)
    text = g_strdup_printf (_("%u cannot be renamed so: nothing is done until "
                            "every name is good"), problems);
  else
    text = g_strdup_printf (_("%u of %u change name"), changes, d->steps->len);
  if (error != NULL || problems > 0)
    gtk_style_context_add_class (context, "mc-error");
  else
    gtk_style_context_remove_class (context, "mc-error");
  gtk_label_set_text (GTK_LABEL (d->status), text);
  gtk_dialog_set_response_sensitive (GTK_DIALOG (d->dialog), GTK_RESPONSE_OK,
                                     changes > 0 && problems == 0);
  g_free (text);
  g_clear_error (&error);
}

/* The buttons that write [C] and its like where the cursor is. */
static void
on_insert_clicked (GtkButton *button, gpointer data)
{
  Dialog      *d = data;
  GtkEditable *name = GTK_EDITABLE (d->name);
  gint         at;

  gtk_editable_delete_selection (name);
  at = gtk_editable_get_position (name);
  gtk_editable_insert_text (name, g_object_get_data (G_OBJECT (button),
                                                     "mc-text"), -1, &at);
  gtk_widget_grab_focus (d->name);
  gtk_editable_set_position (name, at);
}

static GtkWidget *
label (const gchar *text, GtkWidget *of)
{
  GtkWidget *name = gtk_label_new_with_mnemonic (text);

  gtk_label_set_xalign (GTK_LABEL (name), 1.0);
  gtk_label_set_mnemonic_widget (GTK_LABEL (name), of);
  return name;
}

static GtkWidget *
entry_new (Dialog *d, const gchar *text, gint chars)
{
  GtkWidget *entry = gtk_entry_new ();

  gtk_entry_set_text (GTK_ENTRY (entry), text);
  gtk_entry_set_width_chars (GTK_ENTRY (entry), chars);
  gtk_entry_set_activates_default (GTK_ENTRY (entry), TRUE);
  /* After its first text: the other fields are not there yet. */
  g_signal_connect_swapped (entry, "changed", G_CALLBACK (update), d);
  return entry;
}

static GtkWidget *
spin_new (Dialog *d, gint low, gint high, gint value)
{
  GtkWidget *spin = gtk_spin_button_new_with_range (low, high, 1);

  gtk_spin_button_set_value (GTK_SPIN_BUTTON (spin), value);
  gtk_entry_set_activates_default (GTK_ENTRY (spin), TRUE);
  g_signal_connect_swapped (spin, "value-changed", G_CALLBACK (update), d);
  return spin;
}

static void
add_column (GtkWidget *view, const gchar *title, gint column)
{
  GtkCellRenderer   *renderer = gtk_cell_renderer_text_new ();
  GtkTreeViewColumn *view_column = gtk_tree_view_column_new_with_attributes (
      title, renderer, "text", column, NULL);

  g_object_set (renderer, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, NULL);
  if (column == COL_TO)
    gtk_tree_view_column_add_attribute (view_column, renderer, "weight",
                                        COL_BOLD);
  if (column == COL_NOTE)
    g_object_set (renderer, "foreground", "#d9363e", NULL);
  gtk_tree_view_column_set_resizable (view_column, TRUE);
  gtk_tree_view_column_set_expand (view_column, TRUE);
  gtk_tree_view_append_column (GTK_TREE_VIEW (view), view_column);
}

static GtkWidget *
row_of (GtkWidget *grid, gint row, const gchar *text, GtkWidget *first)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);

  gtk_grid_attach (GTK_GRID (grid), label (text, first), 0, row, 1, 1);
  gtk_box_pack_start (GTK_BOX (box), first, FALSE, FALSE, 0);
  gtk_grid_attach (GTK_GRID (grid), box, 1, row, 1, 1);
  return box;
}

GPtrArray *
mc_rename_dialog_run (GtkWindow *parent, const GPtrArray *entries,
                      const GPtrArray *folder)
{
  static const struct { const gchar *label, *text, *tip; } inserts[] = {
    { N_ ("Name"), "[N]", N_ ("The name it has; [N1-3] only its first three letters") },
    { N_ ("Counter"), "[C]", N_ ("1, 2, 3… as set below") },
    { N_ ("Date"), "[D]", N_ ("The day it was modified: 2026-12-23") },
    { N_ ("Time"), "[T]", N_ ("The time it was modified: 18-30-05") },
  };
  Dialog     d = { entries, folder };
  GtkWidget *grid = gtk_grid_new ();
  GtkWidget *scroller = gtk_scrolled_window_new (NULL, NULL);
  GtkWidget *content, *row, *view;
  GPtrArray *result = NULL;
  gint       response;
  guint      i;

  d.dialog = gtk_dialog_new_with_buttons (
      _("Rename Many Files"), parent,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, _("_Cancel"),
      GTK_RESPONSE_CANCEL, _("_Rename"), GTK_RESPONSE_OK, NULL);
  gtk_window_set_default_size (GTK_WINDOW (d.dialog), 760, 560);
  gtk_dialog_set_default_response (GTK_DIALOG (d.dialog), GTK_RESPONSE_OK);
  gtk_style_context_add_class (
      gtk_widget_get_style_context (gtk_dialog_get_widget_for_response (
          GTK_DIALOG (d.dialog), GTK_RESPONSE_OK)), "suggested-action");
  content = gtk_dialog_get_content_area (GTK_DIALOG (d.dialog));
  g_object_set (content, "margin", 12, "spacing", 10, NULL);

  d.status = gtk_label_new ("");
  d.store = gtk_list_store_new (N_COLS, G_TYPE_STRING, G_TYPE_STRING,
                                G_TYPE_STRING, G_TYPE_INT);
  gtk_grid_set_row_spacing (GTK_GRID (grid), 8);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 10);

  d.name = entry_new (&d, "[N]", 24);
  d.extension = entry_new (&d, "[E]", 6);
  d.find = entry_new (&d, "", 18);
  d.replace = entry_new (&d, "", 18);
  d.regex = gtk_check_button_new_with_mnemonic (_("Regular _expression"));
  d.match_case = gtk_check_button_new_with_mnemonic (_("_Match case"));
  d.start = spin_new (&d, -999999, 999999, 1);
  d.step = spin_new (&d, -1000, 1000, 1);
  d.digits = spin_new (&d, 1, 9, 2);
  d.letters = gtk_combo_box_text_new ();
  gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (d.letters), _("As they are"));
  gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (d.letters), _("all small"));
  gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (d.letters), _("ALL CAPITALS"));
  gtk_combo_box_set_active (GTK_COMBO_BOX (d.letters), 0);

  row = row_of (grid, 0, _("_Name:"), d.name);
  gtk_box_pack_start (GTK_BOX (row), label (_("E_xtension:"), d.extension), FALSE,
                      FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), d.extension, FALSE, FALSE, 0);
  for (i = 0; i < G_N_ELEMENTS (inserts); i++)
    {
      GtkWidget *button = gtk_button_new_with_label (_(inserts[i].label));

      gtk_widget_set_tooltip_text (button, _(inserts[i].tip));
      gtk_widget_set_focus_on_click (button, FALSE);
      g_object_set_data (G_OBJECT (button), "mc-text",
                         (gpointer) inserts[i].text);
      g_signal_connect (button, "clicked", G_CALLBACK (on_insert_clicked), &d);
      gtk_box_pack_start (GTK_BOX (row), button, FALSE, FALSE, 0);
    }
  row = row_of (grid, 1, _("_Find:"), d.find);
  gtk_box_pack_start (GTK_BOX (row), label (_("Replace _with:"), d.replace),
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), d.replace, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), d.match_case, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), d.regex, FALSE, FALSE, 0);
  row = row_of (grid, 2, _("Counter from:"), d.start);
  gtk_box_pack_start (GTK_BOX (row), label (_("by:"), d.step), FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), d.step, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), label (_("digits:"), d.digits), FALSE,
                      FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), d.digits, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), label (_("_Letters:"), d.letters), FALSE,
                      FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), d.letters, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (content), grid, FALSE, FALSE, 0);

  view = gtk_tree_view_new_with_model (GTK_TREE_MODEL (d.store));
  gtk_tree_view_set_enable_search (GTK_TREE_VIEW (view), FALSE);
  add_column (view, _("Now"), COL_FROM);
  add_column (view, _("Then"), COL_TO);
  add_column (view, "", COL_NOTE);
  gtk_scrolled_window_set_shadow_type (GTK_SCROLLED_WINDOW (scroller),
                                       GTK_SHADOW_IN);
  gtk_container_add (GTK_CONTAINER (scroller), view);
  gtk_box_pack_start (GTK_BOX (content), scroller, TRUE, TRUE, 0);
  gtk_label_set_xalign (GTK_LABEL (d.status), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (d.status), PANGO_ELLIPSIZE_END);
  gtk_box_pack_start (GTK_BOX (content), d.status, FALSE, FALSE, 0);

  g_signal_connect_swapped (d.regex, "toggled", G_CALLBACK (update), &d);
  g_signal_connect_swapped (d.match_case, "toggled", G_CALLBACK (update), &d);
  g_signal_connect_swapped (d.letters, "changed", G_CALLBACK (update), &d);
  gtk_widget_show_all (content);
  update (&d);
  gtk_widget_grab_focus (d.name);
  gtk_editable_select_region (GTK_EDITABLE (d.name), 0, -1);

  response = gtk_dialog_run (GTK_DIALOG (d.dialog));
  if (response == GTK_RESPONSE_OK)
    result = g_steal_pointer (&d.steps);
  gtk_widget_destroy (d.dialog);
  g_object_unref (d.store);
  g_clear_pointer (&d.steps, g_ptr_array_unref);
  return result;
}
