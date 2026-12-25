/* pane.c - see pane.h. */
#include "pane.h"
#include "namematch.h"

#include <string.h>

TuiPane *
tui_pane_new (void)
{
  TuiPane *pane = g_new0 (TuiPane, 1);

  pane->all = g_ptr_array_new_with_free_func ((GDestroyNotify) mc_entry_free);
  pane->rows = g_ptr_array_new ();
  pane->marked = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  pane->sort = MC_SORT_NAME;
  return pane;
}

void
tui_pane_free (TuiPane *pane)
{
  if (pane == NULL)
    return;
  g_ptr_array_unref (pane->rows);
  g_ptr_array_unref (pane->all);
  g_hash_table_unref (pane->marked);
  g_free (pane->uri);
  g_free (pane->filter);
  g_free (pane);
}

static gint
compare_rows (gconstpointer a, gconstpointer b, gpointer user_data)
{
  const TuiPane *pane = user_data;

  return mc_entry_compare (*(McEntry *const *) a, *(McEntry *const *) b,
                           pane->sort, pane->descending);
}

/* From `all`, what is shown. */
static void
arrange (TuiPane *pane)
{
  McNameMatch *match = pane->filter != NULL ? mc_name_match_new (pane->filter)
                                            : NULL;
  guint        i;

  g_ptr_array_set_size (pane->rows, 0);
  for (i = 0; i < pane->all->len; i++)
    {
      McEntry *entry = g_ptr_array_index (pane->all, i);

      if ((pane->show_hidden || !entry->is_hidden) &&
          (match == NULL || mc_name_match_test (match, entry->name)))
        g_ptr_array_add (pane->rows, entry);
    }
  if (match != NULL)
    mc_name_match_free (match);
  g_ptr_array_sort_with_data (pane->rows, compare_rows, pane);
}

void
tui_pane_set_filter (TuiPane *pane, const gchar *text)
{
  const McEntry *current = tui_pane_current (pane);
  gchar         *name = current != NULL ? g_strdup (current->name) : NULL;
  gchar         *copy = g_strdup (text);

  g_free (pane->filter);
  pane->filter = copy;
  arrange (pane);
  if (!tui_pane_move_to_name (pane, name))
    tui_pane_move_to (pane, copy != NULL && *copy != '\0' && pane->has_parent
                                ? 1 : 0);
  g_free (name);
}

guint
tui_pane_unfiltered (const TuiPane *pane)
{
  guint i, n = 0;

  for (i = 0; i < pane->all->len; i++)
    if (pane->show_hidden ||
        !((McEntry *) g_ptr_array_index (pane->all, i))->is_hidden)
      n++;
  return n;
}

gint
tui_pane_count (const TuiPane *pane)
{
  return (gint) pane->rows->len + (pane->has_parent ? 1 : 0);
}

const McEntry *
tui_pane_entry (const TuiPane *pane, gint row)
{
  gint index = row - (pane->has_parent ? 1 : 0);

  if (index < 0 || index >= (gint) pane->rows->len)
    return NULL;
  return g_ptr_array_index (pane->rows, index);
}

const McEntry *
tui_pane_current (const TuiPane *pane)
{
  return tui_pane_entry (pane, pane->cursor);
}

void
tui_pane_move_to (TuiPane *pane, gint row)
{
  gint count = tui_pane_count (pane);

  pane->cursor = count == 0 ? 0 : CLAMP (row, 0, count - 1);
}

gboolean
tui_pane_move_to_name (TuiPane *pane, const gchar *name)
{
  gint row, count = tui_pane_count (pane);

  if (name == NULL)
    return FALSE;
  for (row = 0; row < count; row++)
    {
      const McEntry *entry = tui_pane_entry (pane, row);

      if (entry != NULL && strcmp (entry->name, name) == 0)
        {
          pane->cursor = row;
          return TRUE;
        }
    }
  return FALSE;
}

void
tui_pane_scroll (TuiPane *pane, gint height)
{
  gint count = tui_pane_count (pane);

  if (height <= 0)
    return;
  if (pane->cursor < pane->top)
    pane->top = pane->cursor;
  if (pane->cursor >= pane->top + height)
    pane->top = pane->cursor - height + 1;
  /* No empty rows below the last while there are some above the first. */
  if (pane->top > MAX (0, count - height))
    pane->top = MAX (0, count - height);
  if (pane->top < 0)
    pane->top = 0;
}

