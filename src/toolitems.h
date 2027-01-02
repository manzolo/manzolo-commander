/* toolitems.h - the buttons of the toolbar: which there are, in which order,
 * and which of them one has chosen to see. */
#pragma once

#include <gtk/gtk.h>

typedef enum {
  TOOLS_GO,
  TOOLS_FILES,
  TOOLS_FIND,
  TOOLS_VIEW,                   /* at the right end, apart */
  N_TOOL_GROUPS
} ToolGroup;

typedef struct {
  const gchar *icon;            /* its drawing, and its name in the settings */
  ToolGroup    group;
  gboolean     usual;           /* there until one chooses otherwise */
  const gchar *action;
  gboolean     toggle;
  const gchar *name;            /* not translated, as `tip` */
  const gchar *tip;
} ToolItem;

extern const ToolItem tool_items[];
extern const gsize    n_tool_items;

/* Not translated. */
const gchar *tool_group_title (ToolGroup group);

gboolean tool_item_shown (const ToolItem *item);

/* Shows or hides one, in the settings; the window hears nothing. */
void     tool_item_show  (const ToolItem *item, gboolean show);

/* Back to the usual ones. */
void     tool_items_restore (void);

/* The bars that can be hidden, and the way to choose the buttons: a part of
 * the View menu, and the right button on the toolbar. */
GMenuModel *tool_bars_menu (void);
