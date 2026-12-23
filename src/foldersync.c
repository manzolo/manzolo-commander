/* foldersync.c - what differs between two folders. See foldersync.h. */
#include "foldersync.h"
#include "i18n.h"

#include <string.h>

#define SAME_TIME 2             /* seconds */
#define BLOCK (256 * 1024)

typedef struct {
  const McSyncOptions *options;
  GPtrArray           *items;
  void               (*entering) (const gchar *path, gpointer data);
  gpointer             data;
  GCancellable        *cancellable;
} Compare;

static void
item_free (gpointer data)
{
  McSyncItem *item = data;

  mc_entry_free (item->left);
  mc_entry_free (item->right);
  g_free (item->path);
  g_free (item->note);
  g_free (item->stamps[0]);
  g_free (item->stamps[1]);
  g_free (item);
}

/* ---- two files --------------------------------------------------------------- */

/* Reads until the buffer is full or the file ends. */
static gssize
fill (GInputStream *in, gchar *buffer, GCancellable *cancellable,
      GError **error)
{
  gsize n = 0;

  if (!g_input_stream_read_all (in, buffer, BLOCK, &n, cancellable, error))
    return -1;
  return n;
}

/* Byte by byte. If one cannot be read, `error` is set. */
static gboolean
same_content (const McEntry *left, const McEntry *right,
              GCancellable *cancellable, GError **error)
{
  GInputStream *a, *b;
  gchar        *block_a, *block_b;
  gssize        n_a, n_b;
  gboolean      same = FALSE;

  a = mc_vfs_for_uri (left->uri)->open_read (left->uri, cancellable, error);
  if (a == NULL)
    return FALSE;
  b = mc_vfs_for_uri (right->uri)->open_read (right->uri, cancellable, error);
  if (b == NULL)
    {
      g_object_unref (a);
      return FALSE;
    }
  block_a = g_malloc (BLOCK);
  block_b = g_malloc (BLOCK);
  for (;;)
    {
      n_a = fill (a, block_a, cancellable, error);
      n_b = n_a < 0 ? -1 : fill (b, block_b, cancellable, error);
      if (n_a < 0 || n_b < 0 || n_a != n_b ||
          memcmp (block_a, block_b, n_a) != 0)
        break;
      if (n_a < BLOCK)
        {
          same = TRUE;
          break;
        }
    }
  g_free (block_a);
  g_free (block_b);
  g_object_unref (a);
  g_object_unref (b);
  return same;
}

