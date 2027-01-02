/* toolitems.c - the buttons of the toolbar. See toolitems.h. */
#include "toolitems.h"

#include "i18n.h"
#include "settings.h"

/* What the function keys at the bottom do is not here as well unless one
 * asks for it: the same command twice in sight says nothing more. */
const ToolItem tool_items[] = {
  { "back", TOOLS_GO, TRUE, "win.go-back", FALSE, N_ ("Back"),
    N_ ("Back (Alt+Left)") },
  { "forward", TOOLS_GO, TRUE, "win.go-forward", FALSE, N_ ("Forward"),
    N_ ("Forward (Alt+Right)") },
  { "up", TOOLS_GO, TRUE, "win.go-up", FALSE, N_ ("Folder Above"),
    N_ ("The folder above (Alt+Up)") },
  { "home", TOOLS_GO, FALSE, "win.go-home", FALSE, N_ ("Home Folder"),
    N_ ("Home folder (Alt+Home)") },
  { "refresh", TOOLS_GO, TRUE, "win.refresh", FALSE, N_ ("Refresh"),
    N_ ("Refresh (Ctrl+R)") },

  { "copy", TOOLS_FILES, FALSE, "win.copy", FALSE, N_ ("Copy"),
    N_ ("Copy to the other panel (F5)") },
  { "move", TOOLS_FILES, FALSE, "win.move", FALSE, N_ ("Move"),
    N_ ("Move to the other panel (F6)") },
  { "new-folder", TOOLS_FILES, FALSE, "win.make-directory", FALSE,
    N_ ("New Folder"), N_ ("New folder (F7)") },
  { "rename", TOOLS_FILES, FALSE, "win.rename", FALSE, N_ ("Rename"),
    N_ ("Rename (F2)") },
  { "delete", TOOLS_FILES, FALSE, "win.delete", FALSE, N_ ("Wastebasket"),
    N_ ("Move to Wastebasket (F8; Shift+F8 deletes for good)") },
  { "open", TOOLS_FILES, FALSE, "win.view", FALSE, N_ ("Open"),
    N_ ("Open (F3)") },
  { "edit", TOOLS_FILES, FALSE, "win.edit", FALSE, N_ ("Edit"),
    N_ ("Edit (F4)") },

  { "find", TOOLS_FIND, TRUE, "win.find", FALSE, N_ ("Find Files"),
    N_ ("Find files (Alt+F7)") },
  { "bookmark", TOOLS_FIND, FALSE, "win.add-bookmark", FALSE,
    N_ ("Bookmark This Folder"), N_ ("Bookmark this folder (Ctrl+D)") },

  { "hidden", TOOLS_VIEW, TRUE, "app.show-hidden", TRUE, N_ ("Hidden Files"),
    N_ ("Hidden files (Ctrl+H)") },
  { "single-panel", TOOLS_VIEW, TRUE, "app.single-panel", TRUE,
    N_ ("One Panel"), N_ ("One panel, with the places at its side (Ctrl+P)") },
  { "large-icons", TOOLS_VIEW, TRUE, "app.icons-view", TRUE,
    N_ ("Large Icons"), N_ ("Large icons, not the list (Ctrl+I)") },
  { "preview-side", TOOLS_VIEW, TRUE, "app.preview", TRUE,
    N_ ("Side Preview"), N_ ("Side preview (F9)") },
  { "swap", TOOLS_VIEW, FALSE, "win.swap", FALSE, N_ ("Swap Panels"),
    N_ ("Swap the panels (Ctrl+U)") },
  { "terminal", TOOLS_VIEW, TRUE, "win.shell", TRUE, N_ ("Terminal"),
    N_ ("Terminal under the panels (F12; Shift+F12 opens one "
        "of its own)") },
};
const gsize n_tool_items = G_N_ELEMENTS (tool_items);

const gchar *
tool_group_title (ToolGroup group)
{
  static const gchar *const titles[N_TOOL_GROUPS] = {
    N_ ("Going round"), N_ ("Files"), N_ ("Finding"),
    N_ ("What one sees"),
  };

  return titles[group];
}

gboolean
tool_item_shown (const ToolItem *item)
{
  gchar **chosen = settings_get ()->toolbar;

  return chosen == NULL
             ? item->usual
             : g_strv_contains ((const gchar *const *) chosen, item->icon);
}

void
tool_item_show (const ToolItem *item, gboolean show)
{
  GPtrArray *now = g_ptr_array_new ();
  gboolean   usual = TRUE;
  gsize      i;

  for (i = 0; i < n_tool_items; i++)
    {
      const ToolItem *other = &tool_items[i];
      gboolean        on = other == item ? show : tool_item_shown (other);

      if (on)
        g_ptr_array_add (now, g_strdup (other->icon));
      usual &= on == other->usual;
    }
  g_ptr_array_add (now, NULL);
  tool_items_restore ();
  if (usual)
    g_strfreev ((gchar **) g_ptr_array_free (now, FALSE));
  else
    settings_get ()->toolbar = (gchar **) g_ptr_array_free (now, FALSE);
}

void
tool_items_restore (void)
{
  g_clear_pointer (&settings_get ()->toolbar, g_strfreev);
}

GMenuModel *
tool_bars_menu (void)
{
  GMenu *menu = g_menu_new ();
  GMenu *bars = g_menu_new ();
  GMenu *choose = g_menu_new ();

  g_menu_append (bars, _("Book_marks Bar"), "app.bookmark-bar");
  g_menu_append (bars, _("Dis_ks Bar"), "app.drive-bar");
  g_menu_append (bars, _("Function Ke_ys Bar"), "app.key-bar");
  g_menu_append (bars, _("Activity _Log"), "app.activity-log");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (bars));
  g_menu_append (choose, _("_Toolbar Buttons…"), "app.toolbar-buttons");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (choose));
  g_object_unref (bars);
  g_object_unref (choose);
  return G_MENU_MODEL (menu);
}
