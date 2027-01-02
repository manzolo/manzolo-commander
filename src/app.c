/* app.c - the application: its actions, its menu bar and its shortcuts. */
#include "app.h"
#include "accents.h"
#include "dates.h"

#include <string.h>

#include "i18n.h"
#include "plugin.h"
#include "localcopy.h"
#include "preview.h"
#include "remote.h"
#include "preferences.h"
#include "settings.h"
#include "toolitems.h"
#include "panel.h"
#include "vfs.h"
#include "window.h"
#include "filemanager1.h"

#ifndef APP_ID
#define APP_ID "it.manzolo.Commander"
#endif
#ifndef APP_VERSION
#define APP_VERSION "dev"
#endif

/* Depth belongs to the containers, never individual file rows. Theme colours
 * keep the same quiet relief in light and dark, with either icon set. */
static const gchar STYLE[] =
    /* The look is Total Commander's, in today's flat manner: two square panels
     * side by side, nothing wasted around them; over each list the room left on
     * its disk and the path on a strip; thin column titles, close rows; under
     * the window a bar of function keys.
     * One colour in several strengths tells the sections apart, with no gaps
     * between them: the menu and the function keys the deepest, the toolbar
     * nearly white, then bookmarks, disk, path, titles: the steps of the
     * ground tell them apart, with hardly a line between them. The full
     * colour is only in small things: the bar beside the cursor and beside
     * the bookmark one is in, the line under the path where the keyboard
     * is. See accents.c for which colour. */
    /* A colour nothing draws with: a list whose own style does not
     * change keeps the old one for its selected rows, and an image is not told
     * to be painted again. This way both follow a change of the accent. */
    ".mc-panel treeview.view, .mc-toolbar image, .mc-sheet image { "
    "  -gtk-secondary-caret-color: @theme_selected_bg_color; }"
    "menubar { background-image: none; box-shadow: none; border: none; "
    "  background-color: mix(@theme_bg_color, @theme_selected_bg_color, 0.32); }"
    ".mc-panel { margin: 0; padding: 0; border-radius: 0; "
    "  background-color: @theme_base_color; "
    "  border: none; }"
    /* a theme (Yaru) fades the names of a window that is not in front, and
     * not the other columns: what one looks for would be the hardest to read */
    ".mc-panel treeview.view:backdrop { color: @theme_fg_color; }"
    /* the disk of the folder: free room, and a meter */
    /* the tabs, over all of it: the one in front goes with the panel below */
    ".mc-tabs { background-color: alpha(@theme_fg_color, 0.06); }"
    ".mc-tab { padding: 0 2px 0 10px; min-height: 25px; font-size: 0.92em; "
    "  border-right: 1px solid alpha(@theme_fg_color, 0.14); }"
    ".mc-tab.mc-front { font-weight: 600; background-color: @theme_base_color; "
    "  box-shadow: inset 0 2px @theme_selected_bg_color; }"
    ".mc-tabs button { min-width: 18px; min-height: 18px; padding: 0 2px; "
    "  margin: 2px 1px; opacity: 0.55; }"
    ".mc-tabs button:hover { opacity: 1; }"
    ".mc-disk { padding: 3px 8px; font-size: 0.88em; "
    "  color: alpha(@theme_fg_color, 0.78); "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.10); }"
    ".mc-disk levelbar trough { padding: 0; border: none; border-radius: 3px; "
    "  min-height: 6px; background-image: none; "
    "  background-color: alpha(@theme_fg_color, 0.14); }"
    ".mc-disk levelbar block { min-height: 6px; border: none; border-radius: 3px; "
    "  background-image: none; }"
    ".mc-disk levelbar block.filled { background-color: @theme_selected_bg_color; }"
    ".mc-disk.mc-full levelbar block.filled { background-color: @error_color; }"
    ".mc-disk levelbar block.empty { background-color: transparent; }"
    /* the path: a strip, with a line under it and its last folder in the
     * accent where the keyboard is; its folders are buttons, or it is a
     * field to type in */
    ".mc-path { padding: 0 0 0 8px; min-height: 26px; font-weight: 600; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.16); "
    "  color: alpha(@theme_fg_color, 0.80); }"
    ".mc-panel.mc-active .mc-path { color: @theme_fg_color; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.26); "
    "  box-shadow: inset 0 -2px @theme_selected_bg_color; }"
    ".mc-panel.mc-active .mc-path button.mc-path-here { "
    "  color: mix(@theme_selected_bg_color, @theme_fg_color, 0.45); }"
    ".mc-panel .mc-path.mc-typing { color: @theme_fg_color; "
    "  background-color: @theme_base_color; "
    "  box-shadow: inset 0 -2px @theme_selected_bg_color; }"
    ".mc-path > image { margin-right: 4px; opacity: 0.7; }"
    ".mc-panel .mc-path scrolledwindow, .mc-panel .mc-path viewport { "
    "  background-color: transparent; border: none; }"
    ".mc-path entry { margin: 0; padding: 0 4px; min-height: 24px; "
    "  border: none; border-radius: 0; background-image: none; box-shadow: none; "
    "  background-color: transparent; color: @theme_fg_color; "
    "  caret-color: @theme_fg_color; }"
    ".mc-path button { margin: 0; padding: 0 4px; min-height: 22px; "
    "  min-width: 8px; border: none; border-radius: 4px; box-shadow: none; "
    "  text-shadow: none; -gtk-icon-shadow: none; background-image: none; "
    "  background-color: transparent; color: inherit; font-weight: 600; }"
    ".mc-path button:hover { background-color: alpha(currentColor, 0.20); }"
    ".mc-path button:active { background-color: alpha(currentColor, 0.32); }"
    ".mc-path > button { border-radius: 0; padding: 0 6px; }"
    ".mc-path-separator { opacity: 0.55; }"
    ".mc-places list, .mc-places scrolledwindow { background-color: transparent; }"
    ".mc-places row { padding: 4px 8px; border-radius: 4px; }"
    ".mc-places row:selected .dim-label { opacity: 0.85; }"
    ".mc-places row:selected { color: @theme_selected_fg_color; "
    "  background-image: none; "
    "  background-color: @theme_selected_bg_color; }"
    ".mc-place-title { padding: 8px 8px 3px; font-size: 0.85em; "
    "  font-weight: 600; color: alpha(@theme_fg_color, 0.70); }"
    /* column titles: a thin ruled band */
    ".mc-panel treeview header button { background-image: none; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.05); "
    "  box-shadow: none; border: none; border-radius: 0; "
    "  border-right: 1px solid transparent; "
    "  border-bottom: 1px solid alpha(@theme_fg_color, 0.10); "
    "  padding: 2px 8px; color: alpha(@theme_fg_color, 0.78); "
    "  font-size: 0.88em; font-weight: 600; }"
    ".mc-panel treeview header button:last-child { border-right: none; }"
    ".mc-panel treeview header button:hover { color: @theme_fg_color; "
    "  border-right-color: alpha(@theme_fg_color, 0.18); "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.14); }"
    ".mc-panel:not(.mc-active) treeview.view:selected { "
    "  background-color: alpha(@theme_selected_bg_color, 0.07); "
    "  color: @theme_fg_color; }"
    ".mc-panel.mc-active treeview.view:selected { "
    "  background-color: alpha(@theme_selected_bg_color, 0.30); "
    "  color: @theme_fg_color; }"
    /* the large icons: the cursor as in the list */
    ".mc-panel:not(.mc-active) iconview.view:selected { "
    "  background-color: alpha(@theme_selected_bg_color, 0.16); "
    "  color: @theme_fg_color; border-radius: 4px; }"
    ".mc-panel.mc-active iconview.view:selected { "
    "  background-color: alpha(@theme_selected_bg_color, 0.34); "
    "  color: @theme_fg_color; border-radius: 4px; }"
    ".mc-panel scrolledwindow { background-color: @theme_base_color; }"
    /* Ctrl+F: the field between the list and that line */
    ".mc-filter { background-color: @theme_base_color; "
    "  border-top: 1px solid alpha(@theme_selected_bg_color, 0.35); }"
    ".mc-filter entry { border: none; border-radius: 0; min-height: 26px; "
    "  background-image: none; background-color: transparent; "
    "  box-shadow: inset 0 -2px @theme_selected_bg_color; }"
    ".mc-filter button { min-width: 24px; min-height: 22px; padding: 0 4px; }"
    /* the line under the list: what is marked, out of what there is */
    ".mc-status { padding: 3px 8px; font-size: 0.88em; "
    "  color: alpha(@theme_fg_color, 0.78); "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.10); "
    "  border: none; }"
    "#panels > separator, #bars > separator { background: none; "
    "  min-width: 2px; }"
    "#panels > separator:hover { background-color: "
    "  alpha(@theme_selected_bg_color, 0.35); }"
    ".mc-inset { padding: 5px 8px; border-radius: 4px; "
    "  background-color: alpha(@theme_fg_color, 0.04); "
    "  border: 1px solid alpha(@theme_fg_color, 0.10); }"
    ".mc-preview-frame { margin: 0; padding: 0; border-radius: 0; "
    "  background-color: @theme_base_color; "
    "  border: 1px solid alpha(@theme_fg_color, 0.10); }"
    ".mc-preview-frame > border { border: none; }"
    /* the terminal under the panels: a dark well, whatever the theme (the
     * ground is the page of shellpane.c) */
    "#shell-box { padding: 0; }"
    "#shell-well { background-color: #1c1c1f; padding: 6px 4px 6px 8px; "
    "  border-top: 1px solid alpha(@theme_selected_bg_color, 0.55); }"
    "#shell-close { color: #dedede; min-width: 20px; min-height: 20px; "
    "  padding: 1px; border-radius: 4px; }"
    "#shell-close:hover { background: rgba(255, 255, 255, 0.18); }"
    "#shell-well scrollbar, #shell-well scrollbar trough { "
    "  background: transparent; border: none; }"
    "#shell-well scrollbar slider { background-color: rgba(255, 255, 255, 0.28); }"
    "#shell-well scrollbar slider:hover { "
    "  background-color: rgba(255, 255, 255, 0.45); }"
    /* bookmarks over the left panel, disks over the right one: flat entries of
     * one strip, ruled like the column titles */
    "#bars { padding: 0; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.30); }"
    "#bookmark-strip, #drive-strip { margin: 0; padding: 0; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.30); }"
    ".mc-bookmarks { padding: 0; }"
    ".mc-bookmarks button { padding: 3px 11px 3px 8px; margin: 0; "
    "  min-height: 22px; border-radius: 0; background-image: none; "
    "  background-color: transparent; border: none; "
    "  border-right: 1px solid alpha(@theme_selected_bg_color, 0.35); "
    "  box-shadow: none; font-size: 0.92em; "
    "  color: alpha(@theme_fg_color, 0.88); }"
    ".mc-bookmarks button image { margin-right: 2px; }"
    ".mc-bookmarks button:hover { color: @theme_fg_color; "
    "  background-color: alpha(@theme_selected_bg_color, 0.25); }"
    ".mc-bookmarks button:active { "
    "  background-color: alpha(@theme_selected_bg_color, 0.40); }"
    /* one panel: the same bookmarks and disks, in a column at its left */
    "#places, #places viewport { "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.16); }"
    "#places { border: none; }"
    ".mc-places { padding: 4px 8px 10px 8px; }"
    ".mc-places button { padding: 5px 8px; margin: 1px 0; min-height: 22px; "
    "  border-radius: 6px; background-image: none; "
    "  background-color: transparent; border: none; box-shadow: none; "
    "  color: alpha(@theme_fg_color, 0.90); }"
    ".mc-places button:hover { color: @theme_fg_color; "
    "  background-color: alpha(@theme_selected_bg_color, 0.25); }"
    ".mc-places button:active { "
    "  background-color: alpha(@theme_selected_bg_color, 0.40); }"
    /* the folder the panel is in */
    ".mc-places button.mc-here, .mc-places button.mc-here:hover { "
    "  background-color: alpha(@theme_selected_bg_color, 0.30); "
    "  box-shadow: inset 3px 0 @theme_selected_bg_color; "
    "  color: @theme_fg_color; }"
    /* where the keyboard is */
    ".mc-places button:focus, .mc-places button.mc-here:focus { "
    "  background-color: alpha(@theme_selected_bg_color, 0.40); "
    "  color: @theme_fg_color; outline: 1px solid "
    "  alpha(@theme_fg_color, 0.70); outline-offset: -1px; "
    "  -gtk-outline-radius: 6px; }"
    ".mc-places-title { padding: 10px 8px 4px 8px; font-size: 0.82em; "
    "  color: alpha(@theme_fg_color, 0.60); }"
    ".mc-places separator { margin: 8px 6px 0 6px; min-height: 1px; "
    "  background-color: alpha(@theme_fg_color, 0.12); }"
    ".mc-place-strong { font-weight: bold; }"
    ".mc-place-caption { font-size: 0.80em; opacity: 0.65; }"
    ".mc-place-dot { font-size: 0.65em; padding-top: 4px; opacity: 0.75; }"
    ".mc-places button.mc-off .mc-place-strong { font-weight: normal; "
    "  opacity: 0.70; }"
    ".mc-places button.mc-off .mc-place-dot { opacity: 0.45; }"
    ".mc-places progressbar { margin: 4px 0 3px 0; }"
    ".mc-places progressbar trough { min-height: 3px; border: none; "
    "  border-radius: 2px; background-color: alpha(@theme_fg_color, 0.16); }"
    ".mc-places progressbar progress { min-height: 3px; border: none; "
    "  border-radius: 2px; background-image: none; "
    "  background-color: mix(@theme_selected_bg_color, @theme_fg_color, 0.25); }"
    ".mc-places progressbar.mc-full progress { "
    "  background-color: @warning_color; }"
    /* a disk with several parts, as one thing */
    /* no frame around it: its name on a light band, its parts a step in */
    ".mc-disk-card { margin: 3px 0 0 0; }"
    ".mc-disk-card-head { padding: 0 4px 0 0; border-radius: 6px; "
    "  background-color: alpha(@theme_fg_color, 0.07); }"
    ".mc-places .mc-disk-card-head > button#disk-toggle { margin: 0; }"
    ".mc-disk-arrow { opacity: 0.55; }"
    ".mc-disk-card > button, .mc-disk-card > overlay > button:first-child { "
    "  margin-left: 24px; }"
    ".mc-places button.mc-unmount { padding: 2px 4px; margin: 4px 4px 0 0; "
    "  min-height: 0; min-width: 0; border-radius: 5px; }"
    ".mc-places button.mc-eject { padding: 2px 4px; margin: 0; min-height: 0; "
    "  min-width: 0; border-radius: 5px; }"
    ".mc-drive-group { margin: 1px 3px; border-radius: 5px; "
    "  border: 1px solid alpha(@theme_selected_bg_color, 0.45); }"
    ".mc-drive-group-name { padding: 0 2px 0 7px; font-size: 0.80em; "
    "  font-style: italic; color: alpha(@theme_fg_color, 0.65); }"
    ".mc-places progressbar trough, .mc-places progressbar progress { "
    "  min-height: 3px; }"
    ".mc-bar-arrow { min-width: 26px; min-height: 22px; padding: 0; "
    "  margin: 0; border-radius: 4px; opacity: 0.75; }"
    ".mc-bar-arrow:hover { opacity: 1; "
    "  background-color: alpha(@theme_fg_color, 0.08); }"
    ".mc-bar-arrow:disabled { opacity: 0.25; }"
    /* the function keys: one bar as wide as the window */
    ".mc-keybar { padding: 0; "
    "  background-color: mix(@theme_bg_color, @theme_selected_bg_color, 0.32); "
    "  border: none; }"
    ".mc-keybar button { padding: 5px 4px; margin: 0; border-radius: 0; "
    "  background-image: none; background-color: transparent; "
    "  border: none; box-shadow: none; }"
    ".mc-keybar button:hover { "
    "  background-color: alpha(@theme_selected_bg_color, 0.25); }"
    ".mc-keybar button:active { "
    "  background-color: alpha(@theme_selected_bg_color, 0.30); }"
    ".mc-keybar button:disabled label { color: alpha(@theme_fg_color, 0.40); }"
    ".mc-keybar.mc-stacked button { padding: 2px 2px; }"
    ".mc-keybar.mc-stacked .mc-key { font-size: 0.85em; }"
    ".mc-key { font-weight: bold; "
    "  color: mix(@theme_selected_bg_color, @theme_fg_color, 0.45); }"
    ".mc-activity { margin: 0; padding: 2px 3px 3px; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.20); }"
    ".mc-activity > box > button { padding: 2px 8px 2px 4px; border-radius: 4px; "
    "  background-image: none; background-color: transparent; "
    "  border: 1px solid transparent; box-shadow: none; "
    "  color: alpha(@theme_fg_color, 0.75); }"
    ".mc-activity > box > button:hover { color: @theme_fg_color; "
    "  background-color: alpha(@theme_fg_color, 0.06); }"
    ".mc-activity > box > button:checked { color: @theme_fg_color; "
    "  background-color: alpha(@theme_fg_color, 0.08); }"
    ".mc-log { border-radius: 0; background-color: @theme_base_color; "
    "  border: 1px solid alpha(@theme_fg_color, 0.20); }"
    ".mc-log textview, .mc-log textview text { "
    "  background-color: transparent; }"
    ".mc-log textview { padding: 6px 10px; }"
    "#activity-latest { color: alpha(@theme_fg_color, 0.70); }"
    "#activity-latest.mc-error, .mc-activity image.mc-error { "
    "  color: @error_color; }"
    ".mc-error { color: @error_color; }"
    ".mc-toolbar { padding: 3px; background-image: none; box-shadow: none; "
    "  border: none; "
    "  border-bottom: 1px solid alpha(@theme_selected_bg_color, 0.40); "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.09); }"
    ".mc-toolbar toolbutton > button { padding: 3px 5px; border-radius: 4px; "
    "  border: 1px solid transparent; background-image: none; box-shadow: none; }"
    ".mc-toolbar toolbutton > button:hover { "
    "  background-color: alpha(@theme_fg_color, 0.07); "
    "  border-color: alpha(@theme_fg_color, 0.14); }"
    ".mc-toolbar toolbutton > button:disabled image { opacity: 0.30; }"
    ".mc-toolbar toolbutton > button:checked { "
    "  background-color: alpha(@theme_selected_bg_color, 0.16); "
    "  border-color: alpha(@theme_selected_bg_color, 0.45); }"
    /* the preview box: a header with the file's name */
    ".mc-preview { padding: 8px; }"
    ".mc-preview-head { padding: 2px 4px 2px 8px; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.20); }"
    /* a question over the panels: a sheet that hangs from the toolbar */
    ".mc-veil { background-color: alpha(@theme_base_color, 0.55); }"
    ".mc-sheet { margin: 0 40px 44px; border-radius: 0 0 9px 9px; "
    "  color: @theme_fg_color; background-color: @theme_base_color; "
    "  border: 1px solid alpha(@theme_selected_bg_color, 0.60); "
    "  border-top: 3px solid @theme_selected_bg_color; "
    "  box-shadow: 0 5px 16px alpha(black, 0.28); }"
    ".mc-sheet-head { padding: 10px 16px; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.18); }"
    ".mc-sheet-title { font-weight: 700; font-size: 1.06em; }"
    ".mc-sheet-detail, .mc-sheet-label { font-size: 0.90em; "
    "  color: alpha(@theme_fg_color, 0.72); }"
    ".mc-sheet-detail.mc-error { color: @error_color; }"
    ".mc-sheet-body { padding: 10px 16px 2px; }"
    ".mc-sheet-body > .mc-sheet-label { margin: 4px 0 3px; }"
    ".mc-sheet-body > entry, .mc-sheet .mc-path { min-height: 32px; "
    "  margin-bottom: 8px; border-radius: 5px; background-image: none; "
    "  background-color: @theme_base_color; color: @theme_fg_color; "
    "  box-shadow: none; font-weight: 400; "
    "  border: 1px solid alpha(@theme_selected_bg_color, 0.50); }"
    ".mc-sheet-body > entry, .mc-sheet entry { padding: 0 9px; }"
    /* a password, and what else is not straight in the body */
    ".mc-sheet .mc-field { min-height: 32px; margin-bottom: 8px; "
    "  border-radius: 5px; background-image: none; box-shadow: none; "
    "  background-color: @theme_base_color; color: @theme_fg_color; "
    "  border: 1px solid alpha(@theme_selected_bg_color, 0.50); }"
    ".mc-sheet box.mc-field entry { border: none; background: none; "
    "  box-shadow: none; min-height: 32px; color: @theme_fg_color; }"
    ".mc-sheet .mc-field:disabled { opacity: 0.45; }"
    ".mc-sheet .mc-reveal { padding: 0 9px; min-height: 22px; border: none; "
    "  font-size: 0.90em; box-shadow: none; background: none; "
    "  color: @theme_selected_bg_color; }"
    ".mc-sheet .mc-reveal:checked { font-weight: 700; }"
    /* one of a few */
    ".mc-choice { margin-bottom: 5px; }"
    ".mc-choice > button { padding: 5px 4px; background-image: none; "
    "  box-shadow: none; text-shadow: none; color: @theme_fg_color; "
    "  background-color: alpha(@theme_selected_bg_color, 0.06); "
    "  border: 1px solid alpha(@theme_selected_bg_color, 0.30); }"
    ".mc-choice > button:hover { "
    "  background-color: alpha(@theme_selected_bg_color, 0.18); }"
    ".mc-choice > button:checked { font-weight: 700; "
    "  color: @theme_selected_fg_color; border-color: @theme_selected_bg_color; "
    "  background-color: @theme_selected_bg_color; }"
    /* The ring in our colour, not in the one of the system's theme. */
    ".mc-choice > button:focus { "
    "  outline-color: alpha(@theme_selected_bg_color, 0.55); "
    "  box-shadow: 0 0 0 2px alpha(@theme_selected_bg_color, 0.35); }"
    ".mc-sheet-warning { font-size: 0.90em; padding: 7px 10px; "
    "  margin: 2px 0 6px; border-left: 3px solid @warning_color; "
    "  background-color: alpha(@warning_color, 0.14); }"
    ".mc-sheet-body > entry:focus { "
    "  border-color: @theme_selected_bg_color; "
    "  box-shadow: inset 0 0 0 1px @theme_selected_bg_color; }"
    ".mc-sheet-foot { padding: 8px 16px 14px; }"
    ".mc-sheet-foot button { padding: 5px 14px; border-radius: 6px; }"
    /* The program's colour, not the green or blue a theme has for it. */
    ".mc-sheet button.suggested-action { background-image: none; "
    "  background-color: @theme_selected_bg_color; box-shadow: none; "
    "  border-color: @theme_selected_bg_color; text-shadow: none; "
    "  color: @theme_selected_fg_color; }"
    ".mc-sheet button.suggested-action:hover { "
    "  background-color: mix(@theme_selected_bg_color, @theme_fg_color, 0.15); }"
    ".mc-sheet button.suggested-action:focus { "
    "  outline-color: alpha(@theme_selected_fg_color, 0.55); }"
    ".mc-sheet button.suggested-action:disabled { opacity: 0.45; }"
    ".mc-sheet entry selection { color: @theme_selected_fg_color; "
    "  background-color: @theme_selected_bg_color; }"
    ".mc-sheet-key { font-size: 0.78em; opacity: 0.65; }"
    ".mc-chips { margin-bottom: 6px; }"
    ".mc-chips button { padding: 1px 11px; min-height: 22px; "
    "  border: none; border-radius: 12px; "
    "  box-shadow: none; background-image: none; font-size: 0.92em; "
    "  color: @theme_fg_color; "
    "  background-color: alpha(@theme_selected_bg_color, 0.16); }"
    ".mc-chips button:hover { "
    "  background-color: alpha(@theme_selected_bg_color, 0.32); }"
    ".mc-chips button:checked { font-weight: 600; "
    "  color: @theme_selected_fg_color; "
    "  background-color: @theme_selected_bg_color; }"
    ".mc-chips button:disabled { opacity: 0.45; }"
    /* the window that finds files */
    ".mc-find-head { padding: 10px 12px 8px; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.16); }"
    ".mc-find-head entry { min-height: 32px; border-radius: 5px; "
    "  background-image: none; box-shadow: none; "
    "  background-color: @theme_base_color; color: @theme_fg_color; "
    "  border: 1px solid alpha(@theme_selected_bg_color, 0.50); }"
    ".mc-find-head entry:focus { border-color: @theme_selected_bg_color; "
    "  box-shadow: inset 0 0 0 1px @theme_selected_bg_color; }"
    ".mc-find-head entry selection { color: @theme_selected_fg_color; "
    "  background-color: @theme_selected_bg_color; }"
    ".mc-find-head .mc-choice { margin: 0; }"
    ".mc-find-head .mc-choice > button { padding: 5px 12px; }"
    ".mc-find-filters { margin: 0; padding: 7px 12px; "
    "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.06); "
    "  border-bottom: 1px solid alpha(@theme_fg_color, 0.10); }"
    ".mc-find-hint { opacity: 0.55; }"
    /* the window with the keys */
    "#shortcuts-list row { padding: 4px 14px; }"
    "#shortcuts-list row:hover { "
    "  background-color: alpha(@theme_selected_bg_color, 0.07); }"
    ".mc-keys-section { padding: 14px 14px 4px; font-weight: 700; "
    "  font-size: 0.92em; "
    "  color: mix(@theme_selected_bg_color, @theme_fg_color, 0.45); }"
    ".mc-keycap { padding: 1px 8px; min-height: 20px; border-radius: 5px; "
    "  font-size: 0.90em; "
    "  background-color: alpha(@theme_selected_bg_color, 0.14); "
    "  border-bottom: 2px solid alpha(@theme_selected_bg_color, 0.35); }"
    ".mc-find-foot { padding: 6px 12px; }"
    ".mc-find-foot button { padding: 3px 12px; min-height: 22px; }"
    ".mc-preview-title { font-weight: 600; }"
    ".mc-preview-name { color: alpha(@theme_fg_color, 0.70); }"
    ".mc-preview-head button { padding: 0 2px; min-height: 20px; min-width: 20px; }";

