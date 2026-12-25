/* main.c - Manzolo Commander in a terminal: the two panels, the keys and
 * the commands. What does the work is the engine of the program with the
 * window (src/): this only draws and asks. */
#include "ui.h"
#include "pane.h"
#include "places.h"
#include "preview.h"
#include "text.h"
#include "viewer.h"

#include "accents.h"
#include "bookmarks.h"
#include "dirsize.h"
#include "drives.h"
#include "i18n.h"
#include "operations.h"
#include "search.h"
#include "settings.h"
#include "untrash.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define UNDO_LIMIT 20

/* What went to the wastebasket in one go, to be put back with Ctrl+Z. */
typedef struct {
  GPtrArray *uris;
  gint64     since;
} Undo;

typedef struct {
  TuiPane    *pane[2];
  gint        active;
  GString    *search;         /* what is being typed to find a name, or NULL */
  gchar      *message;        /* told on the line above the keys, once */
  gboolean    message_is_error;
  GHashTable *sizes;          /* location -> guint64*: folders measured */
  GQueue      undos;
  gchar      *language;
  gchar      *colours;        /* "dark", "light", "terminal"; NULL: not chosen */
  gboolean    quit;
  gint64      click_time;     /* the last click, to tell a double one */
  gint        click_pane, click_row;
  gint        menu_open;      /* the menu F9 opens: the last one used */
  gchar      *free_uri[2];    /* the folder free_text[] was asked for */
  gchar      *free_text[2];   /* "12.3 GB free", or NULL */
  TuiPreview *preview;        /* in the place of the other panel, or NULL */
} App;

static volatile sig_atomic_t asked_to_end;

static void
on_end_signal (int number)
{
  asked_to_end = 1;
}

static void
on_ignored_signal (int number)
{
}

/* ---- small things -------------------------------------------------------- */

static TuiPane *
here (App *app)
{
  return app->pane[app->active];
}

static TuiPane *
there (App *app)
{
  return app->pane[1 - app->active];
}

static void
say (App *app, gboolean is_error, const gchar *format, ...) G_GNUC_PRINTF (3, 4);

static void
say (App *app, gboolean is_error, const gchar *format, ...)
{
  va_list arguments;

  g_free (app->message);
  va_start (arguments, format);
  app->message = g_strdup_vprintf (format, arguments);
  va_end (arguments);
  app->message_is_error = is_error;
}

/* A location as one reads it: a path for a folder of this computer. */
static gchar *
shown_location (const gchar *uri)
{
  return uri != NULL ? mc_vfs_for_uri (uri)->display_name (uri)
                     : g_strdup ("");
}

static gchar *
shown_name (const McEntry *entry)
{
  return g_filename_display_name (entry->name);
}

static void
tell_error (const gchar *title, GError *error)
{
  ui_message (title, error != NULL ? error->message : "");
  g_clear_error (&error);
}

static void
reload_both (App *app)
{
  tui_pane_reload (app->pane[0]);
  tui_pane_reload (app->pane[1]);
}

static gboolean
go_to (App *app, TuiPane *pane, const gchar *uri, const gchar *on)
{
  GError *error = NULL;

  /* A server to connect to first; an archive that asks for its password
   * when it is read. */
  if (!tui_places_prepare (uri))
    return FALSE;
  if (tui_pane_load (pane, uri, on, &error))
    return TRUE;
  if (tui_places_unlock (uri))
    {
      g_clear_error (&error);
      if (tui_pane_load (pane, uri, on, &error))
        return TRUE;
    }
  else if (mc_vfs_get_lock (uri) != NULL &&
           mc_vfs_get_lock (uri)->state (uri) != MC_LOCK_NONE)
    {
      /* The person gave up at the password: nothing more to tell. */
      g_clear_error (&error);
      return FALSE;
    }
  tell_error (_("Cannot open the folder"), error);
  return FALSE;
}

/* ---- settings ------------------------------------------------------------ */

static gchar *
state_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "manzolo-commander",
                           "tui.ini", NULL);
}

static const gchar *const sort_names[] = { "name", "size", "date", "ext" };

/* The colours beside the terminal's background: those chosen here, else
 * what the terminal says of itself. */
static const gchar *const scheme_names[] = { "dark", "light", "terminal" };

static UiScheme
scheme_of (const App *app)
{
  guint i;

  for (i = 0; i < G_N_ELEMENTS (scheme_names); i++)
    if (g_strcmp0 (app->colours, scheme_names[i]) == 0)
      return (UiScheme) i;
  return ui_scheme_guess ();
}

static void
load_state (App *app, const gchar *left, const gchar *right)
{
  GKeyFile *file = g_key_file_new ();
  gchar    *path = state_path ();
  gchar    *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  gchar    *settings_path = settings_default_path ();
  Settings  shared = { 0 };
  gint      i;

  /* The language and the colour are those of the program with the window,
   * unless one was chosen here. */
  settings_set_defaults (&shared);
  settings_load_from (&shared, settings_path);
  g_key_file_load_from_file (file, path, G_KEY_FILE_NONE, NULL);
  app->language = g_key_file_get_string (file, "view", "language", NULL);
  if (app->language == NULL)
    app->language = g_strdup (shared.language != NULL ? shared.language : "en");
  mc_language_set (app->language);
  app->colours = g_key_file_get_string (file, "view", "colours", NULL);

  for (i = 0; i < 2; i++)
    {
      const gchar *side = i == 0 ? "left" : "right";
      const gchar *asked = i == 0 ? left : right;
      gchar       *key = g_strdup_printf ("sort-%s", side);
      gchar       *sort = g_key_file_get_string (file, "panels", key, NULL);
      gchar       *uri = asked != NULL ? mc_vfs_uri_from_input (asked)
                         : g_key_file_get_string (file, "panels", side, NULL);
      guint        s;

      g_free (key);
      key = g_strdup_printf ("descending-%s", side);
      for (s = 0; s < G_N_ELEMENTS (sort_names); s++)
        if (g_strcmp0 (sort, sort_names[s]) == 0)
          app->pane[i]->sort = (McSortColumn) s;
      app->pane[i]->descending = g_key_file_get_boolean (file, "panels", key,
                                                         NULL);
      app->pane[i]->show_hidden =
          g_key_file_has_key (file, "panels", "hidden", NULL)
              ? g_key_file_get_boolean (file, "panels", "hidden", NULL)
              : shared.show_hidden;
      /* A folder that is gone, or cannot be read: home, then the top. */
      if (uri == NULL || !tui_pane_load (app->pane[i], uri, NULL, NULL))
        if (!tui_pane_load (app->pane[i], home, NULL, NULL))
          tui_pane_load (app->pane[i], "file:///", NULL, NULL);
      g_free (uri);
      g_free (sort);
      g_free (key);
    }
  app->active = g_key_file_get_integer (file, "panels", "active", NULL) == 1;

  settings_clear (&shared);
  g_free (settings_path);
  g_free (home);
  g_free (path);
  g_key_file_unref (file);
}

static void
save_state (App *app)
{
  GKeyFile *file = g_key_file_new ();
  gchar    *path = state_path ();
  gchar    *folder = g_path_get_dirname (path);
  gint      i;

  g_key_file_set_string (file, "view", "language", app->language);
  if (app->colours != NULL)
    g_key_file_set_string (file, "view", "colours", app->colours);
  for (i = 0; i < 2; i++)
    {
      const gchar *side = i == 0 ? "left" : "right";
      gchar       *key;

      if (app->pane[i]->uri != NULL)
        g_key_file_set_string (file, "panels", side, app->pane[i]->uri);
      key = g_strdup_printf ("sort-%s", side);
      g_key_file_set_string (file, "panels", key,
                             sort_names[app->pane[i]->sort]);
      g_free (key);
      key = g_strdup_printf ("descending-%s", side);
      g_key_file_set_boolean (file, "panels", key, app->pane[i]->descending);
      g_free (key);
    }
  g_key_file_set_boolean (file, "panels", "hidden", here (app)->show_hidden);
  g_key_file_set_integer (file, "panels", "active", app->active);
  g_mkdir_with_parents (folder, 0700);
  g_key_file_save_to_file (file, path, NULL);
  g_free (folder);
  g_free (path);
  g_key_file_unref (file);
}

/* ---- drawing ------------------------------------------------------------- */

/* Where a panel is on the screen. Around the panels a ground of its own, the
 * desk: the menus above, some room between, the keys below. A panel is a
 * sheet on it: a head with where one is, the names of the columns, the
 * files, and two rows that tell of the file under the cursor and of what is
 * marked. */
typedef struct {
  gint x, y, width, height;
} Area;

/* The rows of files, and where the first one is. */
#define AREA_ROWS(area) ((area).height - 4)
#define AREA_FIRST(area) ((area).y + 2)

/* The preview takes the place of the panel one is not in; where two side by
 * side would be too narrow to read, it goes under the list. */
static Area
area_of (const App *app, gint which)
{
  /* Room around the panels where there is some to spare; between them
   * always. */
  gint side = COLS >= 80 ? 1 : 0, gap = 1 + side;
  gint air = LINES >= 20 ? 1 : 0;
  gint left = (COLS - 2 * side - gap) / 2, height = LINES - 2 - 2 * air;
  Area area = { which == 0 ? side : side + left + gap, 1 + air,
                which == 0 ? left : COLS - 2 * side - gap - left, height };

  if (app->preview != NULL && COLS < 80 && height >= 16)
    {
      gint upper = (height - 1) / 2;

      area.x = 0;
      area.width = COLS;
      if (which == app->active)
        area.height = upper;
      else
        {
          area.y += upper + 1;
          area.height = height - upper - 1;
        }
    }
  return area;
}

/* The sheet of a panel, on the terminal's own ground, and its head. */
static void
draw_sheet (Area area, const gchar *title, gboolean active)
{
  attr_t look = active ? COLOR_PAIR (UI_BAR) | A_BOLD : ui_band (UI_TITLE_OFF);
  gint   y;

  attrset (A_NORMAL);
  for (y = area.y + 1; y < area.y + area.height; y++)
    ui_put (stdscr, y, area.x, "", area.width);
  attrset (look);
  ui_put (stdscr, area.y, area.x, "", area.width);
  mvaddstr (area.y, area.x + 1, title);
  attrset (A_NORMAL);
}

/* After something was made or renamed: the cursor on it, also when the
 * filter would hide it. */
static void
show_name (App *app, const gchar *name)
{
  TuiPane *pane = here (app);

  if (tui_pane_move_to_name (pane, name) || pane->filter == NULL)
    return;
  tui_pane_set_filter (pane, NULL);
  tui_pane_move_to_name (pane, name);
}

/* The marked files are all behind the filter: nothing is done, and it is
 * said why. */
static void
say_marks_hidden (App *app)
{
  if (tui_pane_marked_hidden (here (app)) > 0)
    say (app, TRUE, "%s",
         _("What is marked is hidden by the filter: Esc shows it"));
}

/* How much room is left on the disk of a folder of this computer: asked for
 * once for each folder. NULL where it cannot be told (a server, an archive). */
static const gchar *
free_room (App *app, gint which)
{
  const gchar *uri = app->pane[which]->uri;

  if (uri == NULL)
    return NULL;
  if (g_strcmp0 (app->free_uri[which], uri) != 0)
    {
      g_free (app->free_uri[which]);
      app->free_uri[which] = g_strdup (uri);
      g_clear_pointer (&app->free_text[which], g_free);
      if (g_str_has_prefix (uri, "file://"))
        {
          GFile     *file = g_file_new_for_uri (uri);
          GFileInfo *info = g_file_query_filesystem_info (
              file, G_FILE_ATTRIBUTE_FILESYSTEM_FREE, NULL, NULL);

          if (info != NULL &&
              g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE))
            {
              gchar *size = tui_format_size (g_file_info_get_attribute_uint64 (
                  info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE));

              app->free_text[which] = g_strdup_printf (_("%s free"), size);
              g_free (size);
            }
          g_clear_object (&info);
          g_object_unref (file);
        }
    }
  return app->free_text[which];
}

/* Where a panel is, as its frame says it: the home folder is "~". */
static gchar *
shown_title (const gchar *uri)
{
  gchar       *location = shown_location (uri);
  const gchar *home = g_get_home_dir ();
  gsize        length = home != NULL ? strlen (home) : 0;

  if (length > 1 && g_str_has_prefix (location, home) &&
      (location[length] == '/' || location[length] == '\0'))
    {
      gchar *short_one = g_strconcat ("~", location + length, NULL);

      g_free (location);
      location = short_one;
    }
  return location;
}

