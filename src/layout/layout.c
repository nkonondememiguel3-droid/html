/*
 * layout.c - box tree construction, block/inline/flex/grid
 * layout, positioning, paint order, hit testing.
 *
 * Each layout_run rebuilds the box tree from the DOM and the computed
 * styles, lays it out top-down, then resolves absolute positions and
 * builds a flat paint list that both layout_paint and layout_hit_test
 * walk.
 *
 * Memory, after Clay: everything a run builds lives in two ui_arenas
 * (miguel's vmbla underneath) that are reset, not freed, by the next run.
 * Boxes have an arena of their own, so they form one flat array in
 * document order (box i is boxes[i]); items, line fragments, runs and
 * the rest share the other. Measured text is cached across runs by font
 * and bytes, as Clay caches measured words.
 *
 * Structure, after Taffy: the box tree is a layout tree of its own,
 * separate from the DOM and the styles; each box's children are laid
 * out by one algorithm chosen in lay_box (flow, inline, flex, grid), and a box's inline layout is cached by the available
 * width it was computed for, so measuring and then placing a flex item
 * does not lay its lines out twice. Positions are stored relative to a reference box
 * (`posref`) during layout so parents can move children freely (margin
 * collapsing, flex placement), and made absolute in one final pass.
 */
#include "ui_arena.h"
#include "ui_mem.h"
#include "layout.h"
#include "layout_top.h"

#include <math.h>
#include <stdio.h>
#include <float.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define INF 1e30f
#define EPS 0.01f

/* What is nested deeper has no boxes, as in browsers: layout is recursive. */
#define MAX_DEPTH 512

enum { T = STYLE_TOP, R = STYLE_RIGHT, B = STYLE_BOTTOM, L = STYLE_LEFT };

/* Address space reserved per arena: only the pages a run touches are
 * committed. */
#define ARENA_RESERVE ((size_t)1 << 30)

/* --- boxes -------------------------------------------------------------- */

enum { K_BLOCK, K_FLEX, K_GRID, K_INLINE, K_TEXT };

/* The algorithm that lays out a box's children, after Taffy's
 * per-algorithm dispatch: each has a layout function (flow_layout,
 * ifc_layout, flex_layout, grid_layout) and an intrinsic-size function,
 * chosen in one place, lay_box and intrinsic_impl switching on algo_of. */
typedef enum layout_algo {
  ALGO_FLOW,
  ALGO_INLINE,
  ALGO_FLEX,
  ALGO_GRID
} layout_algo;

typedef struct mc {
  float pos, neg; /* collapsed margin: largest positive + most negative */
} mc;

struct box;

enum { IT_TEXT, IT_OPEN, IT_CLOSE, IT_ATOMIC, IT_BREAK, IT_ABS };

typedef struct item {
  uint8_t type;
  uint8_t space; /* text: whitespace segment */
  uint8_t wrap;  /* a soft wrap opportunity follows */
  uint8_t hang;  /* trailing at a line end: invisible and not measured */
  uint8_t level; /* bidi embedding level (odd: right-to-left) */
  struct box *b;
  uint32_t start, len;
  float w;
} item;

typedef struct frag {
  struct box *b;
  float x, y, w, h;
  uint8_t first, last; /* holds the box's start / end edge */
  uint8_t rtl;         /* start is on the right */
} frag;

typedef struct run_rec {
  struct box *b; /* text box */
  uint32_t start, len;
  float x, baseline, w, ascent, descent;
  uint8_t level;
} run_rec;

/* What a box is laid out with (see lay_box); what makes no difference to it
 * is -1. */
typedef struct lay_key {
  float cbw, cbh, fw, fh;
  int ignore; /* its own height does not count */
} lay_key;

enum { SEQ_FRAG, SEQ_RUN, SEQ_ATOMIC };
typedef struct seq {
  uint8_t type;
  uint32_t idx;
  struct box *b;
} seq;

typedef struct ifc {
  item *items;
  size_t n;
  run_rec *runs;
  size_t nruns, cap_runs;
  frag *frags;
  size_t nfrags, cap_frags;
  seq *seq;
  size_t nseq, cap_seq;
} ifc;

/* An open popover or a modal dialog. */
typedef struct top_rec {
  layout_top info;
  struct box *b, *backdrop;
} top_rec;

typedef struct box {
  dom_node *node; /* NULL: anonymous block or list marker text */
  const style_computed *cs;
  struct box *parent, *first, *last, *next;
  struct box *posref; /* x, y relative to its border box; NULL = document */
  struct box *cb;     /* abspos: containing block; NULL = viewport */
  struct box *abs_list, *abs_next; /* abspos boxes whose cb is this box */
  struct box *sref;   /* abspos: static position reference */
  float sx, sy;       /* static position (margin edge) relative to sref */
  float ins[4];       /* abspos: resolved insets */
  uint8_t ins_def[4];
  float cbw, cbh; /* abspos: containing block padding box size */

  uint8_t kind, atomic, inline_kids, is_abs, through, clips;
  uint8_t flex_item; /* or grid item */
  uint8_t with_anchor; /* it scrolls with the page, as its anchor does */
  uint8_t top;       /* in the top layer: painted after everything else */
  uint8_t replaced, no_ratio;
  float nat_w, nat_h; /* replaced: natural size, negative when none */
  uint8_t has_fb, has_lb, intr_ready, has_geom, in_fixed, has_clip;
  uint8_t mauto[4];
  float x, y, w, h;
  float m[4], bd[4], pd[4];
  mc mt, mb;
  float fb, lb; /* first/last baseline below the border-box top */
  float mn, mx; /* intrinsic border-box widths */
  ifc *ifc;
  const char *text; /* K_TEXT: raw, then processed */
  size_t text_len;
  const char *marker; /* outside list marker text */
  float ax, ay, opacity;
  uint32_t space; /* what ax, ay are in: index in spaces */
  layout_rect clip, cclip; /* clip from ancestors / for contents */
  uint8_t has_cclip;
  /* scrolling: own offset (scroll containers), shift of this box from
   * its ancestors' offsets, unscrolled content extent and range */
  uint8_t scrolls;
  float scx, scy, shx, shy, ext_x, ext_y, max_x, max_y;
  float lines_w, lines_h; /* inline content size, for scroll ranges */
  /* inline layout cache (Taffy): the result for one available width */
  uint8_t ic_ok, ic_has_fb, ic_has_lb;
  float ic_cw, ic_content, ic_lines_w, ic_fb, ic_lb;
  float ic_x, ic_y; /* where its content box began */
  const struct box *ic_ignore;
  /* the same for the whole box (Taffy): how it is laid out now, and the
   * heights that came out before */
  uint8_t laid_ok, nsized, sized_at;
  lay_key laid;
  float laid_ml, laid_mr; /* its margins then: `auto` takes what is left */
  struct {
    lay_key key;
    float h;
  } sized[3];
  /* flex scratch */
  float f_base, f_hypo, f_target, f_min, f_max, f_main, f_cross;
  uint8_t f_frozen;
  float f_viol;
  uint32_t index;
} box;

/* --- paint list --------------------------------------------------------- */

enum { P_BOX, P_FRAG, P_TEXT, P_PUSH, P_POP, P_THUMB, P_REPLACED, P_ENTER,
       P_LEAVE };

/* The coordinates that a transformed element and everything in it are laid
 * out in. Space 0 is the document's own. */
typedef struct xspace {
  dl_matrix own;     /* to the space around it */
  dl_matrix m, inv;  /* to the document's, and back */
  uint32_t outer;
  uint8_t flat;      /* nothing can be seen in it: no way back */
  uint8_t has_clip;  /* in the space around it, by the element's ancestors */
  uint8_t clipped;   /* so is it or one further out */
  layout_rect clip;
} xspace;

typedef struct scroll_rec {
  const dom_node *node;
  float x, y;
} scroll_rec;

typedef struct pitem {
  uint8_t type, fixed, first, last, has_clip, rtl;
  uint32_t space;
  const box *b;
  layout_rect r;
  layout_rect clip;
  dl_radii radii;
  uint32_t run;
} pitem;

struct layout_engine {
  const struct box *ignore_height; /* measuring content height */
  dom_document *doc;
  style_engine *styles;
  layout_text_measurer meas;
  struct mcache *mcache; /* measured text, kept across runs */
  layout_replaced_handler repl;
  int has_repl;
  layout_top_fn top_fn;
  void *top_ud;
  top_rec *tops; /* of this run, in no order */
  size_t ntops, cap_tops;

  ui_arena box_mem; /* the boxes: a flat array, boxes[0..nbox) */
  ui_arena mem;     /* everything else one run builds */
  int nomem;

  box *boxes;
  size_t nbox;
  box *root;
  box *icb_abs;
  box *fixed_cb; /* building: what position: fixed is in; NULL: viewport */
  int depth;     /* building: of elements in elements */
  long ordinal;  /* building: the last list item's number in its list */
  box **late;    /* painting: what the clips at hand do not apply to */
  size_t nlate, cap_late;
  xspace *spaces;
  size_t nspaces, cap_spaces;

  float vw, vh;
  int laid_out;
  uint32_t style_gen, style_layout_gen;

  /* scroll offsets by element, kept across layouts */
  scroll_rec *scrolls;
  size_t nscrolls, cap_scrolls;
  struct box *cur_scroller; /* finalize: nearest scroll container */
  int scroll_dirty;         /* an offset changed: reposition */

  /* scratch for line breaking and bidi */
  uint8_t *scratch;
  size_t cap_scratch;
  char *ptext;
  size_t cap_ptext;
  float *vx;
  size_t cap_vx;
  uint32_t *order;
  size_t cap_order;

  layout_text_run *runs;
  size_t nruns, cap_runs;
  pitem *items;
  size_t nitems, cap_items;
  float doc_w, doc_h;
};

/* --- small helpers ------------------------------------------------------ */

static float maxf(float a, float b) { return a > b ? a : b; }
static float minf(float a, float b) { return a < b ? a : b; }

/* Zeroed memory for this run. */
static void *arena_alloc(layout_engine *e, size_t n) {
  void *p = ui_arena_push(&e->mem, n, 16);
  if (p == NULL)
    e->nomem = 1;
  return p;
}

/* grow() for arrays that live until the next run. */
static int agrow(layout_engine *e, void **items, size_t *cap, size_t need,
                 size_t size) {
  if (need <= *cap)
    return 1;
  size_t c = *cap ? *cap * 2 : 16;
  while (c < need)
    c *= 2;
  void *p = ui_arena_grow(&e->mem, *items, *cap * size, c * size, 16);
  if (p == NULL) {
    e->nomem = 1;
    return 0;
  }
  *items = p;
  *cap = c;
  return 1;
}

/* Long-lived arrays (kept across runs): ui_mem. */
static int grow(void **items, size_t *cap, size_t need, size_t size) {
  if (need <= *cap)
    return 1;
  size_t c = *cap ? *cap * 2 : 64;
  while (c < need)
    c *= 2;
  void *p = ui_mem_realloc(*items, c * size);
  if (p == NULL)
    return 0;
  *items = p;
  *cap = c;
  return 1;
}

static void mc_add(mc *m, float v) {
  if (v > m->pos)
    m->pos = v;
  if (v < m->neg)
    m->neg = v;
}
static void mc_merge(mc *a, mc b) {
  mc_add(a, b.pos);
  mc_add(a, b.neg);
}
static float mc_val(mc m) { return m.pos + m.neg; }
static mc mc_of(float v) {
  mc m = {0, 0};
  mc_add(&m, v);
  return m;
}

/* A definite size: px, or a percentage of a known base. */
static int spec(style_length l, float base, float *out) {
  if (l.unit == STYLE_UNIT_PX) {
    *out = l.value;
    return 1;
  }
  if ((l.unit == STYLE_UNIT_PERCENT || l.unit == STYLE_UNIT_CALC) &&
      base >= 0) {
    *out = style_length_px(l, base);
    return 1;
  }
  return 0;
}

static float resolve(style_length l, float base) {
  float v = 0;
  return spec(l, base < 0 ? 0 : base, &v) ? v : 0;
}

static float pb_h(const box *b) {
  return b->pd[L] + b->pd[R] + b->bd[L] + b->bd[R];
}
static float pb_v(const box *b) {
  return b->pd[T] + b->pd[B] + b->bd[T] + b->bd[B];
}

/* Specified width/height (content or border per box-sizing) to border. */
static float to_border_w(const box *b, float v) {
  return b->cs->box_sizing == STYLE_BOX_BORDER ? maxf(v, pb_h(b))
                                               : v + pb_h(b);
}
static float to_border_h(const box *b, float v) {
  return b->cs->box_sizing == STYLE_BOX_BORDER ? maxf(v, pb_v(b))
                                               : v + pb_v(b);
}

static float clamp_w(const box *b, float w, float cbw) {
  float v = 0;
  if (spec(b->cs->max_width, cbw, &v))
    w = minf(w, to_border_w(b, v));
  if (spec(b->cs->min_width, cbw, &v))
    w = maxf(w, to_border_w(b, v));
  return maxf(w, pb_h(b));
}

static float clamp_h(const box *b, float h, float cbh) {
  float v = 0;
  if (spec(b->cs->max_height, cbh, &v))
    h = minf(h, to_border_h(b, v));
  if (spec(b->cs->min_height, cbh, &v))
    h = maxf(h, to_border_h(b, v));
  return maxf(h, pb_v(b));
}

/* A non-negative integer width/height attribute in CSS px. */
static int attr_px(const box *b, const char *name, float *out) {
  size_t len = 0;
  const char *v = dom_attr(b->node, name, &len);
  if (v == NULL)
    return 0;
  size_t i = 0;
  while (i < len && (v[i] == ' ' || v[i] == '\t' || v[i] == '\n'))
    ++i;
  if (i == len || v[i] < '0' || v[i] > '9')
    return 0;
  float n = 0;
  for (; i < len && v[i] >= '0' && v[i] <= '9' && n < 1e6f; ++i)
    n = n * 10 + (float)(v[i] - '0');
  *out = n;
  return 1;
}

/* A specified content-box size of a replaced element: CSS, else the
 * attribute. */
static int repl_spec(const box *b, style_length l, float base, const char *attr,
                     float pb, float *out) {
  float v = 0;
  if (spec(l, base, &v)) {
    *out = b->cs->box_sizing == STYLE_BOX_BORDER ? maxf(0, v - pb) : v;
    return 1;
  }
  return attr_px(b, attr, out);
}

/* Border-box size of a replaced element (CSS 2.1 10.3.2, 10.6.2, and the
 * min/max rules keeping the ratio when one side is auto). `fixed_w`: a
 * border-box width already decided (flex, atomic inline), or negative. */
static void replaced_size(const box *b, float cbw, float cbh, float fixed_w,
                          float *bw, float *bh) {
  float pbh = pb_h(b), pbv = pb_v(b);
  float nw = b->nat_w, nh = b->nat_h;
  float ratio = nw > 0 && nh > 0 && !b->no_ratio ? nw / nh : 0;
  float w = 0, h = 0;
  int ws = repl_spec(b, b->cs->width, cbw, "width", pbh, &w);
  int hs = repl_spec(b, b->cs->height, cbh, "height", pbv, &h);
  if (fixed_w >= 0) {
    w = maxf(0, fixed_w - pbh);
    ws = 1;
  }
  if (!ws && !hs) {
    w = nw >= 0 ? nw : 300;
    h = nh >= 0 ? nh : 150;
  } else if (!ws) {
    w = ratio > 0 ? h * ratio : nw >= 0 ? nw : 300;
  } else if (!hs) {
    h = ratio > 0 ? w / ratio : nh >= 0 ? nh : 150;
  }
  float cw = fixed_w >= 0 ? fixed_w : clamp_w(b, w + pbh, cbw);
  if (ratio > 0 && !hs && cw - pbh != w)
    h = (cw - pbh) / ratio;
  float ch = clamp_h(b, h + pbv, cbh);
  if (ratio > 0 && !ws && ch - pbv != h)
    cw = clamp_w(b, (ch - pbv) * ratio + pbh, cbw);
  *bw = cw;
  *bh = ch;
}

static void resolve_edges(box *b, float cbw) {
  const style_computed *cs = b->cs;
  for (int i = 0; i < 4; ++i) {
    b->mauto[i] = cs->margin[i].unit == STYLE_UNIT_AUTO;
    b->m[i] = resolve(cs->margin[i], cbw);
    b->pd[i] = maxf(0, resolve(cs->padding[i], cbw));
    b->bd[i] = cs->border_width[i];
  }
}

/* Its edges as they are, to put back after resolving them for a measurement:
 * those of a box that is laid out already must stay. */
typedef struct edge_set {
  float m[4], bd[4], pd[4];
  uint8_t mauto[4];
} edge_set;

static edge_set keep_edges(const box *b) {
  edge_set e;
  memcpy(e.m, b->m, sizeof e.m);
  memcpy(e.bd, b->bd, sizeof e.bd);
  memcpy(e.pd, b->pd, sizeof e.pd);
  memcpy(e.mauto, b->mauto, sizeof e.mauto);
  return e;
}

static void restore_edges(box *b, const edge_set *e) {
  memcpy(b->m, e->m, sizeof e->m);
  memcpy(b->bd, e->bd, sizeof e->bd);
  memcpy(b->pd, e->pd, sizeof e->pd);
  memcpy(b->mauto, e->mauto, sizeof e->mauto);
}

static layout_algo algo_of(const box *b) {
  if (b->kind == K_FLEX)
    return ALGO_FLEX;
  if (b->kind == K_GRID)
    return ALGO_GRID;
  return b->inline_kids ? ALGO_INLINE : ALGO_FLOW;
}

static int positioned(const box *b) {
  return b->cs->position != STYLE_POSITION_STATIC && b->kind != K_TEXT &&
         b->kind != K_INLINE;
}

static int transformed(const box *b) {
  return b->cs->transform != NULL && b->kind != K_TEXT && b->kind != K_INLINE;
}

/* Absolutely positioned boxes inside hang on it. */
static int holds_abs(const box *b) { return positioned(b) || transformed(b); }

/* Painted as one, in the order of z-index. */
static int stacked(const box *b) { return positioned(b) || transformed(b); }

static int bfc_root(const layout_engine *e, const box *b) {
  return b->kind == K_FLEX || b->kind == K_GRID || b->atomic || b->is_abs || b->flex_item ||
         b->cs->overflow_x != STYLE_OVERFLOW_VISIBLE ||
         b->cs->overflow_y != STYLE_OVERFLOW_VISIBLE || b == e->root;
}

/* --- text measuring ----------------------------------------------------- */

static float default_advance(const char *s, size_t len,
                             const style_computed *cs, void *ud) {
  (void)ud;
  size_t n = 0;
  for (size_t i = 0; i < len; ++i)
    n += ((unsigned char)s[i] & 0xC0) != 0x80;
  return (float)n * (0.5f * cs->font_size + cs->letter_spacing);
}

static layout_font_metrics default_metrics(const style_computed *cs,
                                           void *ud) {
  (void)ud;
  layout_font_metrics m = {0.8f * cs->font_size, 0.2f * cs->font_size,
                           0.2f * cs->font_size};
  return m;
}

/* --- measured text cache ------------------------------------------------
 * After Clay: measuring is the costly part of laying out text, and pages
 * repeat the same words in the same fonts, run after run. Results are
 * kept by font (the style properties a measurer may read: family, size,
 * weight, style, letter-spacing) and bytes until the measurer changes.
 * The table and fonts live in ui_mem, the bytes in an arena of their
 * own; when it is full it is cleared. Failing to cache is never an
 * error: the value is just measured again next time. */

typedef struct mfont {
  uint64_t hash;
  const char *family; /* copy in the cache arena */
  float size, letter_spacing;
  int weight;
  uint8_t italic, has_metrics;
  layout_font_metrics metrics;
} mfont;

#define MC_BREAKS UINT32_MAX /* entry kind: break opportunities (no font) */

typedef struct mentry {
  uint64_t hash; /* 0: empty slot */
  const char *text;
  uint32_t len, font;
  float w;
  const uint8_t *breaks; /* MC_BREAKS entries: len bytes */
} mentry;

typedef struct mcache {
  ui_arena mem;
  mfont *fonts;
  size_t nfonts, cap_fonts;
  mentry *slots;
  size_t nslots, used; /* nslots: a power of two */
  const style_computed *last_cs; /* last font lookup, valid in one run */
  uint32_t last_font;
} mcache;

#define MC_RESERVE ((size_t)1 << 30)
#define MC_MAX_BYTES ((size_t)64 << 20)
#define MC_MAX_ENTRIES ((size_t)1 << 20)
#define MC_MAX_FONTS ((size_t)512) /* they are searched one by one */

static uint64_t fnv(uint64_t h, const void *p, size_t n) {
  const unsigned char *b = p;
  for (size_t i = 0; i < n; ++i)
    h = (h ^ b[i]) * 0x100000001b3ull;
  return h;
}
#define FNV0 0xcbf29ce484222325ull

static void mcache_clear(mcache *c) {
  ui_arena_reset(&c->mem);
  c->nfonts = 0;
  if (c->slots != NULL)
    memset(c->slots, 0, c->nslots * sizeof *c->slots);
  c->used = 0;
  c->last_cs = NULL;
}

static void mcache_destroy(mcache *c) {
  if (c == NULL)
    return;
  ui_arena_destroy(&c->mem);
  ui_mem_free(c->fonts);
  ui_mem_free(c->slots);
  ui_mem_free(c);
}

static mcache *mcache_create(void) {
  mcache *c = ui_mem_calloc(1, sizeof *c);
  if (c != NULL && !ui_arena_init(&c->mem, MC_RESERVE)) {
    ui_mem_free(c);
    c = NULL;
  }
  return c;
}

/* The font of `cs`, as an index into c->fonts; UINT32_MAX if it cannot
 * be recorded. */
static uint32_t mcache_font(mcache *c, const style_computed *cs) {
  if (cs == c->last_cs)
    return c->last_font;
  int italic = cs->font_style != STYLE_FONT_NORMAL;
  size_t flen = strlen(cs->font_family);
  uint64_t h = fnv(FNV0, cs->font_family, flen);
  h = fnv(h, &cs->font_size, sizeof cs->font_size);
  h = fnv(h, &cs->letter_spacing, sizeof cs->letter_spacing);
  h = fnv(h, &cs->font_weight, sizeof cs->font_weight);
  h = fnv(h, &italic, sizeof italic);
  uint32_t id = UINT32_MAX;
  for (size_t i = 0; i < c->nfonts; ++i) {
    const mfont *f = &c->fonts[i];
    if (f->hash == h && f->size == cs->font_size &&
        f->letter_spacing == cs->letter_spacing &&
        f->weight == (int)cs->font_weight && f->italic == italic &&
        strcmp(f->family, cs->font_family) == 0) {
      id = (uint32_t)i;
      break;
    }
  }
  if (id == UINT32_MAX && c->nfonts >= MC_MAX_FONTS)
    mcache_clear(c); /* a font size in transition makes one per frame */
  if (id == UINT32_MAX &&
      grow((void **)&c->fonts, &c->cap_fonts, c->nfonts + 1,
           sizeof *c->fonts)) {
    char *fam = ui_arena_push(&c->mem, flen + 1, 1);
    if (fam != NULL) {
      memcpy(fam, cs->font_family, flen);
      mfont *f = &c->fonts[c->nfonts];
      memset(f, 0, sizeof *f);
      f->hash = h;
      f->family = fam;
      f->size = cs->font_size;
      f->letter_spacing = cs->letter_spacing;
      f->weight = (int)cs->font_weight;
      f->italic = (uint8_t)italic;
      id = (uint32_t)c->nfonts++;
    }
  }
  if (id != UINT32_MAX) {
    c->last_cs = cs;
    c->last_font = id;
  }
  return id;
}

static uint64_t mcache_hash(uint32_t font, const char *s, size_t len) {
  uint64_t h = fnv(fnv(FNV0, &font, sizeof font), s, len);
  return h ? h : 1;
}