static GtkApplication *the_app;

static GtkWidget *
main_window (GtkApplication *app)
{
  GList *windows = gtk_application_get_windows (app);

  return windows != NULL ? GTK_WIDGET (windows->data) : NULL;
}

/* ---- settings ----------------------------------------------------------- */

/* The theme the desktop asked for, before this program changed it. */
static gchar *desktop_theme;
static gchar *desktop_icons;  /* the desktop's icon theme, as found */

/* Is there a GTK3 theme called `name` (Adwaita and HighContrast are built
 * into GTK)? */
static gboolean
gtk_theme_exists (const gchar *name)
{
  const gchar *const *dirs = g_get_system_data_dirs ();
  gchar              *path;
  gboolean            found;

  if (g_str_equal (name, "Adwaita") || g_str_equal (name, "HighContrast"))
    return TRUE;
  path = g_build_filename (g_get_user_data_dir (), "themes", name, "gtk-3.0",
                           NULL);
  found = g_file_test (path, G_FILE_TEST_IS_DIR);
  g_free (path);
  if (!found)
    {
      path = g_build_filename (g_get_home_dir (), ".themes", name, "gtk-3.0",
                               NULL);
      found = g_file_test (path, G_FILE_TEST_IS_DIR);
      g_free (path);
    }
  for (; !found && *dirs != NULL; dirs++)
    {
      path = g_build_filename (*dirs, "themes", name, "gtk-3.0", NULL);
      found = g_file_test (path, G_FILE_TEST_IS_DIR);
      g_free (path);
    }
  return found;
}

