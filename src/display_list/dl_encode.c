#include "ui_mem.h"
#include "dl_encode.h"

#include <stdlib.h>
#include <string.h>

#define EPS 1e-3f

typedef struct box {
  float x0, y0, x1, y1;
} box;

/* A resolved clip: the intersection of every pushed clip, plus radii for the
 * corners that are still corners of the clip that rounded them. */
typedef struct clip_state {
  box b;
  dl_radii r;
} clip_state;

static float minf(float a, float b) { return a < b ? a : b; }
static float maxf(float a, float b) { return a > b ? a : b; }
static int near(float a, float b) { return a - b < EPS && b - a < EPS; }

static box to_box(dl_rect r) {
  box b = {r.x, r.y, r.x + r.w, r.y + r.h};
  return b;
}

static box intersect(box a, box b) {
  box c = {maxf(a.x0, b.x0), maxf(a.y0, b.y0), minf(a.x1, b.x1),
           minf(a.y1, b.y1)};
  return c;
}

static int is_empty(box b) { return b.x1 - b.x0 <= 0 || b.y1 - b.y0 <= 0; }

dl_radii dl_normalize_radii(dl_radii r, float w, float h) {
  dl_radii zero = {0, 0, 0, 0};
  if (w <= 0 || h <= 0)
    return zero;
  /* CSS Backgrounds 3, 5.5: f = min(side / sum of its two radii); if f < 1,
   * multiply every radius by f. */
  float f = 1.0f;
  float sums[4] = {r.tl + r.tr, r.bl + r.br, r.tl + r.bl, r.tr + r.br};
  float sides[4] = {w, w, h, h};
  for (int i = 0; i < 4; ++i)
    if (sums[i] > 0)
      f = minf(f, sides[i] / sums[i]);
  if (f < 1.0f) {
    r.tl *= f;
    r.tr *= f;
    r.br *= f;
    r.bl *= f;
  }
  return r;
}

static clip_state push_clip(const clip_state *parent, dl_rect rect,
                            dl_radii radii) {
  box own = to_box(rect);
  dl_radii own_r = dl_normalize_radii(radii, rect.w, rect.h);
  clip_state s;
  s.b = intersect(parent->b, own);
  /* Each corner keeps the radius of whichever clip it still belongs to. */
  s.r.tl = near(s.b.x0, own.x0) && near(s.b.y0, own.y0) ? own_r.tl : 0;
  s.r.tr = near(s.b.x1, own.x1) && near(s.b.y0, own.y0) ? own_r.tr : 0;
  s.r.br = near(s.b.x1, own.x1) && near(s.b.y1, own.y1) ? own_r.br : 0;
  s.r.bl = near(s.b.x0, own.x0) && near(s.b.y1, own.y1) ? own_r.bl : 0;
  if (near(s.b.x0, parent->b.x0) && near(s.b.y0, parent->b.y0))
    s.r.tl = maxf(s.r.tl, parent->r.tl);
  if (near(s.b.x1, parent->b.x1) && near(s.b.y0, parent->b.y0))
    s.r.tr = maxf(s.r.tr, parent->r.tr);
  if (near(s.b.x1, parent->b.x1) && near(s.b.y1, parent->b.y1))
    s.r.br = maxf(s.r.br, parent->r.br);
  if (near(s.b.x0, parent->b.x0) && near(s.b.y1, parent->b.y1))
    s.r.bl = maxf(s.r.bl, parent->r.bl);
  if (is_empty(s.b)) {
    s.b.x1 = s.b.x0; /* keep it empty but well-formed */
    s.b.y1 = s.b.y0;
  }
  return s;
}

static int reserve(dl_instances *v, size_t extra) {
  if (v->count + extra <= v->capacity)
    return 1;
  size_t cap = v->capacity ? v->capacity : 256;
  while (cap < v->count + extra) {
    if (cap > SIZE_MAX / 2 / sizeof *v->data)
      return 0;
    cap *= 2;
  }
  dl_instance *p = ui_mem_realloc(v->data, cap * sizeof *p);
  if (p == NULL)
    return 0;
  v->data = p;
  v->capacity = cap;
  return 1;
}

static uint32_t pack(dl_color c) {
  return (uint32_t)c.r | (uint32_t)c.g << 8 | (uint32_t)c.b << 16 |
         (uint32_t)c.a << 24;
}

