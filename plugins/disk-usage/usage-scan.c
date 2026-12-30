/* usage-scan.c - walks a folder and keeps the size of every branch. */
#include "usage-scan.h"

#include <string.h>

#define ATTRIBUTES \
  G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE "," \
  G_FILE_ATTRIBUTE_STANDARD_SIZE "," \
  G_FILE_ATTRIBUTE_STANDARD_ALLOCATED_SIZE "," \
  G_FILE_ATTRIBUTE_UNIX_INODE "," G_FILE_ATTRIBUTE_UNIX_DEVICE "," \
  G_FILE_ATTRIBUTE_UNIX_NLINK

/* A file with several names, by what makes it one. */
typedef struct {
  guint64 device;
  guint64 inode;
} LinkKey;

typedef struct {
  gchar  *name;
  guint64 size;
  guint64 length;
} Loose;                        /* a file of the folder being read */

typedef struct {
  UsageTree     *tree;
  GHashTable    *links;         /* LinkKey* seen */
  guint32        device;
  gboolean       has_device;
  gboolean       apparent;
  guint          keep;
  UsageProgress *progress;
  GCancellable  *cancellable;
  guint64        new_bytes;     /* not yet told to `progress` */
  guint          new_files;
} Scan;

static guint
link_hash (gconstpointer key)
{
  const LinkKey *k = key;

  return (guint) (k->inode ^ (k->inode >> 32) ^ (k->device * 2654435761u));
}

static gboolean
link_equal (gconstpointer a, gconstpointer b)
{
  const LinkKey *x = a, *y = b;

  return x->inode == y->inode && x->device == y->device;
}

static void
link_free (gpointer key)
{
  g_slice_free (LinkKey, key);
}

static UsageNode *
node_new (Scan *scan, UsageNode *parent, UsageKind kind, const gchar *name)
{
  UsageNode *node = g_slice_new0 (UsageNode);

  node->parent = parent;
  node->kind = kind;
  if (name != NULL)
    node->name = g_string_chunk_insert (scan->tree->names, name);
  return node;
}

static guint64
size_in (const Scan *scan, GFileInfo *info)
{
  if (!scan->apparent &&
      g_file_info_has_attribute (info,
                                 G_FILE_ATTRIBUTE_STANDARD_ALLOCATED_SIZE))
    return g_file_info_get_attribute_uint64 (
        info, G_FILE_ATTRIBUTE_STANDARD_ALLOCATED_SIZE);
  /* The length of what has one: files and links, as du counts it. */
  if (scan->apparent &&
      g_file_info_get_file_type (info) != G_FILE_TYPE_REGULAR &&
      g_file_info_get_file_type (info) != G_FILE_TYPE_SYMBOLIC_LINK)
    return 0;
  return g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_STANDARD_SIZE)
             ? (guint64) g_file_info_get_size (info) : 0;
}

/* How long it is, if it is something that has a length. */
static guint64
length_in (GFileInfo *info)
{
  if (g_file_info_get_file_type (info) != G_FILE_TYPE_REGULAR &&
      g_file_info_get_file_type (info) != G_FILE_TYPE_SYMBOLIC_LINK)
    return 0;
  return g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_STANDARD_SIZE)
             ? (guint64) g_file_info_get_size (info) : 0;
}

/* Has this file been counted under another of its names? */
static gboolean
counted_already (Scan *scan, GFileInfo *info)
{
  LinkKey key, *kept;

  if (!g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_UNIX_NLINK) ||
      g_file_info_get_attribute_uint32 (info, G_FILE_ATTRIBUTE_UNIX_NLINK) < 2 ||
      !g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_UNIX_INODE))
    return FALSE;
  key.inode = g_file_info_get_attribute_uint64 (info,
                                                G_FILE_ATTRIBUTE_UNIX_INODE);
  key.device = g_file_info_get_attribute_uint32 (info,
                                                 G_FILE_ATTRIBUTE_UNIX_DEVICE);
  if (g_hash_table_contains (scan->links, &key))
    return TRUE;
  kept = g_slice_new (LinkKey);
  *kept = key;
  g_hash_table_add (scan->links, kept);
  return FALSE;
}

static void
tell (Scan *scan, const gchar *where)
{
  UsageProgress *p = scan->progress;

  if (p == NULL)
    return;
  g_mutex_lock (&p->lock);
  p->bytes += scan->new_bytes;
  p->files += scan->new_files;
  p->dirs = scan->tree->dirs;
  if (where != NULL)
    {
      g_free (p->where);
      p->where = g_filename_display_name (where);
    }
  g_mutex_unlock (&p->lock);
  scan->new_bytes = 0;
  scan->new_files = 0;
}