/* Is the icon theme `name` installed, for this user or for all? */
static gboolean
icon_theme_installed (const gchar *name)
{
  const gchar *const *dirs = g_get_system_data_dirs ();
  gchar              *path;
  gboolean            found;

  path = g_build_filename (g_get_user_data_dir (), "icons", name,
                           "index.theme", NULL);
  found = g_file_test (path, G_FILE_TEST_EXISTS);
  g_free (path);
  for (; !found && *dirs != NULL; dirs++)
    {
      path = g_build_filename (*dirs, "icons", name, "index.theme", NULL);
      found = g_file_test (path, G_FILE_TEST_EXISTS);
      g_free (path);
    }
  return found;
}

/* Light or dark as the setting says, whatever the desktop's theme: a dark
 * desktop theme ("Yaru-purple-dark") gives way to its light twin
 * ("Yaru-purple"), or to Adwaita if it has none; a light one, to its dark
 * twin, or to GTK's dark variant of it. The icons are the desktop's, or
 * Manzolo (Manzolo-Dark with the dark theme) when chosen and installed. */
static void
apply_dark_theme (void)
{
  GtkSettings *gtk = gtk_settings_get_default ();
  gboolean     dark = settings_get ()->dark_theme;
  gchar       *base, *theme;
  gboolean     prefer_dark = FALSE;

  if (desktop_theme == NULL)
    g_object_get (gtk, "gtk-theme-name", &desktop_theme, NULL);
  if (desktop_theme == NULL)
    desktop_theme = g_strdup ("Adwaita");
  if (desktop_icons == NULL)
    g_object_get (gtk, "gtk-icon-theme-name", &desktop_icons, NULL);

  base = g_strdup (desktop_theme);
  if (g_str_has_suffix (base, "-dark") || g_str_has_suffix (base, "-Dark"))
    base[strlen (base) - 5] = '\0';
  if (!gtk_theme_exists (base))
    {
      g_free (base);
      base = g_strdup ("Adwaita");
    }

  if (!dark)
    theme = g_strdup (base);
  else
    {
      theme = g_strconcat (base, "-dark", NULL);
      if (!gtk_theme_exists (theme))
        {
          g_free (theme);
          theme = g_strdup (base);
          prefer_dark = TRUE;
        }
    }
  g_object_set (gtk, "gtk-theme-name", theme,
                "gtk-application-prefer-dark-theme", prefer_dark, NULL);
  g_free (theme);
  g_free (base);

  {
    const gchar *manzolo = dark ? "Manzolo-Dark" : "Manzolo";
    gboolean     installed = icon_theme_installed (manzolo);
    GAction     *choice = the_app != NULL
                              ? g_action_map_lookup_action (
                                    G_ACTION_MAP (the_app), "manzolo-icons")
                              : NULL;

    /* Offered only when there is something to switch to. */
    if (choice != NULL)
      g_simple_action_set_enabled (G_SIMPLE_ACTION (choice), installed);
    g_object_set (gtk, "gtk-icon-theme-name",
                  installed && settings_get ()->manzolo_icons ? manzolo
                                                              : desktop_icons,
                  NULL);
  }
}

