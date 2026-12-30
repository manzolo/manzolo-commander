/* disk-usage.c - "Disk Usage…": a window that shows what takes the room in
 * a folder. Beside the list of what it holds, the largest first, a drawing:
 * rings round the folder, each ring one level further in, or a map where
 * every rectangle is as large as what it stands for. A click goes into a
 * folder. The count is in usage-scan.c, the geometry in usage-layout.c. */
#include <mc-plugin.h>

#include <math.h>

#include "usage-layout.h"
#include "usage-scan.h"

#include "../plugin-i18n.h"

#define KEEP_FILES   64         /* of each folder, with a piece of their own */
#define RING_LEVELS  4
#define MAP_LEVELS   3

static const McHostApi *host;

typedef struct _View View;

/* One count, in its thread: it may outlive the window that asked for it. */
typedef struct {
  gint          refs;
  gchar        *path;
  UsageProgress progress;
  GCancellable *cancellable;
  View         *view;           /* NULL once the window is gone; main thread */
} Job;

struct _View {
  GtkWidget       *window, *stack, *split, *chart, *list, *where, *up;
  GtkWidget       *status, *spinner, *reading, *counted, *folder, *stop;
  GtkWidget       *rings, *map, *show, *again;
  GtkListStore    *store;
  GtkWindow       *parent;      /* the program's window: a weak pointer */
  gchar           *path;
  UsageTree       *tree;
  const UsageNode *shown;       /* the folder drawn */
  const UsageNode *picked;      /* chosen in the list or with a click */
  gint             hover;       /* a piece, -1 for none, -2 for the centre */
  gboolean         as_map;
  gboolean         filling;     /* the list is being written: not a choice */
  GArray          *pieces;
  gint             laid_w, laid_h;
  gboolean         laid_map;
  const UsageNode *laid_for;
  Job             *job;
  guint            timer;
};

enum { COL_SWATCH, COL_ICON, COL_NAME, COL_BAR, COL_SHARE_TEXT, COL_SIZE,
       COL_NODE, N_COLS };

/* ---- colours --------------------------------------------------------------- */

typedef struct {
  gdouble r, g, b;
} Rgb;

typedef struct {
  Rgb      bg, fg;
  gdouble  hue;                 /* of the colour the desktop marks with */
  gboolean dark;
} Palette;

static gdouble
channel (gdouble p, gdouble q, gdouble t)
{
  if (t < 0)
    t += 1;
  if (t > 1)
    t -= 1;
  if (t < 1.0 / 6)
    return p + (q - p) * 6 * t;
  if (t < 0.5)
    return q;
  if (t < 2.0 / 3)
    return p + (q - p) * (2.0 / 3 - t) * 6;
  return p;
}

static Rgb
from_hsl (gdouble h, gdouble s, gdouble l)
{
  gdouble q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;

  h = h - floor (h);
  return (Rgb) { channel (p, q, h + 1.0 / 3), channel (p, q, h),
                 channel (p, q, h - 1.0 / 3) };
}

static gdouble
hue_of (Rgb c)
{
  gdouble hi = MAX (c.r, MAX (c.g, c.b)), lo = MIN (c.r, MIN (c.g, c.b));
  gdouble d = hi - lo, h;

  if (d < 1e-6)
    return 0.66;                /* no colour at all: blue */
  if (hi == c.r)
    h = fmod ((c.g - c.b) / d, 6);
  else if (hi == c.g)
    h = (c.b - c.r) / d + 2;
  else
    h = (c.r - c.g) / d + 4;
  h /= 6;
  return h < 0 ? h + 1 : h;
}

static gdouble
light_of (Rgb c)
{
  return 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
}

static Rgb
mix (Rgb a, Rgb b, gdouble much)
{
  return (Rgb) { a.r + (b.r - a.r) * much, a.g + (b.g - a.g) * much,
                 a.b + (b.b - a.b) * much };
}

static Rgb
looked_up (GtkStyleContext *style, const gchar *name, Rgb otherwise)
{
  GdkRGBA c;

  if (gtk_style_context_lookup_color (style, name, &c))
    return (Rgb) { c.red, c.green, c.blue };
  return otherwise;
}

static Palette
palette_of (GtkWidget *widget)
{
  GtkStyleContext *style = gtk_widget_get_style_context (widget);
  Palette          p;

  p.bg = looked_up (style, "theme_base_color", (Rgb) { 1, 1, 1 });
  p.fg = looked_up (style, "theme_text_color", (Rgb) { 0.1, 0.1, 0.1 });
  p.hue = hue_of (looked_up (style, "theme_selected_bg_color",
                             (Rgb) { 0.36, 0.38, 0.79 }));
  p.dark = light_of (p.fg) > light_of (p.bg);
  return p;
}

/* The colour of a branch: its place round the folder shown gives the hue,
 * beginning from the colour of the desktop; further in, lighter. What has
 * no name of its own, or could not be read, is grey. */
static Rgb
colour_of (const Palette *p, const UsageNode *node, guint depth, gdouble tint,
           gdouble drift, gboolean lit)
{
  gdouble hue, s, l;

  if (node == NULL || node->kind == USAGE_REST || node->unreadable ||
      node->elsewhere)
    return mix (p->bg, p->fg, lit ? 0.34 : 0.22);
  hue = p->hue + tint * 0.84 + (depth > 1 ? (drift - 0.5) * 0.07 : 0);
  s = p->dark ? 0.46 : 0.56;
  l = (p->dark ? 0.47 : 0.60) + 0.06 * (MIN (depth, 5) - 1);
  if (node->kind == USAGE_FILE)
    {
      s *= 0.78;
      l += 0.035;
    }
  if (lit)
    l += 0.08;
  return from_hsl (hue, s, MIN (l, 0.88));
}

static void
set_rgb (cairo_t *cr, Rgb c, gdouble alpha)
{
  cairo_set_source_rgba (cr, c.r, c.g, c.b, alpha);
}

/* Black or white, whichever reads on `on`. */
static Rgb
ink_on (Rgb on)
{
  return light_of (on) > 0.55 ? (Rgb) { 0.08, 0.08, 0.10 }
                              : (Rgb) { 1, 1, 1 };
}

/* ---- words ----------------------------------------------------------------- */

static gchar *
name_of (const UsageNode *node)
{
  if (node == NULL)
    return g_strdup (_("Smaller items"));
  if (node->kind == USAGE_REST)
    return g_strdup_printf (_("%u smaller files"), node->files);
  return g_filename_display_name (node->name);
}

static gchar *
files_in (guint files)
{
  return files == 1 ? g_strdup (_("1 file"))
                    : g_strdup_printf (_("%u files"), files);
}

/* How much of the folder shown: "34 %", "< 1 %". */
static gchar *
share_text (const View *v, guint64 size)
{
  guint64 all = usage_children_size (v->shown);
  gdouble share = all > 0 ? 100.0 * size / all : 0;

  if (size > 0 && share < 1)
    return g_strdup (_("< 1 %"));
  return g_strdup_printf (_("%.0f %%"), share);
}

/* "1.2 GB", or "9.4 GB on the disk, 17.2 GB long" when the two are far
 * apart: the panel shows the length, and the difference would look like a
 * mistake. */