/* What is marked, in a line: how many, and how much room they take. A
 * folder counts for what it was measured to hold (Ctrl+Space); those not
 * measured are named, and not counted as nothing. */
static gchar *
marked_line (App *app, const TuiPane *pane)
{
  guint64 bytes = 0;
  guint   n = 0, unknown = 0, files = 0;
  gint    count = tui_pane_count (pane), i;
  gchar  *size, *text;

  for (i = 0; i < count; i++)
    {
      const McEntry *entry = tui_pane_entry (pane, i);
      const guint64 *measured;

      if (entry == NULL || !tui_pane_is_marked (pane, i))
        continue;
      n++;
      measured = g_hash_table_lookup (app->sizes, entry->uri);
      if (measured != NULL)
        bytes += *measured;
      else if (entry->is_dir)
        unknown++;
      else
        {
          bytes += entry->size;
          files++;
        }
    }
  size = tui_format_size (bytes);
  if (unknown == 0)
    text = g_strdup_printf (_(" %u marked, %s "), n, size);
  else if (unknown == n)
    text = g_strdup_printf (_(" Marked folders: %u "), n);
  else
    text = g_strdup_printf (_(" %u marked, %s without the folders (%u) "), n,
                            size, unknown);
  g_free (size);
  return text;
}

static const gchar *
sort_arrow (const TuiPane *pane)
{
  return pane->descending ? "▼" : "▲";
}

static void
draw_pane (App *app, gint which)
{
  TuiPane *pane = app->pane[which];
  gboolean active = which == app->active;
  Area     area = area_of (app, which);
  gint     x = area.x, width = area.width, rows = AREA_ROWS (area);
  gint     inner, cx, cw, name_w, date_w, count, i;
  gint     head = area.y + 1, first = AREA_FIRST (area);
  gint     detail = area.y + area.height - 2, summary = detail + 1;
  gint     n_folders = 0, n_files = 0;
  gboolean with_size;
  gchar   *text, *location;
  attr_t   faint = ui_faint ();
  attr_t   band = ui_band (UI_BAND), sorted = ui_band (UI_BAND_TEXT);

  inner = width;
  /* A cell of air at each side: the first one says which rows are marked. */
  cx = x + 1;
  cw = inner - 2;
  /* The names first: the size where there is room, then the day, then the
   * hour too. */
  with_size = cw >= 28;
  date_w = cw >= 52 ? 16 : cw >= 44 ? 10 : 0;
  name_w = cw - (with_size ? 11 : 0) - (date_w > 0 ? date_w + 1 : 0);
  tui_pane_scroll (pane, rows);
  count = tui_pane_count (pane);

  /* Where one is, at the head: the end of the path if it is long. */
  location = shown_title (pane->uri);
  text = tui_width (location) > cw ? tui_fit_end (location, cw)
                                   : g_strdup (location);
  draw_sheet (area, text, active);
  g_free (text);
  g_free (location);

  /* The names of the columns, stepping back; the one the list is in the
   * order of stands out, with its arrow. */
  {
    gboolean by_name = pane->sort == MC_SORT_NAME || pane->sort == MC_SORT_EXT;
    gboolean by_size = pane->sort == MC_SORT_SIZE;
    gboolean by_date = pane->sort == MC_SORT_DATE;

    attrset (band);
    ui_put (stdscr, head, x, "", inner);
    attrset (A_NORMAL);
    text = g_strdup_printf ("%s%s%s%s%s", _("Name"),
                            pane->sort == MC_SORT_EXT ? " · " : "",
                            pane->sort == MC_SORT_EXT ? _("Ext") : "",
                            by_name ? " " : "", by_name ? sort_arrow (pane) : "");
    attrset (by_name ? sorted : band);
    ui_put (stdscr, head, cx, text, name_w);
    attrset (A_NORMAL);
    g_free (text);
    if (with_size)
      {
        gchar *label = g_strdup_printf ("%s%s%s", by_size ? sort_arrow (pane) : "",
                                        by_size ? " " : "", _("Size"));
        gchar *right = tui_fit_right (label, 10);

        attrset (by_size ? sorted : band);
        mvaddstr (head, cx + name_w + 1, right);
        attrset (A_NORMAL);
        g_free (right);
        g_free (label);
      }
    if (date_w > 0)
      {
        text = g_strdup_printf ("%s%s%s", _("Date"), by_date ? " " : "",
                                by_date ? sort_arrow (pane) : "");
        attrset (by_date ? sorted : band);
        ui_put (stdscr, head, cx + name_w + 12, text, date_w);
        attrset (A_NORMAL);
        g_free (text);
      }
  }

  for (i = 0; i < rows; i++)
    {
      gint           row = pane->top + i, y = first + i;
      const McEntry *entry = tui_pane_entry (pane, row);
      gboolean       up = entry == NULL && row < count;
      gboolean       on = row == pane->cursor && row < count;
      gboolean       marked = tui_pane_is_marked (pane, row);
      gboolean       bar = on && active;
      /* The row: nothing, the cursor, or where the other panel's waits. */
      attr_t         back = bar ? COLOR_PAIR (UI_BAR)
                            : on ? ui_off_bar () : A_NORMAL;
      gboolean       painted = bar || (on && (back & A_UNDERLINE) == 0);
      attr_t         look = A_NORMAL;
      gchar         *name = NULL, *size = NULL, *date = NULL;

      if (entry == NULL && !up)
        continue;
      if (up)
        name = g_strdup ("..");
      else
        {
          gchar         *shown = shown_name (entry);
          const guint64 *measured = g_hash_table_lookup (app->sizes, entry->uri);

          name = entry->is_dir ? g_strconcat (shown, "/", NULL)
                               : g_strdup (shown);
          g_free (shown);
          /* A folder has a size only once it was measured (Ctrl+Space). */
          if (measured != NULL)
            size = tui_format_size (*measured);
          else if (!entry->is_dir)
            size = tui_format_size (entry->size);
          date = tui_format_date (entry->mtime, date_w > 10);
        }

      /* The name says what it is by its colour; on a painted row the row
       * decides, and the name is only heavier under the cursor. */
      if (marked)
        look = COLOR_PAIR (UI_MARK);
      else if (up || (entry != NULL && entry->is_dir && !entry->is_symlink))
        look = ui_dir ();
      else if (entry->is_symlink)
        look = COLOR_PAIR (UI_LINK);
      else if ((entry->mode & 0111) != 0)
        look = COLOR_PAIR (UI_EXEC);
      if (painted)
        look = back | (bar ? A_BOLD : look & A_BOLD);
      else
        look |= back;

      attron (back);
      ui_put (stdscr, y, x, "", inner);
      attroff (back);
      if (marked)
        {
          attron (painted ? back : COLOR_PAIR (UI_MARK));
          mvaddstr (y, x, "•");
          attroff (back | COLOR_PAIR (UI_MARK));
        }
      attron (look);
      ui_put (stdscr, y, cx, name, name_w);
      attroff (look);
      /* Why it is here: the piece of the name the filter found. */
      if (!up && pane->filter != NULL && strpbrk (pane->filter, "*?;") == NULL)
        {
          gchar *fitted = tui_fit (name, name_w);

          ui_show_found (stdscr, y, cx, fitted, 0, name_w, pane->filter);
          g_free (fitted);
        }
      /* Sizes and dates step back, beside the names: also those of a marked
       * row, which its dot and its name already tell. */
      attron (painted ? back : faint | back);
      if (with_size)
        {
          gchar *right = tui_fit_right (size != NULL ? size : "", 10);

          mvaddstr (y, cx + name_w + 1, right);
          g_free (right);
        }
      if (date_w > 0)
        ui_put (stdscr, y, cx + name_w + 12, date != NULL ? date : "", date_w);
      attroff (back | faint);
      g_free (name);
      g_free (size);
      g_free (date);
    }

  for (i = 0; i < count; i++)
    {
      const McEntry *entry = tui_pane_entry (pane, i);

      if (entry != NULL && entry->is_dir)
        n_folders++;
      else if (entry != NULL)
        n_files++;
    }
  /* Nothing in it: said, and not left as a blank. Hidden files are not
   * "nothing": where they are not shown, that is what is said. */
  if (n_folders + n_files == 0 && count + 1 < rows)
    {
      gboolean filtered = pane->filter != NULL && *pane->filter != '\0';

      attron (faint);
      ui_put (stdscr, first + count + 1, cx,
              filtered            ? _("No name like this here")
              : pane->show_hidden ? _("This folder is empty")
                                  : _("Nothing to show"), cw);
      if ((filtered || !pane->show_hidden) && count + 2 < rows)
        ui_put (stdscr, first + count + 2, cx,
                filtered ? _("Esc shows them all again")
                         : _("Alt+H shows the hidden files"), cw);
      attroff (faint);
    }

  /* How far down the list one is: a line at the edge. */
  if (count > rows && rows > 2)
    {
      gint thumb = MAX (1, rows * rows / count);
      gint at = (gint) ((gint64) pane->top * (rows - thumb) / (count - rows));

      attron (active ? COLOR_PAIR (UI_FRAME) | A_BOLD : faint);
      for (i = 0; i < thumb; i++)
        mvaddstr (first + at + i, x + width - 1, "┃");
      attrset (A_NORMAL);
    }

  /* Two rows at the foot. The first is of the file under the cursor: its
   * rights and its whole name, which the column may have cut, its size and
   * date; or the name being typed to find one. */
  if (pane->filter != NULL)
    {
      gchar *found = g_strdup_printf (" %u/%u ", pane->rows->len,
                                      tui_pane_unfiltered (pane));
      gint   found_w = tui_width (found), typed_w = inner - found_w;
      attr_t told = COLOR_PAIR (UI_FRAME) | (active ? A_BOLD : 0);

      text = g_strdup_printf (_(" Filter: %s"), pane->filter);
      if (tui_width (text) > typed_w - 1)
        {
          gchar *cut = tui_fit_end (text, typed_w - 1);

          g_free (text);
          text = cut;
        }
      attron (told);
      ui_put (stdscr, detail, x, text, typed_w);
      mvaddstr (detail, x + typed_w, found);
      attroff (told);
      if (active)
        {
          attron (COLOR_PAIR (UI_BAR));
          mvaddstr (detail, x + tui_width (text), " ");
          attroff (COLOR_PAIR (UI_BAR));
        }
      g_free (found);
      g_free (text);
    }
  else if (active && app->search != NULL)
    {
      text = g_strdup_printf (_(" Name: %s"), app->search->str);
      attron (COLOR_PAIR (UI_FRAME) | A_BOLD);
      ui_put (stdscr, detail, x, text, inner);
      attroff (COLOR_PAIR (UI_FRAME) | A_BOLD);
      g_free (text);
    }
  else
    {
      const McEntry *entry = tui_pane_current (pane);

      if (entry != NULL)
        {
          gchar *shown = shown_name (entry);
          gchar *mode = mc_entry_format_mode (entry);
          gchar *size = entry->is_dir ? g_strdup ("")
                                      : tui_format_size (entry->size);
          gchar *date = tui_format_date (entry->mtime, TRUE);
          gchar *right = g_strdup_printf ("%s%s%s ", size,
                                          *size != '\0' ? "  " : "", date);
          /* The name before all the rest: the rights only with room. */
          gint   right_w = inner >= 60 ? tui_width (right) : 0;
          gint   mode_w = 1;

          text = g_strdup_printf (" %s  ", mode);
          if (*mode != '\0' && inner >= 44)
            {
              mode_w = MIN (tui_width (text), inner);
              attron (faint);
              ui_put (stdscr, detail, x, text, mode_w);
              attroff (faint);
            }
          attron (faint);
          if (right_w > 0)
            mvaddstr (detail, x + inner - right_w, right);
          attroff (faint);
          ui_put (stdscr, detail, x + mode_w, shown,
                  inner - right_w - 1 - mode_w);
          g_free (text);
          g_free (right);
          g_free (date);
          g_free (size);
          g_free (mode);
          g_free (shown);
        }
    }

  /* The second: what is marked, or how many there are; and the room left on
   * the disk. */
  {
    const gchar *room = free_room (app, which);
    gint         room_w = room != NULL ? tui_width (room) + 1 : 0;
    guint        behind = tui_pane_marked_hidden (pane);
    gboolean     marks = tui_pane_marked_count (pane) > 0 || behind > 0;

    if (marks)
      {
        gchar *line = tui_pane_marked_count (pane) > 0
                          ? marked_line (app, pane) : g_strdup (" ");
        gchar *more = behind > 0
            ? g_strdup_printf (_("(marked behind the filter: %u) "), behind)
            : g_strdup ("");

        text = g_strconcat (" •", line, more, NULL);
        g_free (more);
        g_free (line);
      }
    else
      text = g_strdup_printf (_(" Folders: %d · Files: %d "), n_folders,
                              n_files);
    if (tui_width (text) + room_w > inner)
      room_w = 0;
    attron (marks ? COLOR_PAIR (UI_MARK) : faint);
    ui_put (stdscr, summary, x, text, inner - room_w);
    attroff (COLOR_PAIR (UI_MARK) | faint);
    if (room_w > 0)
      {
        attron (faint);
        mvaddstr (summary, x + inner - room_w, room);
        attroff (faint);
      }
    g_free (text);
  }
}