/* The colour of the sections, under the names the theme uses for its own;
 * without it, it is the theme's. */
static void
apply_accent (void)
{
  static GtkCssProvider *css;
  const McAccent        *accent = mc_accent_find (settings_get ()->colours);
  gchar                 *text;
  GdkScreen             *screen = gdk_screen_get_default ();

  if (css != NULL)
    gtk_style_context_remove_provider_for_screen (screen,
                                                  GTK_STYLE_PROVIDER (css));
  g_clear_object (&css);
  if (accent->colour == NULL)
    return;
  css = gtk_css_provider_new ();
  text = g_strdup_printf ("@define-color theme_selected_bg_color %s;"
                          "@define-color theme_selected_fg_color #ffffff;",
                          accent->colour);
  gtk_css_provider_load_from_data (css, text, -1, NULL);
  g_free (text);
  gtk_style_context_add_provider_for_screen (
      screen, GTK_STYLE_PROVIDER (css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

/* The setting behind each check item of the "View" menu. */
static gboolean *
toggle_setting (const gchar *action_name)
{
  Settings *s = settings_get ();

  if (g_str_equal (action_name, "show-hidden"))
    return &s->show_hidden;
  if (g_str_equal (action_name, "dark-theme"))
    return &s->dark_theme;
  if (g_str_equal (action_name, "preview"))
    return &s->preview;
  if (g_str_equal (action_name, "activity-log"))
    return &s->activity_log;
  if (g_str_equal (action_name, "preview-box"))
    return &s->preview_box;
  if (g_str_equal (action_name, "manzolo-icons"))
    return &s->manzolo_icons;
  if (g_str_equal (action_name, "bookmark-bar"))
    return &s->bookmark_bar;
  if (g_str_equal (action_name, "drive-bar"))
    return &s->drive_bar;
  if (g_str_equal (action_name, "key-bar"))
    return &s->key_bar;
  if (g_str_equal (action_name, "single-panel"))
    return &s->single_panel;
  if (g_str_equal (action_name, "icons-view"))
    return &s->icons_view;
  if (g_str_equal (action_name, "column-ext"))
    return &s->column_ext;
  if (g_str_equal (action_name, "column-size"))
    return &s->column_size;
  if (g_str_equal (action_name, "column-modified"))
    return &s->column_date;
  if (g_str_equal (action_name, "column-permissions"))
    return &s->column_mode;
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

static void
on_colours_changed (GSimpleAction *action, GVariant *state,
                    gpointer user_data)
{
  GtkWidget *window = main_window (user_data);

  settings_get ()->colours =
      mc_accent_find (g_variant_get_string (state, NULL))->id;
  g_simple_action_set_state (
      action, g_variant_new_string (settings_get ()->colours));
  apply_accent ();
  if (window != NULL)
    mc_window_apply_settings (window);
}

/* How the panels write the dates. */
static void
on_dates_changed (GSimpleAction *action, GVariant *state, gpointer user_data)
{
  GtkWidget *window = main_window (user_data);

  settings_get ()->dates =
      mc_date_style_find (g_variant_get_string (state, NULL))->id;
  g_simple_action_set_state (
      action, g_variant_new_string (settings_get ()->dates));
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
                              plugin->version, _(plugin->description),
                              plugin->path);
    }
  if (plugins->len == 0)
    g_string_append (text, _("No plugins loaded."));

  dialog = gtk_message_dialog_new (
      GTK_WINDOW (main_window (user_data)),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_INFO,
      GTK_BUTTONS_CLOSE, _("Loaded Plugins"));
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
                         _("A light two-panel file manager, "
                         "extensible with plugins"),
                         "copyright", "© 2026 Andrea Manzi",
                         "license-type", GTK_LICENSE_MIT_X11,
                         "logo-icon-name", APP_ID,
                         NULL);
}

static void setup_menubar (GtkApplication *app);

/* The menu and the window made again, in the language asked for. */
static gboolean
change_language (gpointer user_data)
{
  GtkApplication *app = user_data;
  GAction        *action = g_action_map_lookup_action (G_ACTION_MAP (app),
                                                       "language");
  const gchar    *language = g_object_get_data (G_OBJECT (action), "wanted");
  GtkWidget      *window = main_window (app);
  gboolean        preferences = mc_preferences_are_open ();

  if (g_str_equal (language, mc_language_get ()))
    return G_SOURCE_REMOVE;
  if (window != NULL && !mc_window_can_replace (window))
    {
      mc_preferences_refresh ();    /* not now: the choice goes back */
      return G_SOURCE_REMOVE;
    }
  mc_language_set (language);
  setup_menubar (app);
  if (window != NULL)
    window = mc_window_replace (window);
  g_free (settings_get ()->language);
  settings_get ()->language = g_strdup (language);
  g_simple_action_set_state (G_SIMPLE_ACTION (action),
                             g_variant_new_string (language));
  /* The Preferences went with the window: here they are in the new words. */
  if (preferences && window != NULL)
    mc_preferences_show (app, GTK_WINDOW (window));
  return G_SOURCE_REMOVE;
}

static void
on_preferences (GSimpleAction *action, GVariant *parameter,
                gpointer user_data)
{
  mc_preferences_show (user_data, GTK_WINDOW (main_window (user_data)));
}

/* A moment later: the menu it was chosen from goes with the window. */
static void
on_language_changed (GSimpleAction *action, GVariant *state,
                     gpointer user_data)
{
  const gchar *language = g_variant_get_string (state, NULL);

  if (!mc_language_exists (language))
    return;
  g_object_set_data_full (G_OBJECT (action), "wanted", g_strdup (language),
                          g_free);
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, change_language,
                   g_object_ref (user_data), g_object_unref);
}