/* Replaces what is shown. Takes `entries`. */
static void
set_contents (TuiPane *pane, const gchar *uri, GPtrArray *entries)
{
  const McVfs *vfs = mc_vfs_for_uri (uri);
  gchar       *parent = vfs->get_parent (uri);
  gchar       *copy = g_strdup (uri);

  g_ptr_array_set_size (pane->rows, 0);
  g_ptr_array_unref (pane->all);
  pane->all = entries;
  /* Read again it keeps its filter; another folder has none. */
  if (g_strcmp0 (pane->uri, copy) != 0)
    g_clear_pointer (&pane->filter, g_free);
  g_free (pane->uri);
  pane->uri = copy;
  pane->has_parent = parent != NULL;
  g_free (parent);
  arrange (pane);
}

gboolean
tui_pane_load (TuiPane *pane, const gchar *uri, const gchar *on,
               GError **error)
{
  GPtrArray *entries = mc_vfs_for_uri (uri)->list (uri, NULL, error);

  if (entries == NULL)
    return FALSE;
  g_clear_pointer (&pane->filter, g_free);
  set_contents (pane, uri, entries);
  g_hash_table_remove_all (pane->marked);
  pane->cursor = 0;
  pane->top = 0;
  tui_pane_move_to_name (pane, on);
  return TRUE;
}

void
tui_pane_reload (TuiPane *pane)
{
  const McEntry *current = tui_pane_current (pane);
  gchar         *name = current != NULL ? g_strdup (current->name) : NULL;
  gchar         *uri = g_strdup (pane->uri);
  gint           was = pane->cursor;
  GPtrArray     *entries = NULL;
  GHashTableIter iter;
  gpointer       key;
  guint          i;

  if (uri == NULL)
    return;
  /* The folder may be gone (deleted from the other pane, a stick taken
   * out): then the first one above it that answers. */
  while ((entries = mc_vfs_for_uri (uri)->list (uri, NULL, NULL)) == NULL)
    {
      gchar *parent = mc_vfs_for_uri (uri)->get_parent (uri);

      if (parent == NULL)
        break;
      g_free (uri);
      uri = parent;
      g_clear_pointer (&name, g_free);
      was = 0;
    }
  if (entries == NULL)
    {
      g_free (uri);
      g_free (name);
      return;
    }
  set_contents (pane, uri, entries);

  /* Marks of what is gone go with it. */
  g_hash_table_iter_init (&iter, pane->marked);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    {
      gboolean there = FALSE;

      for (i = 0; i < pane->all->len && !there; i++)
        {
          const McEntry *entry = g_ptr_array_index (pane->all, i);

          there = (pane->show_hidden || !entry->is_hidden) &&
                  strcmp (entry->name, key) == 0;
        }
      if (!there)
        g_hash_table_iter_remove (&iter);
    }
  if (!tui_pane_move_to_name (pane, name))
    tui_pane_move_to (pane, was);
  g_free (name);
  g_free (uri);
}

/* The same place, with or without the "/" at the end. */
static gboolean
same_location (const gchar *a, const gchar *b)
{
  gsize la = strlen (a), lb = strlen (b);

  while (la > 1 && a[la - 1] == '/')
    la--;
  while (lb > 1 && b[lb - 1] == '/')
    lb--;
  return la == lb && strncmp (a, b, la) == 0;
}

gboolean
tui_pane_go_up (TuiPane *pane, GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (pane->uri);
  gchar       *parent = vfs->get_parent (pane->uri);
  gchar       *left;
  GPtrArray   *siblings;
  gboolean     ok;
  guint        i;

  if (parent == NULL)
    return FALSE;
  left = g_strdup (pane->uri);
  ok = tui_pane_load (pane, parent, NULL, error);
  if (ok)
    {
      /* The folder just left, found by its location: its name may be
       * written in another way than the end of the location. */
      siblings = pane->rows;
      for (i = 0; i < siblings->len; i++)
        {
          const McEntry *entry = g_ptr_array_index (siblings, i);

          if (same_location (entry->uri, left))
            {
              pane->cursor = (gint) i + (pane->has_parent ? 1 : 0);
              break;
            }
        }
    }
  g_free (left);
  g_free (parent);
  return ok;
}

void
tui_pane_set_sort (TuiPane *pane, McSortColumn column, gboolean descending)
{
  const McEntry *current = tui_pane_current (pane);
  gchar         *name = current != NULL ? g_strdup (current->name) : NULL;

  pane->sort = column;
  pane->descending = descending;
  arrange (pane);
  if (!tui_pane_move_to_name (pane, name))
    tui_pane_move_to (pane, pane->cursor);
  g_free (name);
}