static gchar *
size_text (guint64 size, guint64 length)
{
  gchar *on_disk = g_format_size (size), *text;

  if (!usage_sizes_differ (size, length))
    return on_disk;
  {
    gchar *long_ = g_format_size (length);

    text = g_strdup_printf (_("%s on the disk, %s long"), on_disk, long_);
    g_free (long_);
  }
  g_free (on_disk);
  return text;
}

/* "name — 1.2 GB, 34 %, 120 files": under the mouse, and in the last line. */
static gchar *
describe (const View *v, const UsagePiece *piece)
{
  const UsageNode *node = piece->node;
  gchar           *name = name_of (node), *size, *share, *text;
  guint64          bytes = 0;

  if (node != NULL)
    bytes = node->size;
  else
    {
      /* what was too small to draw, of the folder it is in */
      guint64 all = usage_children_size (piece->within);
      gdouble part = v->as_map ? 0 : (piece->a1 - piece->a0);
      guint   i;

      for (i = 0; i < v->pieces->len; i++)
        {
          const UsagePiece *first = &g_array_index (v->pieces, UsagePiece, i);

          if (first->within == piece->within && first->depth == piece->depth)
            {
              gdouble whole = 0;
              guint   k;

              for (k = i; k < v->pieces->len; k++)
                {
                  const UsagePiece *p = &g_array_index (v->pieces, UsagePiece, k);

                  if (p->within == piece->within && p->depth == piece->depth)
                    whole += p->a1 - p->a0;
                }
              bytes = whole > 0 ? (guint64) (all * part / whole) : 0;
              break;
            }
        }
    }
  size = node != NULL && !node->elsewhere ? size_text (bytes, node->length)
                                           : g_format_size (bytes);
  share = share_text (v, bytes);
  if (node != NULL && node->elsewhere)
    text = g_strdup_printf (_("%s — on another disk: not counted"), name);
  else if (node != NULL && node->kind == USAGE_DIR)
    {
      gchar *files = files_in (node->files);

      text = node->unreadable
                 ? g_strdup_printf (_("%s — %s, %s, %s (not all of it could "
                                      "be read)"), name, size, share, files)
                 : g_strdup_printf (_("%s — %s, %s, %s"), name, size, share,
                                    files);
      g_free (files);
    }
  else
    text = g_strdup_printf (_("%s — %s, %s"), name, size, share);
  g_free (name);
  g_free (size);
  g_free (share);
  return text;
}

/* The last line when nothing is under the mouse: the folder shown. */
static gchar *
summary (const View *v)
{
  GString *text = g_string_new (NULL);
  gchar   *size = g_format_size (v->shown->size);
  gchar   *files = files_in (v->shown->files);

  g_string_printf (text, _("%s on the disk in %s"), size, files);
  if (usage_sizes_differ (v->shown->size, v->shown->length))
    {
      gchar *long_ = g_format_size (v->shown->length);

      g_string_append_printf (text, _(" (%s long)"), long_);
      g_free (long_);
    }
  if (v->tree->unreadable == 1)
    g_string_append_printf (text, " · %s", _("1 folder could not be read"));
  else if (v->tree->unreadable > 1)
    g_string_append_printf (text, _(" · %u folders could not be read"),
                            v->tree->unreadable);
  if (v->tree->elsewhere == 1)
    g_string_append_printf (text, " · %s",
                            _("1 folder is on another disk: not counted"));
  else if (v->tree->elsewhere > 1)
    g_string_append_printf (text,
                            _(" · %u folders are on other disks: not counted"),
                            v->tree->elsewhere);
  if (v->tree->stopped)
    g_string_append_printf (text, " · %s",
                            _("stopped before the end: only what was counted"));
  g_free (size);
  g_free (files);
  return g_string_free (text, FALSE);
}

static void
say (View *v)
{
  gchar *text;

  if (v->tree == NULL)
    return;
  text = v->hover >= 0 && v->pieces != NULL && (guint) v->hover < v->pieces->len
             ? describe (v, &g_array_index (v->pieces, UsagePiece, v->hover))
             : summary (v);
  gtk_label_set_text (GTK_LABEL (v->status), text);
  g_free (text);
}

/* ---- the drawing ------------------------------------------------------------ */

static void
forget_layout (View *v)
{
  g_clear_pointer (&v->pieces, g_array_unref);
  v->hover = -1;
}

/* How many levels there are under a folder, up to `most`. */
static guint
levels_under (const UsageNode *node, guint most)
{
  guint deepest = 0, i;

  if (most == 0)
    return 0;
  for (i = 0; i < node->n_children && deepest < most - 1; i++)
    if (node->children[i]->kind == USAGE_DIR && node->children[i]->size > 0)
      deepest = MAX (deepest, levels_under (node->children[i], most - 1));
  return node->n_children > 0 ? deepest + 1 : 0;
}

/* The radius of the rings in a room of this size. */
static gdouble
ring_radius (gint w, gint h)
{
  return MAX (MIN (w, h) / 2.0 - 10, 20);
}

static void
ensure_layout (View *v, gint w, gint h)
{
  if (v->pieces != NULL && v->laid_w == w && v->laid_h == h &&
      v->laid_map == v->as_map && v->laid_for == v->shown)
    return;
  forget_layout (v);
  if (v->as_map)
    {
      UsageMapStyle style = { MAP_LEVELS, 20, 3, 70, 46 };
      UsageRect     area = { 6, 6, MAX (w - 12, 1), MAX (h - 12, 1) };

      v->pieces = usage_layout_map (v->shown, area, &style);
    }
  else
    /* an arc of three pixels half way out is the narrowest drawn */
    /* as many rings as there are levels: they take the whole room */
    v->pieces = usage_layout_rings (v->shown,
                                    CLAMP (levels_under (v->shown, RING_LEVELS),
                                           2, RING_LEVELS),
                                    3.0 / (ring_radius (w, h) * 0.6));
  v->laid_w = w;
  v->laid_h = h;
  v->laid_map = v->as_map;
  v->laid_for = v->shown;
}

static PangoLayout *
words (View *v, const gchar *markup, gdouble width, PangoAlignment align,
       PangoEllipsizeMode cut)
{
  PangoLayout *layout = gtk_widget_create_pango_layout (v->chart, NULL);

  pango_layout_set_markup (layout, markup, -1);
  pango_layout_set_width (layout, (gint) (MAX (width, 1) * PANGO_SCALE));
  pango_layout_set_ellipsize (layout, cut);
  pango_layout_set_alignment (layout, align);
  return layout;
}

/* Draws `markup` from (x, y) and says how tall it was. */
static gdouble
write_at (View *v, cairo_t *cr, const gchar *markup, gdouble x, gdouble y,
          gdouble width, PangoAlignment align, PangoEllipsizeMode cut, Rgb ink,
          gdouble alpha)
{
  PangoLayout *layout = words (v, markup, width, align, cut);
  gint         height;

  pango_layout_get_pixel_size (layout, NULL, &height);
  set_rgb (cr, ink, alpha);
  cairo_move_to (cr, x, y);
  pango_cairo_show_layout (cr, layout);
  g_object_unref (layout);
  return height;
}