static void
on_toolbar_buttons (GSimpleAction *action, GVariant *parameter,
                    gpointer user_data)
{
  mc_preferences_show (user_data, GTK_WINDOW (main_window (user_data)));
  mc_preferences_show_toolbar ();
}

/* The Preferences changed what the window shows. */
static void
on_toolbar_changed (GSimpleAction *action, GVariant *parameter,
                    gpointer user_data)
{
  GtkWidget *window = main_window (user_data);

  if (window != NULL)
    mc_window_apply_settings (window);
}

static const GActionEntry app_actions[] = {
  { "toolbar-buttons", on_toolbar_buttons },
  { "toolbar-changed", on_toolbar_changed },
  { "quit", on_quit },
  { "preferences", on_preferences },
  { "plugins", on_plugins },
  { "about", on_about },
  { "language", NULL, "s", "'en'", on_language_changed },
  { "show-hidden", NULL, NULL, "false", on_toggle_changed },
  { "dark-theme", NULL, NULL, "false", on_toggle_changed },
  { "preview", NULL, NULL, "false", on_toggle_changed },
  { "activity-log", NULL, NULL, "false", on_toggle_changed },
  { "preview-box", NULL, NULL, "false", on_toggle_changed },
  { "manzolo-icons", NULL, NULL, "false", on_toggle_changed },
  { "colours", NULL, "s", "'indigo'", on_colours_changed },
  { "dates", NULL, "s", "'iso'", on_dates_changed },
  { "bookmark-bar", NULL, NULL, "true", on_toggle_changed },
  { "key-bar", NULL, NULL, "true", on_toggle_changed },
  { "drive-bar", NULL, NULL, "true", on_toggle_changed },
  { "single-panel", NULL, NULL, "false", on_toggle_changed },
  { "icons-view", NULL, NULL, "false", on_toggle_changed },
  { "column-ext", NULL, NULL, "true", on_toggle_changed },
  { "column-size", NULL, NULL, "true", on_toggle_changed },
  { "column-modified", NULL, NULL, "true", on_toggle_changed },
  { "column-permissions", NULL, NULL, "true", on_toggle_changed },
};

