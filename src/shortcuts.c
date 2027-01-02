/* shortcuts.c - the window with all the keys. See shortcuts.h. */
#include "shortcuts.h"

#include <string.h>

#include "i18n.h"

typedef struct {
  const gchar *label;           /* alone: the title of the next ones */
  const gchar *action;          /* whose keys are asked of the application */
  const gchar *keys;            /* or, of what a panel does itself, these:
                                 * accelerators with "|" between them */
} Shortcut;

static const Shortcut shortcuts[] = {
  { N_("Files") },
  { N_("Open, or go into the folder"), NULL, "Return" },
  { N_("Open with the default program"), "win.view" },
  { N_("Edit"), "win.edit" },
  { N_("Copy to the other panel"), "win.copy" },
  { N_("Move to the other panel"), "win.move" },
  { N_("Rename"), "win.rename" },
  { N_("Rename many files at once"), "win.multi-rename" },
  { N_("New folder"), "win.make-directory" },
  { N_("New file"), "win.new-file" },
  { N_("Move to the wastebasket"), "win.delete", "Delete" },
  { N_("Delete for good"), "win.delete-for-good", "<Shift>Delete" },
  { N_("Put back what was deleted or renamed"), NULL, "<Primary>z" },
  { N_("Copy, cut and paste"), NULL, "<Primary>c|<Primary>x|<Primary>v" },
  { N_("The properties of a file"), "win.properties" },
  { N_("All that can be done with a file"), NULL, "Menu|<Shift>F10" },
  { N_("The size of a folder: the room it takes"), "win.folder-size" },

  { N_("Finding") },
  { N_("Find files, in the folders inside too"), "win.find" },
  { N_("Show only some names"), "win.filter" },
  { N_("Jump to a name: type its first letters") },

  { N_("Marking") },
  { N_("Mark, and go to the next one"), NULL, "Insert|<Shift>Down" },
  { N_("Mark the one under the cursor"), NULL, "space" },
  { N_("Mark all"), NULL, "<Primary>a" },
  { N_("Mark the others instead"), NULL, "KP_Multiply" },

  { N_("Going round") },
  { N_("The other panel; with one, the places at the side"), NULL, "Tab" },
  { N_("The folder above"), "win.go-up", "BackSpace" },
  { N_("Back"), "win.go-back" },
  { N_("Forward"), "win.go-forward" },
  { N_("The home folder"), "win.go-home" },
  { N_("Type a path"), "win.focus-path" },
  { N_("Recent folders and bookmarks"), "win.recent-folders" },
  { N_("Bookmark this folder"), "win.add-bookmark" },
  { N_("Read the folder again"), "win.refresh" },

  { N_("Panels") },
  { N_("One panel, or two"), "app.single-panel" },
  { N_("Swap the panels"), "win.swap" },
  { N_("The same folder in the other panel"), "win.same-folder" },
  { N_("New tab"), "win.new-tab" },
  { N_("Close the tab"), "win.close-tab" },
  { N_("The next tab, the one before"), NULL,
    "<Primary>Tab|<Primary><Shift>Tab" },

  { N_("What one sees") },
  { N_("Preview in the other panel"), "app.preview" },
  { N_("Preview below the panels"), "app.preview-box" },
  { N_("Preview on the whole screen"), "win.full-preview" },
  { N_("Hidden files"), "app.show-hidden" },
  { N_("Large icons, with one panel"), "app.icons-view" },
  { N_("Full screen"), "win.fullscreen" },

  { N_("The program") },
  { N_("The menus"), NULL, "Alt_L" },
  { N_("Terminal under the panels"), "win.shell" },
  { N_("Terminal in a window of its own"), "win.terminal" },
  { N_("Preferences"), "app.preferences" },
  { N_("These shortcuts"), "win.shortcuts" },
  { N_("Quit"), "app.quit" },
};

typedef struct {
  GtkWidget *window;
  GtkWidget *sought;
  GtkWidget *list;
  GtkWidget *stack;
} View;

/* Without case, and without accents: "qualità" is found by "qualita". */
static gchar *
comparable (const gchar *text)
{
  gchar   *folded = g_utf8_casefold (text, -1);
  gchar   *apart = g_utf8_normalize (folded, -1, G_NORMALIZE_ALL);
  GString *plain = g_string_new (NULL);
  gchar   *p;

  for (p = apart; *p != '\0'; p = g_utf8_next_char (p))
    if (!g_unichar_ismark (g_utf8_get_char (p)))
      g_string_append_unichar (plain, g_utf8_get_char (p));
  g_free (apart);
  g_free (folded);
  return g_string_free (plain, FALSE);
}

