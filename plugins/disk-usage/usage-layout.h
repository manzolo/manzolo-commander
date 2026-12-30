/* usage-layout.h - where each branch of a UsageTree goes in the two
 * drawings, rings and map: only geometry, no GTK. */
#ifndef USAGE_LAYOUT_H
#define USAGE_LAYOUT_H

#include "usage-scan.h"

typedef struct {
  gdouble x, y, w, h;
} UsageRect;

/* One thing to draw, and to find again under the mouse. */
typedef struct {
  const UsageNode *node;        /* NULL: what is too small to draw, as one */
  const UsageNode *within;      /* the folder it is in */
  guint            depth;       /* 1: a child of the folder shown */
  gdouble          tint;        /* 0 to 1: where its branch begins in the
                                 * folder shown; it gives the colour */
  gdouble          drift;       /* 0 to 1: where it is in its own folder */
  /* rings: angles clockwise from the top, in radians; radii, 1 the edge */
  gdouble          a0, a1, r0, r1;
  /* map */
  UsageRect        box;
  gdouble          head;        /* a folder drawn open: the strip of its
                                 * name; 0 for what is drawn full */
} UsagePiece;

#define USAGE_RING_CENTRE 0.27   /* the radius of the disc in the middle */

/* Rectangles of areas in proportion to `sizes`, as square as can be, that
 * fill `box`: the "squarified" treemap. A size of 0 gets an empty one. */
void usage_squarify (const gdouble *sizes, guint n, UsageRect box,
                     UsageRect *out);

/* The children of `shown` round the centre, theirs outside them, for
 * `levels` rings. An arc narrower than `min_angle` is not drawn: it and
 * all the smaller ones after it make one piece without a node. */
GArray *usage_layout_rings (const UsageNode *shown, guint levels,
                            gdouble min_angle);

typedef struct {
  guint   levels;               /* how deep folders are drawn open */
  gdouble head;                 /* the strip with the name of an open one */
  gdouble pad;
  gdouble min_w, min_h;         /* smaller than this, a folder stays full */
} UsageMapStyle;

/* The children of `shown` in `area`, the folders open with theirs inside. */
GArray *usage_layout_map (const UsageNode *shown, UsageRect area,
                          const UsageMapStyle *style);

/* The piece at a point, the deepest; -1 for none. For the rings the point
 * is from the centre, in radii. */
gint usage_hit_rings (const GArray *pieces, gdouble x, gdouble y);
gint usage_hit_map   (const GArray *pieces, gdouble x, gdouble y);

/* The tint of the child `i` of a folder shown: the same in both drawings
 * and in the list beside them. */
gdouble usage_child_tint (const UsageNode *shown, guint i);

#endif