/* The keys at the bottom: a number and a word each, the number being what
 * the translation begins with ("5Copy"). Two sets: the whole words, and
 * shorter ones written on purpose for where those do not fit (what follows
 * a "|" only tells the two apart for the translation). */
static const gchar *const bar_keys[10] = {
  N_("1Help"), N_("2Rename"), N_("3View"), N_("4Edit"), N_("5Copy"),
  N_("6Move"), N_("7Folder"), N_("8Delete"), N_("9Menu"), N_("10Quit")
};
static const gchar *const bar_keys_short[10] = {
  N_("1Help|short"), N_("2Name|short"), N_("3View|short"), N_("4Edit|short"),
  N_("5Copy|short"), N_("6Move|short"), N_("7New|short"), N_("8Del|short"),
  N_("9Menu|short"), N_("10Quit|short")
};

/* One key of the bar: its number and its word, apart. */
static void
bar_key (const gchar *const *set, gint i, gchar **number, gchar **word)
{
  const gchar *label = _(set[i]);
  const gchar *end = strchr (label, '|');
  gint         digits = 0;

  while (g_ascii_isdigit (label[digits]))
    digits++;
  *number = g_strndup (label, digits);
  *word = end != NULL ? g_strndup (label + digits, end - label - digits)
                      : g_strdup (label + digits);
}

/* Where each of the ten keys begins (`at[10]` is the end of the row), and
 * how they are written: the whole words with "F5 Copy" where they fit with
 * air between them, else the short ones, else those with the number alone
 * ("5 Copy"), and at the very last in ten equal parts, cut. */
static void
bar_layout (gint at[11], const gchar *const **set, gboolean *with_f,
            gboolean *spaced)
{
  static const struct {
    gboolean whole, with_f, spaced;
    gint     air;
  } ways[] = {
    { TRUE, TRUE, TRUE, 2 }, { FALSE, TRUE, TRUE, 1 },
    { FALSE, FALSE, TRUE, 1 }, { FALSE, FALSE, FALSE, 0 }
  };
  guint w;
  gint  i;

  for (w = 0; w < G_N_ELEMENTS (ways); w++)
    {
      const gchar *const *keys = ways[w].whole ? bar_keys : bar_keys_short;
      gint cells[10], total = 0, widest = 0, extra;

      for (i = 0; i < 10; i++)
        {
          gchar *number, *word;

          bar_key (keys, i, &number, &word);
          cells[i] = (ways[w].with_f ? 1 : 0) + (gint) strlen (number) +
                     (ways[w].spaced ? 1 : 0) + tui_width (word);
          total += cells[i];
          widest = MAX (widest, cells[i]);
          g_free (number);
          g_free (word);
        }
      *set = keys;
      *with_f = ways[w].with_f;
      *spaced = ways[w].spaced;
      extra = COLS - total;
      if (w == G_N_ELEMENTS (ways) - 1 || widest + ways[w].air <= COLS / 10)
        {
          /* in ten equal parts: each key in its place, whatever the words */
          for (i = 0; i <= 10; i++)
            at[i] = i < 10 ? i * (COLS / 10) : COLS;
          return;
        }
      if (extra >= 9 * ways[w].air)
        {
          /* the room left over, shared between them */
          gint x = 0;

          for (i = 0; i < 10; i++)
            {
              at[i] = x;
              x += cells[i] + (extra * (i + 1) / 9 - extra * i / 9);
            }
          at[10] = COLS;
          return;
        }
    }
}

static void
draw_bar (void)
{
  const gchar *const *set;
  gboolean            with_f, spaced;
  gint                at[11], i;

  bar_layout (at, &set, &with_f, &spaced);
  attrset (ui_band (UI_DESK));
  ui_put (stdscr, LINES - 1, 0, "", COLS);
  for (i = 0; i < 10; i++)
    {
      gchar *number, *word, *key;
      gint   cells = at[i + 1] - at[i];

      bar_key (set, i, &number, &word);
      key = g_strdup_printf ("%s%s%s", with_f ? "F" : "", number,
                             spaced ? " " : "");
      attrset (ui_band (UI_DESK_KEY) | A_BOLD);
      ui_put (stdscr, LINES - 1, at[i], key, MIN (cells, tui_width (key)));
      attrset (ui_band (UI_DESK));
      ui_put (stdscr, LINES - 1, at[i] + tui_width (key), word,
              cells - tui_width (key));
      g_free (key);
      g_free (number);
      g_free (word);
    }
  attrset (A_NORMAL);
}

/* The preview, in the place of the panel one is not in. That panel is still
 * where copies go, so its folder is always told at the foot. */
static void
draw_preview (App *app)
{
  TuiPreview    *preview = app->preview;
  const McEntry *entry = preview->entry;
  Area           area = area_of (app, 1 - app->active);
  gint           x = area.x, width = area.width, rows = AREA_ROWS (area);
  gint           inner = width, cx = x + 1, cw = inner - 2, i;
  gint           first = AREA_FIRST (area);
  gint           detail = area.y + area.height - 2;
  gint           count = preview->lines != NULL ? (gint) preview->lines->len : 0;
  attr_t         band = ui_band (UI_BAND);
  attr_t         faint = ui_faint ();
  gchar         *text, *told = NULL, *where;
  gint           told_look = 0;

  if (entry != NULL)
    {
      gchar *shown = shown_name (entry);
      gchar *whole = g_strconcat (shown, entry->is_dir ? "/" : "", NULL);

      text = tui_fit (whole, cw);
      g_free (whole);
      g_free (shown);
    }
  else
    text = g_strdup ("");
  draw_sheet (area, text, FALSE);
  g_free (text);
  attrset (band);
  ui_put (stdscr, area.y + 1, x, "", inner);
  ui_put (stdscr, area.y + 1, cx, _("Preview"), cw);
  attrset (A_NORMAL);

  tui_preview_move (preview, 0, rows);
  switch (preview->kind)
    {
    case TUI_PREVIEW_TEXT:
    case TUI_PREVIEW_FOLDER:
      for (i = 0; i < rows && preview->top + i < count; i++)
        {
          const gchar *line = g_ptr_array_index (preview->lines,
                                                 preview->top + i);
          attr_t       look = preview->kind == TUI_PREVIEW_FOLDER &&
                                      g_str_has_suffix (line, "/")
                                  ? ui_dir () : A_NORMAL;

          attron (look);
          ui_put (stdscr, first + i, cx, line, cw);
          attroff (look);
        }
      if (count == 0)
        told = g_strdup (_("This folder is empty"));
      break;
    case TUI_PREVIEW_FACTS:
      {
        gchar *type = mc_entry_get_mime_type (entry);
        gchar *size = tui_format_size (entry->size);
        gchar *date = tui_format_date (entry->mtime, TRUE);
        gchar *mode = mc_entry_format_mode (entry);

        told = g_strdup_printf (_("Not a text.\n\nKind: %s\nSize: %s\n"
                                  "Date: %s\nRights: %s\n\n"
                                  "F3 shows its bytes"),
                                type, size, date, mode);
        g_free (mode);
        g_free (date);
        g_free (size);
        g_free (type);
      }
      break;
    case TUI_PREVIEW_SPECIAL:
      told = g_strdup (_("Not a file to read: a device, a pipe or the like"));
      break;
    case TUI_PREVIEW_REMOTE:
      told = g_strdup (entry->is_dir
                           ? _("On a server: Enter opens the folder")
                           : _("On a server: it is not read unless asked. "
                               "F3 shows it"));
      break;
    case TUI_PREVIEW_ERROR:
      told = g_strdup (preview->error);
      told_look = COLOR_PAIR (UI_ALERT);
      break;
    case TUI_PREVIEW_LOADING:
      /* Said only when it lasts: a word that comes and goes at every step
       * is worse than nothing. */
      if (g_get_monotonic_time () - preview->since > 500 * 1000)
        told = g_strdup (_("Reading…"));
      break;
    case TUI_PREVIEW_NOTHING:
      break;
    }
  if (told != NULL)
    {
      gchar **lines = tui_wrap (told, cw);

      attron (told_look != 0 ? (attr_t) told_look : faint);
      for (i = 0; lines[i] != NULL && i + 1 < rows; i++)
        ui_put (stdscr, first + 1 + i, cx, lines[i], cw);
      attroff ((attr_t) told_look | faint);
      g_strfreev (lines);
      g_free (told);
    }

  /* How far in it one is, and with which keys one moves. */
  if (count > rows || preview->cut)
    {
      text = g_strdup_printf (
          preview->cut ? _(" %d–%d of the first %d   Alt+↑ Alt+↓")
                       : _(" %d–%d of %d   Alt+↑ Alt+↓"),
          MIN (preview->top + 1, count), MIN (preview->top + rows, count),
          count);
      attron (faint);
      ui_put (stdscr, detail, x, text, inner);
      attroff (faint);
      g_free (text);
    }
  where = shown_title (there (app)->uri);
  text = g_strdup_printf (_(" F5 and F6 to: %s"), where);
  if (tui_width (text) > inner)
    {
      gchar *head = g_strdup_printf (_(" F5 and F6 to: %s"), "");
      gchar *end = tui_fit_end (where, MAX (1, inner - tui_width (head)));

      g_free (text);
      text = g_strconcat (head, end, NULL);
      g_free (end);
      g_free (head);
    }
  attron (COLOR_PAIR (UI_FRAME));
  ui_put (stdscr, detail + 1, x, text, inner);
  attroff (COLOR_PAIR (UI_FRAME));
  g_free (text);
  g_free (where);
}

static const UiMenu *menus (gint *n_menus);

static void
draw (App *app)
{
  const UiMenu *bar;
  gint          n_bar, y;

  erase ();
  if (LINES < 10 || COLS < 30)
    {
      mvaddstr (0, 0, _("The terminal is too small"));
      refresh ();
      return;
    }
  attrset (ui_band (UI_DESK));
  for (y = 1; y < LINES - 1; y++)
    ui_put (stdscr, y, 0, "", COLS);
  attrset (A_NORMAL);
  bar = menus (&n_bar);
  /* What was just done is told at the right of the menus. */
  ui_menu_bar (bar, n_bar, -1, app->message, app->message_is_error);
  if (app->preview != NULL)
    {
      draw_pane (app, app->active);
      draw_preview (app);
    }
  else
    {
      draw_pane (app, 0);
      draw_pane (app, 1);
    }
  draw_bar ();
  refresh ();
}

/* ---- long jobs ----------------------------------------------------------- */

typedef enum { JOB_COPY, JOB_MOVE, JOB_DELETE, JOB_TRASH } JobKind;

typedef struct {
  JobKind      kind;
  GPtrArray   *items;         /* McEntry*, not owned */
  const gchar *dst_dir;
  const gchar *new_name;
  McOpContext  context;
  GError      *error;
  guint        stopped_at;
  gint64       since;
  GMutex       lock;
  gchar       *current;
  guint64      bytes_total;
  gint         finished;
} Job;

static const gchar *
job_title (JobKind kind)
{
  switch (kind)
    {
    case JOB_COPY:
      return _("Copying");
    case JOB_MOVE:
      return _("Moving");
    case JOB_TRASH:
      return _("Moving to the wastebasket");
    default:
      return _("Deleting");
    }
}

/* In the worker thread. */
static void
job_progress (const gchar *name, gpointer user_data)
{
  Job *job = user_data;

  g_mutex_lock (&job->lock);
  g_free (job->current);
  job->current = g_strdup (name);
  g_mutex_unlock (&job->lock);
}