/* ---- menu bar and shortcuts --------------------------------------------- */

typedef struct {
  const gchar *label;     /* NULL starts a new section (a separator) */
  const gchar *action;
  const gchar *accel;     /* a key the panels take themselves, only shown */
  GMenuModel *(*submenu) (void);
} MenuItem;

/* The one row whose words change. */
static struct {
  GMenu *section;
  gint   index;
  gchar *label;
} undo_row;

void
mc_app_set_undo_label (const gchar *label)
{
  GMenuItem *item;

  if (label == NULL)
    label = _("_Undo Delete or Rename");
  if (undo_row.section == NULL || g_strcmp0 (label, undo_row.label) == 0)
    return;
  g_free (undo_row.label);
  undo_row.label = g_strdup (label);
  item = g_menu_item_new (label, "win.undo-delete");
  g_menu_item_set_attribute (item, "accel", "s", "<Primary>z");
  g_menu_remove (undo_row.section, undo_row.index);
  g_menu_insert_item (undo_row.section, undo_row.index, item);
  g_object_unref (item);
}

/* `label` is not translated yet: it says which menu this is. */
static void
append_submenu (GMenu *bar, const gchar *label, const MenuItem *items,
                gsize n_items)
{
  GMenu *menu = g_menu_new ();
  GMenu *section = g_menu_new ();
  gsize  i;

  for (i = 0; i < n_items; i++)
    {
      if (items[i].submenu != NULL)
        {
          GMenuModel *submenu = items[i].submenu ();

          g_menu_append_submenu (section, _(items[i].label), submenu);
          g_object_unref (submenu);
          continue;
        }
      if (items[i].label != NULL)
        {
          GMenuItem *item = g_menu_item_new (_(items[i].label),
                                             items[i].action);

          if (items[i].accel != NULL)
            g_menu_item_set_attribute (item, "accel", "s", items[i].accel);
          if (g_str_equal (items[i].action, "win.undo-delete"))
            {
              g_set_object (&undo_row.section, section);
              undo_row.index = g_menu_model_get_n_items (G_MENU_MODEL (section));
              g_free (undo_row.label);
              undo_row.label = g_strdup (_(items[i].label));
            }
          g_menu_append_item (section, item);
          g_object_unref (item);
          continue;
        }
      g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
      g_object_unref (section);
      section = g_menu_new ();
    }
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  if (g_str_equal (label, "_Go"))
    {
      const GPtrArray *actions = mc_plugins_get_menu_actions ();
      GMenu *extra = g_menu_new ();

      for (i = 0; i < actions->len; i++)
        {
          const McAction *action = actions->pdata[i];
          GMenuItem *item = g_menu_item_new (_(action->label), NULL);

          g_menu_item_set_action_and_target (item, "win.plugin-action", "s",
                                             action->id);
          g_menu_append_item (extra, item);
          g_object_unref (item);
        }
      /* Next to what connects to a server. */
      g_menu_append (extra, _("Disconnect from the Ser_ver"),
                     "win.disconnect");
      g_menu_append_section (menu, NULL, G_MENU_MODEL (extra));
      g_object_unref (extra);
    }
  if (g_str_equal (label, "_Tools") &&
      mc_plugins_get_tool_actions ()->len > 0)
    {
      const GPtrArray *actions = mc_plugins_get_tool_actions ();
      GMenu *extra = g_menu_new ();

      for (i = 0; i < actions->len; i++)
        {
          const McAction *action = actions->pdata[i];
          GMenuItem *item = g_menu_item_new (_(action->label), NULL);

          g_menu_item_set_action_and_target (item, "win.plugin-action", "s",
                                             action->id);
          g_menu_append_item (extra, item);
          g_object_unref (item);
        }
      g_menu_append_section (menu, NULL, G_MENU_MODEL (extra));
      g_object_unref (extra);
    }
  g_menu_append_submenu (bar, _(label), G_MENU_MODEL (menu));
  g_object_unref (menu);
}