/* The slot holding (font, s), or the empty slot where it would go. */
static mentry *mcache_slot(mcache *c, uint64_t h, uint32_t font,
                           const char *s, size_t len) {
  size_t mask = c->nslots - 1;
  for (size_t i = (size_t)h & mask;; i = (i + 1) & mask) {
    mentry *m = &c->slots[i];
    if (m->hash == 0 || (m->hash == h && m->font == font && m->len == len &&
                         memcmp(m->text, s, len) == 0))
      return m;
  }
}

static mentry *mcache_find(mcache *c, uint32_t font, const char *s,
                           size_t len) {
  if (c->slots == NULL)
    return NULL;
  mentry *m = mcache_slot(c, mcache_hash(font, s, len), font, s, len);
  return m->hash != 0 ? m : NULL;
}

/* A new entry for (font, s) with its own copy of the bytes, or NULL. */
static mentry *mcache_add(mcache *c, uint32_t font, const char *s,
                          size_t len, size_t extra) {
  if (len > UINT32_MAX)
    return NULL;
  if (c->used + 1 > MC_MAX_ENTRIES ||
      ui_arena_used(&c->mem) + len + extra > MC_MAX_BYTES) {
    /* full: start over. `font` was an index into the fonts just
     * dropped, so this value is not cached. */
    mcache_clear(c);
    return NULL;
  }
  if ((c->used + 1) * 2 > c->nslots) { /* keep the load under 1/2 */
    size_t n = c->nslots ? c->nslots * 2 : 4096;
    mentry *slots = ui_mem_calloc(n, sizeof *slots);
    if (slots == NULL)
      return NULL;
    mentry *old = c->slots;
    size_t nold = c->nslots;
    c->slots = slots;
    c->nslots = n;
    for (size_t i = 0; i < nold; ++i)
      if (old[i].hash != 0)
        *mcache_slot(c, old[i].hash, old[i].font, old[i].text,
                     old[i].len) = old[i];
    ui_mem_free(old);
  }
  char *copy = ui_arena_push(&c->mem, len + extra, 1);
  if (copy == NULL)
    return NULL;
  memcpy(copy, s, len);
  uint64_t h = mcache_hash(font, s, len);
  mentry *m = mcache_slot(c, h, font, s, len);
  m->hash = h;
  m->text = copy;
  m->len = (uint32_t)len;
  m->font = font;
  ++c->used;
  return m;
}

static float advance(const layout_engine *e, const char *s, size_t len,
                     const style_computed *cs) {
  if (len == 0)
    return 0;
  mcache *c = e->mcache;
  uint32_t font = c != NULL ? mcache_font(c, cs) : UINT32_MAX;
  if (font == UINT32_MAX)
    return e->meas.advance(s, len, cs, e->meas.userdata);
  mentry *m = mcache_find(c, font, s, len);
  if (m != NULL)
    return m->w;
  float w = e->meas.advance(s, len, cs, e->meas.userdata);
  m = mcache_add(c, font, s, len, 0);
  if (m != NULL)
    m->w = w;
  return w;
}

static layout_font_metrics font_metrics(const layout_engine *e,
                                        const style_computed *cs) {
  mcache *c = e->mcache;
  uint32_t font = c != NULL ? mcache_font(c, cs) : UINT32_MAX;
  if (font == UINT32_MAX)
    return e->meas.metrics(cs, e->meas.userdata);
  mfont *f = &c->fonts[font];
  if (!f->has_metrics) {
    f->metrics = e->meas.metrics(cs, e->meas.userdata);
    f->has_metrics = 1;
  }
  return f->metrics;
}

/* The measurer's break opportunities for s into out[0..len). */
static void line_breaks(const layout_engine *e, const char *s, size_t len,
                        uint8_t *out) {
  mcache *c = e->mcache;
  mentry *m = c != NULL ? mcache_find(c, MC_BREAKS, s, len) : NULL;
  if (m != NULL) {
    memcpy(out, m->breaks, len);
    return;
  }
  e->meas.breaks(s, len, out, e->meas.userdata);
  m = c != NULL ? mcache_add(c, MC_BREAKS, s, len, len) : NULL;
  if (m != NULL) {
    uint8_t *copy = (uint8_t *)m->text + len;
    memcpy(copy, out, len);
    m->breaks = copy;
  }
}

typedef struct vmetrics {
  float above, below; /* half-leading included */
  float ascent, descent;
} vmetrics;

static vmetrics line_metrics(const layout_engine *e,
                             const style_computed *cs) {
  layout_font_metrics m = font_metrics(e, cs);
  float lh;
  switch (cs->line_height.unit) {
  case STYLE_UNIT_PX:
    lh = cs->line_height.value;
    break;
  case STYLE_UNIT_NUMBER:
    lh = cs->line_height.value * cs->font_size;
    break;
  default:
    lh = m.ascent + m.descent + m.line_gap;
    break;
  }
  float half = (lh - (m.ascent + m.descent)) / 2;
  vmetrics v = {m.ascent + half, m.descent + half, m.ascent, m.descent};
  return v;
}

/* --- box tree ----------------------------------------------------------- */

static box *new_box(layout_engine *e, dom_node *node,
                    const style_computed *cs, int kind) {
  /* The only pushes on box_mem, all one size: boxes[i] is box i. */
  box *b = UI_ARENA_PUSH(&e->box_mem, box);
  if (b == NULL) {
    e->nomem = 1;
    return NULL;
  }
  if (e->nbox == 0)
    e->boxes = b;
  b->node = node;
  b->cs = cs;
  b->kind = (uint8_t)kind;
  b->opacity = 1;
  b->index = (uint32_t)e->nbox++;
  return b;
}

static void append(box *p, box *c) {
  c->parent = p;
  c->next = NULL;
  if (p->last)
    p->last->next = c;
  else
    p->first = c;
  p->last = c;
}

/* Anonymous boxes inherit inherited properties and reset the rest. */
static const style_computed *anon_style(layout_engine *e,
                                        const style_computed *parent) {
  style_computed *s = arena_alloc(e, sizeof *s);
  if (s == NULL)
    return parent;
  *s = *parent;
  s->display = STYLE_DISPLAY_BLOCK;
  s->position = STYLE_POSITION_STATIC;
  s->box_sizing = STYLE_BOX_CONTENT;
  s->overflow_x = s->overflow_y = STYLE_OVERFLOW_VISIBLE;
  style_length autol = {0, STYLE_UNIT_AUTO}, zero = {0, STYLE_UNIT_PX},
               none = {0, STYLE_UNIT_NONE};
  s->width = s->height = s->min_width = s->min_height = autol;
  s->max_width = s->max_height = none;
  for (int i = 0; i < 4; ++i) {
    s->margin[i] = s->padding[i] = zero;
    s->inset[i] = autol;
    s->border_width[i] = 0;
    s->border_style[i] = STYLE_BORDER_NONE;
    s->border_radius[i] = s->border_radius_y[i] = zero;
  }
  s->z_index_auto = 1;
  s->z_index = 0;
  s->flex_grow = 0;
  s->flex_shrink = 1;
  s->flex_basis = autol;
  s->order = 0;
  memset(s->grid_line, 0, sizeof s->grid_line);
  s->justify_self = STYLE_ALIGN_AUTO;
  s->align_self = STYLE_ALIGN_AUTO;
  style_color clear = {0, 0, 0, 0};
  s->background_color = clear;
  s->opacity = 1;
  s->box_shadow = NULL;
  s->transform = NULL;
  return s;
}

