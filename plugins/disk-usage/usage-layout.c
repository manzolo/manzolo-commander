/* usage-layout.c - the geometry of the rings and of the map. */
#include "usage-layout.h"

#include <math.h>

void
usage_squarify (const gdouble *sizes, guint n, UsageRect box, UsageRect *out)
{
  gdouble total = 0, scale;
  guint   i, k;

  for (i = 0; i < n; i++)
    {
      out[i] = (UsageRect) { box.x, box.y, 0, 0 };
      total += sizes[i];
    }
  if (total <= 0 || box.w <= 0 || box.h <= 0)
    return;
  scale = box.w * box.h / total;

  i = 0;
  while (i < n && box.w > 0 && box.h > 0)
    {
      gdouble side = MIN (box.w, box.h);
      gdouble sum = 0, largest = 0, smallest = G_MAXDOUBLE, best = G_MAXDOUBLE;
      gdouble thick, at;
      guint   j = i;

      /* One more in the row as long as it makes them squarer. */
      while (j < n && sizes[j] > 0)
        {
          gdouble area = sizes[j] * scale;
          gdouble s = sum + area;
          gdouble hi = MAX (largest, area), lo = MIN (smallest, area);
          gdouble worst = MAX (side * side * hi / (s * s),
                               s * s / (side * side * lo));

          if (j > i && worst > best)
            break;
          sum = s;
          largest = hi;
          smallest = lo;
          best = worst;
          j++;
        }
      if (j == i)
        break;                  /* only empty ones are left */

      thick = sum / side;
      if (box.w >= box.h)
        {
          /* a column at the left */
          for (k = i, at = box.y; k < j; k++)
            {
              gdouble h = sizes[k] * scale / thick;

              out[k] = (UsageRect) { box.x, at, thick, h };
              at += h;
            }
          box.x += thick;
          box.w -= thick;
        }
      else
        {
          /* a row at the top */
          for (k = i, at = box.x; k < j; k++)
            {
              gdouble w = sizes[k] * scale / thick;

              out[k] = (UsageRect) { at, box.y, w, thick };
              at += w;
            }
          box.y += thick;
          box.h -= thick;
        }
      i = j;
    }
}

gdouble
usage_child_tint (const UsageNode *shown, guint i)
{
  guint64 all = usage_children_size (shown), before = 0;
  guint   k;

  for (k = 0; k < i && k < shown->n_children; k++)
    before += shown->children[k]->size;
  return all > 0 ? (gdouble) before / all : 0;
}

/* ---- rings ---------------------------------------------------------------- */

typedef struct {
  GArray *pieces;
  guint   levels;
  gdouble min_angle;
} Rings;

static void
ring_of (Rings *r, const UsageNode *node, guint depth, gdouble a0, gdouble a1,
         gdouble tint)
{
  guint64 all = usage_children_size (node);
  gdouble thick = (1.0 - USAGE_RING_CENTRE) / r->levels;
  gdouble at = a0;
  guint   i;

  if (depth > r->levels || all == 0)
    return;
  for (i = 0; i < node->n_children; i++)
    {
      const UsageNode *child = node->children[i];
      gdouble          span = (a1 - a0) * child->size / all;
      UsagePiece       piece = { 0 };

      piece.within = node;
      piece.depth = depth;
      piece.r0 = USAGE_RING_CENTRE + (depth - 1) * thick;
      piece.r1 = piece.r0 + thick;
      piece.a0 = at;
      piece.drift = (at - a0) / (a1 - a0);
      piece.tint = depth == 1 ? (at - a0) / (a1 - a0) : tint;
      if (span < r->min_angle)
        {
          /* It and what comes after, smaller still: one piece, if there
           * is anything to see. */
          piece.a1 = a1;
          if (a1 - at >= r->min_angle / 2)
            g_array_append_val (r->pieces, piece);
          return;
        }
      piece.node = child;
      piece.a1 = at + span;
      g_array_append_val (r->pieces, piece);
      if (child->kind == USAGE_DIR)
        ring_of (r, child, depth + 1, at, at + span, piece.tint);
      at += span;
    }
}

GArray *
usage_layout_rings (const UsageNode *shown, guint levels, gdouble min_angle)
{
  Rings r = { g_array_new (FALSE, FALSE, sizeof (UsagePiece)),
              MAX (levels, 1), min_angle };

  ring_of (&r, shown, 1, 0, 2 * G_PI, 0);
  return r.pieces;
}

gint
usage_hit_rings (const GArray *pieces, gdouble x, gdouble y)
{
  gdouble radius = sqrt (x * x + y * y);
  /* clockwise from the top */
  gdouble angle = atan2 (x, -y);
  guint   i;

  if (angle < 0)
    angle += 2 * G_PI;
  for (i = 0; i < pieces->len; i++)
    {
      const UsagePiece *p = &g_array_index (pieces, UsagePiece, i);

      if (radius >= p->r0 && radius < p->r1 && angle >= p->a0 && angle < p->a1)
        return (gint) i;
    }
  return -1;
}

/* ---- map ------------------------------------------------------------------ */

static void
map_of (GArray *pieces, const UsageNode *node, guint depth, UsageRect area,
        gdouble tint, const UsageMapStyle *style)
{
  guint      n = node->n_children, i;
  gdouble   *sizes;
  UsageRect *boxes;
  guint64    all = usage_children_size (node), before = 0;

  if (n == 0 || all == 0 || area.w < 1 || area.h < 1)
    return;
  sizes = g_new (gdouble, n);
  boxes = g_new (UsageRect, n);
  for (i = 0; i < n; i++)
    sizes[i] = (gdouble) node->children[i]->size;
  usage_squarify (sizes, n, area, boxes);

  for (i = 0; i < n; i++)
    {
      const UsageNode *child = node->children[i];
      UsagePiece       piece = { 0 };

      piece.node = child;
      piece.within = node;
      piece.depth = depth;
      piece.drift = (gdouble) before / all;
      piece.tint = depth == 1 ? piece.drift : tint;
      piece.box = boxes[i];
      before += child->size;
      /* The largest first: after one too small to see, nothing more. */
      if (boxes[i].w < 1 || boxes[i].h < 1)
        continue;
      if (child->kind == USAGE_DIR && depth < style->levels &&
          child->n_children > 0 && usage_children_size (child) > 0 &&
          boxes[i].w >= style->min_w && boxes[i].h >= style->min_h)
        {
          UsageRect inside = {
            boxes[i].x + style->pad, boxes[i].y + style->head,
            boxes[i].w - 2 * style->pad,
            boxes[i].h - style->head - style->pad
          };

          piece.head = style->head;
          g_array_append_val (pieces, piece);
          map_of (pieces, child, depth + 1, inside, piece.tint, style);
        }
      else
        g_array_append_val (pieces, piece);
    }
  g_free (sizes);
  g_free (boxes);
}

GArray *
usage_layout_map (const UsageNode *shown, UsageRect area,
                  const UsageMapStyle *style)
{
  GArray *pieces = g_array_new (FALSE, FALSE, sizeof (UsagePiece));

  map_of (pieces, shown, 1, area, 0, style);
  return pieces;
}

gint
usage_hit_map (const GArray *pieces, gdouble x, gdouble y)
{
  gint i;

  /* What is inside a folder comes after it: from the end, the deepest. */
  for (i = (gint) pieces->len - 1; i >= 0; i--)
    {
      const UsageRect *b = &g_array_index (pieces, UsagePiece, i).box;

      if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h)
        return i;
    }
  return -1;
}