/* Every word sought is in the row, whatever the order. */
static gboolean
is_shown (GtkListBoxRow *row, gpointer data)
{
  View        *v = data;
  const gchar *text = g_object_get_data (G_OBJECT (row), "text");
  gchar       *sought = comparable (gtk_entry_get_text (GTK_ENTRY (v->sought)));
  gchar      **words = g_strsplit_set (sought, " ", -1);
  gboolean     shown = TRUE;
  guint        i;

  for (i = 0; words[i] != NULL && shown; i++)
    shown = strstr (text, words[i]) != NULL;
  g_strfreev (words);
  g_free (sought);
  return shown;
}

/* The title of a section over its first row, whichever that is now. */
static void
on_header (GtkListBoxRow *row, GtkListBoxRow *before, gpointer data)
{
  const gchar *section = g_object_get_data (G_OBJECT (row), "section");
  GtkWidget   *title;

  if (before != NULL &&
      g_object_get_data (G_OBJECT (before), "section") == section)
    {
      gtk_list_box_row_set_header (row, NULL);
      return;
    }
  title = gtk_label_new (section);
  gtk_label_set_xalign (GTK_LABEL (title), 0.0);
  gtk_style_context_add_class (gtk_widget_get_style_context (title),
                               "mc-keys-section");
  gtk_widget_show (title);
  gtk_list_box_row_set_header (row, title);
}

static void
add_key (GtkWidget *box, GString *text, const gchar *accel)
{
  guint           keyval;
  GdkModifierType mods;
  gchar          *name;
  GtkWidget      *cap;

  gtk_accelerator_parse (accel, &keyval, &mods);
  /* by itself it has no name of its own for GTK */
  name = keyval == GDK_KEY_Alt_L ? g_strdup ("Alt")
                                 : gtk_accelerator_get_label (keyval, mods);
  cap = gtk_label_new (name);
  gtk_style_context_add_class (gtk_widget_get_style_context (cap), "mc-keycap");
  gtk_box_pack_start (GTK_BOX (box), cap, FALSE, FALSE, 0);
  g_string_append_printf (text, " %s", name);
  g_free (name);
}

static GtkWidget *
make_row (GtkApplication *app, const Shortcut *s, const gchar *section)
{
  GtkWidget *row = gtk_list_box_row_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *label = gtk_label_new (_(s->label));
  GtkWidget *keys = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 5);
  GString   *text = g_string_new (_(s->label));
  gchar    **accels;
  guint      i;

  g_string_append_printf (text, " %s", section);
  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_box_pack_start (GTK_BOX (box), label, TRUE, TRUE, 0);
  if (s->action != NULL)
    {
      accels = gtk_application_get_accels_for_action (app, s->action);
      for (i = 0; accels[i] != NULL; i++)
        if (strstr (accels[i], "KP_") == NULL)
          add_key (keys, text, accels[i]);
      g_strfreev (accels);
    }
  if (s->keys != NULL)
    {
      accels = g_strsplit (s->keys, "|", -1);
      for (i = 0; accels[i] != NULL; i++)
        add_key (keys, text, accels[i]);
      g_strfreev (accels);
    }
  gtk_box_pack_end (GTK_BOX (box), keys, FALSE, FALSE, 0);
  gtk_container_add (GTK_CONTAINER (row), box);
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), FALSE);
  gtk_list_box_row_set_selectable (GTK_LIST_BOX_ROW (row), FALSE);
  g_object_set_data (G_OBJECT (row), "section", (gpointer) section);
  g_object_set_data_full (G_OBJECT (row), "text", comparable (text->str),
                          g_free);
  g_string_free (text, TRUE);
  return row;
}

static void
on_sought (GtkEditable *entry, gpointer data)
{
  View    *v = data;
  GList   *rows = gtk_container_get_children (GTK_CONTAINER (v->list)), *l;
  gboolean any = FALSE;

  gtk_list_box_invalidate_filter (GTK_LIST_BOX (v->list));
  for (l = rows; l != NULL && !any; l = l->next)
    any = is_shown (l->data, v);
  g_list_free (rows);
  gtk_stack_set_visible_child_name (GTK_STACK (v->stack),
                                    any ? "list" : "none");
}

