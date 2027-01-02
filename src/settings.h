/* settings.h - the few preferences kept between runs. */
#ifndef MANZOLO_COMMANDER_SETTINGS_H
#define MANZOLO_COMMANDER_SETTINGS_H

#include <glib.h>

#define SETTINGS_DEFAULT_EDITOR "manzolo-notepad"

typedef struct {
  gchar   *language;      /* "it"; NULL or "en": English */
  gboolean show_hidden;
  gboolean dark_theme;
  gboolean preview;       /* the preview pane (F9) */
  gboolean activity_log;  /* session history strip, off by default */
  gboolean preview_box;   /* the preview below both panels (Shift+F9) */
  gint     preview_box_height;
  gboolean manzolo_icons; /* the Manzolo icon theme, not the desktop's */
  const gchar *colours;   /* the id of one of mc_accents, never NULL */
  gchar  **toolbar;       /* the buttons chosen; NULL: the usual ones */
  gboolean key_bar;       /* F2 to F12 at the bottom */
  gboolean bookmark_bar;  /* the bookmarks under the toolbar */
  gboolean drive_bar;     /* the disks, after the bookmarks */
  gboolean single_panel;  /* one panel, bookmarks and disks in a column */
  gboolean icons_view;    /* that one panel as large icons, not as a list */
  gint     icon_size;     /* of those icons: 48, 64, 96 or 128 */
  const gchar *dates;     /* the id of one of mc_date_styles, never NULL */
  gint     places_width;  /* of that column */
  gboolean column_ext;    /* the panels' columns besides the name */
  gboolean column_size;
  gboolean column_date;
  gboolean column_mode;
  gint     width;         /* window size, pixels */
  gint     height;
  gchar   *left;          /* the folder of each panel, as a URI; may be NULL */
  gchar   *right;
  gchar  **left_tabs;     /* all the tabs of each panel; NULL: only one */
  gchar  **right_tabs;
  gchar  **closed_disks;  /* the disks shown without their parts, by name */
  gint     left_tab;      /* and which one is in front */
  gint     right_tab;
  gchar   *editor;        /* the program F4 starts */
  gchar   *terminal;      /* the command of F12; NULL: the desktop's */
} Settings;

/* The settings of the running application. */
Settings *settings_get (void);

void settings_set_defaults (Settings *settings);
/* Frees the strings: the struct itself belongs to the caller. */
void settings_clear (Settings *settings);

/* A missing or damaged file is not an error: the defaults stay, and values
 * out of range are brought back in. */
void     settings_load_from (Settings *settings, const gchar *path);
gboolean settings_save_to   (const Settings *settings, const gchar *path);

/* ~/.config/manzolo-commander/settings.ini; free with g_free(). */
gchar *settings_default_path (void);

#endif