static int is_ws(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* Whitespace-only text that would collapse away. */
static int collapsible_blank(const box *b) {
  if (b->kind != K_TEXT)
    return 0;
  uint8_t ws = b->cs->white_space;
  if (ws != STYLE_WS_NORMAL && ws != STYLE_WS_NOWRAP)
    return 0;
  for (size_t i = 0; i < b->text_len; ++i)
    if (!is_ws(b->text[i]))
      return 0;
  return 1;
}

static int block_level(const box *b) {
  return !b->is_abs && !b->atomic &&
         (b->kind == K_BLOCK || b->kind == K_FLEX || b->kind == K_GRID);
}

/* 1..3999 */
static void to_roman(unsigned n, int upper, char *out) {
  static const struct {
    unsigned v;
    const char *s;
  } t[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"},
           {90, "xc"},  {50, "l"},   {40, "xl"},  {10, "x"},  {9, "ix"},
           {5, "v"},    {4, "iv"},   {1, "i"}};
  size_t o = 0;
  for (size_t i = 0; i < sizeof t / sizeof t[0] && o < 24; ++i)
    while (n >= t[i].v && o < 24) {
      for (const char *p = t[i].s; *p && o < 24; ++p)
        out[o++] = upper ? (char)(*p - 'a' + 'A') : *p;
      n -= t[i].v;
    }
  out[o] = '\0';
}

/* 1 is a, 26 is z, 27 is aa... */
static void to_letters(unsigned long n, char first, char *out) {
  char rev[16];
  size_t k = 0;
  for (; n > 0 && k < sizeof rev; n = (n - 1) / 26)
    rev[k++] = (char)(first + (char)((n - 1) % 26));
  while (k > 0)
    *out++ = rev[--k];
  *out = '\0';
}

/* The number before a list's first item: <ol start>, less one. */
static long before_first(const dom_node *list) {
  size_t len;
  const char *start = dom_attr(list, "start", &len);
  return start != NULL && len > 0 && len < 10 ? atoi(start) - 1 : 0;
}

static const char *marker_text(layout_engine *e, const box *li, long ord,
                               int inside) {
  char buf[48];
  uint8_t type = li->cs->list_style_type;
  int roman = type == STYLE_LIST_LOWER_ROMAN || type == STYLE_LIST_UPPER_ROMAN;
  int letters =
      type == STYLE_LIST_LOWER_ALPHA || type == STYLE_LIST_UPPER_ALPHA;
  if ((roman && (ord < 1 || ord > 3999)) || (letters && ord < 1))
    type = STYLE_LIST_DECIMAL; /* they have no word for it */
  switch (type) {
  case STYLE_LIST_CIRCLE:
    strcpy(buf, "\xE2\x97\xA6");
    break;
  case STYLE_LIST_SQUARE:
    strcpy(buf, "\xE2\x96\xAA");
    break;
  case STYLE_LIST_DECIMAL:
    snprintf(buf, sizeof buf, "%ld.", ord);
    break;
  case STYLE_LIST_LOWER_ALPHA:
  case STYLE_LIST_UPPER_ALPHA:
    to_letters((unsigned long)ord, type == STYLE_LIST_LOWER_ALPHA ? 'a' : 'A',
               buf);
    strcat(buf, ".");
    break;
  case STYLE_LIST_LOWER_ROMAN:
  case STYLE_LIST_UPPER_ROMAN:
    to_roman((unsigned)ord, type == STYLE_LIST_UPPER_ROMAN, buf);
    strcat(buf, ".");
    break;
  case STYLE_LIST_CLOSED:
    strcpy(buf, "\xE2\x96\xB8");
    break;
  case STYLE_LIST_OPEN:
    strcpy(buf, "\xE2\x96\xBE");
    break;
  default:
    strcpy(buf, "\xE2\x80\xA2");
    break;
  }
  if (inside)
    strcat(buf, " ");
  size_t n = strlen(buf);
  char *s = arena_alloc(e, n + 1);
  if (s != NULL)
    memcpy(s, buf, n + 1);
  return s;
}

static void fixup(layout_engine *e, box *p);

static box *build_element(layout_engine *e, dom_node *el, box *pos_anc);
static box *make_box(layout_engine *e, dom_node *el, const style_computed *cs,
                     box *pos_anc);

/* The box of ::before or ::after, with its text; anonymous, so what is
 * asked about it falls to the element. */
static box *build_pseudo(layout_engine *e, box *p, const dom_node *el,
                         box *anc, style_pseudo which) {
  const style_computed *cs = style_get_pseudo(e->styles, el, which);
  if (cs == NULL)
    return NULL;
  box *b = make_box(e, NULL, cs, anc);
  if (b == NULL)
    return NULL;
  if (cs->content[0] != '\0') {
    box *t = new_box(e, NULL, cs, K_TEXT);
    if (t == NULL)
      return NULL;
    t->text = cs->content;
    t->text_len = strlen(cs->content);
    append(b, t);
  }
  fixup(e, b);
  append(p, b);
  return b;
}

static void build_children(layout_engine *e, box *p, dom_node *el,
                           box *pos_anc) {
  box *anc = holds_abs(p) ? p : pos_anc, *fixed_cb = e->fixed_cb;
  long ordinal = e->ordinal;
  e->ordinal = before_first(el);
  if (transformed(p))
    e->fixed_cb = p;
  if (p->top && e->tops[e->ntops - 1].info.modal) {
    box *fixed = e->fixed_cb;
    size_t at = e->ntops - 1;
    e->fixed_cb = NULL;
    box *back = build_pseudo(e, p, el, NULL, STYLE_BACKDROP);
    e->fixed_cb = fixed;
    if (back != NULL)
      back->top = 1;
    e->tops[at].backdrop = back;
  }
  build_pseudo(e, p, el, anc, STYLE_BEFORE);
  for (dom_node *c = dom_first_child(el); c != NULL && !e->nomem;
       c = dom_next_sibling(c)) {
    dom_node_type t = dom_type(c);
    if (t == DOM_NODE_ELEMENT) {
      box *b = build_element(e, c, anc);
      if (b != NULL)
        append(p, b);
    } else if (t == DOM_NODE_TEXT) {
      size_t len;
      const char *data = dom_data(c, &len);
      if (data == NULL || len == 0)
        continue;
      box *b = new_box(e, c, p->cs, K_TEXT);
      if (b == NULL)
        return;
      b->text = data;
      b->text_len = len;
      append(p, b);
    }
  }
  build_pseudo(e, p, el, anc, STYLE_AFTER);
  e->fixed_cb = fixed_cb;
  e->ordinal = ordinal;
  fixup(e, p);
}

static int tag_is(const char *tag, size_t len, const char *name) {
  return strlen(name) == len && memcmp(tag, name, len) == 0;
}

/* Whether `el` is a replaced element, and its natural size. */
static int is_replaced(layout_engine *e, const dom_node *el, float *w,
                       float *h) {
  static const char *const k_candidates[] = {
      "img", "input", "textarea", "select", "button", "canvas", "video",
      "audio"};
  size_t len = 0;
  const char *tag = dom_tag(el, &len);
  if (tag == NULL)
    return 0;
  int candidate = 0;
  for (size_t i = 0; i < sizeof k_candidates / sizeof *k_candidates; ++i)
    candidate |= tag_is(tag, len, k_candidates[i]);
  if (!candidate)
    return 0;
  *w = *h = -1;
  if (!e->has_repl) {
    if (!tag_is(tag, len, "img"))
      return 0;
    *w = *h = 0;
    return 1;
  }
  return e->repl.size != NULL ? e->repl.size(e->repl.userdata, el, w, h)
                              : LAYOUT_NOT_REPLACED;
}

/* A box for a style: what kind it is and, if it is absolutely positioned,
 * whose list it is on. el is NULL for generated content. */
static box *make_box(layout_engine *e, dom_node *el, const style_computed *cs,
                     box *pos_anc) {
  int kind = K_BLOCK, atomic = 0;
  switch (cs->display) {
  case STYLE_DISPLAY_INLINE:
    kind = K_INLINE;
    break;
  case STYLE_DISPLAY_INLINE_BLOCK:
    atomic = 1;
    break;
  case STYLE_DISPLAY_FLEX:
    kind = K_FLEX;
    break;
  case STYLE_DISPLAY_INLINE_FLEX:
    kind = K_FLEX;
    atomic = 1;
    break;
  case STYLE_DISPLAY_GRID:
    kind = K_GRID;
    break;
  case STYLE_DISPLAY_INLINE_GRID:
    kind = K_GRID;
    atomic = 1;
    break;
  default:
    break;
  }
  box *b = new_box(e, el, cs, kind);
  if (b == NULL)
    return NULL;
  b->atomic = (uint8_t)atomic;
  if (cs->position == STYLE_POSITION_ABSOLUTE ||
      cs->position == STYLE_POSITION_FIXED) {
    b->is_abs = 1;
    b->atomic = 0;
    if (b->kind == K_INLINE)
      b->kind = K_BLOCK;
    layout_top info;
    memset(&info, 0, sizeof info);
    b->top = el != NULL && e->top_fn != NULL &&
             e->top_fn(e->top_ud, el, &info);
    if (b->top) {
      if (!grow((void **)&e->tops, &e->cap_tops, e->ntops + 1,
                sizeof *e->tops)) {
        e->nomem = 1;
        return NULL;
      }
      top_rec t = {info, b, NULL};
      e->tops[e->ntops++] = t;
    }
    b->cb = b->top                                  ? NULL
            : cs->position == STYLE_POSITION_FIXED ? e->fixed_cb
                                                    : pos_anc;
    box **list = b->cb ? &b->cb->abs_list : &e->icb_abs;
    b->abs_next = *list;
    *list = b;
  }
  return b;
}

static box *build_element(layout_engine *e, dom_node *el, box *pos_anc) {
  const style_computed *cs = style_get(e->styles, el);
  if (cs == NULL || cs->display == STYLE_DISPLAY_NONE)
    return NULL;
  float nat_w = -1, nat_h = -1;
  int replaced = is_replaced(e, el, &nat_w, &nat_h);
  box *b = make_box(e, el, cs, pos_anc);
  if (b == NULL)
    return NULL;
  if (replaced) {
    b->replaced = 1;
    b->no_ratio = replaced == LAYOUT_REPLACED_NO_RATIO;
    b->nat_w = nat_w;
    b->nat_h = nat_h;
    if (b->kind != K_BLOCK) { /* inline or flex: an atomic inline or a box */
      b->atomic = !b->is_abs && (b->kind == K_INLINE || b->atomic);
      b->kind = K_BLOCK;
    }
  }
  if (cs->display == STYLE_DISPLAY_LIST_ITEM)
    ++e->ordinal;
  if (cs->display == STYLE_DISPLAY_LIST_ITEM &&
      cs->list_style_type != STYLE_LIST_NONE) {
    int inside = cs->list_style_position == STYLE_LIST_INSIDE;
    const char *m = marker_text(e, b, e->ordinal, inside);
    if (inside && m != NULL) {
      box *t = new_box(e, NULL, cs, K_TEXT);
      if (t != NULL) {
        t->text = m;
        t->text_len = strlen(m);
        append(b, t);
      }
    } else {
      b->marker = m;
    }
  }
  if (!replaced && e->depth < MAX_DEPTH) {
    ++e->depth;
    build_children(e, b, el, pos_anc);
    --e->depth;
  }
  return b;
}

static box *wrap_anon(layout_engine *e, box *p, box **kids, size_t n) {
  box *a = new_box(e, NULL, anon_style(e, p->cs), K_BLOCK);
  if (a == NULL)
    return NULL;
  a->inline_kids = 1;
  for (size_t i = 0; i < n; ++i)
    append(a, kids[i]);
  return a;
}

static void fixup(layout_engine *e, box *p) {
  if (p->kind == K_TEXT || e->nomem)
    return;
  int has_block = 0;
  size_t n = 0;
  for (box *c = p->first; c; c = c->next) {
    has_block |= block_level(c);
    ++n;
  }
  if (p->kind == K_INLINE) {
    if (!has_block)
      return;
    p->kind = K_BLOCK; /* block inside inline: treat the inline as a block */
  }
  if (n == 0)
    return;
  box **kids = arena_alloc(e, n * sizeof *kids);
  if (kids == NULL)
    return;
  size_t k = 0;
  for (box *c = p->first; c; c = c->next)
    kids[k++] = c;

  if (p->kind == K_BLOCK && !has_block) {
    p->inline_kids = 1;
    return;
  }
  /* Rebuild the child list: block-level children stay, runs of inline
   * content are wrapped in anonymous blocks (or dropped when blank). In
   * a flex or grid container every in-flow child becomes an item. */
  int flex = p->kind == K_FLEX || p->kind == K_GRID;
  p->first = p->last = NULL;
  size_t i = 0;
  while (i < n) {
    box *c = kids[i];
    int inline_level = flex ? c->kind == K_TEXT : !block_level(c) &&
                                                      !c->is_abs;
    if (!inline_level && !(c->is_abs && !flex)) {
      append(p, c);
      ++i;
      continue;
    }
    size_t j = i;
    int content = 0;
    while (j < n) {
      box *d = kids[j];
      int il = flex ? d->kind == K_TEXT
                    : (!block_level(d) && !d->is_abs) || d->is_abs;
      if (!il)
        break;
      if (!d->is_abs && !collapsible_blank(d))
        content = 1;
      ++j;
    }
    if (content) {
      box *a = wrap_anon(e, p, kids + i, j - i);
      if (a == NULL)
        return;
      append(p, a);
      a->flex_item = (uint8_t)flex;
    } else {
      for (size_t q = i; q < j; ++q)
        if (kids[q]->is_abs)
          append(p, kids[q]);
    }
    i = j;
  }
  if (flex)
    for (box *c = p->first; c; c = c->next)
      if (!c->is_abs)
        c->flex_item = 1;
}

/* --- inline content: segmentation --------------------------------------- */

typedef struct ivec {
  item *v;
  size_t n, cap;
} ivec;

static item *ipush(layout_engine *e, ivec *iv) {
  if (!agrow(e, (void **)&iv->v, &iv->cap, iv->n + 1, sizeof *iv->v))
    return NULL;
  item *it = &iv->v[iv->n++];
  memset(it, 0, sizeof *it);
  return it;
}

static int push_text(layout_engine *e, ivec *iv, box *t, const char *out,
                     size_t a, size_t b, int space, int wrap, int hang) {
  item *it = ipush(e, iv);
  if (it == NULL)
    return 0;
  it->type = IT_TEXT;
  it->b = t;
  it->start = (uint32_t)a;
  it->len = (uint32_t)(b - a);
  it->space = (uint8_t)space;
  it->wrap = (uint8_t)wrap;
  it->hang = (uint8_t)hang;
  it->w = advance(e, out + a, b - a, t->cs);
  return 1;
}

/* One segment of out[a, b): a run of spaces, or a word that the
 * measurer's break callback may split at its line break opportunities. */
static int push_segment(layout_engine *e, ivec *iv, box *t, const char *out,
                        size_t a, size_t b, int space, int wrap, int hang) {
  size_t len = b - a;
  if (space || !wrap || e->meas.breaks == NULL || len < 2)
    return push_text(e, iv, t, out, a, b, space, space && wrap,
                     space && hang);
  if (!grow((void **)&e->scratch, &e->cap_scratch, len, 1)) {
    e->nomem = 1;
    return 0;
  }
  memset(e->scratch, 0, len);
  line_breaks(e, out + a, len, e->scratch);
  size_t from = a;
  for (size_t k = 1; k < len; ++k)
    if (e->scratch[k]) {
      if (!push_text(e, iv, t, out, from, a + k, 0, 1, 0))
        return 0;
      from = a + k;
    }
  return push_text(e, iv, t, out, from, b, 0, 0, 0);
}

static void segment_text(layout_engine *e, box *t, ivec *iv, int *prev_space) {
  uint8_t ws = t->cs->white_space;
  int collapse = ws == STYLE_WS_NORMAL || ws == STYLE_WS_NOWRAP ||
                 ws == STYLE_WS_PRE_LINE;
  int keep_nl = ws == STYLE_WS_PRE || ws == STYLE_WS_PRE_WRAP ||
                ws == STYLE_WS_PRE_LINE;
  int wrap = ws == STYLE_WS_NORMAL || ws == STYLE_WS_PRE_WRAP ||
             ws == STYLE_WS_PRE_LINE;
  int hang = ws != STYLE_WS_PRE;
  char *out = arena_alloc(e, t->text_len + 1);
  if (out == NULL)
    return;
  size_t o = 0, seg = 0;
  int seg_space = -1; /* kind of the open segment, -1 = none */

#define CLOSE_SEG()                                                            \
  do {                                                                         \
    if (seg_space >= 0 && o > seg &&                                           \
        !push_segment(e, iv, t, out, seg, o, seg_space, wrap, hang))           \
      return;                                                                  \
    seg = o;                                                                   \
    seg_space = -1;                                                            \
  } while (0)

  for (size_t i = 0; i < t->text_len; ++i) {
    char ch = t->text[i];
    if (ch == '\r')
      continue;
    if (ch == '\n' && keep_nl) {
      CLOSE_SEG();
      item *it = ipush(e, iv);
      if (it == NULL)
        return;
      it->type = IT_BREAK;
      it->b = t;
      *prev_space = ws == STYLE_WS_PRE_LINE;
      continue;
    }
    if (is_ws(ch)) {
      if (collapse) {
        if (*prev_space)
          continue;
        *prev_space = 1;
      }
      if (seg_space != 1) {
        CLOSE_SEG();
        seg_space = 1;
      }
      out[o++] = ' ';
      continue;
    }
    if (seg_space != 0) {
      CLOSE_SEG();
      seg_space = 0;
    }
    out[o++] = ch;
    *prev_space = 0;
  }
  CLOSE_SEG();
#undef CLOSE_SEG
  out[o] = '\0';
  t->text = out;
  t->text_len = o;
}

static void segment(layout_engine *e, box *p, ivec *iv, int *prev_space) {
  for (box *c = p->first; c && !e->nomem; c = c->next) {
    item *it;
    if (c->is_abs) {
      if ((it = ipush(e, iv)) != NULL) {
        it->type = IT_ABS;
        it->b = c;
      }
    } else if (c->kind == K_TEXT) {
      segment_text(e, c, iv, prev_space);
    } else if (c->kind == K_INLINE) {
      if ((it = ipush(e, iv)) != NULL) {
        it->type = IT_OPEN;
        it->b = c;
      }
      segment(e, c, iv, prev_space);
      if ((it = ipush(e, iv)) != NULL) {
        it->type = IT_CLOSE;
        it->b = c;
      }
    } else {
      if ((it = ipush(e, iv)) != NULL) {
        it->type = IT_ATOMIC;
        it->b = c;
      }
      *prev_space = 0;
    }
  }
}

/* Bidi levels of an inline formatting context's items. The paragraph text
 * is the items' text in order, with U+FFFC for atomic inlines and '\n'
 * for forced breaks; text items are split where the level changes. Inline
 * box edges take the level of the content next to them. */
static void ifc_bidi(layout_engine *e, const box *b, ivec *iv) {
  uint8_t base = b->cs->direction == STYLE_DIR_RTL;
  size_t total = 0;
  for (size_t k = 0; k < iv->n; ++k) {
    const item *it = &iv->v[k];
    total += it->type == IT_TEXT     ? it->len
             : it->type == IT_ATOMIC ? 3
             : it->type == IT_BREAK  ? 1
                                     : 0;
  }
  if (e->meas.bidi == NULL || total == 0) {
    for (size_t k = 0; k < iv->n; ++k)
      iv->v[k].level = base;
    return;
  }
  if (!grow((void **)&e->ptext, &e->cap_ptext, total, 1) ||
      !grow((void **)&e->scratch, &e->cap_scratch, total, 1)) {
    e->nomem = 1;
    return;
  }
  size_t pos = 0;
  for (size_t k = 0; k < iv->n; ++k) {
    const item *it = &iv->v[k];
    if (it->type == IT_TEXT) {
      memcpy(e->ptext + pos, it->b->text + it->start, it->len);
      pos += it->len;
    } else if (it->type == IT_ATOMIC) {
      memcpy(e->ptext + pos, "\xEF\xBF\xBC", 3);
      pos += 3;
    } else if (it->type == IT_BREAK) {
      e->ptext[pos++] = '\n';
    }
  }
  memset(e->scratch, base, total);
  e->meas.bidi(e->ptext, total, base, e->scratch, e->meas.userdata);
  const uint8_t *lv = e->scratch;

  ivec ov = {0};
  pos = 0;
  for (size_t k = 0; k < iv->n && !e->nomem; ++k) {
    item src = iv->v[k];
    if (src.type == IT_TEXT) {
      size_t from = 0;
      for (size_t c = 1; c <= src.len; ++c) {
        if (c < src.len && lv[pos + c] == lv[pos + from])
          continue;
        item *it = ipush(e, &ov);
        if (it == NULL)
          break;
        *it = src;
        it->start = src.start + (uint32_t)from;
        it->len = (uint32_t)(c - from);
        it->level = lv[pos + from];
        if (it->len != src.len) {
          it->w = advance(e, src.b->text + it->start, it->len, src.b->cs);
          if (c < src.len && !src.space)
            it->wrap = 0; /* no break inside a word */
        }
        from = c;
      }
      pos += src.len;
      continue;
    }
    item *it = ipush(e, &ov);
    if (it == NULL)
      break;
    *it = src;
    it->level = base;
    if (src.type == IT_ATOMIC) {
      it->level = lv[pos];
      pos += 3;
    } else if (src.type == IT_BREAK) {
      pos += 1;
    }
  }
  /* inline box edges: the level of the content they touch */
  uint8_t near = base;
  for (size_t k = 0; k < ov.n; ++k) {
    item *it = &ov.v[k];
    if (it->type == IT_TEXT || it->type == IT_ATOMIC)
      near = it->level;
    else if (it->type == IT_CLOSE)
      it->level = near;
  }
  near = base;
  for (size_t k = ov.n; k-- > 0;) {
    item *it = &ov.v[k];
    if (it->type == IT_TEXT || it->type == IT_ATOMIC)
      near = it->level;
    else if (it->type == IT_OPEN)
      it->level = near;
  }
  *iv = ov; /* the old vector stays in the arena until the next run */
}

static ifc *ifc_get(layout_engine *e, box *b) {
  if (b->ifc != NULL)
    return b->ifc;
  ifc *f = arena_alloc(e, sizeof *f);
  if (f == NULL)
    return NULL;
  ivec iv = {0};
  int prev_space = 1;
  segment(e, b, &iv, &prev_space);
  if (!e->nomem)
    ifc_bidi(e, b, &iv);
  if (iv.n > 0 && !e->nomem) {
    f->items = iv.v; /* already in the arena */
    f->n = iv.n;
  }
  b->ifc = f;
  return f;
}

/* --- intrinsic sizes ---------------------------------------------------- */

static void intrinsic(layout_engine *e, box *b, float *mn, float *mx);

static float px_only(style_length l) {
  return l.unit == STYLE_UNIT_PX || l.unit == STYLE_UNIT_CALC
             ? style_length_px(l, 0)
             : 0;
}

static float edge_px(const box *b, int side) {
  return px_only(b->cs->margin[side]);
}

static float open_w(const box *b, int side) {
  /* An inline box's start/end: margin + border + padding. */
  return px_only(b->cs->margin[side]) + b->cs->border_width[side] +
         maxf(0, px_only(b->cs->padding[side]));
}

static void ifc_intrinsic(layout_engine *e, box *b, float *mn, float *mx) {
  ifc *f = ifc_get(e, b);
  float best_min = 0, best_max = 0, chunk = 0, chunk_trail = 0, line = 0,
        line_trail = 0;
  if (f == NULL)
    return;
  for (size_t i = 0; i < f->n; ++i) {
    item *it = &f->items[i];
    float wmin = 0, wmax = 0;
    switch (it->type) {
    case IT_TEXT:
      wmin = wmax = it->w;
      break;
    case IT_OPEN:
      wmin = wmax = open_w(it->b, L);
      break;
    case IT_CLOSE:
      wmin = wmax = open_w(it->b, R);
      break;
    case IT_ATOMIC: {
      float a, z;
      intrinsic(e, it->b, &a, &z);
      float m = edge_px(it->b, L) + edge_px(it->b, R);
      /* break opportunities around atomic inlines */
      best_min = maxf(best_min, chunk - chunk_trail);
      chunk = chunk_trail = 0;
      best_min = maxf(best_min, a + m);
      line += z + m;
      line_trail = 0;
      continue;
    }
    case IT_BREAK:
      best_min = maxf(best_min, chunk - chunk_trail);
      best_max = maxf(best_max, line - line_trail);
      chunk = chunk_trail = line = line_trail = 0;
      continue;
    default:
      continue;
    }
    chunk += wmin;
    line += wmax;
    if (it->type == IT_TEXT && it->space && it->hang) {
      chunk_trail += wmin;
      line_trail += wmax;
    } else if (wmin > 0) {
      chunk_trail = line_trail = 0;
    }
    if (it->wrap) {
      best_min = maxf(best_min, chunk - chunk_trail);
      chunk = chunk_trail = 0;
    }
  }
  best_min = maxf(best_min, chunk - chunk_trail);
  best_max = maxf(best_max, line - line_trail);
  *mn = best_min;
  *mx = maxf(best_max, best_min);
}

/* use_width = 0 ignores the box's own width (a flex item's content-based
 * minimum); that variant is not cached. */
/* Content min/max-content widths of a flex container's items. */
static void flex_intrinsic(layout_engine *e, box *b, float *lo, float *hi) {
  int row = b->cs->flex_direction == STYLE_FLEX_ROW ||
            b->cs->flex_direction == STYLE_FLEX_ROW_REVERSE;
  int wrap = b->cs->flex_wrap != STYLE_FLEX_NOWRAP;
  float gap = px_only(b->cs->column_gap);
  int count = 0;
  for (box *c = b->first; c; c = c->next) {
    if (c->is_abs)
      continue;
    float a, z;
    intrinsic(e, c, &a, &z);
    float m = edge_px(c, L) + edge_px(c, R);
    if (row) {
      *hi += z + m + (count ? gap : 0);
      *lo = wrap ? maxf(*lo, a + m) : *lo + a + m + (count ? gap : 0);
    } else {
      *hi = maxf(*hi, z + m);
      *lo = maxf(*lo, a + m);
    }
    ++count;
  }
}

/* ... of a grid container (with grid_layout below). */
static void grid_intrinsic(layout_engine *e, box *b, float *lo, float *hi);

/* ... of block children stacked in normal flow. */
static void flow_intrinsic(layout_engine *e, box *b, float *lo, float *hi) {
  for (box *c = b->first; c; c = c->next) {
    if (c->is_abs)
      continue;
    float a, z;
    intrinsic(e, c, &a, &z);
    float m = edge_px(c, L) + edge_px(c, R);
    *lo = maxf(*lo, a + m);
    *hi = maxf(*hi, z + m);
  }
}

static void intrinsic_impl(layout_engine *e, box *b, int use_width,
                           float *mn, float *mx) {
  if (use_width && b->intr_ready) {
    *mn = b->mn;
    *mx = b->mx;
    return;
  }
  /* Percentages against an unknown width count as zero here. */
  const style_computed *cs = b->cs;
  float pbh = cs->border_width[L] + cs->border_width[R] +
              maxf(0, px_only(cs->padding[L])) +
              maxf(0, px_only(cs->padding[R]));
  int border_sizing = cs->box_sizing == STYLE_BOX_BORDER;
#define TO_BORDER(v) (border_sizing ? maxf((v), pbh) : (v) + pbh)
  float lo = 0, hi = 0;
  if (b->replaced) {
    edge_set was = keep_edges(b);
    resolve_edges(b, 0);
    float bw = 0, bh = 0;
    replaced_size(b, -1, -1, -1, &bw, &bh);
    restore_edges(b, &was);
    lo = hi = bw;
  } else if (use_width && cs->width.unit == STYLE_UNIT_PX) {
    lo = hi = TO_BORDER(cs->width.value);
  } else {
    switch (algo_of(b)) {
    case ALGO_FLEX:
      flex_intrinsic(e, b, &lo, &hi);
      break;
    case ALGO_GRID:
      grid_intrinsic(e, b, &lo, &hi);
      break;
    case ALGO_INLINE:
      ifc_intrinsic(e, b, &lo, &hi);
      break;
    case ALGO_FLOW:
      flow_intrinsic(e, b, &lo, &hi);
      break;
    }
    lo += pbh;
    hi += pbh;
  }
  float v = 0;
  if (cs->max_width.unit == STYLE_UNIT_PX) {
    v = TO_BORDER(cs->max_width.value);
    lo = minf(lo, v);
    hi = minf(hi, v);
  }
  if (cs->min_width.unit == STYLE_UNIT_PX) {
    v = TO_BORDER(cs->min_width.value);
    lo = maxf(lo, v);
    hi = maxf(hi, v);
  }
#undef TO_BORDER
  hi = maxf(hi, lo);
  if (use_width) {
    b->mn = lo;
    b->mx = hi;
    b->intr_ready = 1;
  }
  *mn = lo;
  *mx = hi;
}

static void intrinsic(layout_engine *e, box *b, float *mn, float *mx) {
  intrinsic_impl(e, b, 1, mn, mx);
}

static float shrink_to_fit(layout_engine *e, box *b, float avail) {
  float mn, mx;
  intrinsic(e, b, &mn, &mx);
  return minf(maxf(mn, avail), mx);
}

/* --- layout ------------------------------------------------------------- */

static void lay_box(layout_engine *e, box *b, float cbw, float cbh,
                       float fw, float fh);

/* The height that comes out, for boxes that are laid out again later. */
static float measure_box(layout_engine *e, box *b, float cbw, float cbh,
                         float fw);

static void layout_abs(layout_engine *e, box *a);

/* Width of an atomic inline, abspos or column flex item that is not
 * stretched: specified, else shrink-to-fit. Border box. */
static float fit_width(layout_engine *e, box *b, float cbw, float avail) {
  float v = 0;
  if (b->replaced) {
    float bh = 0;
    replaced_size(b, cbw, -1, -1, &v, &bh);
    return v;
  }
  if (spec(b->cs->width, cbw, &v))
    return clamp_w(b, to_border_w(b, v), cbw);
  return clamp_w(b, shrink_to_fit(e, b, maxf(0, avail)), cbw);
}

static float flow_layout(layout_engine *e, box *b, float cw, float ch,
                         int auto_h) {
  float cx = b->bd[L] + b->pd[L], cy = b->bd[T] + b->pd[T];
  mc acc = {0, 0};
  float y = 0;
  int first = 1, any = 0;
  int absorb_top = !bfc_root(e, b) && b->bd[T] == 0 && b->pd[T] == 0;
  b->mt = mc_of(b->m[T]);
  for (box *c = b->first; c; c = c->next) {
    c->posref = b;
    if (c->is_abs) {
      c->sref = b;
      c->sx = cx;
      c->sy = cy + y + mc_val(acc);
      continue;
    }
    lay_box(e, c, cw, ch, -1, -1);
    c->x = cx + c->m[L];
    if (c->through) {
      mc_merge(&acc, c->mt);
      c->y = cy + y + mc_val(acc);
      continue;
    }
    mc top = acc;
    mc_merge(&top, c->mt);
    if (first && absorb_top) {
      mc_merge(&b->mt, top);
      c->y = cy;
    } else {
      c->y = cy + y + mc_val(top);
    }
    y = c->y - cy + c->h;
    acc = c->mb;
    first = 0;
    any = 1;
    if (!b->has_fb && c->has_fb) {
      b->fb = c->y + c->fb;
      b->has_fb = 1;
    }
    if (c->has_lb) {
      b->lb = c->y + c->lb;
      b->has_lb = 1;
    }
  }
  b->mb = mc_of(b->m[B]);
  int bottom = !bfc_root(e, b) && b->bd[B] == 0 && b->pd[B] == 0 && auto_h;
  if (!any && bottom && absorb_top && b->cs->min_height.unit != STYLE_UNIT_PX) {
    /* Nothing in flow: the box's margins collapse through it. */
    mc all = b->mt;
    mc_merge(&all, acc);
    mc_merge(&all, b->mb);
    b->mt = b->mb = all;
    b->through = 1;
    return 0;
  }
  if (bottom && any) {
    mc_merge(&b->mb, acc);
    return y;
  }
  return y + mc_val(acc);
}

/* --- inline layout ------------------------------------------------------ */

static frag *add_frag(layout_engine *e, ifc *f, box *b) {
  if (!agrow(e, (void **)&f->frags, &f->cap_frags, f->nfrags + 1,
             sizeof *f->frags) ||
      !agrow(e, (void **)&f->seq, &f->cap_seq, f->nseq + 1, sizeof *f->seq))
    return NULL;
  frag *fr = &f->frags[f->nfrags];
  memset(fr, 0, sizeof *fr);
  fr->b = b;
  seq *s = &f->seq[f->nseq++];
  s->type = SEQ_FRAG;
  s->idx = (uint32_t)f->nfrags++;
  s->b = b;
  return fr;
}

static run_rec *add_run(layout_engine *e, ifc *f) {
  if (!agrow(e, (void **)&f->runs, &f->cap_runs, f->nruns + 1,
             sizeof *f->runs) ||
      !agrow(e, (void **)&f->seq, &f->cap_seq, f->nseq + 1, sizeof *f->seq))
    return NULL;
  run_rec *r = &f->runs[f->nruns];
  memset(r, 0, sizeof *r);
  seq *s = &f->seq[f->nseq++];
  s->type = SEQ_RUN;
  s->idx = (uint32_t)f->nruns++;
  s->b = NULL;
  return r;
}

static void add_atomic_seq(layout_engine *e, ifc *f, box *a) {
  if (!agrow(e, (void **)&f->seq, &f->cap_seq, f->nseq + 1, sizeof *f->seq))
    return;
  seq *s = &f->seq[f->nseq++];
  s->type = SEQ_ATOMIC;
  s->idx = 0;
  s->b = a;
}

/* Margin-box extent of an atomic inline above and below its baseline. */
static void atomic_vm(const box *a, float *above, float *below) {
  float total = a->m[T] + a->h + a->m[B];
  float base = (a->has_lb && a->cs->overflow_y == STYLE_OVERFLOW_VISIBLE)
                   ? a->m[T] + a->lb
                   : total;
  *above = base;
  *below = total - base;
}

/* Finds the end of the chunk starting at k: items up to and including
 * the next soft wrap opportunity (plus closing tags), a forced break, or
 * an atomic inline (its own chunk). */
static size_t chunk_end(const ifc *f, size_t k, float *w, float *trim,
                        int *forced) {
  size_t e = k;
  float total = 0, trail = 0;
  *forced = 0;
  if (f->items[k].type == IT_ATOMIC) {
    total = f->items[k].w;
    e = k + 1;
  } else {
    while (e < f->n) {
      const item *it = &f->items[e];
      if (it->type == IT_ATOMIC)
        break;
      ++e;
      total += it->w;
      if (it->type == IT_TEXT && it->space && it->hang)
        trail += it->w;
      else if (it->w > 0)
        trail = 0;
      if (it->type == IT_BREAK) {
        *forced = 1;
        break;
      }
      if (it->wrap)
        break;
    }
  }
  while (e < f->n &&
         (f->items[e].type == IT_CLOSE || f->items[e].type == IT_ABS)) {
    total += f->items[e].w;
    if (f->items[e].w > 0)
      trail = 0;
    ++e;
  }
  *w = total;
  *trim = total - trail;
  return e;
}

/* Visual left x (relative to the content box) of each item of the line
 * [i, j) into e->vx: logical order unless some item is right-to-left, then
 * reordered by rule L2 of UAX #9 (reverse every maximal sequence at or
 * above each level, from the highest down to the lowest odd one). Hidden
 * trailing spaces take no room. */
static int line_visual_x(layout_engine *e, const ifc *f, size_t i, size_t j,
                         size_t vis_end, float off) {
  size_t n = j - i;
  if (!grow((void **)&e->vx, &e->cap_vx, n, sizeof *e->vx) ||
      !grow((void **)&e->order, &e->cap_order, n, sizeof *e->order)) {
    e->nomem = 1;
    return 0;
  }
  size_t m = 0;
  uint8_t top = 0, low_odd = UINT8_MAX;
  for (size_t q = i; q < j; ++q) {
    const item *it = &f->items[q];
    e->vx[q - i] = off;
    if (q >= vis_end && it->type == IT_TEXT)
      continue;
    e->order[m++] = (uint32_t)q;
    if (it->level > top)
      top = it->level;
    if ((it->level & 1) && it->level < low_odd)
      low_odd = it->level;
  }
  if (low_odd != UINT8_MAX)
    for (unsigned lvl = top; lvl >= low_odd; --lvl)
      for (size_t k = 0; k < m;) {
        if (f->items[e->order[k]].level < lvl) {
          ++k;
          continue;
        }
        size_t end = k;
        while (end < m && f->items[e->order[end]].level >= lvl)
          ++end;
        for (size_t a = k, z = end - 1; a < z; ++a, --z) {
          uint32_t t = e->order[a];
          e->order[a] = e->order[z];
          e->order[z] = t;
        }
        k = end;
      }
  float x = off;
  for (size_t k = 0; k < m; ++k) {
    e->vx[e->order[k] - i] = x;
    x += f->items[e->order[k]].w;
  }
  return 1;
}

/* A fragment from the visual extent [lo, hi] of its items, less the
 * margins at its left and right edges. */
static void set_frag_x(frag *fr, float cx, float off, float lo, float hi,
                       float lt, float rt) {
  if (lo > hi)
    lo = hi = off; /* nothing of it on this line */
  fr->x = cx + lo + lt;
  fr->w = maxf(0, hi - rt - lo - lt);
}

static float ifc_lines(layout_engine *e, box *b, float cw);

/* Inline layout, cached per box by its inputs (after Taffy's per-node
 * cache keyed on available space). The lines depend only on the content
 * width, the box's own items and edges, and, through atomic inlines,
 * which box is having its height ignored; laying out again with the
 * same inputs reproduces every fragment, run and child position the last
 * call left, so only what it wrote on `b` is restored. */
static float ifc_layout(layout_engine *e, box *b, float cw) {
  float cx = b->bd[L] + b->pd[L], cy = b->bd[T] + b->pd[T];
  if (b->ic_ok && b->ic_cw == cw && b->ic_x == cx && b->ic_y == cy &&
      b->ic_ignore == e->ignore_height) {
    b->lines_w = b->ic_lines_w;
    b->fb = b->ic_fb;
    b->lb = b->ic_lb;
    b->has_fb = b->ic_has_fb;
    b->has_lb = b->ic_has_lb;
    return b->ic_content;
  }
  float content = ifc_lines(e, b, cw);
  b->ic_ok = !e->nomem;
  b->ic_cw = cw;
  b->ic_x = cx;
  b->ic_y = cy;
  b->ic_ignore = e->ignore_height;
  b->ic_content = content;
  b->ic_lines_w = b->lines_w;
  b->ic_fb = b->fb;
  b->ic_lb = b->lb;
  b->ic_has_fb = b->has_fb;
  b->ic_has_lb = b->has_lb;
  return content;
}

static float ifc_lines(layout_engine *e, box *b, float cw) {
  ifc *f = ifc_get(e, b);
  b->lines_w = 0;
  if (f == NULL)
    return 0;
  f->nruns = f->nfrags = f->nseq = 0;
  float cx = b->bd[L] + b->pd[L], cy = b->bd[T] + b->pd[T];

  /* Size atomic inlines and inline box edges first. */
  for (size_t i = 0; i < f->n; ++i) {
    item *it = &f->items[i];
    box *c = it->b;
    if (it->type == IT_OPEN)
      c->has_geom = 0;
    if (it->type == IT_ATOMIC) {
      resolve_edges(c, cw);
      float fw = fit_width(e, c, cw, cw - c->m[L] - c->m[R]);
      lay_box(e, c, cw, -1, fw, -1);
      c->posref = b;
      it->w = c->m[L] + c->w + c->m[R];
    } else if (it->type == IT_OPEN) {
      /* An inline box's start edge: its left side in ltr, its right side
       * in rtl (which reordering then puts on the right). */
      resolve_edges(c, cw);
      int s = it->level & 1 ? R : L;
      it->w = c->m[s] + c->bd[s] + c->pd[s];
    } else if (it->type == IT_CLOSE) {
      int s = it->level & 1 ? L : R;
      it->w = c->m[s] + c->bd[s] + c->pd[s];
    }
  }

  vmetrics strut = line_metrics(e, b->cs);
  box *stack[64];
  uint8_t stack_rtl[64];
  size_t frag_of[64];
  int depth = 0;
  float y = 0;
  size_t i = 0;
  int lines = 0;
  uint8_t align = b->cs->text_align;
  int rtl = b->cs->direction == STYLE_DIR_RTL;
  if (align == STYLE_TEXT_ALIGN_START || align == STYLE_TEXT_ALIGN_JUSTIFY)
    align = rtl ? STYLE_TEXT_ALIGN_RIGHT : STYLE_TEXT_ALIGN_LEFT;
  else if (align == STYLE_TEXT_ALIGN_END)
    align = rtl ? STYLE_TEXT_ALIGN_LEFT : STYLE_TEXT_ALIGN_RIGHT;

  while (i < f->n && !e->nomem) {
    /* 1. pick the items of this line */
    size_t j = i;
    float x = 0;
    int placed = 0;
    while (j < f->n) {
      float w, trim;
      int forced;
      size_t end = chunk_end(f, j, &w, &trim, &forced);
      if (placed && x + trim > cw + EPS)
        break;
      for (size_t q = j; q < end; ++q) {
        const item *it = &f->items[q];
        if (it->type == IT_ATOMIC ||
            (it->type == IT_TEXT && (!it->space || !it->hang)))
          placed = 1;
      }
      x += w;
      j = end;
      if (forced)
        break;
    }
    if (j == i)
      j = i + 1; /* safety: always make progress */

    /* 2. trailing hanging spaces are invisible */
    size_t vis_end = j;
    for (size_t q = j; q > i; --q) {
      const item *it = &f->items[q - 1];
      if (it->type == IT_CLOSE || it->type == IT_ABS ||
          (it->type == IT_BREAK))
        continue;
      if (it->type == IT_TEXT && it->space && it->hang) {
        vis_end = q - 1;
        continue;
      }
      break;
    }
    /* Re-scan: items after vis_end that are spaces are hidden; others
     * (closing tags) still count. */
    float lw = 0;
    int content = 0;
    for (size_t q = i; q < j; ++q) {
      const item *it = &f->items[q];
      int hidden = q >= vis_end && it->type == IT_TEXT;
      if (hidden)
        continue;
      lw += it->w;
      if (it->type == IT_ATOMIC || it->type == IT_BREAK ||
          (it->type == IT_TEXT && (!it->space || !it->hang)) ||
          ((it->type == IT_OPEN || it->type == IT_CLOSE) && it->w > 0))
        content = 1;
    }

    /* 3. vertical metrics */
    float above = 0, below = 0;
    if (content) {
      above = strut.above;
      below = strut.below;
      for (int s = 0; s < depth; ++s) {
        vmetrics v = line_metrics(e, stack[s]->cs);
        above = maxf(above, v.above);
        below = maxf(below, v.below);
      }
      for (size_t q = i; q < j; ++q) {
        const item *it = &f->items[q];
        if (it->type == IT_TEXT || it->type == IT_OPEN) {
          vmetrics v = line_metrics(e, it->b->cs);
          above = maxf(above, v.above);
          below = maxf(below, v.below);
        } else if (it->type == IT_ATOMIC) {
          float a, z;
          atomic_vm(it->b, &a, &z);
          above = maxf(above, a);
          below = maxf(below, z);
        }
      }
    }
    float baseline = y + above;

    /* 4. horizontal placement, in visual order */
    float off = 0;
    if (lw < cw) {
      if (align == STYLE_TEXT_ALIGN_CENTER)
        off = (cw - lw) / 2;
      else if (align == STYLE_TEXT_ALIGN_RIGHT)
        off = cw - lw;
    }
    if (!line_visual_x(e, f, i, j, vis_end, off))
      break;
    const float *vx = e->vx;
    size_t line_frags = f->nfrags;
      /* Each open inline box's fragment spans the visual extent of the items
     * placed while it is open; margins are trimmed at the edge items. */
    float lo[64], hi[64], lt[64], rt[64];
    /* boxes continuing from the previous line */
    for (int s = 0; s < depth; ++s) {
      frag *fr = content ? add_frag(e, f, stack[s]) : NULL;
      if (fr != NULL)
        fr->rtl = stack_rtl[s];
      frag_of[s] = fr != NULL ? (size_t)(fr - f->frags) : SIZE_MAX;
      lo[s] = FLT_MAX;
      hi[s] = -FLT_MAX;
      lt[s] = rt[s] = 0;
    }
    run_rec *run = NULL;
    for (size_t q = i; q < j && !e->nomem; ++q) {
      item *it = &f->items[q];
      box *c = it->b;
      float ix = vx[q - i];
      int hidden = q >= vis_end && it->type == IT_TEXT;
      if (it->type == IT_OPEN && depth < 64) {
        frag *fr = add_frag(e, f, c);
        if (fr != NULL) {
          fr->first = 1;
          fr->rtl = it->level & 1;
        }
        stack[depth] = c;
        stack_rtl[depth] = it->level & 1;
        frag_of[depth] = fr ? (size_t)(fr - f->frags) : SIZE_MAX;
        lo[depth] = FLT_MAX;
        hi[depth] = -FLT_MAX;
        lt[depth] = rt[depth] = 0;
        ++depth;
      }
      if (!hidden && it->type != IT_ABS && it->type != IT_BREAK)
        for (int s = 0; s < depth; ++s) {
          lo[s] = minf(lo[s], ix);
          hi[s] = maxf(hi[s], ix + it->w);
        }
      switch (it->type) {
      case IT_OPEN:
        /* the start margin: left in ltr, right in rtl */
        if (depth > 0 && stack[depth - 1] == c) {
          if (it->level & 1)
            rt[depth - 1] += c->m[R];
          else
            lt[depth - 1] += c->m[L];
        }
        run = NULL;
        break;
      case IT_CLOSE:
        if (depth > 0 && stack[depth - 1] == c) {
          --depth;
          if (it->level & 1)
            lt[depth] += c->m[L];
          else
            rt[depth] += c->m[R];
          if (frag_of[depth] != SIZE_MAX) {
            frag *fr = &f->frags[frag_of[depth]];
            set_frag_x(fr, cx, off, lo[depth], hi[depth], lt[depth],
                       rt[depth]);
            fr->last = 1;
          }
        }
        run = NULL;
        break;
      case IT_TEXT: {
        if (hidden) {
          run = NULL;
          break;
        }
        if (run != NULL && run->b == c && run->level == it->level &&
            run->start + run->len == it->start) {
          run->len += it->len;
          run->w += it->w;
          run->x = minf(run->x, cx + ix);
        } else {
          run = add_run(e, f);
          if (run == NULL)
            break;
          vmetrics v = line_metrics(e, c->cs);
          run->b = c;
          run->start = it->start;
          run->len = it->len;
          run->x = cx + ix;
          run->baseline = cy + baseline;
          run->w = it->w;
          run->ascent = v.ascent;
          run->descent = v.descent;
          run->level = it->level;
        }
        break;
      }
      case IT_ATOMIC: {
        float a, z;
        atomic_vm(c, &a, &z);
        c->x = cx + ix + c->m[L];
        c->y = cy + baseline - a + c->m[T];
        add_atomic_seq(e, f, c);
        run = NULL;
        break;
      }
      case IT_ABS:
        c->sref = b;
        c->sx = cx + ix;
        c->sy = cy + y;
        break;
      default:
        break;
      }
    }
    /* boxes still open at the end of the line */
    for (int s = 0; s < depth; ++s)
      if (frag_of[s] != SIZE_MAX)
        set_frag_x(&f->frags[frag_of[s]], cx, off, lo[s], hi[s], lt[s],
                   rt[s]);
    /* vertical extent of this line's fragments */
    for (size_t q = line_frags; q < f->nfrags; ++q) {
      frag *fr = &f->frags[q];
      box *c = fr->b;
      vmetrics v = line_metrics(e, c->cs);
      fr->y = cy + baseline - v.ascent - c->pd[T] - c->bd[T];
      fr->h = v.ascent + v.descent + pb_v(c);
    }
    if (content) {
      if (lines == 0) {
        b->fb = cy + baseline;
        b->has_fb = 1;
      }
      b->lb = cy + baseline;
      b->has_lb = 1;
      ++lines;
    }
    if (content)
      b->lines_w = maxf(b->lines_w, off + lw);
    y += above + below;
    i = j;
  }

  /* Inline boxes: geometry is the union of their fragments. */
  for (size_t q = 0; q < f->nfrags; ++q) {
    frag *fr = &f->frags[q];
    box *c = fr->b;
    if (!c->has_geom || c->posref != b) {
      c->has_geom = 1;
      c->posref = b;
      c->x = fr->x;
      c->y = fr->y;
      c->w = fr->w;
      c->h = fr->h;
    } else {
      float x0 = minf(c->x, fr->x), y0 = minf(c->y, fr->y);
      float x1 = maxf(c->x + c->w, fr->x + fr->w);
      float y1 = maxf(c->y + c->h, fr->y + fr->h);
      c->x = x0;
      c->y = y0;
      c->w = x1 - x0;
      c->h = y1 - y0;
    }
  }
  return y;
}

/* --- flex layout -------------------------------------------------------- */

typedef struct fline {
  size_t begin, end; /* into the sorted item array */
  float cross, pos;
} fline;

static int is_row(const box *b) {
  return b->cs->flex_direction == STYLE_FLEX_ROW ||
         b->cs->flex_direction == STYLE_FLEX_ROW_REVERSE;
}

/* main/cross helpers for an item */
static float m_start(const box *c, int row) { return c->m[row ? L : T]; }
static float m_end(const box *c, int row) { return c->m[row ? R : B]; }
static float m_main(const box *c, int row) {
  return m_start(c, row) + m_end(c, row);
}
static float m_cross(const box *c, int row) {
  return row ? c->m[T] + c->m[B] : c->m[L] + c->m[R];
}

static uint8_t self_align(const box *container, const box *c) {
  uint8_t a = c->cs->align_self;
  if (a == STYLE_ALIGN_AUTO)
    a = container->cs->align_items;
  if (a == STYLE_ALIGN_NORMAL)
    a = STYLE_ALIGN_STRETCH;
  return a;
}

static int cross_auto_margin(const box *c, int row) {
  return row ? (c->mauto[T] || c->mauto[B]) : (c->mauto[L] || c->mauto[R]);
}

/* Measures the item's content height at a given border-box width. */
static float measure_height(layout_engine *e, box *c, float cw, float width) {
  return measure_box(e, c, cw, -1, width);
}

/* An item of a row that becomes as high as its line. */
static int stretched(const box *container, const box *c) {
  return self_align(container, c) == STYLE_ALIGN_STRETCH &&
         c->cs->height.unit == STYLE_UNIT_AUTO && !cross_auto_margin(c, 1);
}

static float column_cross_width(layout_engine *e, box *b, box *c, float cw) {
  float v = 0;
  if (spec(c->cs->width, cw, &v))
    return clamp_w(c, to_border_w(c, v), cw);
  if (self_align(b, c) == STYLE_ALIGN_STRETCH && !cross_auto_margin(c, 0))
    return clamp_w(c, cw - c->m[L] - c->m[R], cw);
  return fit_width(e, c, cw, cw - c->m[L] - c->m[R]);
}

static float flex_layout(layout_engine *e, box *b, float cw, float ch) {
  int row = is_row(b);
  int reverse = b->cs->flex_direction == STYLE_FLEX_ROW_REVERSE ||
                b->cs->flex_direction == STYLE_FLEX_COLUMN_REVERSE;
  int wrap = b->cs->flex_wrap != STYLE_FLEX_NOWRAP;
  float cx = b->bd[L] + b->pd[L], cy = b->bd[T] + b->pd[T];
  float main = row ? cw : ch;    /* -1 when indefinite */
  float cross = row ? ch : cw;   /* -1 when indefinite */
  int main_def = main >= 0;
  float gap_main =
      maxf(0, resolve(row ? b->cs->column_gap : b->cs->row_gap, cw));
  float gap_cross =
      maxf(0, resolve(row ? b->cs->row_gap : b->cs->column_gap, cw));

  /* items, sorted by `order` (stable) */
  size_t n = 0;
  for (box *c = b->first; c; c = c->next) {
    c->posref = b;
    if (c->is_abs) {
      c->sref = b;
      c->sx = cx;
      c->sy = cy;
    } else {
      ++n;
    }
  }
  if (n == 0)
    return 0;
  box **items = arena_alloc(e, n * sizeof *items);
  fline *lines = arena_alloc(e, n * sizeof *lines);
  if (items == NULL || lines == NULL)
    return 0;
  size_t k = 0;
  for (box *c = b->first; c; c = c->next)
    if (!c->is_abs) {
      size_t q = k++;
      while (q > 0 && items[q - 1]->cs->order > c->cs->order) {
        items[q] = items[q - 1];
        --q;
      }
      items[q] = c;
    }

  /* 1. base and hypothetical main sizes */
  for (k = 0; k < n; ++k) {
    box *c = items[k];
    resolve_edges(c, cw);
    float v = 0, base;
    style_length basis = c->cs->flex_basis;
    style_length main_prop = row ? c->cs->width : c->cs->height;
    float cross_w = row ? 0 : column_cross_width(e, b, c, cw);
    float content = -1;
    if (basis.unit == STYLE_UNIT_PX)
      base = row ? to_border_w(c, basis.value) : to_border_h(c, basis.value);
    else if (spec(basis, main_def ? main : -1, &v))
      base = row ? to_border_w(c, v) : to_border_h(c, v);
    else if (basis.unit != STYLE_UNIT_CONTENT &&
             spec(main_prop, main_def ? main : -1, &v))
      base = row ? to_border_w(c, v) : to_border_h(c, v);
    else {
      float mn, mx;
      if (row) {
        intrinsic(e, c, &mn, &mx);
        content = mx;
      } else {
        content = measure_height(e, c, cw, cross_w);
      }
      base = content;
    }
    /* min/max main */
    style_length minp = row ? c->cs->min_width : c->cs->min_height;
    style_length maxp = row ? c->cs->max_width : c->cs->max_height;
    float mn_main = row ? pb_h(c) : pb_v(c), mx_main = INF;
    if (spec(minp, main_def ? main : -1, &v))
      mn_main = maxf(mn_main, row ? to_border_w(c, v) : to_border_h(c, v));
    else if (minp.unit == STYLE_UNIT_AUTO &&
             c->cs->overflow_x == STYLE_OVERFLOW_VISIBLE &&
             c->cs->overflow_y == STYLE_OVERFLOW_VISIBLE) {
      /* automatic minimum: the content size, capped by a specified size */
      float cm;
      if (row) {
        float mn, mx;
        intrinsic_impl(e, c, 0, &mn, &mx);
        cm = mn;
      } else {
        const box *outer = e->ignore_height;
        e->ignore_height = c;
        cm = measure_height(e, c, cw, cross_w);
        e->ignore_height = outer;
      }
      if (spec(main_prop, main_def ? main : -1, &v))
        cm = minf(cm, row ? to_border_w(c, v) : to_border_h(c, v));
      mn_main = maxf(mn_main, cm);
    }
    if (spec(maxp, main_def ? main : -1, &v))
      mx_main = row ? to_border_w(c, v) : to_border_h(c, v);
    c->f_min = mn_main;
    c->f_max = maxf(mx_main, mn_main);
    c->f_base = base;
    c->f_hypo = minf(maxf(base, c->f_min), c->f_max);
    c->f_cross = cross_w;
  }

  /* 2. lines */
  size_t nl = 0;
  {
    size_t begin = 0;
    float used = 0;
    for (k = 0; k < n; ++k) {
      float outer = items[k]->f_hypo + m_main(items[k], row);
      if (wrap && main_def && k > begin &&
          used + gap_main + outer > main + EPS) {
        lines[nl].begin = begin;
        lines[nl].end = k;
        ++nl;
        begin = k;
        used = 0;
      }
      used += (k > begin ? gap_main : 0) + outer;
    }
    lines[nl].begin = begin;
    lines[nl].end = n;
    ++nl;
  }

  /* 3. flexible lengths per line */
  float used_max = 0;
  for (size_t l = 0; l < nl; ++l) {
    fline *ln = &lines[l];
    size_t cnt = ln->end - ln->begin;
    box **it = items + ln->begin;
    float gaps = gap_main * (float)(cnt - 1);
    float hypo_outer = gaps;
    for (k = 0; k < cnt; ++k)
      hypo_outer += it[k]->f_hypo + m_main(it[k], row);
    float avail = main_def ? main : hypo_outer;
    int growing = hypo_outer < avail;
    for (k = 0; k < cnt; ++k) {
      box *c = it[k];
      float factor = growing ? c->cs->flex_grow : c->cs->flex_shrink;
      c->f_target = c->f_hypo;
      c->f_frozen = factor == 0 || (growing && c->f_base > c->f_hypo) ||
                    (!growing && c->f_base < c->f_hypo) || !main_def;
    }
    float initial_free = avail - gaps;
    for (k = 0; k < cnt; ++k)
      initial_free -= (it[k]->f_frozen ? it[k]->f_target : it[k]->f_base) +
                      m_main(it[k], row);
    for (size_t iter = 0; iter <= cnt; ++iter) {
      float free_space = avail - gaps, sum_f = 0, sum_scaled = 0;
      int open = 0;
      for (k = 0; k < cnt; ++k) {
        box *c = it[k];
        free_space -= (c->f_frozen ? c->f_target : c->f_base) + m_main(c, row);
        if (!c->f_frozen) {
          ++open;
          sum_f += growing ? c->cs->flex_grow : c->cs->flex_shrink;
          sum_scaled += c->cs->flex_shrink * c->f_base;
        }
      }
      if (open == 0)
        break;
      if (sum_f < 1) {
        float lim = initial_free * sum_f;
        if (fabsf(lim) < fabsf(free_space))
          free_space = lim;
      }
      float total_viol = 0;
      for (k = 0; k < cnt; ++k) {
        box *c = it[k];
        if (c->f_frozen)
          continue;
        float t = c->f_base;
        if (growing && sum_f > 0)
          t += free_space * c->cs->flex_grow / sum_f;
        else if (!growing && sum_scaled > 0)
          t += free_space * (c->cs->flex_shrink * c->f_base) / sum_scaled;
        float cl = minf(maxf(t, c->f_min), c->f_max);
        c->f_viol = cl - t;
        c->f_target = cl;
        total_viol += c->f_viol;
      }
      for (k = 0; k < cnt; ++k) {
        box *c = it[k];
        if (c->f_frozen)
          continue;
        if (fabsf(total_viol) < 1e-4f || (total_viol > 0 && c->f_viol > 0) ||
            (total_viol < 0 && c->f_viol < 0))
          c->f_frozen = 1;
      }
    }
    float u = gaps;
    for (k = 0; k < cnt; ++k)
      u += it[k]->f_target + m_main(it[k], row);
    used_max = maxf(used_max, u);
  }

  /* 4. hypothetical cross sizes, line cross sizes */
  for (size_t l = 0; l < nl; ++l) {
    fline *ln = &lines[l];
    ln->cross = 0;
    for (k = ln->begin; k < ln->end; ++k) {
      box *c = items[k];
      float v = 0;
      if (row) {
        float fh = -1, h;
        if (spec(c->cs->height, cross, &v))
          fh = clamp_h(c, to_border_h(c, v), cross);
        if (stretched(b, c)) { /* laid out below, when that is known */
          h = measure_box(e, c, cw, cross, c->f_target);
        } else {
          lay_box(e, c, cw, cross, c->f_target, fh);
          h = c->h;
        }
        ln->cross = maxf(ln->cross, h + m_cross(c, row));
      } else {
        lay_box(e, c, cw, main_def ? main : -1, c->f_cross, c->f_target);
        ln->cross = maxf(ln->cross, c->w + m_cross(c, row));
      }
    }
  }
  float cross_total = gap_cross * (float)(nl - 1);
  for (size_t l = 0; l < nl; ++l)
    cross_total += lines[l].cross;
  if (nl == 1 && cross >= 0)
    lines[0].cross = cross;

  /* align-content (multi-line, definite cross size) */
  float line_off = 0, line_between = 0;
  if (nl > 1 && cross >= 0) {
    float extra = cross - cross_total;
    uint8_t ac = b->cs->align_content;
    if ((ac == STYLE_ALIGN_NORMAL || ac == STYLE_ALIGN_STRETCH) && extra > 0)
      for (size_t l = 0; l < nl; ++l)
        lines[l].cross += extra / (float)nl;
    else if (ac == STYLE_ALIGN_END)
      line_off = extra;
    else if (ac == STYLE_ALIGN_CENTER)
      line_off = extra / 2;
    else if (ac == STYLE_ALIGN_SPACE_BETWEEN && extra > 0)
      line_between = extra / (float)(nl - 1);
    else if (ac == STYLE_ALIGN_SPACE_AROUND && extra > 0) {
      line_between = extra / (float)nl;
      line_off = line_between / 2;
    } else if (ac == STYLE_ALIGN_SPACE_EVENLY && extra > 0) {
      line_between = extra / (float)(nl + 1);
      line_off = line_between;
    }
  }
  {
    float p = line_off;
    for (size_t l = 0; l < nl; ++l) {
      size_t li = b->cs->flex_wrap == STYLE_FLEX_WRAP_REVERSE ? nl - 1 - l : l;
      lines[li].pos = p;
      p += lines[li].cross + gap_cross + line_between;
    }
  }

  /* 5. stretch, then place */
  float main_size = main_def ? main : used_max;
  for (size_t l = 0; l < nl; ++l) {
    fline *ln = &lines[l];
    size_t cnt = ln->end - ln->begin;
    box **it = items + ln->begin;
    for (k = 0; k < cnt; ++k) {
      box *c = it[k];
      if (row && stretched(b, c)) {
        float h = clamp_h(c, ln->cross - m_cross(c, 1), cross);
        lay_box(e, c, cw, cross, c->f_target, h);
      }
    }
    float used = gap_main * (float)(cnt - 1);
    int autos = 0;
    for (k = 0; k < cnt; ++k) {
      box *c = it[k];
      used += c->f_target + m_main(c, row);
      autos += c->mauto[row ? L : T] + c->mauto[row ? R : B];
    }
    float free_space = main_size - used;
    float start = 0, between = 0, auto_each = 0;
    if (autos > 0 && free_space > 0) {
      auto_each = free_space / (float)autos;
    } else {
      uint8_t jc = b->cs->justify_content;
      switch (jc) {
      case STYLE_ALIGN_END:
        start = free_space;
        break;
      case STYLE_ALIGN_CENTER:
        start = free_space / 2;
        break;
      case STYLE_ALIGN_SPACE_BETWEEN:
        if (cnt > 1 && free_space > 0)
          between = free_space / (float)(cnt - 1);
        break;
      case STYLE_ALIGN_SPACE_AROUND:
        if (free_space > 0) {
          between = free_space / (float)cnt;
          start = between / 2;
        } else {
          start = free_space / 2;
        }
        break;
      case STYLE_ALIGN_SPACE_EVENLY:
        if (free_space > 0) {
          between = free_space / (float)(cnt + 1);
          start = between;
        } else {
          start = free_space / 2;
        }
        break;
      default:
        break;
      }
    }
    float pos = start;
    for (k = 0; k < cnt; ++k) {
      box *c = it[k];
      float size_main = row ? c->w : c->h;
      float size_cross = row ? c->h : c->w;
      if (c->mauto[row ? L : T])
        pos += auto_each;
      pos += m_start(c, row);
      float mpos = reverse ? main_size - pos - size_main : pos;
      pos += size_main + m_end(c, row);
      if (c->mauto[row ? R : B])
        pos += auto_each;
      pos += gap_main + between;

      /* cross */
      float ms = row ? c->m[T] : c->m[L];
      float me = row ? c->m[B] : c->m[R];
      int as = row ? c->mauto[T] : c->mauto[L];
      int ae = row ? c->mauto[B] : c->mauto[R];
      float cfree = ln->cross - size_cross - ms - me;
      float coff = 0;
      if (as || ae) {
        if (as && ae)
          coff = cfree / 2;
        else if (as)
          coff = cfree;
      } else {
        switch (self_align(b, c)) {
        case STYLE_ALIGN_END:
          coff = cfree;
          break;
        case STYLE_ALIGN_CENTER:
          coff = cfree / 2;
          break;
        default:
          break;
        }
      }
      float cpos = ln->pos + coff + ms;
      if (row) {
        c->x = cx + mpos;
        c->y = cy + cpos;
      } else {
        c->x = cx + cpos;
        c->y = cy + mpos;
      }
      if (!b->has_fb && c->has_fb) {
        b->fb = c->y + c->fb;
        b->has_fb = 1;
        b->lb = b->fb;
        b->has_lb = 1;
      }
    }
  }
  if (row)
    return ch >= 0 ? ch : cross_total;
  return main_def ? main : used_max;
}

/* --- grid layout -------------------------------------------------------- */

/* CSS Grid 1, in the spec's steps: place the items on the lines (section
 * 8), size the columns, then the rows with the heights the items take in
 * those columns (section 12), then align the items in their areas (10).
 * Lines and tracks are numbered from 0 at the first track, implicit ones
 * before the template included. Not implemented: subgrid, baseline
 * alignment (it is start), and areas as containing blocks of absolutely
 * positioned children. */

typedef struct gitem {
  box *b;
  int from[2], to[2]; /* the area, in lines: [0] columns, [1] rows */
} gitem;

typedef struct gtrack {
  const style_track *def;
  float base, limit; /* limit INF: none */
  float grow, plan;  /* scratch: increase for one item, for all */
  uint8_t growable;  /* its limit was endless until this round */
  float pos;
  uint8_t empty; /* an auto-fit repetition without items: no size, no gap */
} gtrack;

/* One axis of the container's template, repetitions counted. */
typedef struct gaxis {
  const style_grid_tracks *tmpl, *autos;
  const style_grid_areas *areas;
  int axis;     /* 0 columns, 1 rows */
  int reps;     /* copies of the auto-repeated tracks */
  int explicit_n; /* tracks of the explicit grid */
  int tmpl_n;     /* those the template sizes; areas may make more */
} gaxis;

enum { G_COLS, G_ROWS };
enum { GMAX_LINE = 1000 }; /* lines beyond are pulled in, as browsers do */

/* A size known before layout: px, or a percentage of a definite base. */
static int track_spec(const style_track_size *s, float base, float *out) {
  return s->kind == STYLE_TRACK_LENGTH && spec(s->length, base, out);
}

/* `size` is the container's, -1 if it follows from the content; then `least`
 * is what it will be at least (-1: unknown). */
static void axis_init(gaxis *a, const box *b, int axis, float size,
                      float least, float gap) {
  const style_computed *cs = b->cs;
  memset(a, 0, sizeof *a);
  a->axis = axis;
  a->tmpl = axis ? cs->grid_template_rows : cs->grid_template_columns;
  a->autos = axis ? cs->grid_auto_rows : cs->grid_auto_columns;
  a->areas = cs->grid_template_areas;
  if (a->tmpl != NULL) {
    int rep = (int)(a->tmpl->rep_end - a->tmpl->rep_begin);
    a->tmpl_n = (int)a->tmpl->n;
    if (rep > 0) {
      /* as many copies as fit: the fixed side of each track counts */
      float fixed = 0, one = 0, v;
      for (uint32_t i = 0; i < a->tmpl->n; ++i) {
        const style_track *t = &a->tmpl->tracks[i];
        float w = 0;
        if (track_spec(&t->max, size, &v))
          w = v;
        if (track_spec(&t->min, size, &v))
          w = maxf(w, v);
        w += gap;
        if (i >= a->tmpl->rep_begin && i < a->tmpl->rep_end)
          one += w;
        else
          fixed += w;
      }
      a->reps = 1;
      if (size >= 0 && one > 0) {
        float fit = (size + gap - fixed + EPS) / one;
        a->reps = fit < 1 ? 1 : fit * (float)rep > GMAX_LINE ? GMAX_LINE / rep
                                                             : (int)fit;
      } else if (least >= 0 && one > 0) { /* enough to fill it */
        float fill = ceilf((least + gap - fixed - EPS) / one);
        a->reps = fill < 1 ? 1 : fill * (float)rep > GMAX_LINE
                                   ? GMAX_LINE / rep
                                   : (int)fill;
      }
      a->tmpl_n += (a->reps - 1) * rep;
    }
  }
  a->explicit_n = a->tmpl_n;
  if (a->areas != NULL) {
    int n = (int)(axis ? a->areas->rows : a->areas->cols);
    if (n > a->explicit_n)
      a->explicit_n = n;
  }
}

/* The track definition for explicit track i, or an implicit one. */
static const style_track *track_def(const gaxis *a, int i) {
  static const style_track automatic = {
      .min = {.kind = STYLE_TRACK_AUTO}, .max = {.kind = STYLE_TRACK_AUTO}};
  if (i >= 0 && i < a->tmpl_n) {
    int b = (int)a->tmpl->rep_begin,
        rep = (int)a->tmpl->rep_end - b;
    if (rep > 0 && i >= b)
      i = i < b + a->reps * rep ? b + (i - b) % rep : i - (a->reps - 1) * rep;
    return &a->tmpl->tracks[i];
  }
  if (a->autos == NULL)
    return &automatic;
  /* the pattern goes on after the explicit tracks, and backwards before */
  int n = (int)a->autos->n;
  int k = i < 0 ? n - 1 - (-1 - i) % n : (i - a->tmpl_n) % n;
  return &a->autos->tracks[k];
}

/* Is explicit track i one of the auto-fit copies? */
static int auto_fit_track(const gaxis *a, int i) {
  if (a->tmpl == NULL || !a->tmpl->rep_fit)
    return 0;
  int b = (int)a->tmpl->rep_begin, rep = (int)a->tmpl->rep_end - b;
  return i >= b && i < b + a->reps * rep;
}

/* Does explicit line `line` have this name? An area "x" names its edges
 * "x-start" and "x-end". */
static int line_named(const gaxis *a, int line, const char *name) {
  const style_grid_tracks *t = a->tmpl;
  if (t != NULL) {
    int b = (int)t->rep_begin, rep = (int)t->rep_end - b;
    for (uint32_t i = 0; i < t->nnames; ++i) {
      const style_grid_name *n = &t->names[i];
      if (strcmp(n->name, name) != 0)
        continue;
      int at = (int)n->line;
      if (n->in_repeat) {
        if (line >= at && (line - at) % rep == 0 && (line - at) / rep < a->reps)
          return 1;
      } else {
        if (rep > 0 && at >= (int)t->rep_end)
          at += (a->reps - 1) * rep;
        if (at == line)
          return 1;
      }
    }
  }
  size_t len = strlen(name);
  for (uint32_t i = 0; a->areas != NULL && i < a->areas->n; ++i) {
    const style_grid_area *r = &a->areas->areas[i];
    size_t rl = strlen(r->name);
    if (rl >= len || memcmp(r->name, name, rl) != 0)
      continue;
    int from = (int)(a->axis ? r->row : r->col),
        to = (int)(a->axis ? r->row_end : r->col_end);
    if ((strcmp(name + rl, "-start") == 0 && line == from) ||
        (strcmp(name + rl, "-end") == 0 && line == to))
      return 1;
  }
  return 0;
}

/* The n-th line called `name` going from `line` (exclusive) in direction
 * `dir`. Implicit lines count as having every name. */
static int nth_named(const gaxis *a, const char *name, int line, int dir,
                     int n) {
  while (n > 0) {
    line += dir;
    if (line < 0 || line > a->explicit_n)
      return line + dir * (n - 1); /* all that follow match */
    n -= line_named(a, line, name);
  }
  return line;
}

/* The line an edge names (not auto, not a span). `end`: it is the item's
 * end edge. */
static int find_line(const gaxis *a, const style_grid_line *l, int end) {
  if (l->name == NULL)
    return l->number > 0 ? l->number - 1 : a->explicit_n + 1 + l->number;
  if (l->number == 0) { /* just a name: an area's edge, if there is one */
    char edge[256];
    snprintf(edge, sizeof edge, "%s%s", l->name, end ? "-end" : "-start");
    for (int i = 0; i <= a->explicit_n; ++i)
      if (line_named(a, i, edge))
        return i;
  }
  int n = l->number ? l->number : 1;
  return n > 0 ? nth_named(a, l->name, -1, 1, n)
               : nth_named(a, l->name, a->explicit_n + 1, -1, -n);
}

static int clamp_line(int l) {
  return l < -GMAX_LINE ? -GMAX_LINE : l > GMAX_LINE ? GMAX_LINE : l;
}

/* Resolves an item's edges on one axis. Returns 1 when it has a definite
 * place; otherwise [0, span) is all that is known. */
static int item_lines(const gaxis *a, const style_computed *cs, int *from,
                      int *to) {
  const style_grid_line *s =
      &cs->grid_line[a->axis ? STYLE_GRID_ROW_START : STYLE_GRID_COLUMN_START];
  const style_grid_line *t =
      &cs->grid_line[a->axis ? STYLE_GRID_ROW_END : STYLE_GRID_COLUMN_END];
  int sauto = s->name == NULL && s->number == 0;
  int tauto = t->name == NULL && t->number == 0;
  int sdef = !sauto && !s->span, tdef = !tauto && !t->span;
  if (!sdef && !tdef) {
    /* two spans: the first counts; a named one has nothing to go by */
    const style_grid_line *sp = s->span ? s : t;
    *from = 0;
    *to = sp->span && sp->name == NULL ? sp->number : 1;
    if (*to > GMAX_LINE)
      *to = GMAX_LINE;
    return 0;
  }
  if (sdef)
    *from = find_line(a, s, 0);
  if (tdef)
    *to = find_line(a, t, 1);
  if (!sdef)
    *from = s->span && s->name ? nth_named(a, s->name, *to, -1, s->number)
                               : *to - (s->span ? s->number : 1);
  if (!tdef)
    *to = t->span && t->name ? nth_named(a, t->name, *from, 1, t->number)
                             : *from + (t->span ? t->number : 1);
  if (sdef && tdef && *from > *to) {
    int x = *from;
    *from = *to;
    *to = x;
  }
  *from = clamp_line(*from);
  *to = clamp_line(*to);
  if (*to <= *from) {
    if (*from == GMAX_LINE)
      --*from;
    *to = *from + 1;
  }
  return 1;
}

/* The cells taken so far, minor-axis tracks per major-axis track. */
typedef struct gcells {
  uint8_t *used;
  size_t cap;
  int minor, majors;
} gcells;

static int cells_grow(layout_engine *e, gcells *c, int majors) {
  if (majors <= c->majors)
    return 1;
  if (!agrow(e, (void **)&c->used, &c->cap, (size_t)majors * (size_t)c->minor,
             1))
    return 0;
  c->majors = majors;
  return 1;
}

static int cells_free(const gcells *c, int mi, int mspan, int ma, int span) {
  for (int j = ma; j < ma + span && j < c->majors; ++j)
    for (int i = mi; i < mi + mspan; ++i)
      if (c->used[(size_t)j * (size_t)c->minor + (size_t)i])
        return 0;
  return 1;
}

static int cells_take(layout_engine *e, gcells *c, const gitem *it, int mi) {
  if (!cells_grow(e, c, it->to[!mi]))
    return 0;
  for (int j = it->from[!mi]; j < it->to[!mi]; ++j)
    memset(c->used + (size_t)j * (size_t)c->minor + it->from[mi], 1,
           (size_t)(it->to[mi] - it->from[mi]));
  return 1;
}

/* Places every item. first[] receives how many implicit tracks come before
 * the explicit grid, count[] the tracks in all; the items' lines are moved
 * to start at 0. */
static int grid_place(layout_engine *e, const box *b, gitem *items, size_t n,
                      const gaxis ax[2], int first[2], int count[2]) {
  int column = (b->cs->grid_auto_flow & STYLE_GRID_FLOW_COLUMN) != 0;
  int dense = (b->cs->grid_auto_flow & STYLE_GRID_FLOW_DENSE) != 0;
  int mi = column ? G_ROWS : G_COLS, ma = !mi; /* minor, major axis */
  uint8_t *known = arena_alloc(e, n * 2);
  if (known == NULL)
    return 0;
  /* (a major axis without a template has only the tracks its items are in) */
  int lo[2], hi[2];
  for (int k = 0; k < 2; ++k) {
    lo[k] = 0;
    hi[k] = k == mi || ax[k].explicit_n > 0 ? ax[k].explicit_n : -GMAX_LINE;
  }
  for (size_t i = 0; i < n; ++i)
    for (int k = 0; k < 2; ++k) {
      gitem *it = &items[i];
      known[2 * i + (size_t)k] = (uint8_t)item_lines(
          &ax[k], it->b->cs, &it->from[k], &it->to[k]);
      if (known[2 * i + (size_t)k]) {
        lo[k] = it->from[k] < lo[k] ? it->from[k] : lo[k];
        hi[k] = it->to[k] > hi[k] ? it->to[k] : hi[k];
      }
    }
  for (int k = 0; k < 2; ++k) {
    first[k] = -lo[k];
    if (hi[k] < lo[k])
      hi[k] = lo[k];
    count[k] = hi[k] - lo[k];
    for (size_t i = 0; i < n; ++i)
      if (known[2 * i + (size_t)k]) {
        items[i].from[k] -= lo[k];
        items[i].to[k] -= lo[k];
      }
  }
#define KNOWN(i, k) known[2 * (i) + (size_t)(k)]
  /* the minor axis is as long as the longest item needs; items locked to a
   * major track may still make it longer */
  for (size_t i = 0; i < n; ++i)
    if (!KNOWN(i, mi) && items[i].to[mi] > count[mi])
      count[mi] = items[i].to[mi];
  if (count[mi] == 0)
    count[mi] = 1;
  int longest = count[mi];
  for (size_t i = 0; i < n; ++i)
    if (KNOWN(i, ma) && !KNOWN(i, mi))
      longest += items[i].to[mi];
  if (longest > 4 * GMAX_LINE)
    longest = 4 * GMAX_LINE;
  gcells c = {NULL, 0, longest, 0};
  if (!cells_grow(e, &c, count[ma] > 0 ? count[ma] : 1))
    return 0;
  /* 1. both axes given */
  for (size_t i = 0; i < n; ++i)
    if (KNOWN(i, 0) && KNOWN(i, 1) && !cells_take(e, &c, &items[i], mi))
      return 0;
  /* 2. the major one given: the first gap in that track */
  for (size_t i = 0; i < n; ++i) {
    gitem *it = &items[i];
    if (!KNOWN(i, ma) || KNOWN(i, mi))
      continue;
    int span = it->to[mi], at = 0;
    if (!dense) /* after those this step put there before */
      for (size_t j = 0; j < i; ++j)
        if (KNOWN(j, ma) && !KNOWN(j, mi) && items[j].from[ma] == it->from[ma])
          at = items[j].to[mi] > at ? items[j].to[mi] : at;
    while (at + span < c.minor &&
           !cells_free(&c, at, span, it->from[ma], it->to[ma] - it->from[ma]))
      ++at;
    if (at + span > c.minor)
      at = c.minor - span; /* thousands of columns: overlap */
    it->from[mi] = at;
    it->to[mi] = at + span;
    count[mi] = it->to[mi] > count[mi] ? it->to[mi] : count[mi];
    if (!cells_take(e, &c, it, mi))
      return 0;
  }
  /* 3. the rest, along a cursor that only a dense grid moves back */
  int cma = 0, cmi = 0;
  for (size_t i = 0; i < n; ++i) {
    gitem *it = &items[i];
    if (KNOWN(i, ma))
      continue;
    int span = it->to[ma];
    if (dense)
      cma = cmi = 0;
    if (KNOWN(i, mi)) {
      if (!dense && it->from[mi] < cmi)
        ++cma;
      cmi = it->from[mi];
      while (!cells_free(&c, cmi, it->to[mi] - it->from[mi], cma, span))
        ++cma;
    } else {
      int mspan = it->to[mi];
      while (cmi + mspan > count[mi] || !cells_free(&c, cmi, mspan, cma, span))
        if (++cmi + mspan > count[mi]) {
          cmi = 0;
          ++cma;
        }
      it->from[mi] = cmi;
      it->to[mi] = cmi + mspan;
    }
    it->from[ma] = cma;
    it->to[ma] = cma + span;
    if (it->to[ma] > count[ma])
      count[ma] = it->to[ma];
    if (!cells_take(e, &c, it, mi))
      return 0;
  }
#undef KNOWN
  return 1;
}

/* --- track sizing --- */

/* What is asked of the sizes: fill a definite size, or be as small or as
 * large as the content makes them. */
typedef enum { FIT_SIZE, FIT_MIN, FIT_MAX } gfit;

typedef struct gsizing {
  gtrack *t;
  int n;
  float avail; /* -1: indefinite */
  float gap;
  gfit fit;
  /* the min- and max-content sizes (margin box) of each item */
  const float *lo, *hi;
  float *least; /* the minimum contribution */
  const float *edges; /* its part that is margin, border and padding if the
                       * minimum is automatic, else all of it */
  const gitem *items;
  size_t nitems;
  int axis;
} gsizing;

static float gaps_between(const gsizing *s, int from, int to) {
  int k = 0;
  for (int i = from; i < to; ++i)
    k += !s->t[i].empty;
  return k > 1 ? s->gap * (float)(k - 1) : 0;
}

static int intrinsic_size(const gsizing *s, const style_track_size *z) {
  float v;
  return z->kind != STYLE_TRACK_FR && !track_spec(z, s->avail, &v);
}

static int flexible(const gtrack *t) {
  return t->def->max.kind == STYLE_TRACK_FR;
}

/* Content sizes reach the tracks in five steps (12.5): three raise the base
 * sizes, two the limits. */
enum { P_LEAST, P_MIN_MIN, P_MIN_MAX, P_LIMIT_MIN, P_LIMIT_MAX, P_STEPS };

static int step_takes(const gsizing *s, const gtrack *t, int step) {
  const style_track_size *lo = &t->def->min, *hi = &t->def->max;
  if (t->empty)
    return 0;
  switch (step) {
  case P_LEAST:
    return intrinsic_size(s, lo);
  case P_MIN_MIN:
    return lo->kind == STYLE_TRACK_MIN_CONTENT ||
           lo->kind == STYLE_TRACK_MAX_CONTENT;
  case P_MIN_MAX:
    return lo->kind == STYLE_TRACK_MAX_CONTENT;
  case P_LIMIT_MIN:
    return t->def->fit || intrinsic_size(s, hi);
  default:
    return t->def->fit ||
           (intrinsic_size(s, hi) && hi->kind != STYLE_TRACK_MIN_CONTENT);
  }
}

/* Spreads `extra` evenly over tracks [from, to) that `take` marks, into
 * .grow, up to each one's room while any has some. Returns what is left. */
static float spread(gtrack *t, int from, int to, const uint8_t *take,
                    float extra, int limits) {
  for (;;) {
    int open = 0;
    float least = INF;
#define ROOM(k)                                                                \
  (limits ? (t[k].limit >= INF || t[k].growable ? INF : 0) - t[k].grow         \
          : t[k].limit - t[k].base - t[k].grow)
    for (int k = from; k < to; ++k)
      if (take[k] && ROOM(k) > 1e-4f) {
        ++open;
        least = minf(least, ROOM(k));
      }
    if (open == 0 || extra <= 1e-4f)
      return extra;
    float each = minf(least, extra / (float)open);
    for (int k = from; k < to; ++k)
      if (take[k] && ROOM(k) > 1e-4f)
        t[k].grow += each;
    extra -= each * (float)open;
#undef ROOM
  }
}

/* Plans what one item adds to the tracks it spans in a step. */
static void plan_item(gsizing *s, size_t i, int step, uint8_t *take) {
  int from = s->items[i].from[s->axis], to = s->items[i].to[s->axis];
  int limits = step >= P_LIMIT_MIN, flex = 0, any = 0, content = 0;
  float have = gaps_between(s, from, to), frs = 0;
  for (int k = from; k < to; ++k)
    flex |= flexible(&s->t[k]);
  for (int k = from; k < to; ++k) {
    gtrack *t = &s->t[k];
    t->grow = 0;
    have += limits && t->limit < INF ? t->limit : t->base;
    take[k] = step_takes(s, t, step) && (!flex || flexible(t));
    any += take[k];
    if (take[k]) {
      frs += flexible(t) ? t->def->max.fr : 0;
      t->plan = maxf(t->plan, 0); /* asked, if only for nothing */
    }
    content |= take[k] && (t->def->fit || intrinsic_size(s, &t->def->max));
  }
  float need = step == P_LEAST ? s->least[i]
               : step == P_MIN_MIN || step == P_LIMIT_MIN ? s->lo[i]
                                                          : s->hi[i];
  float extra = need - have;
  if (!any || extra <= 0)
    return;
  if (frs > 0) { /* in proportion to the flex factors */
    for (int k = from; k < to; ++k)
      if (take[k])
        s->t[k].grow = extra * s->t[k].def->max.fr / frs;
  } else if ((extra = spread(s->t, from, to, take, extra, limits)) > 1e-4f) {
    /* past their limits: those sized by content first */
    int n = 0;
    for (int k = from; k < to; ++k) {
      if (!limits && content &&
          !(s->t[k].def->fit || intrinsic_size(s, &s->t[k].def->max)))
        take[k] = 0;
      n += take[k];
    }
    for (int k = from; k < to; ++k)
      if (take[k])
        s->t[k].grow += extra / (float)n;
  }
  for (int k = from; k < to; ++k)
    s->t[k].plan = maxf(s->t[k].plan, s->t[k].grow);
}

/* One round of the five steps: for the items in one track, then for those
 * spanning `span` tracks and no flexible one, then (span 0) for all wider
 * ones that touch a flexible track. */
static void fit_items(gsizing *s, int span, uint8_t *take) {
  for (int step = 0; step < P_STEPS; ++step) {
    for (int k = 0; k < s->n; ++k)
      s->t[k].plan = -1;
    for (size_t i = 0; i < s->nitems; ++i) {
      int from = s->items[i].from[s->axis], to = s->items[i].to[s->axis];
      int flex = 0;
      if (span != 0 ? to - from != span : to - from == 1)
        continue;
      for (int k = from; k < to; ++k)
        flex |= flexible(&s->t[k]);
      if (span == 1 || flex == (span == 0))
        plan_item(s, i, step, take);
    }
    for (int k = 0; k < s->n; ++k) {
      gtrack *t = &s->t[k];
      if (t->plan < 0)
        continue;
      if (step < P_LIMIT_MIN) {
        t->base += t->plan;
      } else if (step_takes(s, t, step)) {
        float arg = 0;
        if (t->limit >= INF) {
          t->limit = t->base;
          t->growable = step == P_LIMIT_MIN;
        }
        t->limit += t->plan;
        if (t->def->fit && track_spec(&t->def->max, s->avail, &arg))
          t->limit = minf(t->limit, maxf(arg, t->base));
      }
      t->limit = maxf(t->limit, t->base);
    }
  }
  for (int k = 0; k < s->n; ++k)
    s->t[k].growable = 0;
}

/* The size of 1fr that makes the tracks [from, to) fill `space`. */
static float fr_size(const gsizing *s, int from, int to, float space,
                     uint8_t *inflexible) {
  for (int k = from; k < to; ++k)
    inflexible[k] = !flexible(&s->t[k]) || s->t[k].empty;
  for (;;) {
    float left = space - gaps_between(s, from, to), sum = 0;
    for (int k = from; k < to; ++k)
      if (inflexible[k])
        left -= s->t[k].base;
      else
        sum += s->t[k].def->max.fr;
    float fr = maxf(0, left) / maxf(sum, 1);
    int again = 0;
    for (int k = from; k < to; ++k)
      if (!inflexible[k] && fr * s->t[k].def->max.fr < s->t[k].base - EPS)
        again = inflexible[k] = 1; /* its content needs more */
    if (!again)
      return fr;
  }
}

static float tracks_total(const gsizing *s) {
  float sum = gaps_between(s, 0, s->n);
  for (int i = 0; i < s->n; ++i)
    sum += s->t[i].base;
  return sum;
}

/* Section 12.3 to 12.8. `stretch`: auto tracks share what is left. */
static void size_tracks(layout_engine *e, gsizing *s, int stretch) {
  uint8_t *take = arena_alloc(e, ((size_t)s->n + 1) * 2);
  if (take == NULL)
    return;
  uint8_t *span_used = take + s->n + 1;
  int flex = 0, longest = 0;
  for (int k = 0; k < s->n; ++k) {
    gtrack *t = &s->t[k];
    float v = 0;
    t->base = t->limit = t->grow = t->plan = 0;
    t->growable = 0;
    if (t->empty)
      continue;
    if (track_spec(&t->def->min, s->avail, &v))
      t->base = maxf(0, v);
    if (!t->def->fit && track_spec(&t->def->max, s->avail, &v))
      t->limit = maxf(t->base, v);
    else
      t->limit = INF;
    flex |= flexible(t);
  }
  for (size_t i = 0; i < s->nitems; ++i) {
    int from = s->items[i].from[s->axis], to = s->items[i].to[s->axis];
    longest = to - from > longest ? to - from : longest;
    span_used[to - from] = 1;
    /* an automatic minimum does not push tracks past fixed maximums */
    float cap = gaps_between(s, from, to), v;
    int fixed = 1;
    for (int k = from; k < to; ++k)
      if (to - from > 1 && flexible(&s->t[k]))
        s->least[i] = s->edges[i]; /* nor widen several when one can flex */
    for (int k = from; k < to && fixed; ++k) {
      fixed = !s->t[k].def->fit && track_spec(&s->t[k].def->max, s->avail, &v);
      cap += fixed ? v : 0;
    }
    if (fixed)
      s->least[i] = maxf(minf(s->least[i], cap), s->edges[i]);
  }
  /* content sizes: items in one track first, then ever wider ones; those
   * that touch a flexible track last */
  for (int span = 1; span <= longest; ++span)
    if (span_used[span])
      fit_items(s, span, take);
  if (flex)
    fit_items(s, 0, take);
  float sum = gaps_between(s, 0, s->n);
  for (int k = 0; k < s->n; ++k) {
    gtrack *t = &s->t[k];
    if (t->limit >= INF)
      t->limit = t->base;
    sum += t->base;
  }
  /* grow up to the limits */
  if (s->fit == FIT_MAX || (s->fit == FIT_SIZE && s->avail < 0)) {
    for (int k = 0; k < s->n; ++k)
      s->t[k].base = s->t[k].limit;
  } else if (s->fit == FIT_SIZE && s->avail > sum) {
    memset(take, 1, (size_t)s->n);
    for (int k = 0; k < s->n; ++k)
      s->t[k].grow = 0;
    spread(s->t, 0, s->n, take, s->avail - sum, 0);
    for (int k = 0; k < s->n; ++k)
      s->t[k].base += s->t[k].grow;
  }
  /* fr */
  if (flex && s->fit != FIT_MIN) {
    float fr = 0;
    if (s->avail >= 0) {
      fr = fr_size(s, 0, s->n, s->avail, take);
    } else { /* as large as the content asks for */
      for (int k = 0; k < s->n; ++k)
        if (flexible(&s->t[k]))
          fr = maxf(fr, s->t[k].base / maxf(1, s->t[k].def->max.fr));
      for (size_t i = 0; i < s->nitems; ++i) {
        int from = s->items[i].from[s->axis], to = s->items[i].to[s->axis];
        int f = 0;
        for (int k = from; k < to; ++k)
          f |= flexible(&s->t[k]);
        if (f)
          fr = maxf(fr, fr_size(s, from, to, s->hi[i], take));
      }
    }
    for (int k = 0; k < s->n; ++k)
      if (flexible(&s->t[k]) && !s->t[k].empty)
        s->t[k].base = maxf(s->t[k].base, fr * s->t[k].def->max.fr);
  }
  if (stretch && s->avail >= 0 && s->fit == FIT_SIZE) {
    float left = s->avail - tracks_total(s);
    int autos = 0;
    for (int k = 0; k < s->n; ++k)
      autos += !s->t[k].empty && !s->t[k].def->fit &&
               s->t[k].def->max.kind == STYLE_TRACK_AUTO;
    for (int k = 0; k < s->n && left > 0 && autos > 0; ++k)
      if (!s->t[k].empty && !s->t[k].def->fit &&
          s->t[k].def->max.kind == STYLE_TRACK_AUTO)
        s->t[k].base += left / (float)autos;
  }
}

/* A container's grid: its items placed, its tracks set up. */
typedef struct grid {
  gitem *items;
  size_t n;
  gtrack *t[2];
  int count[2];
  float gap[2];
} grid;

static int grid_setup(layout_engine *e, box *b, float cw, float ch, grid *g) {
  memset(g, 0, sizeof *g);
  for (box *c = b->first; c; c = c->next)
    g->n += !c->is_abs;
  g->gap[G_COLS] = maxf(0, resolve(b->cs->column_gap, cw));
  g->gap[G_ROWS] = maxf(0, resolve(b->cs->row_gap, ch));
  float least = -1;
  if (spec(b->cs->min_height, -1, &least))
    least = maxf(0, to_border_h(b, least) - pb_v(b));
  gaxis ax[2];
  axis_init(&ax[0], b, G_COLS, cw, -1, g->gap[G_COLS]);
  axis_init(&ax[1], b, G_ROWS, ch, least, g->gap[G_ROWS]);
  g->items = arena_alloc(e, (g->n + 1) * sizeof *g->items);
  if (g->items == NULL)
    return 0;
  size_t k = 0;
  for (box *c = b->first; c; c = c->next)
    if (!c->is_abs) { /* sorted by `order` (stable) */
      size_t q = k++;
      while (q > 0 && g->items[q - 1].b->cs->order > c->cs->order) {
        g->items[q] = g->items[q - 1];
        --q;
      }
      g->items[q].b = c;
    }
  int first[2];
  if (!grid_place(e, b, g->items, g->n, ax, first, g->count))
    return 0;
  for (int a = 0; a < 2; ++a) {
    g->t[a] = arena_alloc(e, ((size_t)g->count[a] + 1) * sizeof *g->t[a]);
    if (g->t[a] == NULL)
      return 0;
    for (int i = 0; i < g->count[a]; ++i) {
      g->t[a][i].def = track_def(&ax[a], i - first[a]);
      g->t[a][i].empty = (uint8_t)auto_fit_track(&ax[a], i - first[a]);
    }
    for (size_t i = 0; i < g->n; ++i)
      for (int j = g->items[i].from[a]; j < g->items[i].to[a]; ++j)
        g->t[a][j].empty = 0;
  }
  return 1;
}

static int scrolls_over(const box *b) {
  return b->cs->overflow_x != STYLE_OVERFLOW_VISIBLE ||
         b->cs->overflow_y != STYLE_OVERFLOW_VISIBLE;
}

/* Sizes the columns; cw -1 for the container's own content sizes. */
static void grid_columns(layout_engine *e, const box *b, grid *g, float cw,
                         gfit fit) {
  float *lo = arena_alloc(e, (g->n * 4 + 1) * sizeof *lo);
  if (lo == NULL)
    return;
  float *hi = lo + g->n, *least = hi + g->n, *edges = least + g->n;
  for (size_t i = 0; i < g->n; ++i) {
    box *c = g->items[i].b;
    const style_computed *cs = c->cs;
    float m = edge_px(c, L) + edge_px(c, R);
    intrinsic(e, c, &lo[i], &hi[i]);
    lo[i] += m;
    hi[i] += m;
    least[i] = edges[i] = lo[i];
    if (cs->width.unit != STYLE_UNIT_PX && !c->replaced) {
      float v;
      edge_set was = keep_edges(c);
      resolve_edges(c, -1);
      edges[i] = m + pb_h(c);
      if (spec(cs->min_width, -1, &v)) /* that instead of the content */
        least[i] = edges[i] = m + to_border_w(c, v);
      else if (scrolls_over(c)) /* it can scroll: no automatic minimum */
        least[i] = edges[i];
      restore_edges(c, &was);
    }
  }
  uint8_t jc = b->cs->justify_content;
  gsizing s = {g->t[G_COLS], g->count[G_COLS], cw,    g->gap[G_COLS], fit, lo,
               hi,           least,            edges, g->items,       g->n,
               G_COLS};
  size_tracks(e, &s, jc == STYLE_ALIGN_NORMAL || jc == STYLE_ALIGN_STRETCH);
}

static void grid_intrinsic(layout_engine *e, box *b, float *lo, float *hi) {
  for (int max = 0; max < 2 && !e->nomem; ++max) {
    grid g;
    if (!grid_setup(e, b, -1, -1, &g))
      return;
    grid_columns(e, b, &g, -1, max ? FIT_MAX : FIT_MIN);
    float sum = 0;
    int k = 0;
    for (int i = 0; i < g.count[G_COLS]; ++i)
      if (!g.t[G_COLS][i].empty) {
        sum += g.t[G_COLS][i].base;
        ++k;
      }
    *(max ? hi : lo) = sum + (k > 1 ? g.gap[G_COLS] * (float)(k - 1) : 0);
  }
}

/* Gives each track its position within `size` (-1: no room to spare).
 * Returns the end of the last one. */
static float place_tracks(gtrack *t, int n, float gap, float size,
                          uint8_t align) {
  float total = 0;
  int k = 0;
  for (int i = 0; i < n; ++i)
    if (!t[i].empty) {
      total += t[i].base;
      ++k;
    }
  if (k > 1)
    total += gap * (float)(k - 1);
  float left = size >= 0 ? size - total : 0, at = 0, between = 0;
  switch (align) {
  case STYLE_ALIGN_END:
    at = left;
    break;
  case STYLE_ALIGN_CENTER:
    at = left / 2;
    break;
  case STYLE_ALIGN_SPACE_BETWEEN:
    if (left > 0 && k > 1)
      between = left / (float)(k - 1);
    break;
  case STYLE_ALIGN_SPACE_AROUND:
    if (left > 0 && k > 0) {
      between = left / (float)k;
      at = between / 2;
    }
    break;
  case STYLE_ALIGN_SPACE_EVENLY:
    if (left > 0)
      at = between = left / (float)(k + 1);
    break;
  default:
    break;
  }
  float end = at;
  for (int i = 0; i < n; ++i) {
    t[i].pos = at;
    if (t[i].empty)
      continue;
    end = at + t[i].base;
    at = end + gap + between;
  }
  return end;
}

/* The start and size of tracks [from, to). */
static float area_of(const gtrack *t, int from, int to, float *size) {
  *size = t[to - 1].pos + t[to - 1].base - t[from].pos;
  return t[from].pos;
}

static uint8_t item_align(uint8_t self, uint8_t items, const box *c) {
  uint8_t a = self == STYLE_ALIGN_AUTO ? items : self;
  if (a == STYLE_ALIGN_NORMAL) /* pictures keep their size */
    a = c->replaced ? STYLE_ALIGN_START : STYLE_ALIGN_STRETCH;
  return a;
}

/* The offset of an item in its area on one axis; `s` and `n` are the sides
 * its margins are on. */
static float align_offset(const box *c, float room, uint8_t align, int s,
                          int n) {
  if (c->mauto[s] || c->mauto[n]) {
    room = maxf(room, 0);
    return c->mauto[s] && c->mauto[n] ? room / 2 : c->mauto[s] ? room : 0;
  }
  return align == STYLE_ALIGN_END      ? room
         : align == STYLE_ALIGN_CENTER ? room / 2
                                       : 0;
}

/* An item's border-box width in an area `aw` wide. */
static float item_width(layout_engine *e, const box *b, box *c, float aw) {
  resolve_edges(c, aw);
  float room = aw - c->m[L] - c->m[R], v;
  if (item_align(c->cs->justify_self, b->cs->justify_items, c) ==
          STYLE_ALIGN_STRETCH &&
      !c->mauto[L] && !c->mauto[R] && !c->replaced &&
      !spec(c->cs->width, aw, &v))
    return clamp_w(c, room, aw);
  return fit_width(e, c, aw, room);
}

/* h: the items' heights, margins included. */
static void grid_rows(layout_engine *e, const box *b, grid *g, float ch,
                      const float *h) {
  float *least = arena_alloc(e, (g->n * 2 + 1) * sizeof *least);
  if (least == NULL)
    return;
  float *edges = least + g->n;
  for (size_t i = 0; i < g->n; ++i) {
    const box *c = g->items[i].b;
    least[i] = edges[i] = h[i];
    if (c->cs->height.unit != STYLE_UNIT_PX && !c->replaced) {
      float v;
      edges[i] = c->m[T] + c->m[B] + pb_v(c);
      if (spec(c->cs->min_height, -1, &v))
        least[i] = edges[i] = c->m[T] + c->m[B] + to_border_h(c, v);
      else if (scrolls_over(c))
        least[i] = edges[i];
    }
  }
  uint8_t ac = b->cs->align_content;
  gsizing s = {g->t[G_ROWS], g->count[G_ROWS], ch,    g->gap[G_ROWS],
               FIT_SIZE,     h,                h,     least,
               edges,        g->items,         g->n,  G_ROWS};
  size_tracks(e, &s, ac == STYLE_ALIGN_NORMAL || ac == STYLE_ALIGN_STRETCH);
}

static int of_percent(const style_track_size *z) {
  return z->kind == STYLE_TRACK_LENGTH && z->length.unit != STYLE_UNIT_PX;
}

static float grid_layout(layout_engine *e, box *b, float cw, float ch) {
  float cx = b->bd[L] + b->pd[L], cy = b->bd[T] + b->pd[T];
  for (box *c = b->first; c; c = c->next) {
    c->posref = b;
    if (c->is_abs) {
      c->sref = b;
      c->sx = cx;
      c->sy = cy;
    }
  }
  grid g;
  if (!grid_setup(e, b, cw, ch, &g))
    return 0;
  gtrack *cols = g.t[G_COLS], *rows = g.t[G_ROWS];
  grid_columns(e, b, &g, cw, FIT_SIZE);
  place_tracks(cols, g.count[G_COLS], g.gap[G_COLS], cw,
               b->cs->justify_content);

  /* heights in the columns' widths make the rows */
  float *h = arena_alloc(e, (g.n * 2 + 1) * sizeof *h);
  if (h == NULL)
    return 0;
  float *w = h + g.n;
  for (size_t i = 0; i < g.n && !e->nomem; ++i) {
    box *c = g.items[i].b;
    float aw;
    area_of(cols, g.items[i].from[G_COLS], g.items[i].to[G_COLS], &aw);
    w[i] = item_width(e, b, c, aw);
    h[i] = measure_box(e, c, aw, -1, w[i]) + c->m[T] + c->m[B];
  }
  grid_rows(e, b, &g, ch, h);
  float total = place_tracks(rows, g.count[G_ROWS], g.gap[G_ROWS], ch,
                             b->cs->align_content);
  if (ch < 0) {
    /* min-height: 100vh and the like is room for fr and auto rows; and rows
     * of a percentage take it of the height that came out */
    float least = 0;
    int again = 0;
    if (spec(b->cs->min_height, -1, &least)) {
      least = to_border_h(b, least) - pb_v(b);
      again = total < least;
    }
    for (int k = 0; k < g.count[G_ROWS]; ++k)
      again |= of_percent(&rows[k].def->min) || of_percent(&rows[k].def->max);
    if (again) {
      total = maxf(total, least);
      grid_rows(e, b, &g, total, h);
      place_tracks(rows, g.count[G_ROWS], g.gap[G_ROWS], total,
                   b->cs->align_content);
    }
  }

  /* the items in their areas */
  int rtl = b->cs->direction == STYLE_DIR_RTL;
  for (size_t i = 0; i < g.n && !e->nomem; ++i) {
    const gitem *it = &g.items[i];
    box *c = it->b;
    float aw, ah;
    float ax = area_of(cols, it->from[G_COLS], it->to[G_COLS], &aw);
    float ay = area_of(rows, it->from[G_ROWS], it->to[G_ROWS], &ah);
    uint8_t ji = item_align(c->cs->justify_self, b->cs->justify_items, c);
    uint8_t ai = item_align(c->cs->align_self, b->cs->align_items, c);
    float fh = -1, v;
    if (ai == STYLE_ALIGN_STRETCH && !c->mauto[T] && !c->mauto[B] &&
        !c->replaced && !spec(c->cs->height, ah, &v))
      fh = clamp_h(c, maxf(0, ah - c->m[T] - c->m[B]), ah);
    lay_box(e, c, aw, ah, w[i], fh);
    float ox = align_offset(c, aw - c->w - c->m[L] - c->m[R], ji, rtl ? R : L,
                            rtl ? L : R);
    c->x = rtl ? cx + cw - ax - ox - c->m[R] - c->w : cx + ax + ox + c->m[L];
    c->y = cy + ay +
           align_offset(c, ah - c->h - c->m[T] - c->m[B], ai, T, B) + c->m[T];
    if (!b->has_fb && c->has_fb) {
      b->fb = b->lb = c->y + c->fb;
      b->has_fb = b->has_lb = 1;
    }
  }
  return ch >= 0 ? ch : total;
}

/* --- the box algorithm -------------------------------------------------- */

static void lay_out(layout_engine *e, box *b, float cbw, float cbh, float fw,
                    float fh) {
  resolve_edges(b, cbw);
  b->has_fb = b->has_lb = 0;
  b->through = 0;
  float v = 0;

  if (b->replaced) {
    float rw = 0, rh = 0;
    replaced_size(b, cbw, cbh, fw, &rw, &rh);
    b->w = rw;
    b->h = fh >= 0 ? fh : rh;
    if (fw < 0) {
      float free_space = cbw - b->w - b->m[L] - b->m[R];
      if (b->mauto[L] && b->mauto[R])
        b->m[L] = b->m[R] = maxf(0, free_space / 2);
      else if (b->mauto[L])
        b->m[L] = maxf(0, free_space);
      else if (b->mauto[R])
        b->m[R] = maxf(0, free_space);
    }
    b->mt = mc_of(b->m[T]);
    b->mb = mc_of(b->m[B]);
    if (holds_abs(b))
      for (box *a = b->abs_list; a; a = a->abs_next)
        layout_abs(e, a);
    return;
  }

  /* width */
  if (fw >= 0) {
    b->w = fw;
  } else {
    float w;
    if (spec(b->cs->width, cbw, &v))
      w = to_border_w(b, v);
    else if (b->cs->width.unit == STYLE_UNIT_FIT)
      w = fit_width(e, b, cbw, cbw - b->m[L] - b->m[R]);
    else
      w = cbw - b->m[L] - b->m[R];
    w = clamp_w(b, w, cbw);
    float free_space = cbw - w - b->m[L] - b->m[R];
    if (b->mauto[L] && b->mauto[R]) {
      b->m[L] = b->m[R] = maxf(0, free_space / 2);
    } else if (b->mauto[L]) {
      b->m[L] = maxf(0, free_space);
    } else if (b->mauto[R]) {
      b->m[R] = maxf(0, free_space);
    }
    b->w = w;
  }
  float cw = maxf(0, b->w - pb_h(b));

  /* height, if known up front */
  float ch = -1;
  int fixed_h = 0;
  if (fh >= 0) {
    b->h = fh;
    fixed_h = 1;
  } else if (b != e->ignore_height && spec(b->cs->height, cbh, &v)) {
    b->h = clamp_h(b, to_border_h(b, v), cbh);
    fixed_h = 1;
  }
  if (fixed_h)
    ch = maxf(0, b->h - pb_v(b));

  /* the children, by the algorithm this box's display selects */
  float content = 0;
  switch (algo_of(b)) {
  case ALGO_FLEX:
    content = flex_layout(e, b, cw, ch);
    b->mt = mc_of(b->m[T]);
    b->mb = mc_of(b->m[B]);
    break;
  case ALGO_GRID:
    content = grid_layout(e, b, cw, ch);
    b->mt = mc_of(b->m[T]);
    b->mb = mc_of(b->m[B]);
    break;
  case ALGO_INLINE: {
    content = ifc_layout(e, b, cw);
    b->lines_h = content;
    b->mt = mc_of(b->m[T]);
    b->mb = mc_of(b->m[B]);
    int collapsible = !bfc_root(e, b) && pb_v(b) == 0 && !fixed_h &&
                      b->cs->min_height.unit != STYLE_UNIT_PX;
    if (content == 0 && collapsible && !b->has_fb) {
      mc all = b->mt;
      mc_merge(&all, b->mb);
      b->mt = b->mb = all;
      b->through = 1;
    }
    break;
  }
  case ALGO_FLOW:
    content = flow_layout(e, b, cw, ch, !fixed_h);
    break;
  }
  if (!fixed_h)
    b->h = clamp_h(b, content + pb_v(b), cbh);
  if (b->h > 0 && b->through)
    b->through = 0;

  /* abspos boxes for which this is the containing block */
  if (holds_abs(b))
    for (box *a = b->abs_list; a; a = a->abs_next)
      layout_abs(e, a);
}

/* Flex and grid containers lay their items out several times: to measure
 * them, and then in their places. With containers in containers that
 * multiplies at each level, unless what is known already is used again. The
 * result depends on nothing but the arguments, and what is inside changes
 * only through lay_box: with the arguments of the last time, all is still
 * in its place. */

static int of_percentage(style_length l) {
  return l.unit == STYLE_UNIT_PERCENT || l.unit == STYLE_UNIT_CALC;
}

static lay_key key_of(const layout_engine *e, const box *b, float cbw,
                      float cbh, float fw, float fh) {
  const style_computed *cs = b->cs;
  int uses_cbh = of_percentage(cs->height) || of_percentage(cs->min_height) ||
                 of_percentage(cs->max_height);
  lay_key k = {cbw, uses_cbh && cbh >= 0 ? cbh : -1, fw >= 0 ? fw : -1,
               fh >= 0 ? fh : -1,
               b == e->ignore_height && cs->height.unit != STYLE_UNIT_AUTO};
  return k;
}

static int same_key(const lay_key *a, const lay_key *b) {
  return a->cbw == b->cbw && a->cbh == b->cbh && a->fw == b->fw &&
         a->fh == b->fh && a->ignore == b->ignore;
}

static void lay_box(layout_engine *e, box *b, float cbw, float cbh, float fw,
                    float fh) {
  if (e->nomem)
    return;
  lay_key k = key_of(e, b, cbw, cbh, fw, fh);
  if (b->laid_ok && same_key(&k, &b->laid)) {
    resolve_edges(b, cbw);
    b->m[L] = b->laid_ml;
    b->m[R] = b->laid_mr;
    return;
  }
  lay_out(e, b, cbw, cbh, fw, fh);
  b->laid = k;
  b->laid_ml = b->m[L];
  b->laid_mr = b->m[R];
  b->laid_ok = !e->nomem;
  size_t at = b->sized_at++ % (sizeof b->sized / sizeof b->sized[0]);
  b->sized[at].key = k;
  b->sized[at].h = b->h;
  if (b->nsized <= at)
    b->nsized = (uint8_t)(at + 1);
}

static float measure_box(layout_engine *e, box *b, float cbw, float cbh,
                         float fw) {
  lay_key k = key_of(e, b, cbw, cbh, fw, -1);
  for (size_t i = 0; i < b->nsized; ++i)
    if (same_key(&k, &b->sized[i].key))
      return b->sized[i].h;
  lay_box(e, b, cbw, cbh, fw, -1);
  return b->h;
}

static void layout_abs(layout_engine *e, box *a) {
  box *cb = a->cb;
  float cbw = cb ? cb->w - cb->bd[L] - cb->bd[R] : e->vw;
  float cbh = cb ? cb->h - cb->bd[T] - cb->bd[B] : e->vh;
  a->cbw = cbw;
  a->cbh = cbh;
  resolve_edges(a, cbw);
  for (int i = 0; i < 4; ++i)
    a->ins_def[i] =
        (uint8_t)spec(a->cs->inset[i], (i == T || i == B) ? cbh : cbw,
                      &a->ins[i]);
  float v = 0, fw, fh = -1;
  if (spec(a->cs->width, cbw, &v))
    fw = clamp_w(a, to_border_w(a, v), cbw);
  else if (a->ins_def[L] && a->ins_def[R] &&
           a->cs->width.unit != STYLE_UNIT_FIT)
    fw = clamp_w(a, cbw - a->ins[L] - a->ins[R] - a->m[L] - a->m[R], cbw);
  else
    fw = fit_width(e, a, cbw,
                   cbw - (a->ins_def[L] ? a->ins[L] : 0) -
                       (a->ins_def[R] ? a->ins[R] : 0) - a->m[L] - a->m[R]);
  if (!spec(a->cs->height, cbh, &v) && a->ins_def[T] && a->ins_def[B] &&
      a->cs->height.unit != STYLE_UNIT_FIT)
    fh = clamp_h(a, cbh - a->ins[T] - a->ins[B] - a->m[T] - a->m[B], cbh);
  lay_box(e, a, cbw, cbh, fw, fh);
  /* between two insets, `auto` margins take what is left */
  for (int i = 0; i < 2; ++i) {
    int s = i ? T : L, n = i ? B : R;
    if (!a->ins_def[s] || !a->ins_def[n] || !(a->mauto[s] || a->mauto[n]))
      continue;
    float left = (i ? cbh - a->h : cbw - a->w) - a->ins[s] - a->ins[n] -
                 a->m[s] - a->m[n];
    a->m[s] += !a->mauto[s] ? 0 : maxf(0, a->mauto[n] ? left / 2 : left);
    a->m[n] += !a->mauto[n] ? 0 : maxf(0, a->mauto[s] ? left / 2 : left);
  }
}

/* --- final positions, clips ---------------------------------------------- */

static int intersect(layout_rect *a, layout_rect b) {
  float x0 = maxf(a->x, b.x), y0 = maxf(a->y, b.y);
  float x1 = minf(a->x + a->w, b.x + b.w), y1 = minf(a->y + a->h, b.y + b.h);
  a->x = x0;
  a->y = y0;
  a->w = maxf(0, x1 - x0);
  a->h = maxf(0, y1 - y0);
  return a->w > 0 && a->h > 0;
}

static layout_rect padding_rect(const box *b) {
  layout_rect r = {b->ax + b->bd[L], b->ay + b->bd[T],
                   maxf(0, b->w - b->bd[L] - b->bd[R]),
                   maxf(0, b->h - b->bd[T] - b->bd[B])};
  return r;
}

static scroll_rec *scroll_find(const layout_engine *e, const dom_node *n) {
  for (size_t i = 0; i < e->nscrolls; ++i)
    if (e->scrolls[i].node == n)
      return &e->scrolls[i];
  return NULL;
}

static void finalize(layout_engine *e, box *b, box *parent);

/* The matrix the other way round; 0 if there is none. */
static int invert(dl_matrix m, dl_matrix *out) {
  float det = m.a * m.d - m.b * m.c;
  if (!(det > 1e-9f || det < -1e-9f))
    return 0;
  dl_matrix i = {m.d / det, -m.b / det, -m.c / det, m.a / det, 0, 0};
  i.e = -(i.a * m.e + i.c * m.f);
  i.f = -(i.b * m.e + i.d * m.f);
  *out = i;
  return 1;
}

static void through(dl_matrix m, float x, float y, float *ox, float *oy) {
  *ox = m.a * x + m.c * y + m.e;
  *oy = m.b * x + m.d * y + m.f;
}

/* The upright rectangle around a transformed one. */
static layout_rect rect_through(dl_matrix m, layout_rect r) {
  float x0 = INF, y0 = INF, x1 = -INF, y1 = -INF;
  for (int i = 0; i < 4; ++i) {
    float x, y;
    through(m, i & 1 ? r.x + r.w : r.x, i & 2 ? r.y + r.h : r.y, &x, &y);
    x0 = minf(x0, x);
    x1 = maxf(x1, x);
    y0 = minf(y0, y);
    y1 = maxf(y1, y);
  }
  layout_rect o = {x0, y0, x1 - x0, y1 - y0};
  return o;
}

/* A rectangle of space `from` as it is in space `to`. */
static layout_rect rect_between(const layout_engine *e, layout_rect r,
                                uint32_t from, uint32_t to) {
  if (from == to)
    return r;
  return rect_through(dl_matrix_mul(e->spaces[to].inv, e->spaces[from].m), r);
}

static xspace *add_space(layout_engine *e) {
  if (!grow((void **)&e->spaces, &e->cap_spaces, e->nspaces + 1,
            sizeof *e->spaces)) {
    e->nomem = 1;
    return NULL;
  }
  xspace *s = &e->spaces[e->nspaces++];
  memset(s, 0, sizeof *s);
  s->own.a = s->own.d = 1;
  s->m = s->inv = s->own;
  return s;
}

/* Gives a transformed box, whose place is known, a space of its own. */
static void enter_space(layout_engine *e, box *b) {
  xspace *s = add_space(e);
  if (s == NULL)
    return;
  const xspace *outer = &e->spaces[b->space];
  float t[6];
  style_transform_matrix(b->cs->transform, b->w, b->h, t);
  /* about the origin, which is given from the box's corner */
  float ox = b->ax + style_length_px(b->cs->transform_origin[0], b->w);
  float oy = b->ay + style_length_px(b->cs->transform_origin[1], b->h);
  dl_matrix own = {t[0], t[1], t[2], t[3], t[4], t[5]};
  own.e += ox - (own.a * ox + own.c * oy);
  own.f += oy - (own.b * ox + own.d * oy);
  s->own = own;
  s->m = dl_matrix_mul(outer->m, own);
  if (!isfinite(s->m.a + s->m.b + s->m.c + s->m.d + s->m.e + s->m.f))
    memset(&s->m, 0, sizeof s->m); /* enlarged beyond all numbers */
  s->flat = (uint8_t)(outer->flat || !invert(s->m, &s->inv));
  s->outer = b->space;
  s->has_clip = b->has_clip;
  s->clip = b->clip;
  s->clipped = outer->clipped || b->has_clip;
  b->space = (uint32_t)(e->nspaces - 1);
  b->has_clip = 0;
}

/* After a scroll container's contents are placed: its range from their
 * unscrolled extent; if the offset had to be clamped, place them again. */
static void finish_scroller(layout_engine *e, box *b) {
  if (b->inline_kids) {
    b->ext_x = maxf(b->ext_x, b->pd[L] + b->lines_w);
    b->ext_y = maxf(b->ext_y, b->pd[T] + b->lines_h);
  }
  layout_rect pr = padding_rect(b);
  b->max_x = maxf(0, b->ext_x + b->pd[R] - pr.w);
  b->max_y = maxf(0, b->ext_y + b->pd[B] - pr.h);
  float x = minf(maxf(b->scx, 0), b->max_x);
  float y = minf(maxf(b->scy, 0), b->max_y);
  if (x == b->scx && y == b->scy)
    return;
  b->scx = x;
  b->scy = y;
  scroll_rec *s = scroll_find(e, b->node);
  if (s != NULL) {
    s->x = x;
    s->y = y;
  }
  box *outer = e->cur_scroller;
  e->cur_scroller = b;
  b->ext_x = b->ext_y = 0;
  for (box *c = b->first; c; c = c->next)
    finalize(e, c, b);
  e->cur_scroller = outer;
}

/* The scroll container that b is in, itself included; NULL: the page. */
static box *scroller_of(box *b) {
  while (b != NULL && !b->scrolls)
    b = b->is_abs ? b->cb : b->parent;
  return b;
}

static void finalize(layout_engine *e, box *b, box *parent) {
  /* What it scrolls with and is clipped by: absolutely positioned boxes only
   * what their containing block does, not what is between the two. */
  const box *around = b->is_abs ? b->cb : parent;
  /* Every scroll container above moves this box by its offset. Positions
   * are computed from a reference box that already includes its own
   * shift, so add only the difference. */
  float shx = around ? around->shx + around->scx : 0;
  float shy = around ? around->shy + around->scy : 0;
  const box *rx = NULL, *ry = NULL;
  if (b->is_abs) {
    box *cb = b->cb;
    float ox = cb ? cb->ax + cb->bd[L] : 0, oy = cb ? cb->ay + cb->bd[T] : 0;
    if (b->ins_def[L] || b->ins_def[R]) {
      b->ax = b->ins_def[L] ? ox + b->ins[L] + b->m[L]
                            : ox + b->cbw - b->ins[R] - b->m[R] - b->w;
      rx = cb;
    } else {
      b->ax = (b->sref ? b->sref->ax : 0) + b->sx + b->m[L];
      rx = b->sref;
    }
    if (b->ins_def[T] || b->ins_def[B]) {
      b->ay = b->ins_def[T] ? oy + b->ins[T] + b->m[T]
                            : oy + b->cbh - b->ins[B] - b->m[B] - b->h;
      ry = cb;
    } else {
      b->ay = (b->sref ? b->sref->ay : 0) + b->sy + b->m[T];
      ry = b->sref;
    }
  } else if (b->kind != K_TEXT) {
    b->ax = (b->posref ? b->posref->ax : 0) + b->x;
    b->ay = (b->posref ? b->posref->ay : 0) + b->y;
    rx = ry = b->posref;
  }
  if (b->kind != K_TEXT) {
    b->ax -= shx - (rx ? rx->shx : 0);
    b->ay -= shy - (ry ? ry->shy : 0);
  }
  b->shx = shx;
  b->shy = shy;
  if (b->cs->position == STYLE_POSITION_RELATIVE ||
      b->cs->position == STYLE_POSITION_STICKY) {
    float pw = parent ? maxf(0, parent->w - pb_h(parent)) : e->vw;
    float v = 0;
    if (spec(b->cs->inset[L], pw, &v))
      b->ax += v;
    else if (spec(b->cs->inset[R], pw, &v))
      b->ax -= v;
    if (spec(b->cs->inset[T], -1, &v))
      b->ay += v;
    else if (spec(b->cs->inset[B], -1, &v))
      b->ay -= v;
  }
  b->opacity = (parent && !b->top ? parent->opacity : 1) * b->cs->opacity;
  b->in_fixed =
      (uint8_t)((parent && parent->in_fixed && !b->top) ||
                (b->cb == NULL && !b->with_anchor &&
                 (b->top || b->cs->position == STYLE_POSITION_FIXED)));
  b->space = parent && !b->top ? parent->space : 0;
  b->has_clip = around ? around->has_cclip : 0;
  if (b->has_clip)
    b->clip = around->cclip;
  if (transformed(b))
    enter_space(e, b);
  b->clips = b->kind != K_TEXT && b->kind != K_INLINE &&
             (b->cs->overflow_x != STYLE_OVERFLOW_VISIBLE ||
              b->cs->overflow_y != STYLE_OVERFLOW_VISIBLE);
  b->has_cclip = b->has_clip;
  b->cclip = b->clip;
  if (b->clips) {
    layout_rect pr = padding_rect(b);
    if (b->has_cclip)
      intersect(&b->cclip, pr);
    else
      b->cclip = pr;
    b->has_cclip = 1;
  }
  layout_rect all = {b->ax, b->ay, b->w, b->h};
  if (!b->has_clip && b->kind != K_TEXT && !b->top && !e->spaces[b->space].clipped) {
    layout_rect r = rect_between(e, all, b->space, 0);
    e->doc_w = maxf(e->doc_w, r.x + r.w);
    e->doc_h = maxf(e->doc_h, r.y + r.h);
  }
  /* this box's unscrolled extent counts for its scroll container */
  box *before = e->cur_scroller;
  box *outer = b->is_abs ? scroller_of(b->cb) : before;
  e->cur_scroller = outer;
  if (outer != NULL && b->kind != K_TEXT) {
    layout_rect r = rect_between(e, all, b->space, outer->space);
    float rx0 = r.x + outer->scx - (outer->ax + outer->bd[L]);
    float ry0 = r.y + outer->scy - (outer->ay + outer->bd[T]);
    outer->ext_x = maxf(outer->ext_x, rx0 + r.w + b->m[R]);
    outer->ext_y = maxf(outer->ext_y, ry0 + r.h + b->m[B]);
  }
  b->scrolls = b->clips && b->node != NULL;
  b->scx = b->scy = 0;
  b->ext_x = b->ext_y = 0;
  if (b->scrolls) {
    const scroll_rec *s = scroll_find(e, b->node);
    if (s != NULL) {
      b->scx = s->x;
      b->scy = s->y;
    }
    e->cur_scroller = b;
  }
  for (box *c = b->first; c; c = c->next)
    finalize(e, c, b);
  e->cur_scroller = before;
  if (b->scrolls)
    finish_scroller(e, b);
}

/* --- paint list ---------------------------------------------------------- */

static pitem *pi_push(layout_engine *e, int type, const box *b) {
  if (!grow((void **)&e->items, &e->cap_items, e->nitems + 1,
            sizeof *e->items)) {
    e->nomem = 1;
    return NULL;
  }
  pitem *p = &e->items[e->nitems++];
  memset(p, 0, sizeof *p);
  p->type = (uint8_t)type;
  p->b = b;
  p->fixed = b ? b->in_fixed : 0;
  p->space = b ? b->space : 0;
  return p;
}

/* The corners of a w x h border box: percentages along x are of its width,
 * along y of its height. */
static dl_radii box_radii(const box *b, float w, float h) {
  float x[4], y[4];
  for (int i = 0; i < 4; ++i) {
    x[i] = maxf(0, style_length_px(b->cs->border_radius[i], w));
    y[i] = maxf(0, style_length_px(b->cs->border_radius_y[i], h));
  }
  /* scale down so adjacent radii fit each side */
  float f = 1;
  float sides[4] = {x[0] + x[1], x[3] + x[2], y[0] + y[3], y[1] + y[2]};
  float lens[4] = {w, w, h, h};
  for (int i = 0; i < 4; ++i)
    if (sides[i] > lens[i] && sides[i] > 0)
      f = minf(f, lens[i] / sides[i]);
  dl_radii d = {x[0] * f, x[1] * f, x[2] * f, x[3] * f,
                y[0] * f, y[1] * f, y[2] * f, y[3] * f};
  return d;
}

/* The corners of what is inside: `in` less on each side. */
static dl_radii inner_radii(dl_radii o, const float in[4]) {
  dl_radii d = {maxf(0, o.tl - in[L]),   maxf(0, o.tr - in[R]),
                maxf(0, o.br - in[R]),   maxf(0, o.bl - in[L]),
                maxf(0, o.tl_y - in[T]), maxf(0, o.tr_y - in[T]),
                maxf(0, o.br_y - in[B]), maxf(0, o.bl_y - in[B])};
  return d;
}

static dl_radii scaled_radii(dl_radii r, float s) {
  dl_radii d = {r.tl * s,   r.tr * s,   r.br * s,   r.bl * s,
                r.tl_y * s, r.tr_y * s, r.br_y * s, r.bl_y * s};
  return d;
}

static int any_round(dl_radii r) {
  return r.tl > 0 || r.tr > 0 || r.br > 0 || r.bl > 0;
}

static int visible(const box *b) {
  return b->cs->visibility == STYLE_VISIBILITY_VISIBLE;
}

static void emit_box(layout_engine *e, const box *b) {
  if (!visible(b))
    return;
  pitem *p = pi_push(e, P_BOX, b);
  if (p == NULL)
    return;
  layout_rect r = {b->ax, b->ay, b->w, b->h};
  p->r = r;
  p->has_clip = b->has_clip;
  p->clip = b->clip;
  if (b->replaced && e->has_repl && e->repl.paint != NULL) {
    pitem *q = pi_push(e, P_REPLACED, b);
    if (q == NULL)
      return;
    layout_rect c = {b->ax + b->bd[L] + b->pd[L], b->ay + b->bd[T] + b->pd[T],
                     maxf(0, b->w - pb_h(b)), maxf(0, b->h - pb_v(b))};
    q->r = c;
    q->has_clip = b->has_clip;
    q->clip = b->clip;
  }
}

static void push_run(layout_engine *e, const box *owner, const box *tb,
                     const char *text, size_t len, float x, float baseline,
                     float w, float ascent, float descent, uint8_t level) {
  if (!grow((void **)&e->runs, &e->cap_runs, e->nruns + 1, sizeof *e->runs)) {
    e->nomem = 1;
    return;
  }
  layout_text_run *r = &e->runs[e->nruns];
  r->node = tb->node;
  r->style = tb->cs;
  r->text = text;
  r->len = len;
  r->x = x;
  r->baseline = baseline;
  r->width = w;
  r->ascent = ascent;
  r->descent = descent;
  r->level = level;
  r->opacity = tb->parent ? tb->parent->opacity : owner->opacity;
  pitem *p = pi_push(e, P_TEXT, tb->parent ? tb->parent : owner);
  if (p == NULL)
    return;
  layout_rect rr = {x, baseline - ascent, w, ascent + descent};
  p->r = rr;
  p->run = (uint32_t)e->nruns++;
  p->fixed = owner->in_fixed;
  p->has_clip = owner->has_cclip;
  p->clip = owner->cclip;
}

static void emit_marker(layout_engine *e, const box *b) {
  if (b->marker == NULL || !visible(b))
    return;
  size_t len = strlen(b->marker);
  float w = advance(e, b->marker, len, b->cs);
  float gap = advance(e, " ", 1, b->cs);
  vmetrics v = line_metrics(e, b->cs);
  float base = b->has_fb ? b->ay + b->fb
                         : b->ay + b->bd[T] + b->pd[T] + v.above;
  int rtl = b->cs->direction == STYLE_DIR_RTL;
  /* outside the start edge: left in ltr, right in rtl */
  float x = rtl ? b->ax + b->w - b->bd[R] - b->pd[R] + gap
                : b->ax + b->bd[L] + b->pd[L] - w - gap;
  box tmp = *b;
  tmp.node = NULL;
  tmp.parent = (box *)b;
  push_run(e, b, &tmp, b->marker, len, x, base, w, v.ascent, v.descent,
           (uint8_t)rtl);
}

static void paint_context(layout_engine *e, box *b);

static void paint_ifc(layout_engine *e, box *b) {
  ifc *f = b->ifc;
  if (f == NULL)
    return;
  /* the lines' origin, moved by b's own scrolling */
  float ox = b->ax - b->scx, oy = b->ay - b->scy;
  for (size_t i = 0; i < f->nseq && !e->nomem; ++i) {
    seq *s = &f->seq[i];
    if (s->type == SEQ_FRAG) {
      frag *fr = &f->frags[s->idx];
      if (!visible(fr->b))
        continue;
      pitem *p = pi_push(e, P_FRAG, fr->b);
      if (p == NULL)
        return;
      layout_rect r = {ox + fr->x, oy + fr->y, fr->w, fr->h};
      p->r = r;
      p->first = fr->first;
      p->last = fr->last;
      p->rtl = fr->rtl;
      p->fixed = b->in_fixed;
      p->has_clip = b->has_cclip;
      p->clip = b->cclip;
    } else if (s->type == SEQ_RUN) {
      run_rec *r = &f->runs[s->idx];
      if (!visible(r->b))
        continue;
      push_run(e, b, r->b, r->b->text + r->start, r->len, ox + r->x,
               oy + r->baseline, r->w, r->ascent, r->descent, r->level);
    } else if (!stacked(s->b)) {
      paint_context(e, s->b);
    }
  }
}

/* Overlay scrollbar thumbs inside the padding box, for overflow: auto and
 * scroll when there is something to scroll. */
static void emit_scrollbars(layout_engine *e, const box *b) {
  if (!b->scrolls)
    return;
  layout_rect pr = padding_rect(b);
  uint8_t oy = b->cs->overflow_y, ox = b->cs->overflow_x;
  if ((oy == STYLE_OVERFLOW_AUTO || oy == STYLE_OVERFLOW_SCROLL) &&
      b->max_y > 0 && pr.h > 8) {
    float track = pr.h - 4;
    float th = maxf(track * pr.h / (pr.h + b->max_y), minf(track, 12));
    pitem *p = pi_push(e, P_THUMB, b);
    if (p != NULL) {
      layout_rect r = {pr.x + pr.w - 8,
                       pr.y + 2 + (track - th) * (b->scy / b->max_y), 6, th};
      p->r = r;
      p->has_clip = b->has_cclip;
      p->clip = b->cclip;
    }
  }
  if ((ox == STYLE_OVERFLOW_AUTO || ox == STYLE_OVERFLOW_SCROLL) &&
      b->max_x > 0 && pr.w > 8) {
    float track = pr.w - 4;
    float tw = maxf(track * pr.w / (pr.w + b->max_x), minf(track, 12));
    pitem *p = pi_push(e, P_THUMB, b);
    if (p != NULL) {
      layout_rect r = {pr.x + 2 + (track - tw) * (b->scx / b->max_x),
                       pr.y + pr.h - 8, tw, 6};
      p->r = r;
      p->has_clip = b->has_cclip;
      p->clip = b->cclip;
    }
  }
}

/* Clips to b's padding box from here on. */
static void push_own_clip(layout_engine *e, const box *b) {
  pitem *p = pi_push(e, P_PUSH, b);
  if (p != NULL) {
    p->r = padding_rect(b);
    p->radii = inner_radii(box_radii(b, b->w, b->h), b->bd);
  }
}

static void paint_flow(layout_engine *e, box *b) {
  if (b->inline_kids) {
    paint_ifc(e, b);
    return;
  }
  for (box *c = b->first; c && !e->nomem; c = c->next) {
    if (c->is_abs || stacked(c) || c->kind == K_TEXT ||
        c->kind == K_INLINE)
      continue;
    emit_box(e, c);
    emit_marker(e, c);
    if (c->clips)
      push_own_clip(e, c);
    paint_flow(e, c);
    if (c->clips) {
      emit_scrollbars(e, c);
      pi_push(e, P_POP, c);
    }
  }
}

/* Positioned and transformed descendants that belong to b's stacking context, in tree
 * order. Atomic inlines collect their own. */
static void collect_positioned(layout_engine *e, box *b, box ***out,
                               size_t *n, size_t *cap) {
  for (box *c = b->first; c && !e->nomem; c = c->next) {
    if (c->kind == K_TEXT)
      continue;
    if (c->top)
      continue;
    if (stacked(c)) {
      if (!grow((void **)out, cap, *n + 1, sizeof **out)) {
        e->nomem = 1;
        return;
      }
      (*out)[(*n)++] = c;
    } else if (!c->atomic) {
      collect_positioned(e, c, out, n, cap);
    }
  }
}

/* An absolutely positioned box in b that b does not clip: its containing
 * block is further out (boxes are numbered in document order). */
static int escapes(const box *b, const box *c) {
  return b->clips && c->is_abs &&
         (c->cb == NULL || c->cb->index < b->index);
}

static void paint_later(layout_engine *e, box *c) {
  if (grow((void **)&e->late, &e->cap_late, e->nlate + 1, sizeof *e->late))
    e->late[e->nlate++] = c;
  else
    e->nomem = 1;
}

/* Paints, in b, those put off since there were `from` of them, but for the
 * ones that escape b as well. */
static void paint_late(layout_engine *e, const box *b, size_t from) {
  for (size_t i = from; i < e->nlate && !e->nomem;) {
    box *c = e->late[i];
    if (b != NULL && escapes(b, c)) {
      ++i;
      continue;
    }
    memmove(&e->late[i], &e->late[i + 1],
            (--e->nlate - i) * sizeof *e->late);
    paint_context(e, c);
  }
}

static int zof(const box *b) { return b->cs->z_index_auto ? 0 : b->cs->z_index; }

static void paint_context(layout_engine *e, box *b) {
  int moved = transformed(b);
  const xspace *s = &e->spaces[b->space];
  if (moved && s->flat)
    return;
  int outer_clip = moved ? s->has_clip : positioned(b) && b->has_clip;
  if (outer_clip) {
    pitem *p = pi_push(e, P_PUSH, b);
    if (p != NULL)
      p->r = moved ? s->clip : b->clip;
  }
  if (moved)
    pi_push(e, P_ENTER, b);
  emit_box(e, b);
  emit_marker(e, b);
  if (b->clips)
    push_own_clip(e, b);
  box **pos = NULL;
  size_t np = 0, cap = 0;
  collect_positioned(e, b, &pos, &np, &cap);
  /* stable sort by z-index */
  for (size_t i = 1; i < np; ++i) {
    box *x = pos[i];
    size_t j = i;
    while (j > 0 && zof(pos[j - 1]) > zof(x)) {
      pos[j] = pos[j - 1];
      --j;
    }
    pos[j] = x;
  }
  size_t i = 0;
  int flow = 0;
  while (i < np || !flow) {
    size_t late = e->nlate;
    if (!flow && (i == np || zof(pos[i]) >= 0)) {
      flow = 1;
      paint_flow(e, b);
    } else if (escapes(b, pos[i])) {
      paint_later(e, pos[i++]);
    } else {
      paint_context(e, pos[i++]);
    }
    paint_late(e, b, late);
  }
  ui_mem_free(pos);
  if (b->clips) {
    emit_scrollbars(e, b);
    pi_push(e, P_POP, b);
  }
  if (moved)
    pi_push(e, P_LEAVE, b);
  if (outer_clip)
    pi_push(e, P_POP, b);
}

/* Places the boxes and lists what to paint. */
static void place_all(layout_engine *e) {
  box *r = e->root;
  e->nruns = e->nitems = e->nspaces = 0;
  if (add_space(e) == NULL)
    return;
  finalize(e, r, NULL);
  e->doc_h = maxf(e->doc_h, r->ay + r->h + r->m[B]);
  e->nlate = 0;
  if (!e->nomem)
    paint_context(e, r);
  paint_late(e, NULL, 0);
  /* the top layer: few, so sorted by looking for the next */
  for (int last = 0; !e->nomem;) {
    const top_rec *next = NULL;
    for (size_t i = 0; i < e->ntops; ++i)
      if (e->tops[i].info.order > last &&
          (next == NULL || e->tops[i].info.order < next->info.order))
        next = &e->tops[i];
    if (next == NULL)
      break;
    last = next->info.order;
    if (next->backdrop != NULL)
      paint_context(e, next->backdrop);
    paint_context(e, next->b);
    paint_late(e, NULL, 0);
  }
}

/* One direction of position-area: the start of a box of `size` (margins
 * m0, m1) beside [at, at + length). */
static float area_start(int area, float at, float length, float size,
                        float m0, float m1) {
  switch (area) {
  case STYLE_AREA_BEFORE: return at - size - m1;
  case STYLE_AREA_AFTER: return at + length + m0;
  case STYLE_AREA_SPAN_AFTER: return at + m0;
  case STYLE_AREA_SPAN_BEFORE: return at + length - size - m1;
  default: return at + (length - size) / 2;
  }
}

/* The other side, if there is no room on this one; and within [0, end]. */
static float area_fit(int area, float at, float length, float size, float m0,
                      float m1, float lo, float end) {
  static const int other[] = {
      [STYLE_AREA_CENTER] = STYLE_AREA_CENTER,
      [STYLE_AREA_BEFORE] = STYLE_AREA_AFTER,
      [STYLE_AREA_AFTER] = STYLE_AREA_BEFORE,
      [STYLE_AREA_SPAN_AFTER] = STYLE_AREA_SPAN_BEFORE,
      [STYLE_AREA_SPAN_BEFORE] = STYLE_AREA_SPAN_AFTER};
  float x = area_start(area, at, length, size, m0, m1);
  if (x < lo || x + size > end) {
    float y = area_start(other[area], at, length, size, m0, m1);
    if (y >= lo && y + size <= end)
      return y;
  }
  return maxf(lo, x + size > end ? end - size : x);
}

/* (the elements do not know their new boxes yet) */
static const box *new_box_of(const layout_engine *e, const dom_node *el) {
  for (size_t i = 0; el != NULL && i < e->nbox; ++i)
    if (e->boxes[i].node == el && e->boxes[i].kind != K_TEXT)
      return &e->boxes[i];
  return NULL;
}

/* Puts the popovers that say where beside what opened them, which has been
 * placed. Returns how many. */
static int place_anchored(layout_engine *e) {
  int n = 0;
  for (size_t i = 0; i < e->ntops; ++i) {
    const layout_top *t = &e->tops[i].info;
    box *b = e->tops[i].b;
    const box *a = new_box_of(e, t->anchor);
    int area = b->cs->position_area;
    if (area == 0 || a == NULL)
      continue;
    layout_rect own = {a->ax, a->ay, a->w, a->h};
    layout_rect r = rect_between(e, own, a->space, 0);
    float top = a->in_fixed ? 0 : t->scroll_y;
    for (int k = 0; k < 4; ++k)
      b->m[k] = b->mauto[k] ? 0 : b->m[k];
    b->ins[L] = area_fit((area & 7) - 1, r.x, r.w, b->w, b->m[L], b->m[R], 0,
                         e->vw) - b->m[L];
    b->ins[T] = area_fit((area >> 3) - 1, r.y, r.h, b->h, b->m[T], b->m[B],
                         top, top + e->vh) - b->m[T];
    b->ins_def[L] = b->ins_def[T] = 1;
    b->ins_def[R] = b->ins_def[B] = 0;
    b->with_anchor = !a->in_fixed;
    ++n;
  }
  return n;
}

static const box *box_of(const layout_engine *e, const dom_node *el);

int layout_is_fixed(const layout_engine *e, const dom_node *el) {
  const box *b = box_of(e, el);
  return b != NULL && b->in_fixed;
}

void layout_set_top(layout_engine *e, layout_top_fn fn, void *ud) {
  e->top_fn = fn;
  e->top_ud = ud;
}

/* --- public API --------------------------------------------------------- */

layout_status layout_create(dom_document *doc, style_engine *styles,
                            layout_engine **out) {
  if (out == NULL)
    return LAYOUT_ERR_INVALID_ARG;
  *out = NULL;
  if (doc == NULL || styles == NULL)
    return LAYOUT_ERR_INVALID_ARG;
  layout_engine *e = ui_mem_calloc(1, sizeof *e);
  if (e == NULL)
    return LAYOUT_ERR_NOMEM;
  if (!ui_arena_init(&e->box_mem, ARENA_RESERVE) ||
      !ui_arena_init(&e->mem, ARENA_RESERVE)) {
    ui_arena_destroy(&e->box_mem);
    ui_mem_free(e);
    return LAYOUT_ERR_NOMEM;
  }
  e->mcache = mcache_create();
  if (e->mcache == NULL) {
    ui_arena_destroy(&e->box_mem);
    ui_arena_destroy(&e->mem);
    ui_mem_free(e);
    return LAYOUT_ERR_NOMEM;
  }
  e->doc = doc;
  e->styles = styles;
  layout_set_measurer(e, NULL);
  *out = e;
  return LAYOUT_OK;
}

void layout_destroy(layout_engine *e) {
  if (e == NULL)
    return;
  ui_arena_destroy(&e->box_mem);
  ui_arena_destroy(&e->mem);
  mcache_destroy(e->mcache);
  ui_mem_free(e->runs);
  ui_mem_free(e->items);
  ui_mem_free(e->spaces);
  ui_mem_free(e->scratch);
  ui_mem_free(e->ptext);
  ui_mem_free(e->vx);
  ui_mem_free(e->order);
  ui_mem_free(e->scrolls);
  ui_mem_free(e->late);
  ui_mem_free(e->tops);
  ui_mem_free(e);
}

void layout_set_measurer(layout_engine *e, const layout_text_measurer *m) {
  if (e == NULL)
    return;
  if (e->mcache != NULL)
    mcache_clear(e->mcache); /* results of the old measurer */
  if (m != NULL && m->advance != NULL && m->metrics != NULL) {
    e->meas = *m;
  } else {
    e->meas.advance = default_advance;
    e->meas.metrics = default_metrics;
    e->meas.userdata = NULL;
  }
}

void layout_get_measurer(const layout_engine *e, layout_text_measurer *out) {
  if (e != NULL && out != NULL)
    *out = e->meas;
}

void layout_set_replaced(layout_engine *e, const layout_replaced_handler *h) {
  if (e == NULL)
    return;
  e->has_repl = h != NULL;
  if (h != NULL)
    e->repl = *h;
  else
    memset(&e->repl, 0, sizeof e->repl);
}

static void set_slots(layout_engine *e) {
  for (size_t i = 0; i < e->nbox; ++i) {
    box *b = &e->boxes[i];
    if (b->node == NULL || dom_type(b->node) != DOM_NODE_ELEMENT)
      continue;
    void **slot = style_layout_slot(e->styles, b->node);
    if (slot != NULL)
      *slot = (void *)(uintptr_t)(i + 1);
  }
}

static const box *box_of(const layout_engine *e, const dom_node *el) {
  if (e == NULL || el == NULL || !e->laid_out)
    return NULL;
  void **slot = style_layout_slot(e->styles, el);
  if (slot == NULL || *slot == NULL)
    return NULL;
  size_t i = (size_t)(uintptr_t)*slot - 1;
  if (i >= e->nbox || e->boxes[i].node != el)
    return NULL;
  return &e->boxes[i];
}

/* Forgets offsets of elements that are no longer scroll containers (or
 * gone: their pointers are only compared, never followed). */
static void prune_scrolls(layout_engine *e) {
  size_t keep = 0;
  for (size_t i = 0; i < e->nscrolls; ++i) {
    int live = 0;
    for (size_t k = 0; k < e->nbox && !live; ++k)
      live = e->boxes[k].scrolls && e->boxes[k].node == e->scrolls[i].node;
    if (live)
      e->scrolls[keep++] = e->scrolls[i];
  }
  e->nscrolls = keep;
}

layout_status layout_run(layout_engine *e, float vw, float vh, int force,
                         int *changed) {
  if (changed != NULL)
    *changed = 0;
  if (e == NULL || !(vw >= 0) || !(vh >= 0))
    return LAYOUT_ERR_INVALID_ARG;
  /* styles may have been recomputed (and moved) since the last call */
  e->mcache->last_cs = NULL;
  uint32_t gen = style_generation(e->styles);
  uint32_t layout_gen = style_layout_generation(e->styles);
  if (e->laid_out && !force && vw == e->vw && vh == e->vh &&
      layout_gen == e->style_layout_gen && dom_dirty(dom_root(e->doc)) == 0) {
    if (!e->scroll_dirty && gen == e->style_gen)
      return LAYOUT_OK;
    /* only scroll offsets, or colours and the like, changed: move the boxes
     * and list what to paint again, no reflow */
    e->style_gen = gen;
    e->scroll_dirty = 0;
    e->doc_w = vw;
    e->doc_h = 0;
    e->cur_scroller = NULL;
    place_all(e);
    if (e->nomem) {
      e->nruns = e->nitems = 0;
      e->laid_out = 0;
      return LAYOUT_ERR_NOMEM;
    }
    if (changed != NULL)
      *changed = 1;
    return LAYOUT_OK;
  }
  e->scroll_dirty = 0;
  e->cur_scroller = NULL;

  ui_arena_reset(&e->box_mem);
  ui_arena_reset(&e->mem);
  e->boxes = NULL;
  e->nbox = 0;
  e->nomem = 0;
  e->root = NULL;
  e->icb_abs = e->fixed_cb = NULL;
  e->ntops = 0;
  e->depth = 0;
  e->nruns = e->nitems = 0;
  e->vw = vw;
  e->vh = vh;
  e->style_gen = gen;
  e->style_layout_gen = layout_gen;
  e->doc_w = vw;
  e->doc_h = 0;
  e->laid_out = 0;

  dom_node *html = dom_html(e->doc);
  if (html != NULL)
    e->root = build_element(e, html, NULL);
  if (e->root != NULL && !e->nomem) {
    box *r = e->root;
    lay_box(e, r, vw, vh, -1, -1);
    r->x = r->m[L];
    r->y = r->m[T];
    for (box *a = e->icb_abs; a; a = a->abs_next)
      layout_abs(e, a);
    place_all(e);
    if (e->ntops > 0 && place_anchored(e) > 0) {
      e->doc_w = vw;
      e->doc_h = 0;
      e->cur_scroller = NULL;
      place_all(e);
    }
  }
  if (e->nomem) {
    e->nruns = e->nitems = 0;
    return LAYOUT_ERR_NOMEM;
  }
  set_slots(e);
  prune_scrolls(e);
  e->laid_out = 1;
  if (changed != NULL)
    *changed = 1;
  return LAYOUT_OK;
}

int layout_box(const layout_engine *e, const dom_node *el,
               layout_box_info *out) {
  const box *b = box_of(e, el);
  if (b == NULL || out == NULL)
    return 0;
  if (b->kind == K_INLINE && !b->has_geom)
    return 0;
  memset(out, 0, sizeof *out);
  layout_rect bb = {b->ax, b->ay, b->w, b->h};
  out->border_box = bb;
  out->padding_box = padding_rect(b);
  layout_rect cb = {out->padding_box.x + b->pd[L], out->padding_box.y + b->pd[T],
                    maxf(0, out->padding_box.w - b->pd[L] - b->pd[R]),
                    maxf(0, out->padding_box.h - b->pd[T] - b->pd[B])};
  out->content_box = cb;
  for (int i = 0; i < 4; ++i) {
    out->margin[i] = b->m[i];
    out->border[i] = b->bd[i];
    out->padding[i] = b->pd[i];
  }
  return 1;
}

int layout_bounding_box(const layout_engine *e, const dom_node *el,
                        layout_rect *out) {
  layout_box_info bi;
  if (out == NULL || !layout_box(e, el, &bi))
    return 0;
  *out = rect_between(e, bi.border_box, box_of(e, el)->space, 0);
  return 1;
}

int layout_to_local(const layout_engine *e, const dom_node *el, float *x,
                    float *y) {
  const box *b = box_of(e, el);
  if (b == NULL || x == NULL || y == NULL || e->spaces[b->space].flat)
    return 0;
  through(e->spaces[b->space].inv, *x, *y, x, y);
  return 1;
}

int layout_scroll_get(const layout_engine *e, const dom_node *el,
                      layout_scroll *out) {
  const box *b = box_of(e, el);
  if (b == NULL || !b->scrolls || out == NULL)
    return 0;
  out->x = b->scx;
  out->y = b->scy;
  out->max_x = b->max_x;
  out->max_y = b->max_y;
  out->viewport = padding_rect(b);
  return 1;
}

layout_status layout_scroll_set(layout_engine *e, const dom_node *el,
                                float x, float y) {
  const box *b = box_of(e, el);
  if (b == NULL || !b->scrolls || !(x == x) || !(y == y))
    return LAYOUT_ERR_INVALID_ARG;
  scroll_rec *s = scroll_find(e, el);
  if (s == NULL) {
    if (!grow((void **)&e->scrolls, &e->cap_scrolls, e->nscrolls + 1,
              sizeof *e->scrolls))
      return LAYOUT_ERR_NOMEM;
    s = &e->scrolls[e->nscrolls++];
    s->node = el;
  }
  if (s->x != x || s->y != y) {
    s->x = x;
    s->y = y;
    e->scroll_dirty = 1;
  }
  return LAYOUT_OK;
}

float layout_document_width(const layout_engine *e) {
  return e ? e->doc_w : 0;
}

float layout_document_height(const layout_engine *e) {
  return e ? e->doc_h : 0;
}

static int contains(layout_rect r, float x, float y) {
  return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

/* Is a point of the document within an item, as far as it is shown? */
static int hits(const layout_engine *e, const pitem *p, float dx, float dy) {
  const xspace *s = &e->spaces[p->space];
  float x, y;
  through(s->inv, dx, dy, &x, &y);
  if (!contains(p->r, x, y) || (p->has_clip && !contains(p->clip, x, y)))
    return 0;
  for (uint32_t i = p->space; i != 0; i = s->outer) {
    s = &e->spaces[i];
    through(e->spaces[s->outer].inv, dx, dy, &x, &y);
    if (s->has_clip && !contains(s->clip, x, y))
      return 0;
  }
  return 1;
}

dom_node *layout_hit_test(const layout_engine *e, float x, float y) {
  return layout_hit_test_viewport(e, x, y, 0);
}

dom_node *layout_hit_test_viewport(const layout_engine *e, float x, float vy,
                                   float scroll_y) {
  if (e == NULL || !e->laid_out || e->root == NULL)
    return NULL;
  float y = vy + scroll_y;
  for (size_t i = e->nitems; i-- > 0;) {
    const pitem *p = &e->items[i];
    if (p->type == P_PUSH || p->type == P_POP || p->type == P_ENTER ||
        p->type == P_LEAVE)
      continue;
    if (!hits(e, p, x, p->fixed ? vy : y))
      continue;
    for (const box *b = p->b; b; b = b->parent)
      if (b->node != NULL && dom_type(b->node) == DOM_NODE_ELEMENT)
        return b->node;
  }
  if (x >= 0 && y >= 0 && x < maxf(e->vw, e->doc_w) &&
      y < maxf(e->vh, e->doc_h))
    return e->root->node;
  return NULL;
}

size_t layout_text_runs(const layout_engine *e, const layout_text_run **out) {
  if (out != NULL)
    *out = e ? e->runs : NULL;
  return e ? e->nruns : 0;
}

static const style_color k_thumb = {0, 0, 0, 90};

static dl_color with_opacity(style_color c, float opacity) {
  dl_color d = {c.r, c.g, c.b, (uint8_t)lroundf((float)c.a * opacity)};
  return d;
}

/* CSS 2.1 14.2: the box whose background paints the canvas: the root's,
 * or body's when an HTML root has a transparent one. NULL: none. */
static const box *canvas_box(const layout_engine *e) {
  const box *r = e->root;
  if (r == NULL || !e->laid_out)
    return NULL;
  if (r->cs->background_color.a > 0)
    return r;
  const dom_node *body = dom_body(e->doc);
  for (const box *b = r->first; b != NULL && body != NULL; b = b->next)
    if (b->node == body)
      return b->cs->background_color.a > 0 ? b : NULL;
  return NULL;
}

/* The box-shadows of a kind; the first of the list ends up on top. r and
 * rad: the box they belong to, in pixels. */
static void paint_shadows(const box *b, int inset, dl_list *list, dl_rect r,
                          dl_radii rad, float scale) {
  const style_shadows *s = b->cs->box_shadow;
  for (uint32_t i = s != NULL ? s->n : 0; i-- > 0;) {
    const style_shadow *w = &s->items[i];
    dl_color c = with_opacity(w->color, b->opacity);
    if (w->inset != inset || c.a == 0)
      continue;
    dl_shadow_shape shape = {w->x * scale, w->y * scale, w->blur * scale,
                             w->spread * scale, (uint8_t)inset};
    dl_shadow(list, r, rad, shape, c);
  }
}

/* Clips and transforms in each other; pictures and text add their own. */
#define MAX_NESTED (DL_MAX_CLIP_DEPTH - 4)

layout_status layout_paint(const layout_engine *e, dl_list *list,
                           float scroll_y, float scale,
                           layout_text_paint_fn paint_text, void *ud) {
  if (e == NULL || list == NULL || !(scale > 0))
    return LAYOUT_ERR_INVALID_ARG;
  /* the canvas first, under everything, over the whole viewport; its box
   * then skips its own background */
  const box *canvas = canvas_box(e);
  if (canvas != NULL) {
    dl_color bg = with_opacity(canvas->cs->background_color, canvas->opacity);
    dl_rect all = {0, 0, e->vw * scale, e->vh * scale};
    if (bg.a > 0)
      dl_fill_rect(list, all, bg);
  }
  /* what is nested deeper than the list allows is not clipped (or moved) */
  int clips = 0, moves = 0;
  for (size_t i = 0; i < e->nitems; ++i) {
    const pitem *p = &e->items[i];
    float sy = p->fixed ? 0 : scroll_y;
    dl_rect r = {p->r.x * scale, (p->r.y - sy) * scale, p->r.w * scale,
                 p->r.h * scale};
    switch (p->type) {
    case P_PUSH: {
      if (clips++ < MAX_NESTED)
        dl_push_clip(list, r, scaled_radii(p->radii, scale));
      break;
    }
    case P_POP:
      if (--clips < MAX_NESTED)
        dl_pop_clip(list);
      break;
    case P_ENTER: {
      /* the same in the list's coordinates, scrolled and scaled */
      dl_matrix m = e->spaces[p->space].own;
      m.e = (m.e + m.c * sy) * scale;
      m.f = (m.f + m.d * sy - sy) * scale;
      if (moves++ < MAX_NESTED)
        dl_push_transform(list, m);
      break;
    }
    case P_LEAVE:
      if (--moves < MAX_NESTED)
        dl_pop_transform(list);
      break;
    case P_TEXT:
      if (paint_text != NULL) {
        layout_text_run run = e->runs[p->run];
        run.x *= scale;
        run.baseline = (run.baseline - sy) * scale;
        run.width *= scale;
        run.ascent *= scale;
        run.descent *= scale;
        dl_color c = with_opacity(run.style->color, run.opacity);
        if (c.a > 0)
          paint_text(list, &run, c, ud);
      }
      break;
    case P_REPLACED: {
      /* the inner radii: the outer ones less the borders and padding */
      const box *b = p->b;
      float edge[4];
      for (int s = 0; s < 4; ++s)
        edge[s] = b->bd[s] + b->pd[s];
      dl_radii in =
          scaled_radii(inner_radii(box_radii(b, b->w, b->h), edge), scale);
      if (r.w > 0 && r.h > 0 && b->opacity > 0)
        e->repl.paint(e->repl.userdata, b->node, list, r, in, b->opacity);
      break;
    }
    case P_THUMB: {
      dl_color c = with_opacity(k_thumb, p->b->opacity);
      dl_fill_rounded_rect(list, r, dl_uniform_radii(3 * scale), c);
      break;
    }
    case P_BOX:
    case P_FRAG: {
      const box *b = p->b;
      const style_computed *cs = b->cs;
      if (r.w <= 0 || r.h <= 0)
        break;
      dl_radii rad = {0};
      if (p->type == P_BOX)
        rad = scaled_radii(box_radii(b, p->r.w, p->r.h), scale);
      paint_shadows(b, 0, list, r, rad, scale);
      dl_color bg = with_opacity(cs->background_color, b->opacity);
      if (bg.a > 0 && b != canvas) {
        if (any_round(rad))
          dl_fill_rounded_rect(list, r, rad, bg);
        else
          dl_fill_rect(list, r, bg);
      }
      if (cs->box_shadow != NULL) { /* inside the borders */
        dl_rect in = {r.x + b->bd[L] * scale, r.y + b->bd[T] * scale,
                      maxf(0, r.w - (b->bd[L] + b->bd[R]) * scale),
                      maxf(0, r.h - (b->bd[T] + b->bd[B]) * scale)};
        float edge[4];
        for (int s = 0; s < 4; ++s)
          edge[s] = b->bd[s] * scale;
        paint_shadows(b, 1, list, in, inner_radii(rad, edge), scale);
      }
      float w[4];
      for (int s = 0; s < 4; ++s)
        w[s] = cs->border_style[s] == STYLE_BORDER_NONE ||
                       cs->border_style[s] == STYLE_BORDER_HIDDEN
                   ? 0
                   : b->bd[s] * scale;
      if (p->type == P_FRAG) {
        /* a box split over lines has its start border on its first
         * fragment only: the left in ltr, the right in rtl */
        if (!p->first)
          w[p->rtl ? R : L] = 0;
        if (!p->last)
          w[p->rtl ? L : R] = 0;
      }
      int same = 1;
      for (int s = 1; s < 4; ++s)
        if (memcmp(&cs->border_color[s], &cs->border_color[0],
                   sizeof cs->border_color[0]) != 0 &&
            w[s] > 0)
          same = 0;
      if (same) {
        int first = -1;
        for (int s = 0; s < 4 && first < 0; ++s)
          if (w[s] > 0)
            first = s;
        if (first >= 0) {
          dl_color c = with_opacity(cs->border_color[first], b->opacity);
          if (c.a > 0)
            dl_border(list, r, dl_edges_init(w[T], w[R], w[B], w[L]), rad, c);
        }
      } else {
        for (int s = 0; s < 4; ++s) {
          if (w[s] <= 0)
            continue;
          float ws[4] = {0, 0, 0, 0};
          ws[s] = w[s];
          dl_color c = with_opacity(cs->border_color[s], b->opacity);
          if (c.a > 0)
            dl_border(list, r, dl_edges_init(ws[T], ws[R], ws[B], ws[L]), rad,
                      c);
        }
      }
      break;
    }
    default:
      break;
    }
  }
  return dl_error(list) == DL_OK ? LAYOUT_OK : LAYOUT_ERR_NOMEM;
}

const char *layout_status_str(layout_status status) {
  switch (status) {
  case LAYOUT_OK:
    return "ok";
  case LAYOUT_ERR_INVALID_ARG:
    return "invalid argument";
  case LAYOUT_ERR_NOMEM:
    return "out of memory";
  }
  return "unknown error";
}