static gboolean
on_key (GtkWidget *window, GdkEventKey *event, gpointer data)
{
  if (event->keyval != GDK_KEY_Escape)
    return FALSE;
  gtk_widget_destroy (window);
  return TRUE;
}

static void
on_destroy (GtkWidget *window, gpointer data)
{
  g_object_set_data (G_OBJECT (data), "mc-shortcuts", NULL);
}

gboolean
mc_shortcuts_has (const gchar *action)
{
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (shortcuts); i++)
    if (g_strcmp0 (shortcuts[i].action, action) == 0)
      return TRUE;
  return FALSE;
}

void
mc_shortcuts_show (GtkWindow *parent)
{
  GtkApplication *app = gtk_window_get_application (parent);
  GtkWidget      *there = g_object_get_data (G_OBJECT (parent), "mc-shortcuts");
  GtkWidget      *box, *head, *scroller;
  const gchar    *section = NULL;
  View           *v;
  gsize           i;

  if (there != NULL)
    {
      gtk_window_present (GTK_WINDOW (there));
      return;
    }
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  head = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  scroller = gtk_scrolled_window_new (NULL, NULL);
  v = g_new0 (View, 1);
  v->window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  gtk_widget_set_name (v->window, "shortcuts-window");
  gtk_window_set_title (GTK_WINDOW (v->window), _("Keyboard Shortcuts"));
  gtk_window_set_transient_for (GTK_WINDOW (v->window), parent);
  gtk_window_set_destroy_with_parent (GTK_WINDOW (v->window), TRUE);
  gtk_window_set_position (GTK_WINDOW (v->window),
                           GTK_WIN_POS_CENTER_ON_PARENT);
  gtk_window_set_default_size (GTK_WINDOW (v->window), 560, 620);

  gtk_style_context_add_class (gtk_widget_get_style_context (head),
                               "mc-find-head");
  v->sought = gtk_entry_new ();
  gtk_widget_set_name (v->sought, "shortcuts-sought");
  gtk_entry_set_icon_from_icon_name (GTK_ENTRY (v->sought),
                                     GTK_ENTRY_ICON_PRIMARY,
                                     "edit-find-symbolic");
  gtk_entry_set_icon_activatable (GTK_ENTRY (v->sought),
                                  GTK_ENTRY_ICON_PRIMARY, FALSE);
  gtk_entry_set_placeholder_text (GTK_ENTRY (v->sought),
                                  _("What you want to do, or a key"));
  gtk_box_pack_start (GTK_BOX (head), v->sought, FALSE, FALSE, 0);

  v->list = gtk_list_box_new ();
  gtk_widget_set_name (v->list, "shortcuts-list");
  for (i = 0; i < G_N_ELEMENTS (shortcuts); i++)
    /* a title has the keys of none, and a way to say what has no key: the
     * letters typed in a panel */
    if (shortcuts[i].action == NULL && shortcuts[i].keys == NULL &&
        strchr (shortcuts[i].label, ':') == NULL)
      section = _(shortcuts[i].label);
    else
      gtk_container_add (GTK_CONTAINER (v->list),
                         make_row (app, &shortcuts[i], section));
  gtk_list_box_set_header_func (GTK_LIST_BOX (v->list), on_header, NULL, NULL);
  gtk_list_box_set_filter_func (GTK_LIST_BOX (v->list), is_shown, v, NULL);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add (GTK_CONTAINER (scroller), v->list);
  v->stack = gtk_stack_new ();
  gtk_widget_set_name (v->stack, "shortcuts-stack");
  gtk_stack_add_named (GTK_STACK (v->stack), scroller, "list");
  gtk_stack_add_named (GTK_STACK (v->stack),
                       gtk_label_new (_("No shortcut for that")), "none");
  gtk_box_pack_start (GTK_BOX (box), head, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), v->stack, TRUE, TRUE, 0);
  gtk_container_add (GTK_CONTAINER (v->window), box);

  g_signal_connect (v->sought, "changed", G_CALLBACK (on_sought), v);
  g_signal_connect (v->window, "key-press-event", G_CALLBACK (on_key), NULL);
  g_signal_connect (v->window, "destroy", G_CALLBACK (on_destroy), parent);
  g_object_set_data_full (G_OBJECT (v->window), "view", v, g_free);
  g_object_set_data (G_OBJECT (parent), "mc-shortcuts", v->window);
  gtk_widget_show_all (v->window);
  gtk_widget_grab_focus (v->sought);
}