static void
ring_path (cairo_t *cr, const UsagePiece *p, gdouble cx, gdouble cy, gdouble r)
{
  cairo_new_path (cr);
  cairo_arc (cr, cx, cy, p->r1 * r, p->a0 - G_PI_2, p->a1 - G_PI_2);
  cairo_arc_negative (cr, cx, cy, p->r0 * r, p->a1 - G_PI_2, p->a0 - G_PI_2);
  cairo_close_path (cr);
}

static void
draw_rings (View *v, cairo_t *cr, gint w, gint h, const Palette *pal)
{
  gdouble           cx = w / 2.0, cy = h / 2.0, r = ring_radius (w, h);
  gdouble           disc = USAGE_RING_CENTRE * r;
  const UsagePiece *marked = NULL;
  gchar            *name, *size, *files, *markup;
  gdouble           y, room = disc * 1.62;
  guint             i;

  cairo_set_line_width (cr, 1);
  for (i = 0; i < v->pieces->len; i++)
    {
      const UsagePiece *p = &g_array_index (v->pieces, UsagePiece, i);

      ring_path (cr, p, cx, cy, r);
      set_rgb (cr, colour_of (pal, p->node, p->depth, p->tint, p->drift,
                              (gint) i == v->hover), 1);
      cairo_fill_preserve (cr);
      set_rgb (cr, pal->bg, 1);
      cairo_stroke (cr);
      if (p->node != NULL && p->node == v->picked)
        marked = p;
    }
  if (marked != NULL)
    {
      ring_path (cr, marked, cx, cy, r);
      cairo_set_line_width (cr, 2);
      set_rgb (cr, pal->fg, 0.9);
      cairo_stroke (cr);
    }

  /* The folder itself in the middle: a click there goes to the one above. */
  cairo_new_path (cr);
  cairo_arc (cr, cx, cy, disc - 3, 0, 2 * G_PI);
  set_rgb (cr, mix (pal->bg, pal->fg, v->hover == -2 ? 0.13 : 0.06), 1);
  cairo_fill (cr);

  name = g_filename_display_name (v->shown->name);
  size = g_format_size (v->shown->size);
  files = files_in (v->shown->files);
  {
    gchar *safe = g_markup_escape_text (name, -1);

    markup = g_strdup_printf ("%s<b>%s</b>",
                              v->shown->parent != NULL ? "↑ " : "", safe);
    g_free (safe);
  }
  y = cy - disc * 0.42;
  y += write_at (v, cr, markup, cx - room / 2, y, room, PANGO_ALIGN_CENTER,
                 PANGO_ELLIPSIZE_MIDDLE, pal->fg, 0.85);
  g_free (markup);
  markup = g_strdup_printf ("<span size=\"x-large\" weight=\"bold\">%s</span>",
                            size);
  y += 2 + write_at (v, cr, markup, cx - room / 2, y + 2, room,
                     PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, pal->fg, 1);
  g_free (markup);
  markup = g_strdup_printf ("<small>%s</small>", files);
  write_at (v, cr, markup, cx - room / 2, y + 2, room, PANGO_ALIGN_CENTER,
            PANGO_ELLIPSIZE_END, pal->fg, 0.6);
  g_free (markup);
  g_free (name);
  g_free (size);
  g_free (files);
}

static void
box_path (cairo_t *cr, UsageRect b, gdouble inset, gdouble round)
{
  gdouble x = b.x + inset, y = b.y + inset;
  gdouble w = b.w - 2 * inset, h = b.h - 2 * inset;

  cairo_new_path (cr);
  if (w <= 0 || h <= 0)
    return;
  round = MIN (round, MIN (w, h) / 2);
  cairo_arc (cr, x + w - round, y + round, round, -G_PI_2, 0);
  cairo_arc (cr, x + w - round, y + h - round, round, 0, G_PI_2);
  cairo_arc (cr, x + round, y + h - round, round, G_PI_2, G_PI);
  cairo_arc (cr, x + round, y + round, round, G_PI, 3 * G_PI_2);
  cairo_close_path (cr);
}

static void
draw_map (View *v, cairo_t *cr, const Palette *pal)
{
  const UsagePiece *marked = NULL;
  guint             i;

  for (i = 0; i < v->pieces->len; i++)
    {
      const UsagePiece *p = &g_array_index (v->pieces, UsagePiece, i);
      gboolean          lit = (gint) i == v->hover;
      Rgb               colour = colour_of (pal, p->node, p->depth, p->tint,
                                            p->drift, lit);
      gchar            *name, *safe, *size, *markup;

      if (p->node == v->picked)
        marked = p;
      if (p->box.w < 2 || p->box.h < 2)
        {
          /* a sliver: its colour, and no more */
          cairo_rectangle (cr, p->box.x, p->box.y, p->box.w, p->box.h);
          set_rgb (cr, colour, 1);
          cairo_fill (cr);
          continue;
        }
      name = name_of (p->node);
      safe = g_markup_escape_text (name, -1);
      size = g_format_size (p->node->size);
      if (p->head > 0)
        {
          /* a folder open: a frame of its colour, its name on the strip */
          Rgb ground = mix (pal->bg, colour, lit ? 0.52 : 0.36);

          box_path (cr, p->box, 0.5, 4);
          set_rgb (cr, ground, 1);
          cairo_fill (cr);
          markup = g_strdup_printf ("<small><b>%s</b>  %s</small>", safe, size);
          cairo_save (cr);
          cairo_rectangle (cr, p->box.x, p->box.y, p->box.w, p->head);
          cairo_clip (cr);
          write_at (v, cr, markup, p->box.x + 6, p->box.y + 2, p->box.w - 10,
                    PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, ink_on (ground),
                    0.9);
          cairo_restore (cr);
          g_free (markup);
        }
      else
        {
          box_path (cr, p->box, 0.75, 3);
          set_rgb (cr, colour, 1);
          cairo_fill (cr);
          if (p->box.w >= 48 && p->box.h >= 20)
            {
              gboolean two = p->box.h >= 38;

              markup = two ? g_strdup_printf ("<small>%s\n<span alpha=\"72%%\">"
                                              "%s</span></small>", safe, size)
                           : g_strdup_printf ("<small>%s</small>", safe);
              cairo_save (cr);
              cairo_rectangle (cr, p->box.x, p->box.y, p->box.w, p->box.h);
              cairo_clip (cr);
              write_at (v, cr, markup, p->box.x + 5, p->box.y + 3,
                        p->box.w - 9, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END,
                        ink_on (colour), 0.92);
              cairo_restore (cr);
              g_free (markup);
            }
        }
      g_free (name);
      g_free (safe);
      g_free (size);
    }
  if (marked != NULL && v->picked != NULL)
    {
      box_path (cr, marked->box, 1.5, 3);
      cairo_set_line_width (cr, 2);
      set_rgb (cr, pal->fg, 0.9);
      cairo_stroke (cr);
    }
}

