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
  dl_radii zero = {0};
  if (w <= 0 || h <= 0)
    return zero;
  /* CSS Backgrounds 3, 5.5: f = min(side / sum of its two radii); if f < 1,
   * multiply every radius by f. */
  float f = 1.0f;
  float sums[4] = {r.tl + r.tr, r.bl + r.br, r.tl_y + r.bl_y, r.tr_y + r.br_y};
  float sides[4] = {w, w, h, h};
  for (int i = 0; i < 4; ++i)
    if (sums[i] > 0)
      f = minf(f, sides[i] / sums[i]);
  if (f < 1.0f) {
    r.tl *= f, r.tl_y *= f;
    r.tr *= f, r.tr_y *= f;
    r.br *= f, r.br_y *= f;
    r.bl *= f, r.bl_y *= f;
  }
  return r;
}

static clip_state push_clip(const clip_state *parent, dl_rect rect,
                            dl_radii radii) {
  box own = to_box(rect);
  dl_radii own_r = dl_normalize_radii(radii, rect.w, rect.h);
  clip_state s;
  s.b = intersect(parent->b, own);
  /* Each corner keeps the radius of whichever clip it still belongs to; of
   * both, the larger. */
  dl_radii none = {0};
  s.r = none;
  const clip_state from[2] = {{own, own_r}, *parent};
  for (int i = 0; i < 2; ++i) {
    const box *k = &from[i].b;
    const dl_radii *r = &from[i].r;
    int left = near(s.b.x0, k->x0), right = near(s.b.x1, k->x1);
    int top = near(s.b.y0, k->y0), bottom = near(s.b.y1, k->y1);
    if (left && top && r->tl > s.r.tl)
      s.r.tl = r->tl, s.r.tl_y = r->tl_y;
    if (right && top && r->tr > s.r.tr)
      s.r.tr = r->tr, s.r.tr_y = r->tr_y;
    if (right && bottom && r->br > s.r.br)
      s.r.br = r->br, s.r.br_y = r->br_y;
    if (left && bottom && r->bl > s.r.bl)
      s.r.bl = r->bl, s.r.bl_y = r->bl_y;
  }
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

static int reserve_states(dl_instances *v, size_t extra) {
  if (v->state_count + extra <= v->state_capacity)
    return 1;
  size_t cap = v->state_capacity ? v->state_capacity : 16;
  while (cap < v->state_count + extra) {
    if (cap > SIZE_MAX / 2 / sizeof *v->states)
      return 0;
    cap *= 2;
  }
  dl_state *p = ui_mem_realloc(v->states, cap * sizeof *p);
  if (p == NULL)
    return 0;
  v->states = p;
  v->state_capacity = cap;
  return 1;
}

static uint32_t pack(dl_color c) {
  return (uint32_t)c.r | (uint32_t)c.g << 8 | (uint32_t)c.b << 16 |
         (uint32_t)c.a << 24;
}

static void put_radii(float x[4], float y[4], const dl_radii *r) {
  x[0] = r->tl, x[1] = r->tr, x[2] = r->br, x[3] = r->bl;
  y[0] = r->tl_y, y[1] = r->tr_y, y[2] = r->br_y, y[3] = r->bl_y;
}

/* What commands are drawn in: a point p of theirs is at m (p + shift). */
typedef struct context {
  dl_matrix m;
  float shift_x, shift_y; /* plain moves, kept out of the matrix */
  clip_state clip;        /* after the shift, before m */
  uint8_t clipped;        /* by more than the viewport */
  uint8_t gone;           /* the transform leaves nothing to see */
  uint32_t outer, state;  /* states; `state` is DL_NO_STATE until used */
} context;

/* The state of a context, for instances and inner states to refer to. There
 * is room for it. */
static uint32_t state_of(context *c, dl_instances *out) {
  if (c->state != DL_NO_STATE)
    return c->state;
  c->state = (uint32_t)out->state_count;
  dl_state *s = &out->states[out->state_count++];
  memset(s, 0, sizeof *s);
  dl_matrix m = c->m;
  float det = m.a * m.d - m.b * m.c;
  dl_matrix i = {m.d / det, -m.b / det, -m.c / det, m.a / det, 0, 0};
  s->m[0] = m.a, s->m[1] = m.b, s->m[2] = m.c, s->m[3] = m.d;
  s->inv[0] = i.a, s->inv[1] = i.b, s->inv[2] = i.c, s->inv[3] = i.d;
  s->move[0] = m.e, s->move[1] = m.f;
  s->inv_move[0] = -(i.a * m.e + i.c * m.f);
  s->inv_move[1] = -(i.b * m.e + i.d * m.f);
  s->clip[0] = c->clip.b.x0;
  s->clip[1] = c->clip.b.y0;
  s->clip[2] = c->clip.b.x1 - c->clip.b.x0;
  s->clip[3] = c->clip.b.y1 - c->clip.b.y0;
  put_radii(s->clip_radii, s->clip_radii_y, &c->clip.r);
  s->outer = c->outer;
  return c->state;
}

static context push_transform(context *parent, dl_matrix t,
                              dl_instances *out) {
  context c = *parent;
  if (t.a == 1 && t.b == 0 && t.c == 0 && t.d == 1) {
    c.shift_x += t.e;
    c.shift_y += t.f;
    return c;
  }
  t.e += parent->shift_x;
  t.f += parent->shift_y;
  c.m = dl_matrix_mul(parent->m, t);
  c.shift_x = c.shift_y = 0;
  c.state = DL_NO_STATE;
  float det = c.m.a * c.m.d - c.m.b * c.m.c;
  if (parent->gone || !(det > 1e-9f || det < -1e-9f)) {
    c.gone = 1;
    return c;
  }
  if (t.b == 0 && t.c == 0 && t.a > 0 && t.d > 0) {
    box *b = &c.clip.b;
    b->x0 = (b->x0 - t.e) / t.a;
    b->x1 = (b->x1 - t.e) / t.a;
    b->y0 = (b->y0 - t.f) / t.d;
    b->y1 = (b->y1 - t.f) / t.d;
    dl_radii *r = &c.clip.r;
    r->tl /= t.a, r->tr /= t.a, r->br /= t.a, r->bl /= t.a;
    r->tl_y /= t.d, r->tr_y /= t.d, r->br_y /= t.d, r->bl_y /= t.d;
    return c;
  }
  if (parent->clipped)
    c.outer = state_of(parent, out);
  c.clipped = 0;
  static const clip_state anywhere = {{-1e7f, -1e7f, 1e7f, 1e7f}, {0}};
  c.clip = anywhere;
  return c;
}

dl_status dl_encode(const dl_list *list, float viewport_w, float viewport_h,
                    dl_instances *out) {
  if (list == NULL || out == NULL)
    return DL_ERR_INVALID_ARG;
  dl_status st = dl_error(list);
  if (st != DL_OK)
    return st;

  const dl_cmd *cmds = dl_commands(list);
  size_t n = dl_count(list), pushes = 0;
  for (size_t i = 0; i < n; ++i)
    pushes += cmds[i].type == DL_CMD_PUSH_CLIP ||
              cmds[i].type == DL_CMD_PUSH_TRANSFORM;
  /* upper bounds: an instance per command, a state per push */
  if (!reserve(out, n) || !reserve_states(out, pushes + 1))
    return DL_ERR_NOMEM;

  context stack[2 * DL_MAX_CLIP_DEPTH + 1];
  int depth = 0;
  memset(&stack[0], 0, sizeof stack[0]);
  stack[0].m.a = stack[0].m.d = 1;
  stack[0].clip.b.x1 = maxf(viewport_w, 0);
  stack[0].clip.b.y1 = maxf(viewport_h, 0);
  stack[0].outer = stack[0].state = DL_NO_STATE;

  for (size_t i = 0; i < n; ++i) {
    const dl_cmd *c = &cmds[i];
    context *in = &stack[depth];
    dl_rect rect = c->rect;
    rect.x += in->shift_x;
    rect.y += in->shift_y;
    switch (c->type) {
    case DL_CMD_PUSH_CLIP:
      stack[depth + 1] = *in;
      stack[++depth].clip = push_clip(&in->clip, rect, c->radii);
      stack[depth].clipped = 1;
      stack[depth].state = DL_NO_STATE;
      continue;
    case DL_CMD_PUSH_TRANSFORM:
      stack[depth + 1] = push_transform(in, c->matrix, out);
      ++depth;
      continue;
    case DL_CMD_POP_CLIP:
    case DL_CMD_POP_TRANSFORM:
      --depth; /* dl_error() guaranteed balance */
      continue;
    case DL_CMD_FILL:
    case DL_CMD_BORDER:
    case DL_CMD_GLYPH:
    case DL_CMD_IMAGE:
    case DL_CMD_SHADOW:
      break;
    }

    box b = to_box(rect);
    const dl_shadow_shape *sh = &c->shadow;
    if (c->type == DL_CMD_SHADOW && !sh->inset) {
      /* what the shadow covers; none if the spread leaves nothing of it */
      float grow = sh->spread + sh->blur * 1.5f;
      if (rect.w + 2 * sh->spread <= 0 || rect.h + 2 * sh->spread <= 0)
        continue;
      b.x0 += sh->dx - grow;
      b.y0 += sh->dy - grow;
      b.x1 += sh->dx + grow;
      b.y1 += sh->dy + grow;
    }
    if (in->gone || c->color.a == 0 || is_empty(b) ||
        is_empty(intersect(b, in->clip.b)))
      continue;

    if ((c->type == DL_CMD_GLYPH || c->type == DL_CMD_IMAGE) &&
        (c->uv.w <= 0 || c->uv.h <= 0))
      continue;
    dl_edges w = c->widths;
    if (c->type == DL_CMD_BORDER) {
      if (w.top == 0 && w.right == 0 && w.bottom == 0 && w.left == 0)
        continue; /* nothing to draw */
      if (w.top + w.bottom >= rect.h || w.left + w.right >= rect.w)
        memset(&w, 0, sizeof w); /* no hole left: a plain fill */
    }

    dl_radii r = dl_normalize_radii(c->radii, rect.w, rect.h);
    dl_instance *inst = &out->data[out->count++];
    inst->rect[0] = rect.x;
    inst->rect[1] = rect.y;
    inst->rect[2] = rect.w;
    inst->rect[3] = rect.h;
    put_radii(inst->radii, inst->radii_y, &r);
    inst->widths[0] = w.top;
    inst->widths[1] = w.right;
    inst->widths[2] = w.bottom;
    inst->widths[3] = w.left;
    inst->color = pack(c->color);
    inst->state = state_of(in, out);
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
      inst->widths[0] = (float)c->texture;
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
    v->count = v->state_count = 0;
}

void dl_instances_free(dl_instances *v) {
  if (v == NULL)
    return;
  ui_mem_free(v->data);
  ui_mem_free(v->states);
  memset(v, 0, sizeof *v);
}
