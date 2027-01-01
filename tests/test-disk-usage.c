/* test-disk-usage.c - the plugin "disk-usage" without its window: what it
 * counts in a folder made here, against du where there is one, and where
 * the pieces of its two drawings go. */
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>
#ifdef G_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "usage-layout.h"
#include "usage-scan.h"

static gchar *root;

static gchar *
at (const gchar *path)
{
  return g_build_filename (root, path, NULL);
}

/* A file of `size` bytes, its folders made. */
static void
make_file (const gchar *path, gsize size)
{
  gchar *full = at (path), *dir = g_path_get_dirname (full);
  gchar *bytes = g_malloc (size + 1);

  memset (bytes, 'x', size);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);
  g_assert_true (g_file_set_contents (full, bytes, (gssize) size, NULL));
  g_free (bytes);
  g_free (dir);
  g_free (full);
}

static const UsageNode *
child_named (const UsageNode *node, const gchar *name)
{
  guint i;

  for (i = 0; i < node->n_children; i++)
    if (g_strcmp0 (node->children[i]->name, name) == 0)
      return node->children[i];
  return NULL;
}

/* What du says of a folder, in bytes; FALSE where there is no du. */
static gboolean
du_says (const gchar *path, const gchar *how, guint64 *bytes)
{
  const gchar *argv[] = { "du", how, "--", path, NULL };
  gchar       *out = NULL;
  gint         status = 1;
  gboolean     ok = g_spawn_sync (NULL, (gchar **) argv, NULL,
                                  G_SPAWN_SEARCH_PATH |
                                  G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                                  &out, NULL, &status, NULL) && status == 0;

  if (ok)
    *bytes = g_ascii_strtoull (out, NULL, 10);
  g_free (out);
  return ok;
}

static void
make_tree (void)
{
  make_file ("tree/a/big.bin", 5000);
  make_file ("tree/a/small.txt", 10);
  make_file ("tree/b/c/deep.dat", 300);
  make_file ("tree/b/c/deeper/leaf", 120000);
  make_file ("tree/top.txt", 7);
  make_file ("tree/empty/.keep", 0);
#ifdef G_OS_UNIX
  {
    gchar *big = at ("tree/a/big.bin"), *twin = at ("tree/b/twin.bin");
    gchar *loop = at ("tree/b/c/back");

    /* a second name for the same file, and a link that would never end */
    g_assert_cmpint (link (big, twin), ==, 0);
    g_assert_cmpint (symlink ("../..", loop), ==, 0);
    g_free (big);
    g_free (twin);
    g_free (loop);
  }
#endif
}