static gboolean
on_draw (GtkWidget *chart, cairo_t *cr, gpointer user_data)
{
  View    *v = user_data;
  gint     w = gtk_widget_get_allocated_width (chart);
  gint     h = gtk_widget_get_allocated_height (chart);
  Palette  pal = palette_of (chart);

  set_rgb (cr, pal.bg, 1);
  cairo_paint (cr);
  if (v->tree == NULL || v->shown == NULL)
    return TRUE;
  ensure_layout (v, w, h);
  if (v->as_map)
    draw_map (v, cr, &pal);
  else
    draw_rings (v, cr, w, h, &pal);
  if (usage_children_size (v->shown) == 0)
    {
      /* nothing to draw: say so, under the name or in the empty room */
      gchar *markup = g_strdup_printf ("<i>%s</i>",
                                       _("Nothing in here takes any room"));

      write_at (v, cr, markup, 0,
                v->as_map ? h / 2.0 - 10
                          : h / 2.0 + ring_radius (w, h) * USAGE_RING_CENTRE + 8,
                w, PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, pal.fg, 0.6);
      g_free (markup);
    }
  return TRUE;
}

/* The piece at a point of the drawing: -1 none, -2 the disc in the middle. */
static gint
piece_at (View *v, gdouble x, gdouble y)
{
  gint w = gtk_widget_get_allocated_width (v->chart);
  gint h = gtk_widget_get_allocated_height (v->chart);

  if (v->tree == NULL || v->shown == NULL)
    return -1;
  ensure_layout (v, w, h);
  if (v->as_map)
    return usage_hit_map (v->pieces, x, y);
  {
    gdouble r = ring_radius (w, h);
    gdouble dx = (x - w / 2.0) / r, dy = (y - h / 2.0) / r;

    if (sqrt (dx * dx + dy * dy) < USAGE_RING_CENTRE)
      return -2;
    return usage_hit_rings (v->pieces, dx, dy);
  }
}

/* ---- the list --------------------------------------------------------------- */

static GdkPixbuf *
swatch (const Palette *pal, const UsageNode *node, gdouble tint)
{
  GdkPixbuf       *pixbuf;
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32,
                                                         14, 14);
  cairo_t         *cr = cairo_create (surface);

  box_path (cr, (UsageRect) { 1, 1, 12, 12 }, 0, 3);
  set_rgb (cr, colour_of (pal, node, 1, tint, 0, FALSE), 1);
  cairo_fill (cr);
  cairo_destroy (cr);
  pixbuf = gdk_pixbuf_get_from_surface (surface, 0, 0, 14, 14);
  cairo_surface_destroy (surface);
  return pixbuf;
}

/* How much of the folder shown, as a bar of the colour it is drawn in. */
static GdkPixbuf *
share_bar (const Palette *pal, const UsageNode *node, gdouble tint,
           gdouble share)
{
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32,
                                                         64, 14);
  cairo_t         *cr = cairo_create (surface);
  GdkPixbuf       *pixbuf;

  box_path (cr, (UsageRect) { 0, 4, 64, 6 }, 0, 3);
  set_rgb (cr, pal->fg, 0.13);
  cairo_fill (cr);
  if (share > 0)
    {
      box_path (cr, (UsageRect) { 0, 4, MAX (64 * share, 3), 6 }, 0, 3);
      set_rgb (cr, colour_of (pal, node, 1, tint, 0, FALSE), 1);
      cairo_fill (cr);
    }
  cairo_destroy (cr);
  pixbuf = gdk_pixbuf_get_from_surface (surface, 0, 0, 64, 14);
  cairo_surface_destroy (surface);
  return pixbuf;
}

static void
fill_list (View *v)
{
  Palette pal = palette_of (v->chart);
  guint   i;

  v->filling = TRUE;
  gtk_list_store_clear (v->store);
  for (i = 0; i < v->shown->n_children; i++)
    {
      const UsageNode *node = v->shown->children[i];
      GdkPixbuf       *colour = swatch (&pal, node,
                                        usage_child_tint (v->shown, i));
      guint64          all = usage_children_size (v->shown);
      GdkPixbuf       *bar = share_bar (&pal, node,
                                        usage_child_tint (v->shown, i),
                                        all > 0 ? (gdouble) node->size / all
                                                : 0);
      gchar           *name = name_of (node), *size = g_format_size (node->size);
      gchar           *share = share_text (v, node->size);
      GtkTreeIter      row;

      gtk_list_store_append (v->store, &row);
      gtk_list_store_set (v->store, &row,
                          COL_SWATCH, colour,
                          COL_ICON, node->kind == USAGE_DIR
                                        ? "folder-symbolic"
                                        : node->kind == USAGE_REST
                                            ? "view-more-symbolic"
                                            : "text-x-generic-symbolic",
                          COL_NAME, name,
                          COL_BAR, bar,
                          COL_SHARE_TEXT, share,
                          COL_SIZE, node->elsewhere ? _("other disk") : size,
                          COL_NODE, node,
                          -1);
      g_object_unref (colour);
      g_object_unref (bar);
      g_free (name);
      g_free (size);
      g_free (share);
    }
  v->filling = FALSE;
}

/* The row of a node, chosen and in sight; none chosen for NULL. */
static void
choose_row (View *v, const UsageNode *node)
{
  GtkTreeSelection *selection =
      gtk_tree_view_get_selection (GTK_TREE_VIEW (v->list));
  GtkTreeModel     *model = GTK_TREE_MODEL (v->store);
  GtkTreeIter       row;
  gboolean          more;

  v->filling = TRUE;
  gtk_tree_selection_unselect_all (selection);
  for (more = gtk_tree_model_get_iter_first (model, &row); more && node != NULL;
       more = gtk_tree_model_iter_next (model, &row))
    {
      gpointer here;

      gtk_tree_model_get (model, &row, COL_NODE, &here, -1);
      if (here == node)
        {
          GtkTreePath *path = gtk_tree_model_get_path (model, &row);

          gtk_tree_view_set_cursor (GTK_TREE_VIEW (v->list), path, NULL, FALSE);
          gtk_tree_view_scroll_to_cell (GTK_TREE_VIEW (v->list), path, NULL,
                                        FALSE, 0, 0);
          gtk_tree_path_free (path);
          break;
        }
    }
  v->filling = FALSE;
  v->picked = node;
  gtk_widget_queue_draw (v->chart);
}

/* ---- moving about ----------------------------------------------------------- */

static gboolean
can_enter (const UsageNode *node)
{
  return node != NULL && node->kind == USAGE_DIR && !node->elsewhere &&
         node->n_children > 0;
}

static void
show_node (View *v, const UsageNode *node)
{
  gchar *path = usage_node_path (v->tree, node);
  gchar *shown = g_filename_display_name (path);
  gchar *name = g_filename_display_name (node->name);
  gchar *title = g_strdup_printf (_("Disk Usage — %s"), name);

  v->shown = node;
  v->picked = NULL;
  forget_layout (v);
  gtk_label_set_text (GTK_LABEL (v->where), shown);
  gtk_widget_set_tooltip_text (v->where, shown);
  gtk_window_set_title (GTK_WINDOW (v->window), title);
  gtk_widget_set_sensitive (v->up, node->parent != NULL);
  fill_list (v);
  say (v);
  gtk_widget_queue_draw (v->chart);
  g_free (title);
  g_free (name);
  g_free (shown);
  g_free (path);
}

/* To the folder above, with the one just left chosen there. */
static void
go_up (View *v)
{
  const UsageNode *from = v->shown;

  if (v->tree == NULL || from == NULL || from->parent == NULL)
    return;
  show_node (v, from->parent);
  choose_row (v, from);
}

/* A click on something: into a folder; anything else is chosen, in the
 * folder it is in. */