static gpointer
job_thread (gpointer user_data)
{
  Job  *job = user_data;
  guint i;

  /* How much there is to write, for a bar that says how far it is. */
  if (job->kind == JOB_COPY || job->kind == JOB_MOVE)
    {
      guint64 total = 0;

      for (i = 0; i < job->items->len; i++)
        {
          const McEntry *item = g_ptr_array_index (job->items, i);
          McDirSize      size = { 0 };

          if (!item->is_dir || item->is_symlink)
            total += item->size;
          else if (mc_dir_size (item->uri, &size, job->context.cancellable,
                                NULL))
            total += size.bytes;
        }
      g_mutex_lock (&job->lock);
      job->bytes_total = total;
      g_mutex_unlock (&job->lock);
    }
  mc_op_begin (&job->context);
  for (i = 0; i < job->items->len && job->error == NULL; i++)
    {
      const McEntry *item = g_ptr_array_index (job->items, i);

      job->stopped_at = i;
      switch (job->kind)
        {
        case JOB_COPY:
          mc_op_copy (item->uri, job->dst_dir, job->new_name, &job->context,
                      &job->error);
          break;
        case JOB_MOVE:
          mc_op_move (item->uri, job->dst_dir, job->new_name, &job->context,
                      &job->error);
          break;
        case JOB_DELETE:
          mc_op_delete (item->uri, &job->context, &job->error);
          break;
        case JOB_TRASH:
          mc_op_trash (item->uri, &job->context, &job->error);
          break;
        }
    }
  mc_op_end (&job->context, job->error == NULL,
             job->error == NULL ? &job->error : NULL);
  g_atomic_int_set (&job->finished, 1);
  return NULL;
}

/* Does the job on `items`, showing how far it is if it lasts; Esc stops it.
 * The job comes back finished: its error and its counts are for the caller,
 * who clears it with job_clear(). */
static void
job_run (App *app, Job *job, JobKind kind, GPtrArray *items,
         const gchar *dst_dir, const gchar *new_name, gboolean overwrite)
{
  GThread *thread;
  gint     ticks = 0;
  gboolean stopping = FALSE;

  memset (job, 0, sizeof *job);
  job->kind = kind;
  job->items = items;
  job->dst_dir = dst_dir;
  job->new_name = new_name;
  job->since = g_get_real_time () / G_USEC_PER_SEC;
  job->context.cancellable = g_cancellable_new ();
  job->context.overwrite = overwrite;
  job->context.progress = job_progress;
  job->context.user_data = job;
  g_mutex_init (&job->lock);

  thread = g_thread_new ("mc-job", job_thread, job);
  while (!g_atomic_int_get (&job->finished))
    {
      UiKey key;

      /* Most jobs are over before anyone could read a window. */
      if (++ticks > 3)
        {
          gchar  *current, *shown = NULL, *amount;
          guint64 total, done;
          gdouble fraction = -1;

          g_mutex_lock (&job->lock);
          current = g_strdup (job->current);
          total = job->bytes_total;
          g_mutex_unlock (&job->lock);
          done = __atomic_load_n (&job->context.bytes_done, __ATOMIC_RELAXED);
          if (current != NULL)
            shown = g_filename_display_name (current);
          amount = mc_op_describe_progress (done, total, &fraction);
          if (amount == NULL || done == 0)
            fraction = -1;
          ui_progress (job_title (kind),
                       stopping ? _("Stopping…") : shown, amount, fraction,
                       _("Esc stops"));
          g_free (amount);
          g_free (shown);
          g_free (current);
        }
      if (ui_read_key (stdscr, 100, &key) && key.code == UI_KEY_ESC)
        {
          g_cancellable_cancel (job->context.cancellable);
          stopping = TRUE;
        }
    }
  g_thread_join (thread);
  (void) app;
}

static void
job_clear (Job *job)
{
  g_object_unref (job->context.cancellable);
  g_clear_error (&job->error);
  g_mutex_clear (&job->lock);
  g_free (job->current);
}