static void
test_counts (void)
{
  gchar           *path = at ("tree");
  GError          *error = NULL;
  UsageProgress    progress = { 0 };
  UsageTree       *tree;
  const UsageNode *a, *b, *c, *deeper, *leaf;
  gchar           *where;
  guint64          du, big;

  g_mutex_init (&progress.lock);
  tree = usage_scan (path, TRUE, 64, &progress, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (tree);
  g_assert_false (tree->stopped);
  g_assert_cmpuint (tree->unreadable, ==, 0);
  g_assert_cmpstr (tree->root->name, ==, "tree");
  g_assert_cmpuint (tree->dirs, ==, 5);

  a = child_named (tree->root, "a");
  b = child_named (tree->root, "b");
  g_assert_nonnull (a);
  g_assert_nonnull (b);
  g_assert_cmpuint (a->kind, ==, USAGE_DIR);
  /* the lengths of the files, to the byte. big.bin has a second name in b,
   * and the 5000 bytes go to the one the disk gives first: here or there */
  big = child_named (a, "big.bin")->size;
#ifdef G_OS_UNIX
  g_assert_true (big == 5000 || big == 0);
#else
  g_assert_cmpuint (big, ==, 5000);
#endif
  g_assert_cmpuint (child_named (a, "small.txt")->size, ==, 10);
  g_assert_cmpuint (usage_children_size (a), ==, big + 10);
  g_assert_cmpuint (child_named (tree->root, "top.txt")->size, ==, 7);
  g_assert_cmpuint (child_named (tree->root, "top.txt")->kind, ==, USAGE_FILE);
  c = child_named (b, "c");
  deeper = child_named (c, "deeper");
  leaf = child_named (deeper, "leaf");
  g_assert_cmpuint (leaf->size, ==, 120000);
  g_assert_true (leaf->parent == deeper && deeper->parent == c);
  /* a folder holds what its folders hold: lengths alone, so to the byte */
  g_assert_cmpuint (deeper->size, ==, 120000);
  g_assert_cmpuint (a->size, ==, big + 10);
  g_assert_cmpuint (child_named (tree->root, "empty")->size, ==, 0);
  /* the largest first */
  g_assert_true (tree->root->children[0] == b);
  g_assert_true (c->children[0] == deeper);
#ifdef G_OS_UNIX
  /* the second name of big.bin weighs nothing, but is a file; the link is
   * one more, as long as what it says, and nobody went through it */
  g_assert_cmpuint (child_named (b, "twin.bin")->size +
                    child_named (a, "big.bin")->size, ==, 5000);
  g_assert_cmpuint (child_named (c, "back")->kind, ==, USAGE_FILE);
  g_assert_cmpuint (child_named (c, "back")->size, ==, 5);
  g_assert_cmpuint (child_named (c, "back")->n_children, ==, 0);
  g_assert_cmpuint (tree->root->files, ==, 8);
  g_assert_cmpuint (b->files, ==, 4);
  g_assert_cmpuint (c->size, ==, 120305);
  g_assert_cmpuint (tree->root->size, ==, 125322);
#else
  g_assert_cmpuint (tree->root->files, ==, 6);
  g_assert_cmpuint (c->size, ==, 120300);
  g_assert_cmpuint (tree->root->size, ==, 125317);
#endif
  /* what the window was told while it went */
  g_assert_cmpuint (progress.files, ==, tree->root->files);
  g_assert_cmpuint (progress.bytes, ==, tree->root->size);
  g_assert_cmpuint (progress.dirs, ==, 5);
  g_assert_nonnull (progress.where);

  where = usage_node_path (tree, leaf);
  g_assert_true (g_str_has_suffix (where, "/tree/b/c/deeper/leaf") ||
                 g_str_has_suffix (where, "\\tree\\b\\c\\deeper\\leaf"));
  g_assert_true (g_file_test (where, G_FILE_TEST_IS_REGULAR));
  g_free (where);
  where = usage_node_path (tree, tree->root);
  g_assert_cmpstr (where, ==, path);
  g_free (where);

  usage_tree_free (tree);

  /* The room taken on the disk depends on the disk: du counts it the same
   * way, the folders' own entries too, and must say the same to the byte. */
  tree = usage_scan (path, FALSE, 64, NULL, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (tree->root->files, ==, progress.files);
#ifdef G_OS_UNIX
  if (du_says (path, "-sB1", &du))
    g_assert_cmpuint (tree->root->size, ==, du);
  else
    g_test_message ("no du here: the room on the disk is not checked");
#else
  (void) du;
  (void) du_says;
#endif
  usage_tree_free (tree);

  g_free (progress.where);
  g_mutex_clear (&progress.lock);
  g_free (path);
}

/* Of many files the largest have a piece each, the others one together. */
static void
test_rest (void)
{
  gchar           *path = at ("many");
  UsageTree       *tree;
  const UsageNode *rest;
  guint            i;

  for (i = 1; i <= 10; i++)
    {
      gchar *name = g_strdup_printf ("many/f%02u", i);

      make_file (name, i * 1000);
      g_free (name);
    }
  tree = usage_scan (path, TRUE, 3, NULL, NULL, NULL);
  g_assert_nonnull (tree);
  g_assert_cmpuint (tree->root->n_children, ==, 4);
  g_assert_cmpuint (tree->root->files, ==, 10);
  g_assert_cmpuint (usage_children_size (tree->root), ==, 55000);
  /* by size: the 7 small ones together weigh more than any one file */
  rest = tree->root->children[0];
  g_assert_cmpstr (tree->root->children[1]->name, ==, "f10");
  g_assert_cmpstr (tree->root->children[3]->name, ==, "f08");
  g_assert_cmpuint (rest->kind, ==, USAGE_REST);
  g_assert_null (rest->name);
  g_assert_cmpuint (rest->files, ==, 7);
  g_assert_cmpuint (rest->size, ==, 28000);
  {
    gchar *where = usage_node_path (tree, rest);

    g_assert_cmpstr (where, ==, path);
    g_free (where);
  }
  usage_tree_free (tree);

  /* one more than the limit: by itself, not a "rest" of one */
  tree = usage_scan (path, TRUE, 9, NULL, NULL, NULL);
  g_assert_cmpuint (tree->root->n_children, ==, 10);
  for (i = 0; i < 10; i++)
    g_assert_cmpuint (tree->root->children[i]->kind, ==, USAGE_FILE);
  usage_tree_free (tree);
  g_free (path);
}

/* The length beside the room taken: the same for ordinary files, far
 * apart for one with holes, as the disk of a virtual machine is. */
static void
test_length (void)
{
  gchar           *path = at ("long");
  UsageTree       *tree;
  const UsageNode *plain, *inside;

  make_file ("long/plain", 5000);
  make_file ("long/inside/a", 300);
  make_file ("long/inside/b", 700);
  tree = usage_scan (path, FALSE, 64, NULL, NULL, NULL);
  g_assert_nonnull (tree);
  plain = child_named (tree->root, "plain");
  inside = child_named (tree->root, "inside");
  g_assert_cmpuint (plain->length, ==, 5000);
  g_assert_cmpuint (inside->length, ==, 1000);
  g_assert_cmpuint (child_named (inside, "b")->length, ==, 700);
  g_assert_cmpuint (tree->root->length, ==, 6000);
  g_assert_false (usage_sizes_differ (plain->size, plain->length));
  usage_tree_free (tree);

#ifdef G_OS_UNIX
  {
    gchar *holes = at ("long/holes.img");
    gint   fd = g_open (holes, O_WRONLY | O_CREAT, 0644);
    const UsageNode *node;

    g_assert_cmpint (fd, >=, 0);
    g_assert_cmpint (ftruncate (fd, 8 * 1000 * 1000), ==, 0);
    close (fd);
    tree = usage_scan (path, FALSE, 64, NULL, NULL, NULL);
    node = child_named (tree->root, "holes.img");
    g_assert_cmpuint (node->length, ==, 8 * 1000 * 1000);
    g_assert_cmpuint (tree->root->length, ==, 8 * 1000 * 1000 + 6000);
    /* where the disk keeps the holes as holes: nearly nothing is taken */
    if (node->size < 1000 * 1000)
      {
        g_assert_true (usage_sizes_differ (node->size, node->length));
        g_assert_true (usage_sizes_differ (tree->root->size,
                                           tree->root->length));
      }
    usage_tree_free (tree);
    g_free (holes);
  }
#endif

  /* a block more or less is nothing to say; a tenth and a megabyte are */
  g_assert_false (usage_sizes_differ (4096, 10));
  g_assert_false (usage_sizes_differ (900 * 1000, 10));
  g_assert_false (usage_sizes_differ (100 * 1000 * 1000, 95 * 1000 * 1000));
  g_assert_true (usage_sizes_differ (9400 * 1000 * 1000ull,
                                     17200 * 1000 * 1000ull));
  g_assert_true (usage_sizes_differ (3 * 1000 * 1000, 1000 * 1000));
  g_free (path);
}

static void
test_problems (void)
{
  gchar        *missing = at ("nowhere"), *path = at ("locked");
  GError       *error = NULL;
  GCancellable *stop = g_cancellable_new ();
  UsageTree    *tree;

  g_assert_null (usage_scan (missing, FALSE, 64, NULL, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);

  /* stopped before it began: nothing, and no folder called unreadable */
  make_file ("locked/open/seen", 2000);
  make_file ("locked/shut/hidden", 4000);
  g_cancellable_cancel (stop);
  tree = usage_scan (path, TRUE, 64, NULL, stop, &error);
  g_assert_true (tree == NULL || (tree->stopped && tree->unreadable == 0));
  g_clear_error (&error);
  usage_tree_free (tree);

#ifdef G_OS_UNIX
  if (geteuid () != 0)
    {
      gchar           *shut = at ("locked/shut");
      const UsageNode *node;

      g_assert_cmpint (g_chmod (shut, 0), ==, 0);
      tree = usage_scan (path, TRUE, 64, NULL, NULL, &error);
      g_assert_no_error (error);
      g_assert_nonnull (tree);
      g_assert_cmpuint (tree->unreadable, ==, 1);
      node = child_named (tree->root, "shut");
      g_assert_true (node->unreadable);
      g_assert_cmpuint (node->n_children, ==, 0);
      g_assert_false (child_named (tree->root, "open")->unreadable);
      g_assert_cmpuint (usage_children_size (child_named (tree->root, "open")),
                        ==, 2000);
      g_assert_cmpuint (tree->root->files, ==, 1);
      usage_tree_free (tree);
      g_assert_cmpint (g_chmod (shut, 0755), ==, 0);
      g_free (shut);
    }
  else
    g_test_message ("root reads everything: no folder can be shut to it");
#endif
  g_object_unref (stop);
  g_free (missing);
  g_free (path);
}

/* ---- the drawings ---------------------------------------------------------- */

static gboolean
close_to (gdouble a, gdouble b)
{
  return fabs (a - b) < 1e-6;
}

static void
test_squarify (void)
{
  /* the example of the paper that describes it (Bruls, Huizing, van Wijk) */
  const gdouble sizes[] = { 6, 6, 4, 3, 2, 2, 1, 0 };
  UsageRect     box = { 10, 20, 6, 4 }, out[8];
  guint         i, j;
  gdouble       area = 0;

  usage_squarify (sizes, 8, box, out);
  g_assert_true (close_to (out[0].x, 10) && close_to (out[0].y, 20) &&
                 close_to (out[0].w, 3) && close_to (out[0].h, 2));
  g_assert_true (close_to (out[1].x, 10) && close_to (out[1].y, 22) &&
                 close_to (out[1].w, 3) && close_to (out[1].h, 2));
  for (i = 0; i < 7; i++)
    {
      /* as large as it weighs, and inside */
      g_assert_true (close_to (out[i].w * out[i].h, sizes[i]));
      g_assert_cmpfloat (out[i].x, >=, box.x - 1e-9);
      g_assert_cmpfloat (out[i].y, >=, box.y - 1e-9);
      g_assert_cmpfloat (out[i].x + out[i].w, <=, box.x + box.w + 1e-9);
      g_assert_cmpfloat (out[i].y + out[i].h, <=, box.y + box.h + 1e-9);
      area += out[i].w * out[i].h;
      /* and on nothing else */
      for (j = 0; j < i; j++)
        g_assert_true (out[i].x >= out[j].x + out[j].w - 1e-9 ||
                       out[j].x >= out[i].x + out[i].w - 1e-9 ||
                       out[i].y >= out[j].y + out[j].h - 1e-9 ||
                       out[j].y >= out[i].y + out[i].h - 1e-9);
    }
  g_assert_true (close_to (area, 24));
  g_assert_true (close_to (out[7].w * out[7].h, 0));

  /* nothing to share out: nothing drawn, and no division by zero */
  {
    const gdouble none[] = { 0, 0 };

    usage_squarify (none, 2, box, out);
    g_assert_true (close_to (out[0].w, 0) && close_to (out[1].h, 0));
  }
}

/* A tree written by hand: 60 % in a folder (two halves inside), 30 % in a
 * file, then five crumbs of 2 % each. */
static UsageNode *
hand_tree (void)
{
  static UsageNode  top, dir, half[2], file, crumb[5];
  static UsageNode *top_children[7], *dir_children[2];
  guint             i;

  memset (&top, 0, sizeof top);
  top.name = "top";
  top.size = 1000;
  dir = (UsageNode) { &top, dir_children, "dir", 600, 2, 2, USAGE_DIR };
  for (i = 0; i < 2; i++)
    {
      half[i] = (UsageNode) { &dir, NULL, i == 0 ? "one" : "two", 300, 0, 1,
                              USAGE_FILE };
      dir_children[i] = &half[i];
    }
  file = (UsageNode) { &top, NULL, "file", 300, 0, 1, USAGE_FILE };
  top_children[0] = &dir;
  top_children[1] = &file;
  for (i = 0; i < 5; i++)
    {
      crumb[i] = (UsageNode) { &top, NULL, "crumb", 20, 0, 1, USAGE_FILE };
      top_children[2 + i] = &crumb[i];
    }
  top.children = top_children;
  top.n_children = 7;
  top.files = 8;
  return &top;
}

static void
test_rings (void)
{
  const UsageNode  *top = hand_tree ();
  /* 2 % of a turn is 7.2 degrees: with 10 the crumbs are one piece */
  GArray           *pieces = usage_layout_rings (top, 3, 10 * G_PI / 180);
  const UsagePiece *p;
  gdouble           mid;

  g_assert_cmpuint (pieces->len, ==, 5);
  p = &g_array_index (pieces, UsagePiece, 0);
  g_assert_cmpstr (p->node->name, ==, "dir");
  g_assert_cmpuint (p->depth, ==, 1);
  g_assert_true (close_to (p->a0, 0) && close_to (p->a1, 0.6 * 2 * G_PI));
  g_assert_true (close_to (p->r0, USAGE_RING_CENTRE));
  g_assert_true (close_to (p->tint, 0));
  /* its two halves outside it, under the same arc and of its colour */
  p = &g_array_index (pieces, UsagePiece, 2);
  g_assert_cmpstr (p->node->name, ==, "two");
  g_assert_cmpuint (p->depth, ==, 2);
  g_assert_true (close_to (p->a0, 0.3 * 2 * G_PI) &&
                 close_to (p->a1, 0.6 * 2 * G_PI));
  g_assert_true (close_to (p->r0, g_array_index (pieces, UsagePiece, 0).r1));
  g_assert_true (close_to (p->tint, 0) && close_to (p->drift, 0.5));
  p = &g_array_index (pieces, UsagePiece, 3);
  g_assert_cmpstr (p->node->name, ==, "file");
  g_assert_true (close_to (p->tint, 0.6));
  /* the crumbs: one piece to the end of the turn, with no name */
  p = &g_array_index (pieces, UsagePiece, 4);
  g_assert_null (p->node);
  g_assert_true (p->within == top);
  g_assert_true (close_to (p->a0, 0.9 * 2 * G_PI) && close_to (p->a1, 2 * G_PI));

  /* under the mouse: just right of the top, in the first ring, is "dir" */
  mid = USAGE_RING_CENTRE + 0.05;
  g_assert_cmpint (usage_hit_rings (pieces, 0.01, -mid), ==, 0);
  /* the same way out, a ring further: its first half */
  g_assert_cmpint (usage_hit_rings (pieces, 0.01, -(mid + 0.25)), ==, 1);
  /* just left of the top: the end of the turn, the crumbs */
  g_assert_cmpint (usage_hit_rings (pieces, -0.01, -mid), ==, 4);
  /* in the disc of the middle, and out of the drawing: nothing */
  g_assert_cmpint (usage_hit_rings (pieces, 0.05, 0.05), ==, -1);
  g_assert_cmpint (usage_hit_rings (pieces, 0.9, 0.9), ==, -1);
  g_array_free (pieces, TRUE);

  /* with room for them, each crumb is a piece */
  pieces = usage_layout_rings (top, 3, G_PI / 180);
  g_assert_cmpuint (pieces->len, ==, 9);
  g_assert_true (close_to (g_array_index (pieces, UsagePiece, 8).a1, 2 * G_PI));
  g_array_free (pieces, TRUE);
  /* one ring only: nothing of what is inside "dir" */
  pieces = usage_layout_rings (top, 1, G_PI / 180);
  g_assert_cmpuint (pieces->len, ==, 7);
  g_array_free (pieces, TRUE);

  g_assert_true (close_to (usage_child_tint (top, 0), 0));
  g_assert_true (close_to (usage_child_tint (top, 1), 0.6));
  g_assert_true (close_to (usage_child_tint (top, 2), 0.9));
}

static void
test_map (void)
{
  const UsageNode  *top = hand_tree ();
  UsageMapStyle     style = { 3, 20, 4, 60, 40 };
  UsageRect         area = { 0, 0, 500, 200 };
  GArray           *pieces = usage_layout_map (top, area, &style);
  const UsagePiece *dir, *one, *file;
  gdouble           total = 0;
  guint             i;
  gint              hit;

  g_assert_cmpuint (pieces->len, ==, 9);
  dir = &g_array_index (pieces, UsagePiece, 0);
  one = &g_array_index (pieces, UsagePiece, 1);
  file = &g_array_index (pieces, UsagePiece, 3);
  g_assert_cmpstr (dir->node->name, ==, "dir");
  g_assert_cmpstr (file->node->name, ==, "file");
  /* 60 % of the area, open: its name on a strip, its two halves inside */
  g_assert_true (close_to (dir->box.w * dir->box.h, 0.6 * 500 * 200));
  g_assert_true (close_to (dir->head, 20));
  g_assert_true (close_to (file->head, 0));
  g_assert_cmpuint (one->depth, ==, 2);
  g_assert_cmpfloat (one->box.x, >=, dir->box.x + 4 - 1e-9);
  g_assert_cmpfloat (one->box.y, >=, dir->box.y + 20 - 1e-9);
  g_assert_cmpfloat (one->box.y + one->box.h, <=,
                     dir->box.y + dir->box.h - 4 + 1e-9);
  g_assert_true (close_to (one->tint, dir->tint));
  for (i = 0; i < pieces->len; i++)
    if (g_array_index (pieces, UsagePiece, i).depth == 1)
      total += g_array_index (pieces, UsagePiece, i).box.w *
               g_array_index (pieces, UsagePiece, i).box.h;
  g_assert_true (close_to (total, 500 * 200));

  /* under the mouse: the half, not the folder round it; on the strip of
   * the name, the folder */
  hit = usage_hit_map (pieces, one->box.x + 5, one->box.y + 5);
  g_assert_cmpint (hit, ==, 1);
  hit = usage_hit_map (pieces, dir->box.x + 10, dir->box.y + 5);
  g_assert_cmpint (hit, ==, 0);
  g_assert_cmpint (usage_hit_map (pieces, 600, 10), ==, -1);
  g_array_free (pieces, TRUE);

  /* too little room to open a folder: it stays full */
  area = (UsageRect) { 0, 0, 50, 30 };
  pieces = usage_layout_map (top, area, &style);
  g_assert_true (close_to (g_array_index (pieces, UsagePiece, 0).head, 0));
  g_assert_cmpstr (g_array_index (pieces, UsagePiece, 1).node->name, ==, "file");
  g_array_free (pieces, TRUE);
}

int
main (int argc, char **argv)
{
  gint         status;
  const gchar *clean[] = { "rm", "-rf", "--", NULL, NULL };

  g_test_init (&argc, &argv, NULL);
  root = g_dir_make_tmp ("mc-usage-XXXXXX", NULL);
  make_tree ();
  g_test_add_func ("/disk-usage/counts", test_counts);
  g_test_add_func ("/disk-usage/rest", test_rest);
  g_test_add_func ("/disk-usage/length", test_length);
  g_test_add_func ("/disk-usage/problems", test_problems);
  g_test_add_func ("/disk-usage/squarify", test_squarify);
  g_test_add_func ("/disk-usage/rings", test_rings);
  g_test_add_func ("/disk-usage/map", test_map);
  status = g_test_run ();
  clean[3] = root;
  g_spawn_sync (NULL, (gchar **) clean, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                NULL, NULL, NULL, NULL);
  g_free (root);
  return status;
}