static void
go_to (View *v, const UsageNode *node, const UsageNode *within)
{
  if (can_enter (node))
    {
      show_node (v, node);
      return;
    }
  if (within != NULL && within != v->shown)
    show_node (v, within);
  choose_row (v, node);
}

/* What to show in the program's panel: the folder chosen, or the one drawn;
 * a chosen file in its folder, with the cursor on it. */
static void
show_in_panel (View *v, const UsageNode *node)
{
  gchar *path, *uri;

  if (v->parent == NULL || v->tree == NULL)
    return;
  if (node == NULL)
    node = v->picked != NULL ? v->picked : v->shown;
  if (node->kind == USAGE_FILE)
    {
      path = usage_node_path (v->tree, node);
      uri = g_filename_to_uri (path, NULL, NULL);
      if (uri != NULL)
        {
          host->show_item (v->parent, uri);
          gtk_window_present_with_time (v->parent,
                                        gtk_get_current_event_time ());
        }
      g_free (uri);
      g_free (path);
      return;
    }
  if (node->kind != USAGE_DIR || node->elsewhere)
    node = node->parent != NULL ? node->parent : v->tree->root;
  path = usage_node_path (v->tree, node);
  uri = g_filename_to_uri (path, NULL, NULL);
  if (uri != NULL)
    {
      /* The program comes to the front with the folder; this window stays
       * open behind it, with what it counted. */
      host->open_location (v->parent, uri);
      gtk_window_present_with_time (v->parent, gtk_get_current_event_time ());
    }
  g_free (uri);
  g_free (path);
}

/* ---- the mouse on the drawing ------------------------------------------------ */

static gboolean
on_motion (GtkWidget *chart, GdkEventMotion *event, gpointer user_data)
{
  View *v = user_data;
  gint  at = piece_at (v, event->x, event->y);

  if (at != v->hover)
    {
      v->hover = at;
      say (v);
      gtk_widget_queue_draw (chart);
      gtk_widget_trigger_tooltip_query (chart);
    }
  return FALSE;
}

static gboolean
on_leave (GtkWidget *chart, GdkEventCrossing *event, gpointer user_data)
{
  View *v = user_data;

  if (v->hover != -1)
    {
      v->hover = -1;
      say (v);
      gtk_widget_queue_draw (chart);
    }
  return FALSE;
}

static gboolean
on_tooltip (GtkWidget *chart, gint x, gint y, gboolean keyboard,
            GtkTooltip *tooltip, gpointer user_data)
{
  View  *v = user_data;
  gint   at = keyboard ? -1 : piece_at (v, x, y);
  gchar *text;

  if (at == -2 && v->shown != NULL && v->shown->parent != NULL)
    {
      gtk_tooltip_set_text (tooltip, _("A click: the folder above"));
      return TRUE;
    }
  if (at < 0)
    return FALSE;
  text = describe (v, &g_array_index (v->pieces, UsagePiece, at));
  gtk_tooltip_set_text (tooltip, text);
  g_free (text);
  return TRUE;
}

static void
on_menu_open (GtkMenuItem *item, gpointer user_data)
{
  View *v = user_data;

  go_to (v, g_object_get_data (G_OBJECT (item), "node"),
         g_object_get_data (G_OBJECT (item), "within"));
}

static void
on_menu_show (GtkMenuItem *item, gpointer user_data)
{
  show_in_panel (user_data, g_object_get_data (G_OBJECT (item), "node"));
}

static void
on_menu_done (GtkMenuShell *menu, gpointer user_data)
{
  gtk_widget_destroy (GTK_WIDGET (menu));
}

static void
context_menu (View *v, const UsagePiece *piece, GdkEvent *event)
{
  GtkWidget *menu = gtk_menu_new ();
  GtkWidget *open = gtk_menu_item_new_with_label (_("Look Inside"));
  GtkWidget *show = gtk_menu_item_new_with_label (_("Show in the Panel"));

  g_object_set_data (G_OBJECT (open), "node", (gpointer) piece->node);
  g_object_set_data (G_OBJECT (open), "within", (gpointer) piece->within);
  g_object_set_data (G_OBJECT (show), "node",
                     (gpointer) (piece->node != NULL ? piece->node
                                                     : piece->within));
  gtk_widget_set_sensitive (open, can_enter (piece->node));
  gtk_widget_set_sensitive (show, v->parent != NULL);
  g_signal_connect (open, "activate", G_CALLBACK (on_menu_open), v);
  g_signal_connect (show, "activate", G_CALLBACK (on_menu_show), v);
  gtk_menu_shell_append (GTK_MENU_SHELL (menu), open);
  gtk_menu_shell_append (GTK_MENU_SHELL (menu), show);
  gtk_menu_attach_to_widget (GTK_MENU (menu), v->chart, NULL);
  /* Not on "deactivate": that comes before the entry is activated. */
  g_signal_connect (menu, "selection-done", G_CALLBACK (on_menu_done), NULL);
  gtk_widget_show_all (menu);
  gtk_menu_popup_at_pointer (GTK_MENU (menu), event);
}

static gboolean
on_press (GtkWidget *chart, GdkEventButton *event, gpointer user_data)
{
  View             *v = user_data;
  gint              at = piece_at (v, event->x, event->y);
  const UsagePiece *piece;

  if (event->type != GDK_BUTTON_PRESS || v->tree == NULL)
    return FALSE;
  gtk_widget_grab_focus (chart);
  if (at == -2 && event->button == GDK_BUTTON_PRIMARY)
    {
      go_up (v);
      return TRUE;
    }
  if (at < 0)
    return FALSE;
  piece = &g_array_index (v->pieces, UsagePiece, at);
  if (event->button == GDK_BUTTON_SECONDARY)
    {
      UsagePiece copy = *piece;         /* the layout may be made again */

      context_menu (v, &copy, (GdkEvent *) event);
      return TRUE;
    }
  if (event->button != GDK_BUTTON_PRIMARY)
    return FALSE;
  if (piece->node == NULL)
    {
      /* the many small ones: the folder they are in shows them */
      if (piece->within != v->shown)
        show_node (v, piece->within);
      return TRUE;
    }
  go_to (v, piece->node, piece->within);
  return TRUE;
}

/* ---- the list and the buttons ------------------------------------------------ */

static void
on_row_chosen (GtkTreeSelection *selection, gpointer user_data)
{
  View         *v = user_data;
  GtkTreeModel *model;
  GtkTreeIter   row;
  gpointer      node = NULL;

  if (v->filling)
    return;
  if (gtk_tree_selection_get_selected (selection, &model, &row))
    gtk_tree_model_get (model, &row, COL_NODE, &node, -1);
  v->picked = node;
  gtk_widget_queue_draw (v->chart);
}

static void
on_row_activated (GtkTreeView *list, GtkTreePath *path,
                  GtkTreeViewColumn *column, gpointer user_data)
{
  View       *v = user_data;
  GtkTreeIter row;
  gpointer    node = NULL;

  if (gtk_tree_model_get_iter (GTK_TREE_MODEL (v->store), &row, path))
    gtk_tree_model_get (GTK_TREE_MODEL (v->store), &row, COL_NODE, &node, -1);
  if (can_enter (node))
    show_node (v, node);
}