dl_status dl_encode(const dl_list *list, float viewport_w, float viewport_h,
                    dl_instances *out) {
  if (list == NULL || out == NULL)
    return DL_ERR_INVALID_ARG;
  dl_status st = dl_error(list);
  if (st != DL_OK)
    return st;

  const dl_cmd *cmds = dl_commands(list);
  size_t n = dl_count(list);
  if (!reserve(out, n)) /* upper bound: one instance per command */
    return DL_ERR_NOMEM;

  clip_state stack[DL_MAX_CLIP_DEPTH + 1];
  int depth = 0;
  stack[0].b.x0 = stack[0].b.y0 = 0;
  stack[0].b.x1 = maxf(viewport_w, 0);
  stack[0].b.y1 = maxf(viewport_h, 0);
  memset(&stack[0].r, 0, sizeof stack[0].r);

  for (size_t i = 0; i < n; ++i) {
    const dl_cmd *c = &cmds[i];
    switch (c->type) {
    case DL_CMD_PUSH_CLIP:
      stack[depth + 1] = push_clip(&stack[depth], c->rect, c->radii);
      ++depth;
      continue;
    case DL_CMD_POP_CLIP:
      --depth; /* dl_error() guaranteed balance */
      continue;
    case DL_CMD_FILL:
    case DL_CMD_BORDER:
    case DL_CMD_GLYPH:
    case DL_CMD_IMAGE:
    case DL_CMD_SHADOW:
      break;
    }

    const clip_state *clip = &stack[depth];
    box b = to_box(c->rect);
    const dl_shadow_shape *sh = &c->shadow;
    if (c->type == DL_CMD_SHADOW && !sh->inset) {
      /* what the shadow covers; none if the spread leaves nothing of it */
      float grow = sh->spread + sh->blur * 1.5f;
      if (c->rect.w + 2 * sh->spread <= 0 || c->rect.h + 2 * sh->spread <= 0)
        continue;
      b.x0 += sh->dx - grow;
      b.y0 += sh->dy - grow;
      b.x1 += sh->dx + grow;
      b.y1 += sh->dy + grow;
    }
    if (c->color.a == 0 || is_empty(b) || is_empty(intersect(b, clip->b)))
      continue;

    if ((c->type == DL_CMD_GLYPH || c->type == DL_CMD_IMAGE) &&
        (c->uv.w <= 0 || c->uv.h <= 0))
      continue;
    dl_edges w = c->widths;
    if (c->type == DL_CMD_BORDER) {
      if (w.top == 0 && w.right == 0 && w.bottom == 0 && w.left == 0)
        continue; /* nothing to draw */
      if (w.top + w.bottom >= c->rect.h || w.left + w.right >= c->rect.w)
        memset(&w, 0, sizeof w); /* no hole left: a plain fill */
    }

    dl_radii r = dl_normalize_radii(c->radii, c->rect.w, c->rect.h);
    dl_instance *inst = &out->data[out->count++];
    inst->rect[0] = c->rect.x;
    inst->rect[1] = c->rect.y;
    inst->rect[2] = c->rect.w;
    inst->rect[3] = c->rect.h;
    inst->radii[0] = r.tl;
    inst->radii[1] = r.tr;
    inst->radii[2] = r.br;
    inst->radii[3] = r.bl;
    inst->widths[0] = w.top;
    inst->widths[1] = w.right;
    inst->widths[2] = w.bottom;
    inst->widths[3] = w.left;
    inst->clip[0] = clip->b.x0;
    inst->clip[1] = clip->b.y0;
    inst->clip[2] = clip->b.x1 - clip->b.x0;
    inst->clip[3] = clip->b.y1 - clip->b.y0;
    inst->clip_radii[0] = clip->r.tl;
    inst->clip_radii[1] = clip->r.tr;
    inst->clip_radii[2] = clip->r.br;
    inst->clip_radii[3] = clip->r.bl;
    inst->color = pack(c->color);
    if (c->type == DL_CMD_GLYPH) {
      inst->uv[0] = c->uv.x;
      inst->uv[1] = c->uv.y;
      inst->uv[2] = c->uv.w;
      inst->uv[3] = c->uv.h;
    } else if (c->type == DL_CMD_IMAGE) {
      inst->uv[0] = c->uv.x; /* a negative width marks an image */
      inst->uv[1] = c->uv.y;
      inst->uv[2] = -c->uv.w;
      inst->uv[3] = c->uv.h;
    } else {
      memset(inst->uv, 0, sizeof inst->uv);
      if (c->type == DL_CMD_SHADOW) {
        inst->uv[3] = sh->inset ? -2.0f : -1.0f;
        inst->widths[0] = sh->dx;
        inst->widths[1] = sh->dy;
        inst->widths[2] = sh->spread;
        inst->widths[3] = sh->blur * 0.5f;
      }
    }
  }
  return DL_OK;
}

void dl_instances_clear(dl_instances *v) {
  if (v != NULL)
    v->count = 0;
}

void dl_instances_free(dl_instances *v) {
  if (v == NULL)
    return;
  ui_mem_free(v->data);
  v->data = NULL;
  v->count = v->capacity = 0;
}