void
tui_pane_set_hidden (TuiPane *pane, gboolean show_hidden)
{
  const McEntry *current = tui_pane_current (pane);
  gchar         *name = current != NULL ? g_strdup (current->name) : NULL;
  guint          i;

  pane->show_hidden = show_hidden;
  arrange (pane);
  /* What is not shown any more is not marked either: a command would work
   * on files nobody sees. */
  if (!show_hidden)
    for (i = 0; i < pane->all->len; i++)
      {
        const McEntry *entry = g_ptr_array_index (pane->all, i);

        if (entry->is_hidden)
          g_hash_table_remove (pane->marked, entry->name);
      }
  if (!tui_pane_move_to_name (pane, name))
    tui_pane_move_to (pane, pane->cursor);
  g_free (name);
}

gboolean
tui_pane_is_marked (const TuiPane *pane, gint row)
{
  const McEntry *entry = tui_pane_entry (pane, row);

  return entry != NULL && g_hash_table_contains (pane->marked, entry->name);
}

void
tui_pane_toggle_mark (TuiPane *pane, gint row)
{
  const McEntry *entry = tui_pane_entry (pane, row);

  if (entry == NULL)
    return;
  if (!g_hash_table_remove (pane->marked, entry->name))
    g_hash_table_add (pane->marked, g_strdup (entry->name));
}

guint
tui_pane_mark_matching (TuiPane *pane, const gchar *pattern, gboolean mark)
{
  McNameMatch *match = mc_name_match_new (pattern);
  guint        i, changed = 0;

  for (i = 0; i < pane->rows->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (pane->rows, i);

      if (!mc_name_match_test (match, entry->name))
        continue;
      if (mark && !g_hash_table_contains (pane->marked, entry->name))
        {
          g_hash_table_add (pane->marked, g_strdup (entry->name));
          changed++;
        }
      else if (!mark && g_hash_table_remove (pane->marked, entry->name))
        changed++;
    }
  mc_name_match_free (match);
  return changed;
}

void
tui_pane_invert_marks (TuiPane *pane)
{
  guint i;

  for (i = 0; i < pane->rows->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (pane->rows, i);

      if (!g_hash_table_remove (pane->marked, entry->name))
        g_hash_table_add (pane->marked, g_strdup (entry->name));
    }
}

void
tui_pane_clear_marks (TuiPane *pane)
{
  guint i;

  for (i = 0; i < pane->rows->len; i++)
    g_hash_table_remove (pane->marked,
                         ((McEntry *) g_ptr_array_index (pane->rows, i))->name);
}

guint
tui_pane_marked_count (const TuiPane *pane)
{
  guint i, n = 0;

  for (i = 0; i < pane->rows->len; i++)
    n += g_hash_table_contains (
        pane->marked, ((McEntry *) g_ptr_array_index (pane->rows, i))->name);
  return n;
}

guint
tui_pane_marked_hidden (const TuiPane *pane)
{
  return g_hash_table_size (pane->marked) - tui_pane_marked_count (pane);
}

guint64
tui_pane_marked_size (const TuiPane *pane)
{
  guint64 bytes = 0;
  guint   i;

  for (i = 0; i < pane->rows->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (pane->rows, i);

      if (!entry->is_dir && g_hash_table_contains (pane->marked, entry->name))
        bytes += entry->size;
    }
  return bytes;
}

GPtrArray *
tui_pane_targets (const TuiPane *pane)
{
  GPtrArray *targets = g_ptr_array_new_with_free_func (
      (GDestroyNotify) mc_entry_free);
  guint      i;

  for (i = 0; i < pane->rows->len; i++)
    {
      const McEntry *entry = g_ptr_array_index (pane->rows, i);

      if (g_hash_table_contains (pane->marked, entry->name))
        g_ptr_array_add (targets, mc_entry_copy (entry));
    }
  if (targets->len == 0 && tui_pane_marked_hidden (pane) == 0 &&
      tui_pane_current (pane) != NULL)
    g_ptr_array_add (targets, mc_entry_copy (tui_pane_current (pane)));
  return targets;
}

gint
tui_pane_find (const TuiPane *pane, const gchar *text, gint from)
{
  gint   count = tui_pane_count (pane), pass, i;
  gchar *wanted;

  if (text == NULL || *text == '\0' || count == 0)
    return -1;
  wanted = g_utf8_casefold (text, -1);
  for (pass = 0; pass < 2; pass++)
    for (i = 0; i < count; i++)
      {
        gint           row = (CLAMP (from, 0, count - 1) + i) % count;
        const McEntry *entry = tui_pane_entry (pane, row);
        gchar         *valid, *name;
        gboolean       found;

        if (entry == NULL)
          continue;
        valid = g_utf8_make_valid (entry->name, -1);
        name = g_utf8_casefold (valid, -1);
        found = pass == 0 ? g_str_has_prefix (name, wanted)
                          : strstr (name, wanted) != NULL;
        g_free (name);
        g_free (valid);
        if (found)
          {
            g_free (wanted);
            return row;
          }
      }
  g_free (wanted);
  return -1;
}