static void
on_up (GtkButton *button, gpointer user_data)
{
  go_up (user_data);
}

static void
on_show (GtkButton *button, gpointer user_data)
{
  show_in_panel (user_data, NULL);
}

static void
on_kind (GtkToggleButton *button, gpointer user_data)
{
  View    *v = user_data;
  gboolean as_map = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (v->map));

  if (as_map == v->as_map)
    return;
  v->as_map = as_map;
  forget_layout (v);
  say (v);
  gtk_widget_queue_draw (v->chart);
}

/* ---- the count --------------------------------------------------------------- */

static void
job_unref (gpointer data)
{
  Job *job = data;

  if (!g_atomic_int_dec_and_test (&job->refs))
    return;
  g_mutex_clear (&job->progress.lock);
  g_free (job->progress.where);
  g_object_unref (job->cancellable);
  g_free (job->path);
  g_free (job);
}

static void
count_thread (GTask *task, gpointer source, gpointer task_data,
              GCancellable *cancellable)
{
  Job       *job = task_data;
  GError    *error = NULL;
  UsageTree *tree = usage_scan (job->path, FALSE, KEEP_FILES, &job->progress,
                                job->cancellable, &error);

  if (tree != NULL)
    g_task_return_pointer (task, tree, (GDestroyNotify) usage_tree_free);
  else
    g_task_return_error (task, error);
}

static gboolean
on_tick (gpointer user_data)
{
  View    *v = user_data;
  Job     *job = v->job;
  gchar   *size, *files, *text, *where;
  guint64  bytes;
  guint    n_files, n_dirs;

  g_mutex_lock (&job->progress.lock);
  bytes = job->progress.bytes;
  n_files = job->progress.files;
  n_dirs = job->progress.dirs;
  where = g_strdup (job->progress.where);
  g_mutex_unlock (&job->progress.lock);

  size = g_format_size (bytes);
  files = files_in (n_files);
  text = g_strdup_printf (_("%s in %s, %u folders"), size, files, n_dirs);
  gtk_label_set_text (GTK_LABEL (v->counted), text);
  gtk_label_set_text (GTK_LABEL (v->folder), where != NULL ? where : "");
  g_free (text);
  g_free (files);
  g_free (size);
  g_free (where);
  return G_SOURCE_CONTINUE;
}

static void
stop_job (View *v)
{
  if (v->timer != 0)
    g_source_remove (v->timer);
  v->timer = 0;
  if (v->job != NULL)
    {
      g_cancellable_cancel (v->job->cancellable);
      v->job->view = NULL;
      job_unref (v->job);
      v->job = NULL;
    }
}

static void
on_counted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Job       *job = user_data;
  View      *v = job->view;
  GError    *error = NULL;
  UsageTree *tree;

  /* The window went, or asked for another count: the task frees this one. */
  if (v == NULL || v->job != job)
    return;
  tree = g_task_propagate_pointer (G_TASK (result), &error);
  if (v->timer != 0)
    g_source_remove (v->timer);
  v->timer = 0;
  v->job = NULL;
  job->view = NULL;
  job_unref (job);
  gtk_spinner_stop (GTK_SPINNER (v->spinner));
  gtk_widget_hide (v->spinner);
  gtk_widget_hide (v->stop);
  gtk_widget_set_sensitive (v->again, TRUE);
  if (tree == NULL)
    {
      gtk_label_set_text (GTK_LABEL (v->reading),
                          g_error_matches (error, G_IO_ERROR,
                                           G_IO_ERROR_CANCELLED)
                              ? _("Stopped before anything was counted")
                              : _("This folder cannot be read"));
      gtk_label_set_text (GTK_LABEL (v->counted),
                          g_error_matches (error, G_IO_ERROR,
                                           G_IO_ERROR_CANCELLED)
                              ? "" : error->message);
      gtk_label_set_text (GTK_LABEL (v->folder), "");
      g_clear_error (&error);
      return;
    }
  v->tree = tree;
  gtk_widget_set_sensitive (v->rings, TRUE);
  gtk_widget_set_sensitive (v->map, TRUE);
  gtk_widget_set_sensitive (v->show, v->parent != NULL);
  gtk_stack_set_visible_child_name (GTK_STACK (v->stack), "drawing");
  show_node (v, tree->root);
  gtk_widget_grab_focus (v->list);
}

static void
start_count (View *v)
{
  GTask *task;
  Job   *job;

  stop_job (v);
  forget_layout (v);
  v->shown = v->picked = NULL;
  gtk_list_store_clear (v->store);
  g_clear_pointer (&v->tree, usage_tree_free);

  job = g_new0 (Job, 1);
  job->refs = 2;                /* the window's, and the task's */
  job->path = g_strdup (v->path);
  job->cancellable = g_cancellable_new ();
  job->view = v;
  g_mutex_init (&job->progress.lock);
  v->job = job;

  gtk_label_set_text (GTK_LABEL (v->reading), _("Counting what is in here…"));
  gtk_label_set_text (GTK_LABEL (v->counted), "");
  gtk_label_set_text (GTK_LABEL (v->folder), "");
  gtk_label_set_text (GTK_LABEL (v->status), "");
  gtk_widget_show (v->spinner);
  gtk_widget_show (v->stop);
  gtk_spinner_start (GTK_SPINNER (v->spinner));
  gtk_widget_set_sensitive (v->up, FALSE);
  gtk_widget_set_sensitive (v->rings, FALSE);
  gtk_widget_set_sensitive (v->map, FALSE);
  gtk_widget_set_sensitive (v->show, FALSE);
  gtk_widget_set_sensitive (v->again, FALSE);
  gtk_stack_set_visible_child_name (GTK_STACK (v->stack), "reading");
  v->timer = g_timeout_add (120, on_tick, v);

  task = g_task_new (NULL, NULL, on_counted, job);
  g_task_set_task_data (task, job, job_unref);
  g_task_run_in_thread (task, count_thread);
  g_object_unref (task);
}

static void
on_stop (GtkButton *button, gpointer user_data)
{
  View *v = user_data;

  /* What was counted till now comes back as usual, marked as stopped. */
  if (v->job != NULL)
    g_cancellable_cancel (v->job->cancellable);
}

static void
on_again (GtkButton *button, gpointer user_data)
{
  start_count (user_data);
}

/* ---- the window --------------------------------------------------------------- */

static gboolean
on_key (GtkWidget *window, GdkEventKey *event, gpointer user_data)
{
  View *v = user_data;
  guint mods = event->state & gtk_accelerator_get_default_mod_mask ();

  if (event->keyval == GDK_KEY_Escape)
    {
      gtk_window_close (GTK_WINDOW (window));
      return TRUE;
    }
  if (event->keyval == GDK_KEY_BackSpace ||
      (event->keyval == GDK_KEY_Up && mods == GDK_MOD1_MASK))
    {
      go_up (v);
      return TRUE;
    }
  if (event->keyval == GDK_KEY_F5 ||
      (event->keyval == GDK_KEY_r && mods == GDK_CONTROL_MASK))
    {
      if (v->job == NULL)
        start_count (v);
      return TRUE;
    }
  return FALSE;
}