static gint
by_size (gconstpointer a, gconstpointer b)
{
  const UsageNode *x = *(UsageNode *const *) a, *y = *(UsageNode *const *) b;

  if (x->size != y->size)
    return x->size > y->size ? -1 : 1;
  /* What stands for many comes after what has a name. */
  if (x->name == NULL || y->name == NULL)
    return (x->name == NULL) - (y->name == NULL);
  return strcmp (x->name, y->name);
}

static gint
loose_by_size (gconstpointer a, gconstpointer b)
{
  const Loose *x = a, *y = b;

  if (x->size != y->size)
    return x->size > y->size ? -1 : 1;
  return strcmp (x->name, y->name);
}

static gboolean
stopped (Scan *scan)
{
  if (g_cancellable_is_cancelled (scan->cancellable))
    scan->tree->stopped = TRUE;
  return scan->tree->stopped;
}

/* Fills `node`, a folder whose own size is in it already. FALSE if it
 * could not be listed at all. */
static gboolean
read_folder (Scan *scan, GFile *folder, UsageNode *node, GError **error)
{
  GFileEnumerator *all;
  GFileInfo       *info;
  GError          *problem = NULL;
  GPtrArray       *nodes = g_ptr_array_new ();
  GArray          *loose = g_array_new (FALSE, FALSE, sizeof (Loose));
  guint            i, first_dir_end;
  gboolean         listed = TRUE;

  {
    gchar *path = g_file_get_path (folder);

    tell (scan, path);
    g_free (path);
  }
  all = g_file_enumerate_children (folder, ATTRIBUTES,
                                   G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                   scan->cancellable, &problem);
  if (all == NULL)
    {
      listed = FALSE;
      if (!stopped (scan))
        {
          node->unreadable = 1;
          scan->tree->unreadable++;
        }
      g_propagate_error (error, problem);
      problem = NULL;
    }

  while (all != NULL &&
         (info = g_file_enumerator_next_file (all, scan->cancellable,
                                              &problem)) != NULL)
    {
      const gchar *name = g_file_info_get_name (info);

      if (g_file_info_get_file_type (info) == G_FILE_TYPE_DIRECTORY)
        {
          UsageNode *child = node_new (scan, node, USAGE_DIR, name);

          child->size = size_in (scan, info);
          scan->tree->dirs++;
          if (scan->has_device &&
              g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_UNIX_DEVICE) &&
              g_file_info_get_attribute_uint32 (
                  info, G_FILE_ATTRIBUTE_UNIX_DEVICE) != scan->device)
            {
              child->elsewhere = 1;
              child->size = 0;
              scan->tree->elsewhere++;
            }
          scan->new_bytes += child->size;
          g_ptr_array_add (nodes, child);
        }
      else
        {
          Loose file = { g_strdup (name), 0, 0 };

          if (!counted_already (scan, info))
            {
              file.size = size_in (scan, info);
              file.length = length_in (info);
            }
          g_array_append_val (loose, file);
          node->files++;
          scan->new_bytes += file.size;
          if (++scan->new_files >= 512)
            tell (scan, NULL);
        }
      g_object_unref (info);
    }
  if (problem != NULL)
    {
      /* Not to its end: what was seen stays, and the folder says so. */
      if (!stopped (scan) && !node->unreadable)
        {
          node->unreadable = 1;
          scan->tree->unreadable++;
        }
      g_clear_error (&problem);
    }
  g_clear_object (&all);

  /* The folders inside, now that this one is closed. */
  first_dir_end = nodes->len;
  for (i = 0; i < first_dir_end; i++)
    {
      UsageNode *child = g_ptr_array_index (nodes, i);

      if (!child->elsewhere && !stopped (scan))
        {
          GFile *inside = g_file_get_child (folder, child->name);

          read_folder (scan, inside, child, NULL);
          g_object_unref (inside);
        }
      node->size += child->size;
      node->length += child->length;
      node->files += child->files;
    }

  /* The largest files by themselves, the others together. */
  g_array_sort (loose, loose_by_size);
  {
    guint      kept = loose->len <= scan->keep + 1 ? loose->len : scan->keep;
    UsageNode *rest = NULL;

    for (i = 0; i < loose->len; i++)
      {
        Loose *file = &g_array_index (loose, Loose, i);

        node->size += file->size;
        node->length += file->length;
        if (i < kept)
          {
            UsageNode *child = node_new (scan, node, USAGE_FILE, file->name);

            child->size = file->size;
            child->length = file->length;
            child->files = 1;
            g_ptr_array_add (nodes, child);
          }
        else
          {
            if (rest == NULL)
              {
                rest = node_new (scan, node, USAGE_REST, NULL);
                g_ptr_array_add (nodes, rest);
              }
            rest->size += file->size;
            rest->length += file->length;
            rest->files++;
          }
        g_free (file->name);
      }
  }
  g_array_free (loose, TRUE);

  g_ptr_array_sort (nodes, by_size);
  node->n_children = nodes->len;
  node->children = (UsageNode **) g_ptr_array_free (nodes, FALSE);
  return listed;
}