/* What a link points to, as it is written; NULL if that is not known. */
static gchar *
link_target (const McEntry *entry)
{
  GFile     *file;
  GFileInfo *info;
  gchar     *target = NULL;

  if (mc_vfs_for_uri (entry->uri) != mc_vfs_gio ())
    return NULL;
  file = g_file_new_for_uri (entry->uri);
  info = g_file_query_info (file, G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET,
                            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
  if (info != NULL)
    {
      target = g_strdup (g_file_info_get_attribute_byte_string (
          info, G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET));
      g_object_unref (info);
    }
  g_object_unref (file);
  return target;
}

static McSyncState
compare_files (Compare *c, const McEntry *left, const McEntry *right,
               GError **error)
{
  gint64 apart = left->mtime - right->mtime;

  /* Links are copied as links: what counts is where they point. */
  if (left->is_symlink || right->is_symlink)
    {
      gchar   *a = left->is_symlink ? link_target (left) : NULL;
      gchar   *b = right->is_symlink ? link_target (right) : NULL;
      gboolean same = a != NULL && g_strcmp0 (a, b) == 0;

      g_free (a);
      g_free (b);
      return same ? MC_SYNC_SAME : MC_SYNC_DIFFERENT;
    }
  if (left->size == right->size)
    {
      if (c->options->content)
        {
          GError *local_error = NULL;

          if (same_content (left, right, c->cancellable, &local_error))
            return MC_SYNC_SAME;
          if (local_error != NULL)
            {
              g_propagate_error (error, local_error);
              return MC_SYNC_BLOCKED;
            }
        }
      else if (ABS (apart) <= SAME_TIME)
        return MC_SYNC_SAME;
    }
  /* A date that is not known says nothing. */
  if (left->mtime == 0 || right->mtime == 0 || ABS (apart) <= SAME_TIME)
    return MC_SYNC_DIFFERENT;
  return apart > 0 ? MC_SYNC_LEFT_NEWER : MC_SYNC_RIGHT_NEWER;
}

/* ---- two folders --------------------------------------------------------------- */

static gboolean
is_folder (const McEntry *entry)
{
  return entry->is_dir && !entry->is_symlink;
}

/* On Windows "A" and "a" are the same file. */
static gint
compare_names (const McEntry *a, const McEntry *b)
{
#ifdef G_OS_WIN32
  gchar *key_a = g_utf8_casefold (a->name, -1);
  gchar *key_b = g_utf8_casefold (b->name, -1);
  gint   order = strcmp (key_a, key_b);

  g_free (key_a);
  g_free (key_b);
  return order;
#else
  return strcmp (a->name, b->name);
#endif
}

static gint
by_name (gconstpointer a, gconstpointer b)
{
  return compare_names (*(McEntry *const *) a, *(McEntry *const *) b);
}

static McSyncItem *
add_item (Compare *c, const gchar *under, const McEntry *left,
          const McEntry *right, McSyncState state)
{
  McSyncItem  *item = g_new0 (McSyncItem, 1);
  const gchar *name = left != NULL ? left->name : right->name;

  item->path = *under == '\0' ? g_strdup (name)
                              : g_strconcat (under, "/", name, NULL);
  item->left = left != NULL ? mc_entry_copy (left) : NULL;
  item->right = right != NULL ? mc_entry_copy (right) : NULL;
  item->state = state;
  item->leave_hidden = !c->options->hidden;
  if (left != NULL && right != NULL && state != MC_SYNC_SAME &&
      state != MC_SYNC_BLOCKED)
    {
      item->stamps[0] = mc_op_stamp (left->uri);
      item->stamps[1] = mc_op_stamp (right->uri);
    }
  g_ptr_array_add (c->items, item);
  return item;
}

static gboolean compare_folders (Compare *c, const gchar *left,
                                 const gchar *right, const gchar *under,
                                 GError **error);

static void
compare_pair (Compare *c, const McEntry *left, const McEntry *right,
              const gchar *under)
{
  McSyncItem *item;
  GError     *error = NULL;

  if (is_folder (left) != is_folder (right))
    {
      item = add_item (c, under, left, right, MC_SYNC_BLOCKED);
      item->note = g_strdup (_("a file on one side, a folder on the other"));
    }
  else if (is_folder (left))
    {
      gchar *path = *under == '\0' ? g_strdup (left->name)
                                   : g_strconcat (under, "/", left->name, NULL);

      if (!compare_folders (c, left->uri, right->uri, path, &error) &&
          !g_cancellable_is_cancelled (c->cancellable))
        {
          item = add_item (c, under, left, right, MC_SYNC_BLOCKED);
          item->note = g_strdup (error->message);
        }
      g_free (path);
    }
  else
    {
      McSyncState state = compare_files (c, left, right, &error);

      item = add_item (c, under, left, right, state);
      if (error != NULL)
        item->note = g_strdup (error->message);
    }
  g_clear_error (&error);
}

/* Both lists before anything is said of them: from a folder that cannot be
 * read nothing is missing. */
static gboolean
compare_folders (Compare *c, const gchar *left_uri, const gchar *right_uri,
                 const gchar *under, GError **error)
{
  GPtrArray *left, *right;
  guint      i = 0, j = 0;

  if (c->entering != NULL)
    c->entering (under, c->data);
  left = mc_vfs_for_uri (left_uri)->list (left_uri, c->cancellable, error);
  if (left == NULL)
    return FALSE;
  right = mc_vfs_for_uri (right_uri)->list (right_uri, c->cancellable, error);
  if (right == NULL)
    {
      g_ptr_array_unref (left);
      return FALSE;
    }
  g_ptr_array_sort (left, by_name);
  g_ptr_array_sort (right, by_name);

  while ((i < left->len || j < right->len) &&
         !g_cancellable_is_cancelled (c->cancellable))
    {
      const McEntry *a = i < left->len ? g_ptr_array_index (left, i) : NULL;
      const McEntry *b = j < right->len ? g_ptr_array_index (right, j) : NULL;
      gint           order = a == NULL ? 1 : b == NULL ? -1
                                                       : compare_names (a, b);

      if (order <= 0)
        i++;
      else
        a = NULL;
      if (order >= 0)
        j++;
      else
        b = NULL;
      /* Hidden on either side is hidden: not half a pair. */
      if (!c->options->hidden && ((a != NULL && a->is_hidden) ||
                                  (b != NULL && b->is_hidden)))
        continue;
      if (!c->options->subfolders && (a == NULL || is_folder (a)) &&
          (b == NULL || is_folder (b)))
        continue;
      if (a != NULL && b != NULL)
        compare_pair (c, a, b, under);
      else
        add_item (c, under, a, b,
                  a != NULL ? MC_SYNC_LEFT_ONLY : MC_SYNC_RIGHT_ONLY);
    }
  g_ptr_array_unref (left);
  g_ptr_array_unref (right);
  return TRUE;
}

GPtrArray *
mc_sync_compare (const gchar *left_uri, const gchar *right_uri,
                 const McSyncOptions *options,
                 void (*entering) (const gchar *path, gpointer data),
                 gpointer data, GCancellable *cancellable, GError **error)
{
  Compare c = { options, g_ptr_array_new_with_free_func (item_free), entering,
                data, cancellable };

  if (!compare_folders (&c, left_uri, right_uri, "", error) ||
      g_cancellable_set_error_if_cancelled (cancellable, error))
    {
      g_ptr_array_unref (c.items);
      return NULL;
    }
  return c.items;
}

/* ---- the copies ------------------------------------------------------------------ */

gboolean
mc_sync_can_go (const McSyncItem *item, McSyncWay way)
{
  if (way == MC_SYNC_SKIP)
    return TRUE;
  if (item->state == MC_SYNC_SAME || item->state == MC_SYNC_BLOCKED)
    return FALSE;
  return (way == MC_SYNC_TO_RIGHT ? item->left : item->right) != NULL;
}

McSyncWay
mc_sync_propose (const McSyncItem *item, gboolean to_right, gboolean to_left)
{
  switch (item->state)
    {
    case MC_SYNC_LEFT_ONLY:
    case MC_SYNC_LEFT_NEWER:
      return to_right ? MC_SYNC_TO_RIGHT : MC_SYNC_SKIP;
    case MC_SYNC_RIGHT_ONLY:
    case MC_SYNC_RIGHT_NEWER:
      return to_left ? MC_SYNC_TO_LEFT : MC_SYNC_SKIP;
    default:
      return MC_SYNC_SKIP;
    }
}

McSyncCopy *
mc_sync_copy_new (const McSyncItem *item, McSyncWay way,
                  const gchar *left_uri, const gchar *right_uri)
{
  McSyncCopy    *copy = g_new0 (McSyncCopy, 1);
  const McEntry *from = way == MC_SYNC_TO_RIGHT ? item->left : item->right;
  const McEntry *over = way == MC_SYNC_TO_RIGHT ? item->right : item->left;
  gchar        **parts = g_strsplit (item->path, "/", -1);
  guint          i;

  copy->item = mc_entry_copy (from);
  copy->replaces = over != NULL ? mc_entry_copy (over) : NULL;
  copy->stamp = g_strdup (item->stamps[way == MC_SYNC_TO_RIGHT ? 1 : 0]);
  copy->leave_hidden = item->leave_hidden;
  copy->dst_dir = g_strdup (way == MC_SYNC_TO_RIGHT ? right_uri : left_uri);
  for (i = 0; parts[i] != NULL && parts[i + 1] != NULL; i++)
    {
      gchar *child = mc_vfs_for_uri (copy->dst_dir)->get_child (copy->dst_dir,
                                                                parts[i]);

      g_free (copy->dst_dir);
      copy->dst_dir = child;
    }
  g_strfreev (parts);
  return copy;
}

void
mc_sync_copy_free (McSyncCopy *copy)
{
  mc_entry_free (copy->item);
  mc_entry_free (copy->replaces);
  g_free (copy->dst_dir);
  g_free (copy->stamp);
  g_free (copy);
}

gboolean
mc_sync_copy_run (const McSyncCopy *copy, McOpContext *context,
                  GError **error)
{
  const McVfs *vfs = mc_vfs_for_uri (copy->dst_dir);
  /* On Windows the two may differ in the case. */
  const gchar *name = copy->replaces != NULL ? copy->replaces->name
                                             : copy->item->name;
  gchar       *uri = vfs->get_child (copy->dst_dir, name);
  McEntry     *now = vfs->stat (uri, context->cancellable, NULL);
  gchar       *stamp = copy->stamp != NULL ? mc_op_stamp (uri) : NULL;
  gboolean     as_seen, ok = TRUE;

  g_free (uri);
  as_seen = now == NULL
      ? copy->replaces == NULL
      : copy->replaces != NULL && now->size == copy->replaces->size &&
            now->mtime == copy->replaces->mtime &&
            is_folder (now) == is_folder (copy->replaces) &&
            g_strcmp0 (stamp, copy->stamp) == 0;
  g_free (stamp);
  mc_entry_free (now);
  if (g_cancellable_set_error_if_cancelled (context->cancellable, error))
    return FALSE;
  if (!as_seen)
    context->files_skipped++;
  else
    {
      context->overwrite = copy->replaces != NULL;
      context->leave_hidden = copy->leave_hidden;
      ok = mc_op_copy (copy->item->uri, copy->dst_dir, name, context, error);
      context->leave_hidden = FALSE;
    }
  return ok;
}