static void
on_destroy (GtkWidget *window, gpointer user_data)
{
  View *v = user_data;

  stop_job (v);
  forget_layout (v);
  if (v->parent != NULL)
    g_object_remove_weak_pointer (G_OBJECT (v->parent),
                                  (gpointer *) &v->parent);
  usage_tree_free (v->tree);
  g_object_unref (v->store);
  g_free (v->path);
  g_free (v);
}

static GtkWidget *
icon_button (const gchar *icon, const gchar *tip, const gchar *name)
{
  GtkWidget *button = gtk_button_new_from_icon_name (icon,
                                                     GTK_ICON_SIZE_BUTTON);

  gtk_widget_set_tooltip_text (button, tip);
  gtk_widget_set_name (button, name);
  return button;
}

static GtkWidget *
build_list (View *v)
{
  GtkWidget         *scroller = gtk_scrolled_window_new (NULL, NULL);
  GtkTreeViewColumn *column;
  GtkCellRenderer   *cell;

  v->store = gtk_list_store_new (N_COLS, GDK_TYPE_PIXBUF,
                                 G_TYPE_STRING, G_TYPE_STRING, GDK_TYPE_PIXBUF,
                                 G_TYPE_STRING, G_TYPE_STRING, G_TYPE_POINTER);
  v->list = gtk_tree_view_new_with_model (GTK_TREE_MODEL (v->store));
  gtk_widget_set_name (v->list, "usage-list");
  gtk_tree_view_set_enable_search (GTK_TREE_VIEW (v->list), FALSE);

  column = gtk_tree_view_column_new ();
  gtk_tree_view_column_set_title (column, _("Name"));
  gtk_tree_view_column_set_expand (column, TRUE);
  cell = gtk_cell_renderer_pixbuf_new ();
  gtk_tree_view_column_pack_start (column, cell, FALSE);
  gtk_tree_view_column_add_attribute (column, cell, "pixbuf", COL_SWATCH);
  cell = gtk_cell_renderer_pixbuf_new ();
  g_object_set (cell, "xpad", 4, NULL);
  gtk_tree_view_column_pack_start (column, cell, FALSE);
  gtk_tree_view_column_add_attribute (column, cell, "icon-name", COL_ICON);
  cell = gtk_cell_renderer_text_new ();
  g_object_set (cell, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, NULL);
  gtk_tree_view_column_pack_start (column, cell, TRUE);
  gtk_tree_view_column_add_attribute (column, cell, "text", COL_NAME);
  gtk_tree_view_append_column (GTK_TREE_VIEW (v->list), column);

  column = gtk_tree_view_column_new ();
  gtk_tree_view_column_set_title (column, _("Share"));
  cell = gtk_cell_renderer_pixbuf_new ();
  g_object_set (cell, "xpad", 4, NULL);
  gtk_tree_view_column_pack_start (column, cell, FALSE);
  gtk_tree_view_column_add_attribute (column, cell, "pixbuf", COL_BAR);
  cell = gtk_cell_renderer_text_new ();
  g_object_set (cell, "xalign", 1.0, "width-chars", 6, NULL);
  gtk_tree_view_column_pack_start (column, cell, TRUE);
  gtk_tree_view_column_add_attribute (column, cell, "text", COL_SHARE_TEXT);
  gtk_tree_view_append_column (GTK_TREE_VIEW (v->list), column);

  cell = gtk_cell_renderer_text_new ();
  g_object_set (cell, "xalign", 1.0, NULL);
  column = gtk_tree_view_column_new_with_attributes (_("Size"), cell, "text",
                                                     COL_SIZE, NULL);
  gtk_tree_view_column_set_alignment (column, 1.0);
  gtk_tree_view_append_column (GTK_TREE_VIEW (v->list), column);

  g_signal_connect (gtk_tree_view_get_selection (GTK_TREE_VIEW (v->list)),
                    "changed", G_CALLBACK (on_row_chosen), v);
  g_signal_connect (v->list, "row-activated", G_CALLBACK (on_row_activated),
                    v);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add (GTK_CONTAINER (scroller), v->list);
  /* As the program's panels are: its classes, where it has them. */
  gtk_style_context_add_class (gtk_widget_get_style_context (scroller),
                               "mc-panel");
  gtk_style_context_add_class (gtk_widget_get_style_context (scroller),
                               "mc-active");
  return scroller;
}

/* The page shown while the folder is counted. */
static GtkWidget *
build_reading (View *v)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);

  gtk_widget_set_halign (box, GTK_ALIGN_FILL);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_start (box, 40);
  gtk_widget_set_margin_end (box, 40);
  v->spinner = gtk_spinner_new ();
  gtk_widget_set_size_request (v->spinner, 36, 36);
  v->reading = gtk_label_new (NULL);
  gtk_widget_set_name (v->reading, "usage-reading");
  {
    PangoAttrList *large = pango_attr_list_new ();

    pango_attr_list_insert (large, pango_attr_scale_new (PANGO_SCALE_LARGE));
    pango_attr_list_insert (large, pango_attr_weight_new (PANGO_WEIGHT_BOLD));
    gtk_label_set_attributes (GTK_LABEL (v->reading), large);
    pango_attr_list_unref (large);
  }
  v->counted = gtk_label_new (NULL);
  gtk_widget_set_name (v->counted, "usage-counted");
  gtk_label_set_line_wrap (GTK_LABEL (v->counted), TRUE);
  gtk_label_set_justify (GTK_LABEL (v->counted), GTK_JUSTIFY_CENTER);
  v->folder = gtk_label_new (NULL);
  gtk_label_set_ellipsize (GTK_LABEL (v->folder), PANGO_ELLIPSIZE_MIDDLE);
  gtk_style_context_add_class (gtk_widget_get_style_context (v->folder),
                               GTK_STYLE_CLASS_DIM_LABEL);
  v->stop = gtk_button_new_with_mnemonic (_("_Stop and Show What Was Counted"));
  gtk_widget_set_name (v->stop, "usage-stop");
  gtk_widget_set_halign (v->stop, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_top (v->stop, 10);
  g_signal_connect (v->stop, "clicked", G_CALLBACK (on_stop), v);
  gtk_box_pack_start (GTK_BOX (box), v->spinner, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), v->reading, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), v->counted, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), v->folder, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), v->stop, FALSE, FALSE, 0);
  return box;
}