UsageTree *
usage_scan (const gchar *path, gboolean apparent, guint keep,
            UsageProgress *progress, GCancellable *cancellable,
            GError **error)
{
  Scan       scan = { 0 };
  GFile     *folder = g_file_new_for_path (path);
  GFileInfo *info = g_file_query_info (folder, ATTRIBUTES,
                                       G_FILE_QUERY_INFO_NONE, cancellable,
                                       error);
  UsageTree *tree;
  gchar     *name;

  if (info == NULL)
    {
      g_object_unref (folder);
      return NULL;
    }
  tree = g_new0 (UsageTree, 1);
  tree->path = g_strdup (path);
  tree->names = g_string_chunk_new (4096);
  scan.tree = tree;
  scan.links = g_hash_table_new_full (link_hash, link_equal, link_free, NULL);
  scan.apparent = apparent;
  scan.keep = MAX (keep, 1);
  scan.progress = progress;
  scan.cancellable = cancellable;
  scan.has_device = g_file_info_has_attribute (info,
                                               G_FILE_ATTRIBUTE_UNIX_DEVICE);
  if (scan.has_device)
    scan.device = g_file_info_get_attribute_uint32 (
        info, G_FILE_ATTRIBUTE_UNIX_DEVICE);

  name = g_path_get_basename (path);
  tree->root = node_new (&scan, NULL, USAGE_DIR, name);
  tree->root->size = size_in (&scan, info);
  scan.new_bytes = tree->root->size;
  g_free (name);
  g_object_unref (info);

  if (!read_folder (&scan, folder, tree->root, error) && !tree->stopped)
    g_clear_pointer (&tree, usage_tree_free);
  else
    g_clear_error (error);
  tell (&scan, NULL);
  g_hash_table_destroy (scan.links);
  g_object_unref (folder);
  return tree;
}

static void
node_free (UsageNode *node)
{
  guint i;

  for (i = 0; i < node->n_children; i++)
    node_free (node->children[i]);
  g_free (node->children);
  g_slice_free (UsageNode, node);
}

void
usage_tree_free (UsageTree *tree)
{
  if (tree == NULL)
    return;
  if (tree->root != NULL)
    node_free (tree->root);
  g_string_chunk_free (tree->names);
  g_free (tree->path);
  g_free (tree);
}

gchar *
usage_node_path (const UsageTree *tree, const UsageNode *node)
{
  GPtrArray *parts = g_ptr_array_new ();
  gchar     *path;
  guint      i;

  if (node->kind == USAGE_REST)
    node = node->parent;
  for (; node != NULL && node->parent != NULL; node = node->parent)
    g_ptr_array_add (parts, (gpointer) node->name);
  g_ptr_array_add (parts, tree->path);
  /* From the root down. */
  for (i = 0; i < parts->len / 2; i++)
    {
      gpointer swap = parts->pdata[i];

      parts->pdata[i] = parts->pdata[parts->len - 1 - i];
      parts->pdata[parts->len - 1 - i] = swap;
    }
  g_ptr_array_add (parts, NULL);
  path = g_build_filenamev ((gchar **) parts->pdata);
  g_ptr_array_free (parts, TRUE);
  return path;
}

guint64
usage_children_size (const UsageNode *node)
{
  guint64 sum = 0;
  guint   i;

  for (i = 0; i < node->n_children; i++)
    sum += node->children[i]->size;
  return sum;
}

gboolean
usage_sizes_differ (guint64 size, guint64 length)
{
  guint64 more = MAX (size, length), gap = more - MIN (size, length);

  return gap >= 1000 * 1000 && gap >= more / 10;
}