static void
setup_menubar (GtkApplication *app)
{
  static const MenuItem file_items[] = {
    { N_ ("_Open"), "win.view" },
    { N_ ("_Edit"), "win.edit" },
    { NULL },
    { N_ ("New _Folder…"), "win.make-directory" },
    { N_ ("New F_ile…"), "win.new-file" },
    { NULL },
    { N_ ("_Copy to…"), "win.copy" },
    { N_ ("_Move to…"), "win.move" },
    { N_ ("_Rename…"), "win.rename" },
    { NULL },
    { N_ ("Move to _Wastebasket"), "win.delete" },
    { N_ ("Delete for _Good…"), "win.delete-for-good" },
    { N_ ("Res_tore from Wastebasket"), "win.restore" },
    { N_ ("Empt_y Wastebasket…"), "win.empty-trash" },
    { NULL },
    { N_ ("Folder _Size"), "win.folder-size" },
    { N_ ("_Properties"), "win.properties" },
    { NULL },
    { N_ ("_Quit"), "app.quit" },
  };
  static const MenuItem edit_items[] = {
    { N_ ("_Undo Delete or Rename"), "win.undo-delete", "<Primary>z" },
    { NULL },
    { N_ ("Cu_t"), "win.clip-cut", "<Primary>x" },
    { N_ ("_Copy"), "win.clip-copy", "<Primary>c" },
    { N_ ("_Paste Here"), "win.clip-paste", "<Primary>v" },
    { NULL },
    { N_ ("Select _All"), "win.select-all" },
    { NULL },
    { N_ ("Pr_eferences…"), "app.preferences" },
  };
  /* The plugins' own (SSH Places…) come after these. */
  static const MenuItem go_items[] = {
    { N_ ("_Back"), "win.go-back" },
    { N_ ("_Forward"), "win.go-forward" },
    { N_ ("_Up"), "win.go-up" },
    { NULL },
    { N_ ("_Home Folder"), "win.go-home" },
    { N_ ("_Wastebasket"), "win.go-trash" },
    { N_ ("Type a _Path…"), "win.focus-path" },
    { N_ ("Choose a Folde_r…"), "win.browse" },
    { NULL },
    { N_ ("Boo_kmark This Folder…"), "win.add-bookmark" },
    { N_ ("Recent Fol_ders…"), "win.recent-folders" },
    { N_ ("_Clear Recent Folders"), "win.clear-recent-folders" },
  };
  static const MenuItem panels_items[] = {
    { N_ ("New _Tab"), "win.new-tab" },
    { N_ ("Cl_ose Tab"), "win.close-tab" },
    { NULL },
    { N_ ("One _Panel, Places at the Side"), "app.single-panel" },
    { N_ ("_Swap Panels"), "win.swap" },
    { N_ ("Same Folder in the Other Pa_nel"), "win.same-folder" },
  };
  /* What one changes often. The colours, the theme and the language are in
   * the Preferences. */
  static const MenuItem view_items[] = {
    { N_ ("_Refresh"), "win.refresh" },
    { NULL },
    { N_ ("_Hidden Files"), "app.show-hidden" },
    { N_ ("_Filter Names…"), "win.filter" },
    { N_ ("Large _Icons, with One Panel"), "app.icons-view" },
    /* as the panels' headers have it */
    { N_ ("_Columns"), NULL, NULL, mc_panel_columns_menu },
    { NULL },
    { N_ ("_Side Preview"), "app.preview" },
    { N_ ("Preview _Below the Panels"), "app.preview-box" },
    { N_ ("Preview on the _Whole Screen"), "win.full-preview" },
    { NULL },
    { N_ ("B_ars"), NULL, NULL, tool_bars_menu },
    { N_ ("_Terminal Under the Panels"), "win.shell" },
    { NULL },
    { N_ ("F_ull Screen"), "win.fullscreen" },
  };
  static const MenuItem tools_items[] = {
    { N_ ("_Find Files…"), "win.find" },
    { N_ ("_Rename Many Files…"), "win.multi-rename" },
    { N_ ("_Compare Folders…"), "win.compare" },
    { NULL },
    { N_ ("_Terminal Here"), "win.terminal" },
  };
  static const MenuItem help_items[] = {
    { N_ ("_Keyboard Shortcuts"), "win.shortcuts" },
    { NULL },
    { N_ ("Loaded _Plugins"), "app.plugins" },
    { N_ ("_About"), "app.about" },
  };
  GMenu *bar = g_menu_new ();

  append_submenu (bar, N_ ("_File"), file_items, G_N_ELEMENTS (file_items));
  append_submenu (bar, N_ ("_Edit"), edit_items, G_N_ELEMENTS (edit_items));
  append_submenu (bar, N_ ("_Go"), go_items, G_N_ELEMENTS (go_items));
  append_submenu (bar, N_ ("_Panels"), panels_items,
                  G_N_ELEMENTS (panels_items));
  append_submenu (bar, N_ ("_View"), view_items, G_N_ELEMENTS (view_items));
  append_submenu (bar, N_ ("_Tools"), tools_items, G_N_ELEMENTS (tools_items));
  append_submenu (bar, N_ ("_Help"), help_items, G_N_ELEMENTS (help_items));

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
    { "win.shortcuts", { "F1" } },
    { "win.rename", { "F2", "<Shift>F6" } },
    { "win.view", { "F3" } },
    { "win.edit", { "F4" } },
    { "win.new-file", { "<Shift>F4" } },
    { "win.copy", { "F5" } },
    { "win.move", { "F6" } },
    { "win.make-directory", { "F7" } },
    { "win.delete", { "F8" } },
    { "win.multi-rename", { "<Primary>m" } },
    { "win.filter", { "<Primary>f" } },
    { "win.new-tab", { "<Primary>t" } },
    { "win.close-tab", { "<Primary>w" } },
    { "win.shell", { "F12" } },
    { "win.terminal", { "<Shift>F12" } },
    { "win.find", { "<Alt>F7", "<Primary><Shift>f" } },
    { "win.delete-for-good", { "<Shift>F8" } },
    { "app.quit", { "F10", "<Primary>q" } },
    { "app.preferences", { "<Primary>comma" } },
    { "app.show-hidden", { "<Primary>h" } },
    { "app.single-panel", { "<Primary>p" } },
    { "app.icons-view", { "<Primary>i" } },
    { "app.preview", { "F9" } },
    { "app.preview-box", { "<Shift>F9" } },
    { "win.fullscreen", { "F11" } },
    { "win.full-preview", { "<Shift>F11" } },
    { "win.add-bookmark", { "<Primary>d" } },
    { "win.refresh", { "<Primary>r" } },
    { "win.focus-path", { "<Primary>l" } },
    { "win.recent-folders", { "<Alt>Down" } },
    { "win.swap", { "<Primary>u" } },
    { "win.same-folder", { "<Alt>i" } },
    { "win.go-up", { "<Alt>Up" } },
    { "win.go-back", { "<Alt>Left" } },
    { "win.go-forward", { "<Alt>Right" } },
    { "win.go-home", { "<Alt>Home" } },
    { "win.properties", { "<Alt>Return", "<Alt>KP_Enter" } },
    { "win.folder-size", { "<Primary>space" } },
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

static guint filemanager1;    /* the name org.freedesktop.FileManager1 */
static void show_locations (const gchar *const *uris, gboolean items,
                            gboolean properties, gpointer user_data);

static void
on_startup (GApplication *app, gpointer user_data)
{
  static const gchar *const toggles[] = { "show-hidden", "dark-theme",
                                          "preview", "preview-box", "activity-log",
                                          "manzolo-icons",
                                          "bookmark-bar",
                                          "drive-bar", "key-bar",
                                          "single-panel",
                                          "icons-view",
                                          "column-ext",
                                          "column-size",
                                          "column-modified",
                                          "column-permissions" };
  GtkCssProvider *css = gtk_css_provider_new ();
  gchar          *path = settings_default_path ();
  gsize           i;

  settings_load_from (settings_get (), path);
  g_free (path);
  mc_language_set (settings_get ()->language);

  the_app = GTK_APPLICATION (app);
  mc_vfs_init ();
  mc_plugins_set_refresh_func (refresh_panels);
  mc_plugins_load_default ();
  mc_preview_register_builtin ();
  mc_local_copy_sweep ();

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

  g_simple_action_set_state (
      G_SIMPLE_ACTION (g_action_map_lookup_action (G_ACTION_MAP (app),
                                                   "language")),
      g_variant_new_string (mc_language_get ()));

  g_simple_action_set_state (
      G_SIMPLE_ACTION (g_action_map_lookup_action (G_ACTION_MAP (app),
                                                   "colours")),
      g_variant_new_string (settings_get ()->colours));

  g_simple_action_set_state (
      G_SIMPLE_ACTION (g_action_map_lookup_action (G_ACTION_MAP (app),
                                                   "dates")),
      g_variant_new_string (settings_get ()->dates));

  gtk_css_provider_load_from_data (css, STYLE, -1, NULL);
  gtk_style_context_add_provider_for_screen (
      gdk_screen_get_default (), GTK_STYLE_PROVIDER (css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref (css);
  apply_accent ();

  /* F10 quits, as in Midnight Commander: GTK must not take it to open the
   * menu bar. */
  g_object_set (gtk_settings_get_default (), "gtk-menu-bar-accel", "", NULL);

  gtk_window_set_default_icon_name (APP_ID);
  /* The icons no standard theme has, last: installed, or in the sources
   * when the program runs from its build folder. */
  {
    gchar *dir = mc_installed_path (ICONS_DIR,
                                    "share/manzolo-commander/icons");

    gtk_icon_theme_append_search_path (gtk_icon_theme_get_default (), dir);
    g_free (dir);
  }
  gtk_icon_theme_append_search_path (gtk_icon_theme_get_default (),
                                     SOURCE_ICONS_DIR);
  apply_dark_theme ();
  /* Other programs' "Show in Folder", while no other file manager has it. */
  filemanager1 = mc_filemanager1_own (show_locations, app);
  setup_menubar (GTK_APPLICATION (app));
  setup_shortcuts (GTK_APPLICATION (app));
}

/* Locations asked for from outside: one goes to the active panel; with
 * two or more, the first two to the left and the right panel. A folder is
 * opened; anything else, unless `items` says so already, is shown in its
 * folder with the cursor on it. */
static void
show_locations (const gchar *const *uris, gboolean items, gboolean properties,
                gpointer user_data)
{
  GtkApplication *app = user_data;
  GtkWidget      *window = main_window (app);
  guint           n = g_strv_length ((gchar **) uris);
  guint           i;

  if (window == NULL)
    window = mc_window_new (app);
  for (i = 0; i < n && i < 2; i++)
    {
      gboolean item = items;

      if (!item)
        {
          GFile *file = g_file_new_for_uri (uris[i]);

          item = g_file_query_file_type (file, G_FILE_QUERY_INFO_NONE, NULL)
                 != G_FILE_TYPE_DIRECTORY &&
                 g_file_query_exists (file, NULL);
          g_object_unref (file);
        }
      mc_window_show_location (window, n == 1 ? -1 : (gint) i, uris[i], item,
                               properties && n == 1);
    }
  gtk_window_present (GTK_WINDOW (window));
}

/* manzolo-commander FOLDER (or FILE), and the desktop's "Open with". */
static void
on_open (GApplication *app, GFile **files, gint n_files, const gchar *hint,
         gpointer user_data)
{
  gchar **uris = g_new0 (gchar *, n_files + 1);
  gint    i;

  for (i = 0; i < n_files; i++)
    uris[i] = g_file_get_uri (files[i]);
  show_locations ((const gchar *const *) uris, FALSE, FALSE, app);
  g_strfreev (uris);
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
  mc_remote_disconnect_all (3000);
  mc_filemanager1_unown (filemanager1);
  filemanager1 = 0;
  the_app = NULL;
}

static gchar *original_language;   /* "" if it was not set */

gchar **
mc_app_child_environ (void)
{
  gchar **env = g_get_environ ();

  if (original_language == NULL || *original_language == '\0')
    return g_environ_unsetenv (env, "LANGUAGE");
  return g_environ_setenv (env, "LANGUAGE", original_language, TRUE);
}

GAppLaunchContext *
mc_app_launch_context (void)
{
  GdkAppLaunchContext *context =
      gdk_display_get_app_launch_context (gdk_display_get_default ());

  if (original_language == NULL || *original_language == '\0')
    g_app_launch_context_unsetenv (G_APP_LAUNCH_CONTEXT (context), "LANGUAGE");
  else
    g_app_launch_context_setenv (G_APP_LAUNCH_CONTEXT (context), "LANGUAGE",
                                 original_language);
  return G_APP_LAUNCH_CONTEXT (context);
}

GtkApplication *
mc_app_new (GApplicationFlags flags)
{
  GtkApplication *app;

  /* The interface is in English until another language is chosen, GTK's own
   * words too ("Shift+F4", "6 bytes"): without this they follow the language
   * of the system, half and half. See mc_language_set(). The programs started from here get that language back: see
   * mc_app_launch_context() and mc_app_child_environ(). */
  if (original_language == NULL)
    original_language = g_strdup (g_getenv ("LANGUAGE") != NULL
                                      ? g_getenv ("LANGUAGE") : "");
  g_setenv ("LANGUAGE", "en", TRUE);
  app = gtk_application_new (APP_ID, flags);

  /* On Wayland a window is told apart by the name of its program: with
   * the application id there, docks and task bars find the menu entry and
   * the icon, which are named after it. */
  g_set_prgname (APP_ID);
  g_set_application_name ("Manzolo Commander");
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "open", G_CALLBACK (on_open), NULL);
  g_signal_connect (app, "shutdown", G_CALLBACK (on_shutdown), NULL);
  return app;
}