static void
open_window (GtkWindow *parent, const gchar *path)
{
  View      *v = g_new0 (View, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *kinds = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *frame;

  v->path = g_strdup (path);
  v->hover = -1;
  v->parent = parent;
  if (parent != NULL)
    g_object_add_weak_pointer (G_OBJECT (parent), (gpointer *) &v->parent);

  v->window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  gtk_widget_set_name (v->window, "disk-usage");
  gtk_window_set_title (GTK_WINDOW (v->window), _("Disk Usage"));
  gtk_window_set_default_size (GTK_WINDOW (v->window), 1040, 660);
  /* A window of its own, not one of the program's: tied to it, it would
   * stay above and hide the panel that "Show in the Panel" has just moved.
   * It still goes when the program does. */
  if (parent != NULL)
    g_signal_connect_object (parent, "destroy",
                             G_CALLBACK (gtk_widget_destroy), v->window,
                             G_CONNECT_SWAPPED);

  /* Above: where one is, and what to do there. */
  gtk_container_set_border_width (GTK_CONTAINER (bar), 6);
  v->up = icon_button ("go-up-symbolic", _("The folder above (Backspace)"),
                       "usage-up");
  g_signal_connect (v->up, "clicked", G_CALLBACK (on_up), v);
  v->where = gtk_label_new (NULL);
  gtk_widget_set_name (v->where, "usage-where");
  gtk_label_set_xalign (GTK_LABEL (v->where), 0);
  gtk_label_set_ellipsize (GTK_LABEL (v->where), PANGO_ELLIPSIZE_START);
  v->rings = gtk_radio_button_new_with_mnemonic (NULL, _("_Rings"));
  v->map = gtk_radio_button_new_with_mnemonic_from_widget (
      GTK_RADIO_BUTTON (v->rings), _("_Map"));
  gtk_widget_set_name (v->rings, "usage-rings");
  gtk_widget_set_name (v->map, "usage-map");
  gtk_widget_set_tooltip_text (v->rings,
                               _("The folder in the middle, what it holds "
                                 "round it: each ring one level further in"));
  gtk_widget_set_tooltip_text (v->map,
                               _("Every rectangle as large as what it stands "
                                 "for, the folders with theirs inside"));
  gtk_toggle_button_set_mode (GTK_TOGGLE_BUTTON (v->rings), FALSE);
  gtk_toggle_button_set_mode (GTK_TOGGLE_BUTTON (v->map), FALSE);
  gtk_style_context_add_class (gtk_widget_get_style_context (kinds),
                               GTK_STYLE_CLASS_LINKED);
  gtk_box_pack_start (GTK_BOX (kinds), v->rings, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (kinds), v->map, FALSE, FALSE, 0);
  g_signal_connect (v->map, "toggled", G_CALLBACK (on_kind), v);
  v->show = gtk_button_new_with_mnemonic (_("Show in the _Panel"));
  gtk_widget_set_name (v->show, "usage-show");
  gtk_widget_set_tooltip_text (v->show,
                               _("The program's panel goes to the folder "
                                 "chosen here"));
  g_signal_connect (v->show, "clicked", G_CALLBACK (on_show), v);
  v->again = icon_button ("view-refresh-symbolic", _("Count again (F5)"),
                          "usage-again");
  g_signal_connect (v->again, "clicked", G_CALLBACK (on_again), v);
  gtk_box_pack_start (GTK_BOX (bar), v->up, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (bar), v->where, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (bar), kinds, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (bar), v->show, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (bar), v->again, FALSE, FALSE, 0);

  /* In the middle: the count going on, then the list and the drawing. */
  v->chart = gtk_drawing_area_new ();
  gtk_widget_set_name (v->chart, "usage-chart");
  gtk_widget_set_size_request (v->chart, 320, 260);
  gtk_widget_set_can_focus (v->chart, TRUE);
  gtk_widget_set_has_tooltip (v->chart, TRUE);
  gtk_widget_add_events (v->chart, GDK_POINTER_MOTION_MASK |
                                   GDK_BUTTON_PRESS_MASK |
                                   GDK_LEAVE_NOTIFY_MASK);
  g_signal_connect (v->chart, "draw", G_CALLBACK (on_draw), v);
  g_signal_connect (v->chart, "motion-notify-event", G_CALLBACK (on_motion), v);
  g_signal_connect (v->chart, "leave-notify-event", G_CALLBACK (on_leave), v);
  g_signal_connect (v->chart, "button-press-event", G_CALLBACK (on_press), v);
  g_signal_connect (v->chart, "query-tooltip", G_CALLBACK (on_tooltip), v);
  v->split = gtk_paned_new (GTK_ORIENTATION_HORIZONTAL);
  frame = build_list (v);
  gtk_paned_pack1 (GTK_PANED (v->split), frame, FALSE, FALSE);
  gtk_paned_pack2 (GTK_PANED (v->split), v->chart, TRUE, FALSE);
  gtk_paned_set_position (GTK_PANED (v->split), 380);
  v->stack = gtk_stack_new ();
  gtk_widget_set_name (v->stack, "usage-stack");
  gtk_stack_add_named (GTK_STACK (v->stack), build_reading (v), "reading");
  gtk_stack_add_named (GTK_STACK (v->stack), v->split, "drawing");

  /* Below: the folder shown, or what is under the mouse. */
  v->status = gtk_label_new (NULL);
  gtk_widget_set_name (v->status, "usage-status");
  gtk_label_set_xalign (GTK_LABEL (v->status), 0);
  gtk_label_set_ellipsize (GTK_LABEL (v->status), PANGO_ELLIPSIZE_END);
  gtk_style_context_add_class (gtk_widget_get_style_context (v->status),
                               "mc-status");

  gtk_box_pack_start (GTK_BOX (box), bar, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box),
                      gtk_separator_new (GTK_ORIENTATION_HORIZONTAL), FALSE,
                      FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), v->stack, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), v->status, FALSE, FALSE, 0);
  gtk_container_add (GTK_CONTAINER (v->window), box);

  g_signal_connect (v->window, "key-press-event", G_CALLBACK (on_key), v);
  g_signal_connect (v->window, "destroy", G_CALLBACK (on_destroy), v);
  gtk_widget_show_all (box);
  start_count (v);
  gtk_window_present (GTK_WINDOW (v->window));
}

/* ---- the entries in the menus -------------------------------------------------- */

static gchar *
local_path (const gchar *uri)
{
  GFile *file = uri != NULL ? g_file_new_for_uri (uri) : NULL;
  gchar *path = file != NULL && g_file_is_native (file)
                    ? g_file_get_path (file) : NULL;

  g_clear_object (&file);
  return path;
}

/* In the context menu: the folder under the cursor. */
static gboolean
folder_applies (const McSelection *selection, gpointer user_data)
{
  gchar   *path = selection->n_entries == 1 && selection->entries[0]->is_dir
                      ? local_path (selection->entries[0]->uri) : NULL;
  gboolean ok = path != NULL;

  g_free (path);
  return ok;
}

static void
folder_activate (const McSelection *selection, gpointer user_data)
{
  gchar *path = selection->n_entries == 1 && selection->entries[0]->is_dir
                    ? local_path (selection->entries[0]->uri) : NULL;

  if (path != NULL)
    open_window (selection->window, path);
  g_free (path);
}

/* In Tools: the folder the panel shows. */
static void
here_activate (const McSelection *selection, gpointer user_data)
{
  gchar *path = local_path (selection->directory_uri);

  if (path != NULL)
    open_window (selection->window, path);
  else
    host->show_message (selection->window, _("Disk Usage"),
                        _("Only the folders of this computer can be counted: "
                          "this one is somewhere else."));
  g_free (path);
}

static const McAction folder_action = {
  .id = "disk-usage.folder",
  .label = N_("Disk Usage…"),
  .applies = folder_applies,
  .activate = folder_activate,
};

static const McAction here_action = {
  .id = "disk-usage.here",
  .label = N_("_Disk Usage of This Folder…"),
  .activate = here_activate,
};

MC_PLUGIN_DEFINE ("disk-usage",
                  N_("What takes the room in a folder, drawn as rings or as "
                     "a map"),
                  "1.0")
{
  plugin_translate = host_api->translate;
  host = host_api;
  host->register_action (&folder_action);
  host->register_tool_action (&here_action);
  return TRUE;
}