/* What stopped a job, told; not that the user stopped it. */
static void
job_tell (Job *job)
{
  if (job->error != NULL &&
      !g_error_matches (job->error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    ui_message (_("The operation stopped"), job->error->message);
}

/* ---- copy and move ------------------------------------------------------- */

static gboolean
is_folder (const gchar *uri)
{
  McEntry *entry = mc_vfs_for_uri (uri)->stat (uri, NULL, NULL);
  gboolean yes = entry != NULL && entry->is_dir;

  mc_entry_free (entry);
  return yes;
}

/* What was typed as a destination: the folder to copy into and, for one
 * item sent to a name that is not there yet, that name. FALSE if it is
 * neither. Strings to be freed. */
static gboolean
parse_destination (App *app, const gchar *typed, guint n_items,
                   gchar **dst_dir, gchar **new_name)
{
  gchar *text = g_strstrip (g_strdup (typed));
  gchar *uri, *parent;

  *dst_dir = *new_name = NULL;
  /* A name alone, or a path that does not start at the top, is counted
   * from the folder one is in. */
  if (*text != '\0' && *text != '/' && *text != '~' &&
      strstr (text, "://") == NULL)
    {
      gchar *base = g_filename_from_uri (here (app)->uri, NULL, NULL);

      if (base != NULL)
        {
          gchar *joined = g_build_filename (base, text, NULL);

          if (g_str_has_suffix (text, "/"))
            {
              gchar *slashed = g_strconcat (joined, "/", NULL);

              g_free (joined);
              joined = slashed;
            }
          g_free (text);
          text = joined;
        }
      g_free (base);
    }
  uri = mc_vfs_uri_from_input (text);
  if (uri == NULL)
    {
      g_free (text);
      return FALSE;
    }
  if (is_folder (uri))
    {
      *dst_dir = uri;
      g_free (text);
      return TRUE;
    }
  parent = mc_vfs_for_uri (uri)->get_parent (uri);
  if (n_items == 1 && !g_str_has_suffix (text, "/") && parent != NULL &&
      is_folder (parent))
    {
      *dst_dir = parent;
      *new_name = g_path_get_basename (text);
      g_free (uri);
      g_free (text);
      return TRUE;
    }
  g_free (parent);
  g_free (uri);
  g_free (text);
  return FALSE;
}

static void
transfer (App *app, gboolean move)
{
  GPtrArray *items = tui_pane_targets (here (app));
  gchar     *label, *initial, *typed, *dst_dir = NULL, *new_name = NULL;
  gboolean   overwrite = FALSE;
  guint      conflicts = 0, i;
  Job        job;

  if (items->len == 0)
    {
      say_marks_hidden (app);
      g_ptr_array_unref (items);
      return;
    }
  if (items->len == 1)
    {
      gchar *name = shown_name (g_ptr_array_index (items, 0));

      label = g_strdup_printf (move ? _("Move “%s” to:") : _("Copy “%s” to:"),
                               name);
      g_free (name);
    }
  else
    label = g_strdup_printf (move ? _("Move %u items to:")
                                  : _("Copy %u items to:"), items->len);
  initial = shown_location (there (app)->uri);
  if (!g_str_has_suffix (initial, "/"))
    {
      gchar *slashed = g_strconcat (initial, "/", NULL);

      g_free (initial);
      initial = slashed;
    }
  typed = ui_input (move ? _("Move") : _("Copy"), label, initial);
  g_free (initial);
  g_free (label);
  if (typed == NULL)
    {
      g_ptr_array_unref (items);
      return;
    }
  if (!parse_destination (app, typed, items->len, &dst_dir, &new_name))
    {
      ui_message (move ? _("Cannot move") : _("Cannot copy"),
                  _("The destination is not an existing folder"));
      g_free (typed);
      g_ptr_array_unref (items);
      return;
    }
  g_free (typed);

  /* Never onto itself: "overwrite" would destroy what is being copied. */
  for (i = 0; i < items->len; i++)
    {
      const McEntry *item = g_ptr_array_index (items, i);
      gchar         *from = mc_vfs_for_uri (item->uri)->get_parent (item->uri);
      gchar         *from_dir = from != NULL ? shown_location (from) : NULL;
      gchar         *to_dir = shown_location (dst_dir);
      gboolean       same = g_strcmp0 (from_dir, to_dir) == 0 &&
          g_strcmp0 (new_name != NULL ? new_name : item->name, item->name) == 0;

      g_free (to_dir);
      g_free (from_dir);
      g_free (from);
      if (same)
        {
          gchar *name = shown_name (item);
          gchar *text = g_strdup_printf (
              _("“%s” would go onto itself: give it another name."), name);

          ui_message (move ? _("Cannot move") : _("Cannot copy"), text);
          g_free (text);
          g_free (name);
          goto out;
        }
    }

  /* Asked once, before starting, for everything that is already there. */
  for (i = 0; i < items->len; i++)
    {
      const McEntry *item = g_ptr_array_index (items, i);

      if (mc_op_exists (dst_dir, new_name != NULL ? new_name : item->name))
        conflicts++;
    }
  if (conflicts > 0)
    {
      const gchar *const buttons[] = { _("Skip"), _("Overwrite"), _("Cancel"),
                                       NULL };
      gchar *question = g_strdup_printf (
          conflicts == 1 ? _("%u item is already in the destination")
                         : _("%u items are already in the destination"),
          conflicts);
      gint   answer = ui_choice (
          move ? _("Move") : _("Copy"), question,
          _("Folders of the same name are merged. Files of the same name "
            "can be skipped or overwritten: what is overwritten does not go "
            "to the wastebasket."),
          buttons, 0);

      g_free (question);
      if (answer != 0 && answer != 1)
        goto out;
      overwrite = answer == 1;
    }

  job_run (app, &job, move ? JOB_MOVE : JOB_COPY, items, dst_dir, new_name,
           overwrite);
  reload_both (app);
  tui_pane_clear_marks (here (app));
  job_tell (&job);
  if (job.error == NULL && job.context.files_skipped > 0)
    say (app, FALSE, _("%u already there, left as they were"),
         job.context.files_skipped);
  else if (job.error == NULL)
    say (app, FALSE, move ? _("Moved: %u") : _("Copied: %u"),
         job.context.files_done);
  job_clear (&job);
out:
  g_free (dst_dir);
  g_free (new_name);
  g_ptr_array_unref (items);
}

/* ---- delete, and taking it back ------------------------------------------ */

static void
undo_free (gpointer data)
{
  Undo *undo = data;

  g_ptr_array_unref (undo->uris);
  g_free (undo);
}

static void
delete_items (App *app, gboolean for_good)
{
  GPtrArray     *items = tui_pane_targets (here (app));
  const McEntry *first;
  const gchar   *buttons[3] = { NULL, NULL, NULL };
  gchar         *name, *question;
  Job            job;

  if (items->len == 0)
    {
      say_marks_hidden (app);
      g_ptr_array_unref (items);
      return;
    }
  first = g_ptr_array_index (items, 0);
  /* What is in the wastebasket can only leave it for good. */
  if (mc_op_in_trash (first->uri))
    for_good = TRUE;
  name = shown_name (first);
  if (for_good)
    question = items->len > 1
        ? g_strdup_printf (_("Delete %u items for good?"), items->len)
        : g_strdup_printf (first->is_dir && !first->is_symlink
              ? _("Delete the folder “%s” and everything in it for good?")
              : _("Delete “%s” for good?"), name);
  else
    question = items->len > 1
        ? g_strdup_printf (_("Move %u items to the wastebasket?"), items->len)
        : g_strdup_printf (first->is_dir && !first->is_symlink
              ? _("Move the folder “%s” and everything in it to the wastebasket?")
              : _("Move “%s” to the wastebasket?"), name);
  buttons[0] = for_good ? _("Delete for Good") : _("Move to Wastebasket");
  buttons[1] = _("Cancel");
  /* Enter sends to the wastebasket, from where things come back; for good,
   * Enter is on Cancel. */
  if (ui_choice (_("Delete"), question,
                 for_good ? _("Not to the wastebasket: they cannot be brought back.")
                          : NULL,
                 buttons, for_good ? 1 : 0) != 0)
    {
      g_free (question);
      g_free (name);
      g_ptr_array_unref (items);
      return;
    }
  g_free (question);
  g_free (name);

  job_run (app, &job, for_good ? JOB_DELETE : JOB_TRASH, items, NULL, NULL,
           FALSE);
  /* What did go to the wastebasket can come back, also when the job
   * stopped half way. */
  if (!for_good && job.context.files_done > 0)
    {
      Undo *undo = g_new0 (Undo, 1);
      guint i;

      undo->since = job.since;
      undo->uris = g_ptr_array_new_with_free_func (g_free);
      for (i = 0; i < job.context.files_done && i < items->len; i++)
        g_ptr_array_add (undo->uris, g_strdup (
            ((McEntry *) g_ptr_array_index (items, i))->uri));
      g_queue_push_head (&app->undos, undo);
      if (g_queue_get_length (&app->undos) > UNDO_LIMIT)
        undo_free (g_queue_pop_tail (&app->undos));
    }
  if (!for_good && g_error_matches (job.error, G_IO_ERROR,
                                    G_IO_ERROR_NOT_SUPPORTED))
    {
      /* No wastebasket where they are: for good, if the user says so. */
      const McEntry *item = g_ptr_array_index (items, job.stopped_at);
      guint          left = items->len - job.stopped_at;
      gchar         *stuck = shown_name (item);
      gchar         *ask = left == 1
          ? g_strdup_printf (_("“%s” cannot go to the wastebasket. Delete it for good?"),
                             stuck)
          : g_strdup_printf (_("“%s” and %u more cannot go to the wastebasket. "
                               "Delete them for good?"), stuck, left - 1);
      gchar         *detail = g_strdup_printf (
          _("%s. Deleted for good, they cannot be brought back."),
          job.error->message);
      const gchar *const again[] = { _("Delete for Good"), _("Cancel"), NULL };

      if (ui_choice (_("Delete"), ask, detail, again, 1) == 0)
        {
          GPtrArray *rest = g_ptr_array_new ();
          Job        second;
          guint      i;

          for (i = job.stopped_at; i < items->len; i++)
            g_ptr_array_add (rest, g_ptr_array_index (items, i));
          job_run (app, &second, JOB_DELETE, rest, NULL, NULL, FALSE);
          job_tell (&second);
          job_clear (&second);
          g_ptr_array_unref (rest);
        }
      g_free (detail);
      g_free (ask);
      g_free (stuck);
    }
  else
    job_tell (&job);
  if (!for_good && job.context.files_done > 0)
    say (app, FALSE, _("In the wastebasket: %u. Ctrl+Z puts them back"),
         job.context.files_done);
  job_clear (&job);
  reload_both (app);
  g_ptr_array_unref (items);
}

static void
undo_delete (App *app)
{
  Undo         *undo = g_queue_peek_head (&app->undos);
  McTrashIndex *index;
  GString      *failed;
  gchar        *first = NULL;
  guint         i = 0, done = 0;

  if (undo == NULL)
    {
      say (app, FALSE, "%s",
           _("Nothing to undo: nothing was moved to the wastebasket from here"));
      return;
    }
  index = mc_trash_index_new (undo->uris, undo->since);
  failed = g_string_new (NULL);
  while (i < undo->uris->len)
    {
      const gchar *uri = g_ptr_array_index (undo->uris, i);
      GError      *error = NULL;

      if (mc_op_untrash (index, uri, &error))
        {
          done++;
          if (first == NULL)
            first = g_strdup (uri);
        }
      else
        {
          /* Something is in its place now: it can be tried again later.
           * Gone from the wastebasket: there is nothing to try. */
          gboolean again = !g_error_matches (error, G_IO_ERROR,
                                             G_IO_ERROR_NOT_FOUND);

          g_string_append_printf (failed, "%s%s", failed->len ? "\n" : "",
                                  error->message);
          g_error_free (error);
          if (again)
            {
              i++;
              continue;
            }
        }
      g_ptr_array_remove_index (undo->uris, i);
    }
  mc_trash_index_free (index);
  if (undo->uris->len == 0)
    undo_free (g_queue_pop_head (&app->undos));
  reload_both (app);
  if (first != NULL)
    {
      gchar *name = g_path_get_basename (first);
      gchar *plain = g_uri_unescape_string (name, NULL);

      show_name (app, plain != NULL ? plain : name);
      g_free (plain);
      g_free (name);
    }
  if (done > 0)
    say (app, FALSE, _("Put back from the wastebasket: %u"), done);
  if (failed->len > 0)
    ui_message (_("Not everything came back"), failed->str);
  g_string_free (failed, TRUE);
  g_free (first);
}

/* ---- the other commands -------------------------------------------------- */

static void
make_folder (App *app)
{
  gchar  *name = ui_input (_("New folder"), _("Name of the new folder:"), NULL);
  GError *error = NULL;

  if (name == NULL || *g_strstrip (name) == '\0')
    {
      g_free (name);
      return;
    }
  if (mc_op_make_directory (here (app)->uri, name, &error))
    {
      reload_both (app);
      show_name (app, name);
    }
  else
    tell_error (_("Cannot create the folder"), error);
  g_free (name);
}

static void
rename_item (App *app)
{
  const McEntry *entry = tui_pane_current (here (app));
  gchar         *old, *name;
  GError        *error = NULL;

  if (entry == NULL)
    return;
  old = shown_name (entry);
  name = ui_input (_("Rename"), _("New name:"), old);
  if (name != NULL && *name != '\0' && strcmp (name, old) != 0)
    {
      if (mc_op_exists (here (app)->uri, name))
        {
          gchar *text = g_strdup_printf (_("“%s” is already there"), name);

          ui_message (_("Cannot rename"), text);
          g_free (text);
        }
      else if (mc_op_rename (entry->uri, name, &error))
        {
          reload_both (app);
          show_name (app, name);
        }
      else
        tell_error (_("Cannot rename"), error);
    }
  g_free (name);
  g_free (old);
}

/* Gives the terminal to a program until it ends. FALSE with `error` if it
 * could not be started. */
static gboolean
run_in_terminal (gchar **argv, const gchar *folder, GError **error)
{
  gboolean ok;

  ui_suspend ();
  ok = g_spawn_sync (folder, argv, NULL,
                     G_SPAWN_SEARCH_PATH | G_SPAWN_CHILD_INHERITS_STDIN,
                     NULL, NULL, NULL, NULL, NULL, error);
  ui_resume ();
  return ok;
}

/* The folder of a panel as a path of this computer; NULL elsewhere. */
static gchar *
local_folder (const TuiPane *pane)
{
  return pane->uri != NULL ? g_filename_from_uri (pane->uri, NULL, NULL) : NULL;
}

static void
edit_path (App *app, const gchar *path)
{
  static const gchar *const known[] = { "nano", "vim", "vi", NULL };
  const gchar *chosen = g_getenv ("VISUAL");
  gchar      **argv = NULL;
  gchar       *folder = local_folder (here (app));
  GError      *error = NULL;
  gint         argc = 0, i;

  if (chosen == NULL || *chosen == '\0')
    chosen = g_getenv ("EDITOR");
  for (i = 0; (chosen == NULL || *chosen == '\0') && known[i] != NULL; i++)
    {
      gchar *found = g_find_program_in_path (known[i]);

      if (found != NULL)
        chosen = known[i];
      g_free (found);
    }
  if (chosen == NULL || *chosen == '\0' ||
      !g_shell_parse_argv (chosen, &argc, &argv, NULL))
    {
      ui_message (_("Cannot start the editor"),
                  _("No editor was found: name one in the variable EDITOR, "
                    "or install nano."));
      g_free (folder);
      return;
    }
  argv = g_renew (gchar *, argv, argc + 2);
  argv[argc] = g_strdup (path);
  argv[argc + 1] = NULL;
  if (!run_in_terminal (argv, folder, &error))
    tell_error (_("Cannot start the editor"), error);
  g_strfreev (argv);
  g_free (folder);
  reload_both (app);
}

static void
edit_item (App *app)
{
  const McEntry *entry = tui_pane_current (here (app));
  gchar         *path;

  if (entry == NULL)
    return;
  if (entry->is_dir)
    {
      gchar *name = shown_name (entry);

      say (app, FALSE, _("F4 edits files: “%s” is a folder"), name);
      g_free (name);
      return;
    }
  path = g_filename_from_uri (entry->uri, NULL, NULL);
  if (path == NULL)
    say (app, FALSE, "%s", _("Only files of this computer can be edited here"));
  else
    edit_path (app, path);
  g_free (path);
}

static void
new_file (App *app)
{
  gchar  *name = ui_input (_("New file"), _("Name of the new file:"), NULL);
  GError *error = NULL;

  if (name == NULL || *g_strstrip (name) == '\0')
    {
      g_free (name);
      return;
    }
  if (mc_op_create_file (here (app)->uri, name, &error))
    {
      gchar *folder = local_folder (here (app));

      reload_both (app);
      show_name (app, name);
      if (folder != NULL)
        {
          gchar *path = g_build_filename (folder, name, NULL);

          edit_path (app, path);
          show_name (app, name);
          g_free (path);
        }
      g_free (folder);
    }
  else
    tell_error (_("Cannot create the file"), error);
  g_free (name);
}

static void
view_item (App *app)
{
  const McEntry *entry = tui_pane_current (here (app));

  if (entry != NULL && !entry->is_dir)
    tui_view (entry);
}

static void
enter_item (App *app)
{
  TuiPane       *pane = here (app);
  const McEntry *entry = tui_pane_current (pane);
  GError        *error = NULL;
  gchar         *inside, *path;

  if (entry == NULL)
    {
      if (pane->has_parent && !tui_pane_go_up (pane, &error))
        tell_error (_("Cannot open the folder"), error);
      return;
    }
  if (entry->is_dir)
    {
      gchar *uri = g_strdup (entry->uri);

      go_to (app, pane, uri, NULL);
      g_free (uri);
      return;
    }
  inside = mc_vfs_enter (entry);
  if (inside != NULL)
    {
      go_to (app, pane, inside, NULL);
      g_free (inside);
      return;
    }
  /* With a desktop around, the program the desktop opens it with; in a bare
   * terminal, looked at here. */
  path = g_filename_from_uri (entry->uri, NULL, NULL);
  if (path != NULL &&
      (g_getenv ("DISPLAY") != NULL || g_getenv ("WAYLAND_DISPLAY") != NULL))
    {
      gchar *argv[] = { (gchar *) "xdg-open", path, NULL };

      if (g_spawn_async (NULL, argv, NULL,
                         G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                         G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL))
        {
          g_free (path);
          return;
        }
    }
  g_free (path);
  tui_view (entry);
}

static void
open_shell (App *app)
{
  const gchar *shell = g_getenv ("SHELL");
  gchar       *folder = local_folder (here (app));
  gchar       *argv[] = { (gchar *) (shell != NULL && *shell != '\0'
                                         ? shell : "/bin/sh"), NULL };
  GError      *error = NULL;

  ui_suspend ();
  printf ("%s\n", _("A shell in this folder: “exit” comes back to Manzolo Commander."));
  fflush (stdout);
  ui_resume ();
  if (!run_in_terminal (argv, folder, &error))
    tell_error (_("Cannot start the terminal"), error);
  g_free (folder);
  reload_both (app);
}

static void
go_to_typed (App *app)
{
  gchar *shown = shown_location (here (app)->uri);
  gchar *typed = ui_input (_("Go to Folder"), _("Folder:"), shown);
  gchar *uri = typed != NULL ? mc_vfs_uri_from_input (typed) : NULL;

  if (uri != NULL)
    go_to (app, here (app), uri, NULL);
  g_free (uri);
  g_free (typed);
  g_free (shown);
}

/* Bookmarks, disks and the usual places, to jump to. */
static void
places (App *app)
{
  GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
  GPtrArray *uris = g_ptr_array_new_with_free_func (g_free);
  gchar     *path = mc_bookmarks_default_path ();
  GPtrArray *bookmarks = mc_bookmarks_load (path);
  GPtrArray *drives = mc_drives_list ();
  gint       chosen;
  guint      i;

  if (bookmarks == NULL)
    bookmarks = mc_bookmarks_defaults ();
  for (i = 0; i < bookmarks->len; i++)
    {
      const McBookmark *bookmark = g_ptr_array_index (bookmarks, i);

      g_ptr_array_add (names, g_strdup (bookmark->name));
      g_ptr_array_add (uris, g_strdup (bookmark->uri));
    }
  g_ptr_array_add (names, g_strdup (_("Top of the disk  /")));
  g_ptr_array_add (uris, g_strdup ("file:///"));
  for (i = 0; i < drives->len; i++)
    {
      const McDrive *drive = g_ptr_array_index (drives, i);
      gchar         *uri = mc_drive_get_uri (drive);

      if (uri != NULL)
        {
          g_ptr_array_add (names, g_strdup_printf ("%s  %s", _("Disk:"),
                                                   drive->name));
          g_ptr_array_add (uris, uri);
        }
    }
  if (mc_op_trash_browsable ())
    {
      g_ptr_array_add (names, g_strdup (_("Wastebasket")));
      g_ptr_array_add (uris, g_strdup ("trash:///"));
    }
  chosen = ui_pick (_("Bookmarks"), (const gchar *const *) names->pdata, NULL,
                    (gint) names->len, 0);
  if (chosen >= 0)
    go_to (app, here (app), g_ptr_array_index (uris, chosen), NULL);
  g_ptr_array_unref (drives);
  g_ptr_array_unref (bookmarks);
  g_free (path);
  g_ptr_array_unref (uris);
  g_ptr_array_unref (names);
}

/* A worker that the screen waits for, Esc stopping it. */
typedef struct {
  GCancellable *cancellable;
  gint          finished;
  /* Folder sizes. */
  GPtrArray    *items;
  GHashTable   *sizes;
  McDirSize     total;
  /* Find. */
  const gchar  *folder;
  McSearchOptions options;
  GPtrArray    *found;
  GMutex        lock;
  gchar        *looking;
  GError       *error;
} Work;

static void
wait_for (Work *work, GThreadFunc function, const gchar *title)
{
  GThread *thread;
  gint     ticks = 0;

  work->cancellable = g_cancellable_new ();
  g_mutex_init (&work->lock);
  thread = g_thread_new ("mc-work", function, work);
  while (!g_atomic_int_get (&work->finished))
    {
      UiKey key;

      if (++ticks > 3)
        {
          gchar *looking, *shown = NULL;

          g_mutex_lock (&work->lock);
          looking = g_strdup (work->looking);
          g_mutex_unlock (&work->lock);
          if (looking != NULL)
            shown = shown_location (looking);
          ui_progress (title, shown, NULL, -1, _("Esc stops"));
          g_free (shown);
          g_free (looking);
        }
      if (ui_read_key (stdscr, 100, &key) && key.code == UI_KEY_ESC)
        g_cancellable_cancel (work->cancellable);
    }
  g_thread_join (thread);
  g_object_unref (work->cancellable);
  g_mutex_clear (&work->lock);
  g_free (work->looking);
}

static gpointer
size_thread (gpointer user_data)
{
  Work *work = user_data;
  guint i;

  for (i = 0; i < work->items->len; i++)
    {
      const McEntry *item = g_ptr_array_index (work->items, i);
      McDirSize      size = { 0 };

      if (!item->is_dir || item->is_symlink)
        continue;
      g_mutex_lock (&work->lock);
      g_free (work->looking);
      work->looking = g_strdup (item->uri);
      g_mutex_unlock (&work->lock);
      if (!mc_dir_size (item->uri, &size, work->cancellable, NULL))
        break;
      g_hash_table_insert (work->sizes, g_strdup (item->uri),
                           g_memdup2 (&size.bytes, sizeof size.bytes));
      work->total.bytes += size.bytes;
      work->total.files += size.files;
      work->total.dirs += size.dirs + 1;
      work->total.unreadable += size.unreadable;
    }
  g_atomic_int_set (&work->finished, 1);
  return NULL;
}

static void
folder_sizes (App *app)
{
  Work  work = { 0 };
  guint i, folders = 0;

  work.items = tui_pane_targets (here (app));
  for (i = 0; i < work.items->len; i++)
    folders += ((McEntry *) g_ptr_array_index (work.items, i))->is_dir;
  if (work.items->len == 0 && tui_pane_marked_hidden (here (app)) > 0)
    say_marks_hidden (app);
  else if (folders == 0)
    say (app, FALSE, "%s",
         _("No folder to measure: put the cursor on one, or mark some"));
  else
    {
      gchar *told;

      work.sizes = app->sizes;
      wait_for (&work, size_thread, _("Folder Size"));
      if (folders == 1 && work.total.dirs > 0)
        work.total.dirs--;      /* the one counted is not inside itself */
      told = mc_dir_size_describe (&work.total);
      say (app, FALSE, "%s", told);
      g_free (told);
    }
  g_ptr_array_unref (work.items);
}

static gboolean
on_found (const McEntry *entry, gpointer data)
{
  Work *work = data;

  g_ptr_array_add (work->found, mc_entry_copy (entry));
  return work->found->len < 5000;
}

static void
on_entering (const gchar *folder_uri, gpointer data)
{
  Work *work = data;

  g_mutex_lock (&work->lock);
  g_free (work->looking);
  work->looking = g_strdup (folder_uri);
  g_mutex_unlock (&work->lock);
}

static gpointer
find_thread (gpointer user_data)
{
  Work *work = user_data;

  mc_search (work->folder, &work->options, on_found, on_entering, work, NULL,
             work->cancellable, &work->error);
  g_atomic_int_set (&work->finished, 1);
  return NULL;
}

static void
find_files (App *app)
{
  Work       work = { 0 };
  gchar     *names, *text;
  GPtrArray *shown;
  gint       chosen;
  guint      i;

  names = ui_input (_("Find Files"),
                    _("Names to look for, here and in the folders inside "
                      "(“report”, “*.pdf;*.odt”; empty: every name):"), NULL);
  if (names == NULL)
    return;
  text = ui_input (_("Find Files"),
                   _("Text written in the files (empty: any):"), NULL);
  if (text == NULL)
    {
      g_free (names);
      return;
    }
  work.folder = here (app)->uri;
  work.options.names = names;
  work.options.text = text;
  work.options.hidden = here (app)->show_hidden;
  work.found = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  wait_for (&work, find_thread, _("Searching…"));

  if (work.found->len == 0)
    {
      if (work.error != NULL &&
          !g_error_matches (work.error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        ui_message (_("Find Files"), work.error->message);
      else
        say (app, FALSE, "%s", _("Nothing found"));
    }
  else
    {
      gchar *title = g_strdup_printf (_("Found: %u — Enter goes there"),
                                      work.found->len);

      /* Each one as its path from the folder searched. */
      shown = g_ptr_array_new_with_free_func (g_free);
      for (i = 0; i < work.found->len; i++)
        {
          const McEntry *entry = g_ptr_array_index (work.found, i);
          gchar         *whole = shown_location (entry->uri);
          gchar         *base = shown_location (here (app)->uri);
          gsize          length = strlen (base);
          const gchar   *rest = g_str_has_prefix (whole, base)
                                    ? whole + length : whole;

          while (*rest == '/' && rest != whole)
            rest++;
          g_ptr_array_add (shown, g_strconcat (rest, entry->is_dir ? "/" : "",
                                               NULL));
          g_free (base);
          g_free (whole);
        }
      chosen = ui_pick (title, (const gchar *const *) shown->pdata, NULL,
                        (gint) shown->len, 0);
      if (chosen >= 0)
        {
          const McEntry *entry = g_ptr_array_index (work.found, chosen);
          gchar         *parent = mc_vfs_for_uri (entry->uri)->get_parent (
              entry->uri);

          if (parent != NULL)
            go_to (app, here (app), parent, entry->name);
          g_free (parent);
        }
      g_ptr_array_unref (shown);
      g_free (title);
    }
  g_clear_error (&work.error);
  g_ptr_array_unref (work.found);
  g_free (text);
  g_free (names);
}

static void
mark_by_name (App *app, gboolean mark)
{
  gchar *pattern = ui_input (mark ? _("Mark") : _("Unmark"),
                             _("Names (“*.jpg”, “report”; “*” for all):"),
                             "*");

  if (pattern != NULL)
    tui_pane_mark_matching (here (app), pattern, mark);
  g_free (pattern);
}

static void
set_hidden (App *app, gboolean show)
{
  tui_pane_set_hidden (app->pane[0], show);
  tui_pane_set_hidden (app->pane[1], show);
}

/* The same column again turns the order round. */
static void
sort_by (App *app, McSortColumn column)
{
  TuiPane *pane = here (app);

  tui_pane_set_sort (pane, column,
                     pane->sort == column ? !pane->descending
                     /* The biggest and the newest first: what one looks for. */
                     : column == MC_SORT_SIZE || column == MC_SORT_DATE);
}

static void
swap_panes (App *app)
{
  TuiPane *left = app->pane[0];

  app->pane[0] = app->pane[1];
  app->pane[1] = left;
  app->active = 1 - app->active;
}

static void
same_folder (App *app)
{
  if (here (app)->uri != NULL)
    go_to (app, there (app), here (app)->uri, NULL);
}

/* A server left: the panels that showed it go home. */
static void
leave_server (App *app, const gchar *uri)
{
  gchar *server = g_strndup (uri, 7 + strcspn (uri + 7, "/"));
  gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);
  gint   i;

  for (i = 0; i < 2; i++)
    if (app->pane[i]->uri != NULL &&
        g_str_has_prefix (app->pane[i]->uri, server))
      tui_pane_load (app->pane[i], home, NULL, NULL);
  say (app, FALSE, _("Disconnected from %s"), server + 7);
  g_free (home);
  g_free (server);
}

static void
servers (App *app)
{
  gchar   *current = g_strdup (here (app)->uri);
  gboolean left = FALSE;
  gchar   *uri;

  if (!tui_places_has_ssh ())
    {
      say (app, FALSE, "%s", _("This mcommander was built without SSH"));
      g_free (current);
      return;
    }
  uri = tui_places_servers (current, &left);
  if (left)
    leave_server (app, current);
  else if (uri != NULL)
    go_to (app, here (app), uri, NULL);
  g_free (uri);
  g_free (current);
}

static void
go_home (App *app)
{
  gchar *home = g_filename_to_uri (g_get_home_dir (), NULL, NULL);

  go_to (app, here (app), home, NULL);
  g_free (home);
}

/* The next of the three sets of colours, and which one it is. */
static void
switch_colours (App *app)
{
  static const gchar *const told[] = {
    N_("Colours for a dark terminal"), N_("Colours for a light terminal"),
    N_("The terminal's own colours")
  };
  UiScheme next = (UiScheme) ((scheme_of (app) + 1) % G_N_ELEMENTS (told));

  g_free (app->colours);
  app->colours = g_strdup (scheme_names[next]);
  ui_set_scheme (next);
  say (app, FALSE, "%s", _(told[next]));
}

static void
switch_language (App *app)
{
  g_free (app->language);
  app->language = g_strdup (g_strcmp0 (mc_language_get (), "it") == 0 ? "en"
                                                                       : "it");
  mc_language_set (app->language);
}

/* ---- the list of every command (F9) and the keys ------------------------- */

typedef enum {
  CMD_NONE, CMD_HELP, CMD_RENAME, CMD_VIEW, CMD_EDIT, CMD_NEW_FILE, CMD_COPY,
  CMD_MOVE, CMD_MAKE_FOLDER, CMD_DELETE, CMD_DELETE_FOR_GOOD, CMD_UNDO,
  CMD_MENU, CMD_QUIT, CMD_MARK, CMD_UNMARK, CMD_INVERT, CMD_FIND, CMD_SIZES,
  CMD_GO_TO, CMD_PLACES, CMD_HOME, CMD_REFRESH, CMD_HIDDEN, CMD_SORT_NAME,
  CMD_SORT_EXT, CMD_SORT_SIZE, CMD_SORT_DATE, CMD_SWAP, CMD_SAME, CMD_SHELL,
  CMD_SERVERS, CMD_LANGUAGE, CMD_COLOURS, CMD_FILTER, CMD_PREVIEW,
  CMD_COMMANDS
} Command;

/* The menus at the top: every command, by what it is about. */
static const UiMenuItem file_menu[] = {
  { N_("View"), "F3", CMD_VIEW },
  { N_("Edit"), "F4", CMD_EDIT },
  { N_("New file…"), "Shift+F4", CMD_NEW_FILE },
  { NULL, NULL, 0 },
  { N_("Copy…"), "F5", CMD_COPY },
  { N_("Move…"), "F6", CMD_MOVE },
  { N_("Rename…"), "F2", CMD_RENAME },
  { N_("New Folder…"), "F7", CMD_MAKE_FOLDER },
  { NULL, NULL, 0 },
  { N_("Move to Wastebasket"), "F8  Del", CMD_DELETE },
  { N_("Delete for Good…"), "Shift+F8", CMD_DELETE_FOR_GOOD },
  { N_("Put back from the wastebasket"), "Ctrl+Z", CMD_UNDO },
  { NULL, NULL, 0 },
  { N_("Quit"), "F10  Ctrl+Q", CMD_QUIT },
};
static const UiMenuItem mark_menu[] = {
  { N_("Mark by name…"), "+", CMD_MARK },
  { N_("Unmark by name…"), "-", CMD_UNMARK },
  { N_("Turn the marks round"), "*", CMD_INVERT },
  { NULL, NULL, 0 },
  { N_("Folder Size"), "Ctrl+Space", CMD_SIZES },
};
static const UiMenuItem go_menu[] = {
  { N_("Go to Folder…"), "Ctrl+L", CMD_GO_TO },
  { N_("Home folder"), "~", CMD_HOME },
  { N_("Bookmarks and disks…"), "Ctrl+D", CMD_PLACES },
  { N_("Servers (SSH)…"), "Ctrl+S", CMD_SERVERS },
  { NULL, NULL, 0 },
  { N_("Same folder in the other panel"), "Alt+I", CMD_SAME },
  { N_("Swap the panels"), "Ctrl+U", CMD_SWAP },
  { N_("Refresh"), "Ctrl+R", CMD_REFRESH },
};
static const UiMenuItem view_menu[] = {
  { N_("Filter the names…"), "/", CMD_FILTER },
  { N_("Preview: show or not"), "Alt+P", CMD_PREVIEW },
  { NULL, NULL, 0 },
  { N_("Sort by name"), "Alt+N", CMD_SORT_NAME },
  { N_("Sort by extension"), "Alt+E", CMD_SORT_EXT },
  { N_("Sort by size"), "Alt+S", CMD_SORT_SIZE },
  { N_("Sort by date"), "Alt+D", CMD_SORT_DATE },
  { NULL, NULL, 0 },
  { N_("Hidden files: show or not"), "Alt+H", CMD_HIDDEN },
};
static const UiMenuItem tools_menu[] = {
  { N_("Find a command…"), "Ctrl+P", CMD_COMMANDS },
  { N_("Find Files…"), "Ctrl+F", CMD_FIND },
  { N_("Shell in this folder"), "Ctrl+O", CMD_SHELL },
  { NULL, NULL, 0 },
  { N_("Language: English or Italiano"), NULL, CMD_LANGUAGE },
  { N_("Colours: for a dark terminal, a light one, or its own"), NULL,
    CMD_COLOURS },
};
static const UiMenuItem help_menu[] = {
  { N_("The keys"), "F1", CMD_HELP },
};

static const UiMenu *
menus (gint *n_menus)
{
  static const UiMenu all[] = {
    { N_("File"), file_menu, G_N_ELEMENTS (file_menu) },
    { N_("Mark"), mark_menu, G_N_ELEMENTS (mark_menu) },
    { N_("Go"), go_menu, G_N_ELEMENTS (go_menu) },
    { N_("Panel"), view_menu, G_N_ELEMENTS (view_menu) },
    { N_("Tools"), tools_menu, G_N_ELEMENTS (tools_menu) },
    { N_("Help"), help_menu, G_N_ELEMENTS (help_menu) },
  };

  *n_menus = G_N_ELEMENTS (all);
  return all;
}

static Command
menu (App *app)
{
  gint          n;
  const UiMenu *all = menus (&n);

  return (Command) ui_menu_run (all, n, &app->menu_open);
}

static void
help (void)
{
  ui_message (
      _("The keys"),
      _("Arrows, PgUp, PgDn, Home, End move the cursor; Tab goes to the "
        "other panel.\n"
        "Enter opens; Backspace goes to the folder above.\n"
        "Ins or Space marks; + and - mark and unmark by name; * turns the "
        "marks round.\n"
        "Typing letters finds a name; Esc leaves the search.\n"
        "/ shows only the names with what you type (or *.pdf); Esc shows "
        "them all again.\n"
        "Ctrl+P finds a command by typing a piece of its name.\n"
        "Alt+P shows what the file under the cursor holds in the place of "
        "the other panel; Tab gives the panel back.\n"
        "F3 view, F4 edit, F5 copy, F6 move, F2 rename, F7 new folder.\n"
        "F8 or Del moves to the wastebasket, Ctrl+Z puts back.\n"
        "F9 or Esc opens the menus, with every command and its key: the "
        "arrows go from one to the next. F10 quits."));
}

/* Every command of the menus, to be found by typing. */
static Command
find_command (App *app)
{
  gint          n_menus, m, i, chosen;
  const UiMenu *all = menus (&n_menus);
  GArray       *items = g_array_new (FALSE, FALSE, sizeof (UiFindItem));
  GArray       *ids = g_array_new (FALSE, FALSE, sizeof (gint));
  GPtrArray    *targets = tui_pane_targets (here (app));
  gchar        *on = NULL, *to = NULL, *where = shown_title (there (app)->uri);
  gint          id = CMD_NONE;

  /* What a command on files would work on, told before it is chosen. */
  if (targets->len == 1)
    {
      gchar *name = shown_name (g_ptr_array_index (targets, 0));

      on = g_strdup_printf (_("On: %s"), name);
      g_free (name);
    }
  else if (targets->len > 1)
    on = g_strdup_printf (_("On the %u marked"), targets->len);
  else
    on = g_strdup (_("Nothing to work on here"));
  to = targets->len > 0 ? g_strdup_printf ("%s → %s", on, where)
                        : g_strdup (on);
  for (m = 0; m < n_menus; m++)
    for (i = 0; i < all[m].n_items; i++)
      {
        const UiMenuItem *from = &all[m].items[i];
        UiFindItem        item = { 0 };

        if (from->label == NULL || from->id == CMD_COMMANDS)
          continue;
        item.label = _(from->label);
        item.keys = from->keys;
        item.group = _(all[m].title);
        item.others = from->label;      /* its English name finds it too */
        switch (from->id)
          {
          case CMD_COPY:
          case CMD_MOVE:
            item.note = to;
            break;
          case CMD_DELETE:
          case CMD_DELETE_FOR_GOOD:
          case CMD_SIZES:
            item.note = on;
            break;
          default:
            break;
          }
        g_array_append_val (items, item);
        g_array_append_val (ids, from->id);
      }
  chosen = ui_find (_("Find a command"), (const UiFindItem *) items->data,
                    (gint) items->len);
  if (chosen >= 0)
    id = g_array_index (ids, gint, chosen);
  g_array_unref (items);
  g_array_unref (ids);
  g_ptr_array_unref (targets);
  g_free (where);
  g_free (to);
  g_free (on);
  return (Command) id;
}

static void
switch_preview (App *app)
{
  if (app->preview != NULL)
    g_clear_pointer (&app->preview, tui_preview_free);
  else
    app->preview = tui_preview_new ();
}

/* To the other panel, which the preview gives back. */
static void
go_to_panel (App *app, gint which)
{
  if (which != app->active)
    g_clear_pointer (&app->preview, tui_preview_free);
  app->active = which;
}

static void
run (App *app, Command command)
{
  switch (command)
    {
    case CMD_HELP:            help (); break;
    case CMD_RENAME:          rename_item (app); break;
    case CMD_VIEW:            view_item (app); break;
    case CMD_EDIT:            edit_item (app); break;
    case CMD_NEW_FILE:        new_file (app); break;
    case CMD_COPY:            transfer (app, FALSE); break;
    case CMD_MOVE:            transfer (app, TRUE); break;
    case CMD_MAKE_FOLDER:     make_folder (app); break;
    case CMD_DELETE:          delete_items (app, FALSE); break;
    case CMD_DELETE_FOR_GOOD: delete_items (app, TRUE); break;
    case CMD_UNDO:            undo_delete (app); break;
    case CMD_MENU:            run (app, menu (app)); break;
    case CMD_QUIT:            app->quit = TRUE; break;
    case CMD_MARK:            mark_by_name (app, TRUE); break;
    case CMD_UNMARK:          mark_by_name (app, FALSE); break;
    case CMD_INVERT:          tui_pane_invert_marks (here (app)); break;
    case CMD_FIND:            find_files (app); break;
    case CMD_SIZES:           folder_sizes (app); break;
    case CMD_GO_TO:           go_to_typed (app); break;
    case CMD_PLACES:          places (app); break;
    case CMD_HOME:            go_home (app); break;
    case CMD_REFRESH:         g_hash_table_remove_all (app->sizes);
                              reload_both (app); break;
    case CMD_HIDDEN:          set_hidden (app, !here (app)->show_hidden); break;
    case CMD_SORT_NAME:       sort_by (app, MC_SORT_NAME); break;
    case CMD_SORT_EXT:        sort_by (app, MC_SORT_EXT); break;
    case CMD_SORT_SIZE:       sort_by (app, MC_SORT_SIZE); break;
    case CMD_SORT_DATE:       sort_by (app, MC_SORT_DATE); break;
    case CMD_SWAP:            swap_panes (app); break;
    case CMD_SAME:            same_folder (app); break;
    case CMD_SHELL:           open_shell (app); break;
    case CMD_SERVERS:         servers (app); break;
    case CMD_LANGUAGE:        switch_language (app); break;
    case CMD_COLOURS:         switch_colours (app); break;
    case CMD_FILTER:          tui_pane_set_filter (here (app), ""); break;
    case CMD_PREVIEW:         switch_preview (app); break;
    case CMD_COMMANDS:        run (app, find_command (app)); break;
    case CMD_NONE:            break;
    }
}

/* A click: the panel and the row under it; twice on a row opens it. The
 * wheel moves the cursor; the right button marks. */
static void
on_mouse (App *app)
{
  MEVENT event;
  gint   which, first, rows, row;
  Area   area;

  if (getmouse (&event) != OK)
    return;
  if (event.y == LINES - 1 && (event.bstate & BUTTON1_PRESSED))
    {
      static const Command of_slot[10] = {
        CMD_HELP, CMD_RENAME, CMD_VIEW, CMD_EDIT, CMD_COPY, CMD_MOVE,
        CMD_MAKE_FOLDER, CMD_DELETE, CMD_MENU, CMD_QUIT
      };

      const gchar *const *set;
      gboolean            with_f, spaced;
      gint                at[11], slot = 9;

      bar_layout (at, &set, &with_f, &spaced);
      while (slot > 0 && event.x < at[slot])
        slot--;
      run (app, of_slot[slot]);
      return;
    }
  if (event.y == 0 && (event.bstate & BUTTON1_PRESSED))
    {
      gint          n;
      const UiMenu *all = menus (&n);
      gint          over = ui_menu_at (all, n, event.x);

      if (over >= 0)
        {
          app->menu_open = over;
          run (app, CMD_MENU);
        }
      return;
    }
  which = event.x >= COLS / 2;
  if (app->preview != NULL)
    {
      Area seen = area_of (app, 1 - app->active);

      which = app->active;
      if (event.x >= seen.x && event.x < seen.x + seen.width &&
          event.y >= seen.y && event.y < seen.y + seen.height)
        {
          /* The wheel moves in what is shown; there is nothing to click. */
          if (event.bstate & BUTTON4_PRESSED)
            tui_preview_move (app->preview, -3, AREA_ROWS (seen));
#ifdef BUTTON5_PRESSED
          if (event.bstate & BUTTON5_PRESSED)
            tui_preview_move (app->preview, 3, AREA_ROWS (seen));
#endif
          return;
        }
    }
  area = area_of (app, which);
  first = AREA_FIRST (area);
  rows = AREA_ROWS (area);
  if (event.bstate & BUTTON4_PRESSED)
    {
      tui_pane_move_to (app->pane[which], app->pane[which]->cursor - 3);
      return;
    }
#ifdef BUTTON5_PRESSED
  if (event.bstate & BUTTON5_PRESSED)
    {
      tui_pane_move_to (app->pane[which], app->pane[which]->cursor + 3);
      return;
    }
#endif
  if (event.y < first || event.y >= first + rows)
    {
      if (event.bstate & BUTTON1_PRESSED)
        app->active = which;
      return;
    }
  row = app->pane[which]->top + event.y - first;
  if (row >= tui_pane_count (app->pane[which]))
    {
      app->active = which;
      return;
    }
  app->active = which;
  tui_pane_move_to (app->pane[which], row);
  if (event.bstate & BUTTON3_PRESSED)
    tui_pane_toggle_mark (app->pane[which], row);
  else if (event.bstate & BUTTON1_PRESSED)
    {
      gint64 now = g_get_monotonic_time ();

      if (app->click_pane == which && app->click_row == row &&
          now - app->click_time < 400000)
        {
          app->click_time = 0;
          enter_item (app);
        }
      else
        {
          app->click_time = now;
          app->click_pane = which;
          app->click_row = row;
        }
    }
}

/* While the panel is filtered, what is typed goes to the filter; the arrows,
 * Ins and the F keys work on what is left. TRUE if the key was for it. */
static gboolean
filter_key (App *app, const UiKey *key)
{
  TuiPane *pane = here (app);
  GString *text;

  if (pane->filter == NULL)
    return FALSE;
  if (key->code == UI_KEY_ESC)
    {
      tui_pane_set_filter (pane, NULL);
      return TRUE;
    }
  if (key->code == KEY_BACKSPACE ||
      (key->code == 0 && (key->ch == 127 || key->ch == 8)))
    {
      if (*pane->filter == '\0')
        {
          tui_pane_set_filter (pane, NULL);
          return TRUE;
        }
      text = g_string_new (pane->filter);
      g_string_truncate (text, (gsize) (g_utf8_find_prev_char (
          text->str, text->str + text->len) - text->str));
    }
  else if (key->code == 0 && !key->alt && g_unichar_isprint (key->ch))
    {
      text = g_string_new (pane->filter);
      g_string_append_unichar (text, key->ch);
    }
  else
    /* Nothing found: Enter would open "..", which is not what was typed. */
    return pane->rows->len == 0 && *pane->filter != '\0' &&
           (key->code == KEY_ENTER ||
            (key->code == 0 && (key->ch == '\r' || key->ch == '\n')));
  tui_pane_set_filter (pane, text->str);
  g_string_free (text, TRUE);
  return TRUE;
}

/* While a name is being typed. TRUE if the key was for the search. */
static gboolean
search_key (App *app, const UiKey *key)
{
  TuiPane *pane = here (app);
  gint     found;

  if (key->code == 0 && !key->alt && g_unichar_isprint (key->ch) &&
      (app->search != NULL ||
       (key->ch != '+' && key->ch != '-' && key->ch != '*' &&
        key->ch != ' ' && key->ch != '~' && key->ch != '/')))
    {
      gsize before;

      if (app->search == NULL)
        app->search = g_string_new (NULL);
      before = app->search->len;
      g_string_append_unichar (app->search, key->ch);
      found = tui_pane_find (pane, app->search->str, pane->cursor);
      if (found >= 0)
        tui_pane_move_to (pane, found);
      else
        g_string_truncate (app->search, before);  /* no such name: not taken */
      if (app->search->len == 0)
        {
          g_string_free (app->search, TRUE);
          app->search = NULL;
        }
      return TRUE;
    }
  if (app->search == NULL)
    return FALSE;
  if (key->code == KEY_BACKSPACE ||
      (key->code == 0 && (key->ch == 127 || key->ch == 8)))
    {
      gchar *end = g_utf8_find_prev_char (app->search->str,
                                          app->search->str + app->search->len);

      g_string_truncate (app->search, (gsize) (end - app->search->str));
      if (app->search->len > 0)
        return TRUE;
    }
  else if (key->code == KEY_DOWN && !key->alt)
    {
      /* The next name that matches. */
      found = tui_pane_find (pane, app->search->str, pane->cursor + 1);
      if (found >= 0)
        tui_pane_move_to (pane, found);
      return TRUE;
    }
  g_string_free (app->search, TRUE);
  app->search = NULL;
  /* Esc and Backspace only end the search; any other key ends it and does
   * what it does. */
  return key->code == UI_KEY_ESC || key->code == KEY_BACKSPACE ||
         (key->code == 0 && (key->ch == 127 || key->ch == 8));
}

static void
on_key (App *app, const UiKey *key)
{
  TuiPane *pane = here (app);
  gint     rows = AREA_ROWS (area_of (app, app->active));

  rows = MAX (rows, 1);
  if (key->code == KEY_RESIZE)
    return;
  if (key->code == KEY_MOUSE)
    {
      on_mouse (app);
      return;
    }
  g_clear_pointer (&app->message, g_free);
  if (filter_key (app, key) || search_key (app, key))
    return;
  if (app->preview != NULL && key->alt)
    {
      gint seen = AREA_ROWS (area_of (app, 1 - app->active));
      gint by = key->code == KEY_UP ? -1 : key->code == KEY_DOWN ? 1
                : key->code == KEY_PPAGE ? 1 - seen
                : key->code == KEY_NPAGE ? seen - 1 : 0;

      if (by != 0)
        {
          tui_preview_move (app->preview, by, seen);
          return;
        }
    }

  if (key->alt && key->code == 0)
    switch (g_unichar_tolower (key->ch))
      {
      case 'h': run (app, CMD_HIDDEN); return;
      case 'n': run (app, CMD_SORT_NAME); return;
      case 'e': run (app, CMD_SORT_EXT); return;
      case 's': run (app, CMD_SORT_SIZE); return;
      case 'd': run (app, CMD_SORT_DATE); return;
      case 'i': run (app, CMD_SAME); return;
      case 'p': run (app, CMD_PREVIEW); return;
      default: return;
      }

  switch (key->code)
    {
    case KEY_UP:        tui_pane_move_to (pane, pane->cursor - 1); return;
    case KEY_DOWN:      tui_pane_move_to (pane, pane->cursor + 1); return;
    case KEY_PPAGE:     tui_pane_move_to (pane, pane->cursor - rows + 1); return;
    case KEY_NPAGE:     tui_pane_move_to (pane, pane->cursor + rows - 1); return;
    case KEY_HOME:      tui_pane_move_to (pane, 0); return;
    case KEY_END:       tui_pane_move_to (pane, tui_pane_count (pane) - 1); return;
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_BTAB:      go_to_panel (app, key->code == KEY_LEFT ? 0
                            : key->code == KEY_RIGHT ? 1 : 1 - app->active);
                        return;
    case KEY_ENTER:     enter_item (app); return;
    case KEY_BACKSPACE: if (pane->has_parent) tui_pane_go_up (pane, NULL);
                        return;
    case KEY_IC:        tui_pane_toggle_mark (pane, pane->cursor);
                        tui_pane_move_to (pane, pane->cursor + 1); return;
    case KEY_DC:        run (app, CMD_DELETE); return;
    case KEY_F (1):     run (app, CMD_HELP); return;
    case KEY_F (2):
    case KEY_F (18):    run (app, CMD_RENAME); return;      /* Shift+F6 */
    case KEY_F (3):     run (app, CMD_VIEW); return;
    case KEY_F (4):     run (app, CMD_EDIT); return;
    case KEY_F (16):    run (app, CMD_NEW_FILE); return;    /* Shift+F4 */
    case KEY_F (5):     run (app, CMD_COPY); return;
    case KEY_F (6):     run (app, CMD_MOVE); return;
    case KEY_F (7):     run (app, CMD_MAKE_FOLDER); return;
    case KEY_F (8):     run (app, CMD_DELETE); return;
    case KEY_F (20):    run (app, CMD_DELETE_FOR_GOOD); return; /* Shift+F8 */
    case KEY_SDC:       run (app, CMD_DELETE_FOR_GOOD); return; /* Shift+Del */
    case UI_KEY_ESC:    /* where F9 belongs to the terminal */
    case KEY_F (9):     run (app, CMD_MENU); return;
    case KEY_F (10):    run (app, CMD_QUIT); return;
    case KEY_F (12):    run (app, CMD_SHELL); return;
    case KEY_F (55):    run (app, CMD_FIND); return;        /* Alt+F7 */
    default:            break;
    }
  if (key->code != 0)
    return;
  switch (key->ch)
    {
    case '\t':          go_to_panel (app, 1 - app->active); break;
    case '\r':
    case '\n':          enter_item (app); break;
    case 127:
    case 8:             if (pane->has_parent) tui_pane_go_up (pane, NULL);
                        break;
    case ' ':           tui_pane_toggle_mark (pane, pane->cursor);
                        tui_pane_move_to (pane, pane->cursor + 1); break;
    case '+':           run (app, CMD_MARK); break;
    case '-':           run (app, CMD_UNMARK); break;
    case '*':           run (app, CMD_INVERT); break;
    case '~':           run (app, CMD_HOME); break;
    case '/':           run (app, CMD_FILTER); break;
    case 0:             run (app, CMD_SIZES); break;        /* Ctrl+Space */
    case 4:             run (app, CMD_PLACES); break;       /* Ctrl+D */
    case 6:             run (app, CMD_FIND); break;         /* Ctrl+F */
    case 12:            run (app, CMD_GO_TO); break;        /* Ctrl+L */
    case 15:            run (app, CMD_SHELL); break;        /* Ctrl+O */
    case 16:            run (app, CMD_COMMANDS); break;     /* Ctrl+P */
    case 17:            run (app, CMD_QUIT); break;         /* Ctrl+Q */
    case 18:            run (app, CMD_REFRESH); break;      /* Ctrl+R */
    case 19:            run (app, CMD_SERVERS); break;      /* Ctrl+S */
    case 21:            run (app, CMD_SWAP); break;         /* Ctrl+U */
    case 26:            run (app, CMD_UNDO); break;         /* Ctrl+Z */
    default:            break;
    }
}

int
main (int argc, char **argv)
{
  App          app = { 0 };
  Settings     shared = { 0 };
  gchar       *settings_path;
  const gchar *left = NULL, *right = NULL;
  gint         i;

  for (i = 1; i < argc; i++)
    if (strcmp (argv[i], "--version") == 0)
      {
        /* The tests read here what this one was built with. */
        printf ("mcommander %s%s%s\n", APP_VERSION,
#ifdef TUI_ARCHIVES
                " archives",
#else
                "",
#endif
#ifdef TUI_SSH
                " ssh"
#else
                ""
#endif
                );
        return 0;
      }
    else if (strcmp (argv[i], "--help") == 0 || strcmp (argv[i], "-h") == 0)
      {
        printf ("Usage: mcommander [FOLDER [FOLDER]]\n"
                "Manzolo Commander in a terminal: two panels of files.\n"
                "The folders are those of the left and of the right panel;\n"
                "without them, the ones of the last time.\n"
                "F1 shows the keys, F9 the menus, F10 quits.\n");
        return 0;
      }
    else if (left == NULL)
      left = argv[i];
    else if (right == NULL)
      right = argv[i];
  if (!isatty (STDIN_FILENO) || !isatty (STDOUT_FILENO))
    {
      fprintf (stderr, "mcommander: this program needs a terminal\n");
      return 1;
    }

  mc_vfs_init ();
  tui_places_register ();
  app.pane[0] = tui_pane_new ();
  app.pane[1] = tui_pane_new ();
  app.sizes = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  g_queue_init (&app.undos);
  load_state (&app, left, right);

  settings_path = settings_default_path ();
  settings_set_defaults (&shared);
  settings_load_from (&shared, settings_path);
  g_free (settings_path);

  signal (SIGTERM, on_end_signal);
  signal (SIGHUP, on_end_signal);
  /* Ctrl+C in a program started from here (a shell, an editor) is for that
   * program: a handler, and not "ignore", which the program would inherit. */
  signal (SIGINT, on_ignored_signal);
  signal (SIGQUIT, on_ignored_signal);
  ui_init (mc_accent_find (shared.colours)->colour, scheme_of (&app));
  settings_clear (&shared);

  while (!app.quit && !asked_to_end)
    {
      UiKey    key;
      gboolean waiting = FALSE;

      if (app.preview != NULL)
        {
          tui_preview_aim (app.preview, tui_pane_current (here (&app)),
                           here (&app)->show_hidden);
          waiting = tui_preview_tick (app.preview);
        }
      draw (&app);
      if (ui_read_key (stdscr, waiting ? 40 : 500, &key))
        on_key (&app, &key);
    }
  ui_done ();
  save_state (&app);
  g_free (app.free_uri[0]); g_free (app.free_uri[1]);
  g_free (app.free_text[0]); g_free (app.free_text[1]);
  tui_places_leave (app.pane[0]->uri);
  tui_places_leave (app.pane[1]->uri);

  g_queue_clear_full (&app.undos, undo_free);
  g_hash_table_unref (app.sizes);
  tui_preview_free (app.preview);
  tui_pane_free (app.pane[0]);
  tui_pane_free (app.pane[1]);
  if (app.search != NULL)
    g_string_free (app.search, TRUE);
  g_free (app.message);
  g_free (app.language);
  g_free (app.colours);
  return 0;
}
