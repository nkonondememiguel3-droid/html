/*
 * css_effects.c - see css_effects.h.
 */
#include "ui_mem.h"
#include "css_effects.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

_Static_assert(CSS_PROP_COUNT <= CSS_MASK_WORDS * 32, "a bit per property");

/* --- token helpers --------------------------------------------------------- */

typedef struct range {
  const css_token *b, *e;
} range;

static void trim(range *r) {
  while (r->b < r->e && r->b->type == CSS_TOK_WHITESPACE)
    ++r->b;
  while (r->e > r->b && r->e[-1].type == CSS_TOK_WHITESPACE)
    --r->e;
}

/* Past the component at t: a token, or a function with its arguments. */
static const css_token *after(const css_token *t, const css_token *e) {
  int depth = 0;
  do {
    if (t->type == CSS_TOK_FUNCTION || t->type == CSS_TOK_LPAREN)
      ++depth;
    else if (t->type == CSS_TOK_RPAREN)
      --depth;
    ++t;
  } while (t < e && depth > 0);
  return t;
}

/* Cuts the next item off a comma-separated list. */
static int next_item(range *list, range *item) {
  if (list->b > list->e)
    return 0;
  const css_token *t = list->b;
  while (t < list->e && t->type != CSS_TOK_COMMA)
    t = after(t, list->e);
  item->b = list->b;
  item->e = t;
  trim(item);
  list->b = t + 1; /* one past the end when done */
  return 1;
}

static int next_comp(range *r, range *comp) {
  trim(r);
  if (r->b >= r->e)
    return 0;
  comp->b = r->b;
  comp->e = r->b = after(r->b, r->e);
  return 1;
}

static int is_word(const range *c, const char *lower) {
  return c->e - c->b == 1 && c->b->type == CSS_TOK_IDENT &&
         css_str_ieq(c->b->str, c->b->len, lower);
}

static css_value keyword(uint16_t ident) {
  css_value v;
  memset(&v, 0, sizeof v);
  v.kind = CSS_V_KEYWORD;
  v.ident = ident;
  return v;
}

int css_effect_prop(css_prop prop) {
  return prop >= CSS_PROP_BOX_SHADOW && prop <= CSS_PROP_TRANSITION_DELAY;
}

/* Copies `n` items into the arena as a value. */
static css_effect_result finish_items(const void *items, size_t size,
                                      uint32_t n, css_value *v,
                                      css_arena **arena) {
  css_items *l = css_arena_alloc(arena, sizeof *l);
  void *copy = css_arena_alloc(arena, size * n);
  if (l == NULL || copy == NULL)
    return CSS_EFFECT_NOMEM;
  memcpy(copy, items, size * n);
  l->items = copy;
  l->n = n;
  memset(v, 0, sizeof *v);
  v->kind = CSS_V_ITEMS;
  v->items = l;
  return CSS_EFFECT_OK;
}

/* --- box-shadow ------------------------------------------------------------- */

#define MAX_SHADOWS 16

static int one_shadow(range item, css_shadow *s) {
  int nlen = 0, have_color = 0, closed = 0;
  memset(s, 0, sizeof *s);
  s->color.kind = CSS_V_CURRENT_COLOR;
  for (int i = 0; i < 4; ++i)
    s->len[i].kind = CSS_V_LENGTH; /* 0px */
  range c;
  while (next_comp(&item, &c)) {
    css_value v;
    if (is_word(&c, "inset") && !s->inset) {
      s->inset = 1;
      closed = nlen > 0;
    } else if (c.e - c.b == 1 && nlen < 4 && !closed &&
               css_parse_length_any(c.b, &v)) {
      /* a blur below 0 is an error (math is raised to 0) */
      if (nlen == 2 && v.kind == CSS_V_LENGTH && v.number < 0) {
        if (!c.b->calc)
          return 0;
        v.number = 0;
      }
      if (nlen == 2 && v.kind == CSS_V_CALC)
        v.unit = 1;
      s->len[nlen++] = v;
    } else if (!have_color) {
      if (is_word(&c, "currentcolor"))
        s->color.kind = CSS_V_CURRENT_COLOR;
      else if (css_parse_color(c.b, c.e, &s->color.rgba))
        s->color.kind = CSS_V_COLOR;
      else
        return 0;
      have_color = 1;
      closed = nlen > 0;
    } else {
      return 0;
    }
  }
  return nlen >= 2;
}

static css_effect_result parse_shadows(range list, css_value *v,
                                       css_arena **arena) {
  css_shadow s[MAX_SHADOWS];
  uint32_t n = 0;
  range item;
  if (is_word(&list, "none")) {
    *v = keyword(CSS_KW_NONE);
    return CSS_EFFECT_OK;
  }
  while (next_item(&list, &item))
    if (n == MAX_SHADOWS || !one_shadow(item, &s[n++]))
      return CSS_EFFECT_INVALID;
  return finish_items(s, sizeof *s, n, v, arena);
}

/* --- content ------------------------------------------------------------------ */

static css_effect_result parse_content(range r, css_value *v,
                                       css_arena **arena) {
  css_content_part part[16];
  uint32_t n = 0;
  range c;
  if (is_word(&r, "none") || is_word(&r, "normal")) {
    *v = keyword(CSS_KW_NONE);
    return CSS_EFFECT_OK;
  }
  while (next_comp(&r, &c)) {
    const css_token *t = c.b;
    const char *s = NULL;
    size_t len = 0;
    if (n == sizeof part / sizeof part[0])
      return CSS_EFFECT_INVALID;
    memset(&part[n], 0, sizeof part[n]);
    if (t->type == CSS_TOK_STRING) {
      s = t->str;
      len = t->len;
    } else if (is_word(&c, "open-quote")) {
      s = "\xE2\x80\x9C";
      len = 3;
    } else if (is_word(&c, "close-quote")) {
      s = "\xE2\x80\x9D";
      len = 3;
    } else if (t->type == CSS_TOK_FUNCTION &&
               css_str_ieq(t->str, t->len, "attr")) {
      range in = {t + 1, c.e - (c.e[-1].type == CSS_TOK_RPAREN)};
      trim(&in);
      if (in.e - in.b != 1 || in.b->type != CSS_TOK_IDENT)
        return CSS_EFFECT_INVALID;
      s = in.b->str;
      len = in.b->len;
      part[n].attr = 1;
    } else {
      return CSS_EFFECT_INVALID;
    }
    part[n].str = css_arena_strdup(arena, s, len);
    if (part[n++].str == NULL)
      return CSS_EFFECT_NOMEM;
  }
  return finish_items(part, sizeof *part, n, v, arena);
}

/* --- transition-* --------------------------------------------------------------- */

#define MAX_TRANSITIONS 32

static int read_time(const range *c, float *ms, int negative) {
  const css_token *t = c->b;
  if (c->e - c->b != 1 || t->type != CSS_TOK_DIMENSION)
    return 0;
  if (css_str_ieq(t->str, t->len, "s"))
    *ms = (float)(t->number * 1000);
  else if (css_str_ieq(t->str, t->len, "ms"))
    *ms = (float)t->number;
  else
    return 0;
  return negative || *ms >= 0;
}

static void curve(css_transition_item *i, float x1, float y1, float x2,
                  float y2) {
  i->x1 = x1;
  i->y1 = y1;
  i->x2 = x2;
  i->y2 = y2;
}

static int read_steps(range in, css_transition_item *i) {
  range arg;
  if (!next_item(&in, &arg) || arg.e - arg.b != 1 ||
      arg.b->type != CSS_TOK_NUMBER || !arg.b->is_integer ||
      arg.b->number < 1 || arg.b->number > 10000)
    return 0;
  i->steps = (int)arg.b->number;
  i->jump_end = 1;
  if (next_item(&in, &arg)) {
    if (is_word(&arg, "start") || is_word(&arg, "jump-start")) {
      i->jump_start = 1;
      i->jump_end = 0;
    } else if (is_word(&arg, "jump-both")) {
      i->jump_start = 1;
    } else if (is_word(&arg, "jump-none")) {
      i->jump_end = 0;
      if (i->steps < 2)
        return 0;
    } else if (!is_word(&arg, "end") && !is_word(&arg, "jump-end")) {
      return 0;
    }
  }
  return !next_item(&in, &arg);
}

static int read_timing(const range *c, css_transition_item *i) {
  static const struct {
    const char *name;
    float p[4];
  } named[] = {{"ease", {0.25f, 0.1f, 0.25f, 1}},
               {"linear", {0, 0, 1, 1}},
               {"ease-in", {0.42f, 0, 1, 1}},
               {"ease-out", {0, 0, 0.58f, 1}},
               {"ease-in-out", {0.42f, 0, 0.58f, 1}}};
  for (size_t k = 0; k < sizeof named / sizeof named[0]; ++k)
    if (is_word(c, named[k].name)) {
      const float *p = named[k].p;
      curve(i, p[0], p[1], p[2], p[3]);
      return 1;
    }
  if (is_word(c, "step-start") || is_word(c, "step-end")) {
    i->steps = 1;
    i->jump_start = (uint8_t)is_word(c, "step-start");
    i->jump_end = !i->jump_start;
    return 1;
  }
  if (c->b->type != CSS_TOK_FUNCTION || c->e[-1].type != CSS_TOK_RPAREN)
    return 0;
  range in = {c->b + 1, c->e - 1};
  if (css_str_ieq(c->b->str, c->b->len, "steps"))
    return read_steps(in, i);
  if (!css_str_ieq(c->b->str, c->b->len, "cubic-bezier"))
    return 0;
  float p[4];
  range arg;
  for (int k = 0; k < 4; ++k) {
    if (!next_item(&in, &arg) || arg.e - arg.b != 1 ||
        arg.b->type != CSS_TOK_NUMBER)
      return 0;
    p[k] = (float)arg.b->number;
  }
  if (next_item(&in, &arg) || p[0] < 0 || p[0] > 1 || p[2] < 0 || p[2] > 1)
    return 0;
  curve(i, p[0], p[1], p[2], p[3]);
  return 1;
}

static int read_property(const range *c, css_transition_item *i) {
  if (c->e - c->b != 1 || c->b->type != CSS_TOK_IDENT)
    return 0;
  css_property_mask(c->b->str, c->b->len, i->mask);
  return 1; /* unknown names are fine: they match nothing */
}

static css_effect_result finish_list(const css_transition_item *item,
                                     uint32_t n, css_value *v,
                                     css_arena **arena) {
  size_t size = n * sizeof *item;
  struct style_transition_list *l =
      css_arena_alloc(arena, sizeof *l + size);
  if (l == NULL)
    return CSS_EFFECT_NOMEM;
  memset(l, 0, sizeof *l);
  l->n = n;
  memcpy(l->item, item, size);
  memset(v, 0, sizeof *v);
  v->kind = CSS_V_TRANSITION;
  v->transition = l;
  return CSS_EFFECT_OK;
}

static css_effect_result parse_transition(css_prop prop, range list,
                                          css_value *v, css_arena **arena) {
  css_transition_item item[MAX_TRANSITIONS];
  uint32_t n = 0;
  range c;
  memset(item, 0, sizeof item);
  if (prop == CSS_PROP_TRANSITION_PROPERTY && is_word(&list, "none")) {
    *v = keyword(CSS_KW_NONE);
    return CSS_EFFECT_OK;
  }
  while (next_item(&list, &c)) {
    if (n == MAX_TRANSITIONS || c.b >= c.e)
      return CSS_EFFECT_INVALID;
    css_transition_item *i = &item[n++];
    int ok = prop == CSS_PROP_TRANSITION_PROPERTY
                 ? !is_word(&c, "none") && read_property(&c, i)
             : prop == CSS_PROP_TRANSITION_TIMING_FUNCTION
                 ? read_timing(&c, i)
                 : read_time(&c, &i->ms, prop == CSS_PROP_TRANSITION_DELAY);
    if (!ok)
      return CSS_EFFECT_INVALID;
  }
  return finish_list(item, n, v, arena);
}

css_effect_result css_transition_expand(const css_token *b,
                                        const css_token *e, css_value v[4],
                                        css_arena **arena) {
  css_transition_item prop[MAX_TRANSITIONS], dur[MAX_TRANSITIONS],
      timing[MAX_TRANSITIONS], delay[MAX_TRANSITIONS];
  memset(prop, 0, sizeof prop);
  memset(dur, 0, sizeof dur);
  memset(timing, 0, sizeof timing);
  memset(delay, 0, sizeof delay);
  range list = {b, e}, item, c;
  uint32_t n = 0;
  int none = 0;
  while (next_item(&list, &item)) {
    if (n == MAX_TRANSITIONS || item.b >= item.e)
      return CSS_EFFECT_INVALID;
    int times = 0, have_prop = 0, have_timing = 0;
    css_property_mask("all", 3, prop[n].mask);
    curve(&timing[n], 0.25f, 0.1f, 0.25f, 1);
    while (next_comp(&item, &c)) {
      if (times < 2 && read_time(&c, times ? &delay[n].ms : &dur[n].ms, times)) {
        ++times;
      } else if (!have_timing && read_timing(&c, &timing[n])) {
        have_timing = 1;
      } else if (!have_prop && is_word(&c, "none")) {
        have_prop = none = 1;
      } else if (!have_prop) {
        memset(prop[n].mask, 0, sizeof prop[n].mask);
        if (!read_property(&c, &prop[n]))
          return CSS_EFFECT_INVALID;
        have_prop = 1;
      } else {
        return CSS_EFFECT_INVALID;
      }
    }
    ++n;
  }
  if (none && n > 1)
    return CSS_EFFECT_INVALID;
  css_effect_result r = CSS_EFFECT_OK;
  if (none)
    v[0] = keyword(CSS_KW_NONE);
  else
    r = finish_list(prop, n, &v[0], arena);
  if (r == CSS_EFFECT_OK)
    r = finish_list(dur, n, &v[1], arena);
  if (r == CSS_EFFECT_OK)
    r = finish_list(timing, n, &v[2], arena);
  if (r == CSS_EFFECT_OK)
    r = finish_list(delay, n, &v[3], arena);
  return r;
}

css_effect_result css_effect_parse(css_prop prop, const css_token *b,
                                   const css_token *e, css_value *v,
                                   css_arena **arena) {
  range r = {b, e};
  switch (prop) {
  case CSS_PROP_BOX_SHADOW:
    return parse_shadows(r, v, arena);
  case CSS_PROP_CONTENT:
    return parse_content(r, v, arena);
  default:
    return parse_transition(prop, r, v, arena);
  }
}

/* --- what can change gradually ------------------------------------------------ */

typedef enum { A_COLOR, A_FLOAT, A_LENGTH, A_SHADOW } anim_kind;

static const struct field {
  uint8_t prop, kind;
  uint16_t offset;
} k_fields[] = {
#define F(p, k, m) {CSS_PROP_##p, k, offsetof(style_computed, m)}
#define F4(p, k, m)                                                            \
  {CSS_PROP_##p, k, offsetof(style_computed, m[0])},                           \
      {CSS_PROP_##p + 1, k, offsetof(style_computed, m[1])},                   \
      {CSS_PROP_##p + 2, k, offsetof(style_computed, m[2])},                   \
      {CSS_PROP_##p + 3, k, offsetof(style_computed, m[3])}
    F(COLOR, A_COLOR, color),
    F(BACKGROUND_COLOR, A_COLOR, background_color),
    F4(BORDER_TOP_COLOR, A_COLOR, border_color),
    F(OPACITY, A_FLOAT, opacity),
    F(BOX_SHADOW, A_SHADOW, box_shadow),
    F(WIDTH, A_LENGTH, width),
    F(HEIGHT, A_LENGTH, height),
    F(MIN_WIDTH, A_LENGTH, min_width),
    F(MIN_HEIGHT, A_LENGTH, min_height),
    F(MAX_WIDTH, A_LENGTH, max_width),
    F(MAX_HEIGHT, A_LENGTH, max_height),
    F4(MARGIN_TOP, A_LENGTH, margin),
    F4(PADDING_TOP, A_LENGTH, padding),
    F4(TOP, A_LENGTH, inset),
    F4(BORDER_TOP_WIDTH, A_FLOAT, border_width),
    F4(BORDER_TOP_LEFT_RADIUS, A_LENGTH, border_radius),
    F(ROW_GAP, A_LENGTH, row_gap),
    F(COLUMN_GAP, A_LENGTH, column_gap),
    F(FLEX_GROW, A_FLOAT, flex_grow),
    F(FLEX_SHRINK, A_FLOAT, flex_shrink),
    F(FLEX_BASIS, A_LENGTH, flex_basis),
    F(FONT_SIZE, A_FLOAT, font_size),
    F(LINE_HEIGHT, A_LENGTH, line_height),
    F(LETTER_SPACING, A_FLOAT, letter_spacing),
#undef F
#undef F4
};
#define NFIELDS (sizeof k_fields / sizeof k_fields[0])

#define ANIM_SHADOWS 4 /* longer lists change at once */

typedef struct shadow_list {
  uint32_t n; /* > ANIM_SHADOWS: too many */
  style_shadow s[ANIM_SHADOWS];
} shadow_list;

typedef union aval {
  style_color color;
  float f;
  style_length len;
  shadow_list sh;
} aval;

static void get(const style_computed *c, const struct field *f, aval *v) {
  const char *p = (const char *)c + f->offset;
  memset(v, 0, sizeof *v);
  switch ((anim_kind)f->kind) {
  case A_COLOR: v->color = *(const style_color *)p; break;
  case A_FLOAT: v->f = *(const float *)(const void *)p; break;
  case A_LENGTH: v->len = *(const style_length *)(const void *)p; break;
  case A_SHADOW: {
    const style_shadows *s = c->box_shadow;
    v->sh.n = s != NULL ? s->n : 0;
    for (uint32_t i = 0; i < v->sh.n && i < ANIM_SHADOWS; ++i)
      v->sh.s[i] = s->items[i];
    break;
  }
  }
}

static int set(style_computed *c, const struct field *f, const aval *v,
               css_keep_fn keep, void *ud) {
  char *p = (char *)c + f->offset;
  switch ((anim_kind)f->kind) {
  case A_COLOR: *(style_color *)p = v->color; break;
  case A_FLOAT: *(float *)(void *)p = v->f; break;
  case A_LENGTH: *(style_length *)(void *)p = v->len; break;
  case A_SHADOW: {
    style_shadows s;
    memset(&s, 0, sizeof s);
    s.n = v->sh.n;
    c->box_shadow = NULL;
    if (s.n > 0) {
      s.items = keep(ud, v->sh.s, s.n * sizeof *s.items);
      if (s.items == NULL || (c->box_shadow = keep(ud, &s, sizeof s)) == NULL)
        return 0;
    }
    break;
  }
  }
  return 1;
}

static int same_color(style_color a, style_color b) {
  return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

static int same_shadow(const style_shadow *a, const style_shadow *b) {
  return a->x == b->x && a->y == b->y && a->blur == b->blur &&
         a->spread == b->spread && a->inset == b->inset &&
         same_color(a->color, b->color);
}

static int same(anim_kind k, const aval *a, const aval *b) {
  switch (k) {
  case A_COLOR: return same_color(a->color, b->color);
  case A_FLOAT: return a->f == b->f;
  case A_LENGTH:
    return a->len.unit == b->len.unit && a->len.value == b->len.value &&
           a->len.calc == b->len.calc;
  case A_SHADOW:
    if (a->sh.n != b->sh.n)
      return 0;
    for (uint32_t i = 0; i < a->sh.n && i < ANIM_SHADOWS; ++i)
      if (!same_shadow(&a->sh.s[i], &b->sh.s[i]))
        return 0;
    return 1;
  }
  return 1;
}

/* Brings two values into a form with steps between them; 0: there is
 * none. */
static int match(anim_kind k, aval *a, aval *b) {
  if (k == A_LENGTH) {
    style_length *x = &a->len, *y = &b->len;
    /* 0px is 0% */
    if (x->unit == STYLE_UNIT_PX && x->value == 0 &&
        y->unit == STYLE_UNIT_PERCENT)
      x->unit = y->unit;
    if (y->unit == STYLE_UNIT_PX && y->value == 0 &&
        x->unit == STYLE_UNIT_PERCENT)
      y->unit = x->unit;
    return x->unit == y->unit &&
           (x->unit == STYLE_UNIT_PX || x->unit == STYLE_UNIT_PERCENT ||
            x->unit == STYLE_UNIT_NUMBER);
  }
  if (k == A_SHADOW) {
    if (a->sh.n > ANIM_SHADOWS || b->sh.n > ANIM_SHADOWS)
      return 0;
    while (a->sh.n < b->sh.n) /* the missing ones are clear and flat */
      a->sh.s[a->sh.n].inset = b->sh.s[a->sh.n].inset, ++a->sh.n;
    while (b->sh.n < a->sh.n)
      b->sh.s[b->sh.n].inset = a->sh.s[b->sh.n].inset, ++b->sh.n;
    for (uint32_t i = 0; i < a->sh.n; ++i)
      if (a->sh.s[i].inset != b->sh.s[i].inset)
        return 0;
  }
  return 1;
}

static float lerp(float a, float b, float t) { return a + (b - a) * t; }

static uint8_t byte(float v) {
  return (uint8_t)(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5f);
}

/* With the colour weighted by alpha, so that fading to transparent does
 * not go through grey. */
static style_color mix_color(style_color a, style_color b, float t) {
  float alpha = lerp(a.a, b.a, t);
  style_color c = {0, 0, 0, byte(alpha)};
  if (alpha <= 0)
    return c;
  c.r = byte(lerp((float)a.r * a.a, (float)b.r * b.a, t) / alpha);
  c.g = byte(lerp((float)a.g * a.a, (float)b.g * b.a, t) / alpha);
  c.b = byte(lerp((float)a.b * a.a, (float)b.b * b.a, t) / alpha);
  return c;
}

/* Values that cannot be negative stay so when the curve overshoots. */
static int below_zero_ok(css_prop p) {
  return (p >= CSS_PROP_MARGIN_TOP && p <= CSS_PROP_MARGIN_LEFT) ||
         (p >= CSS_PROP_TOP && p <= CSS_PROP_LEFT) ||
         p == CSS_PROP_LETTER_SPACING;
}

static void mix(const struct field *f, const aval *a, const aval *b, float t,
                aval *out) {
  memset(out, 0, sizeof *out);
  int neg = below_zero_ok((css_prop)f->prop);
  switch ((anim_kind)f->kind) {
  case A_COLOR:
    out->color = mix_color(a->color, b->color, t);
    break;
  case A_FLOAT:
    out->f = lerp(a->f, b->f, t);
    if (out->f < 0 && !neg)
      out->f = 0;
    if (f->prop == CSS_PROP_OPACITY && out->f > 1)
      out->f = 1;
    break;
  case A_LENGTH:
    out->len.unit = a->len.unit;
    out->len.value = lerp(a->len.value, b->len.value, t);
    if (out->len.value < 0 && !neg)
      out->len.value = 0;
    break;
  case A_SHADOW:
    out->sh.n = a->sh.n;
    for (uint32_t i = 0; i < a->sh.n; ++i) {
      const style_shadow *x = &a->sh.s[i], *y = &b->sh.s[i];
      style_shadow *o = &out->sh.s[i];
      o->x = lerp(x->x, y->x, t);
      o->y = lerp(x->y, y->y, t);
      o->blur = lerp(x->blur, y->blur, t);
      o->blur = o->blur < 0 ? 0 : o->blur;
      o->spread = lerp(x->spread, y->spread, t);
      o->color = mix_color(x->color, y->color, t);
      o->inset = x->inset;
    }
    break;
  }
}

/* --- running them -------------------------------------------------------------- */

typedef struct running {
  uint16_t field;
  double start; /* ms, the delay not included */
  float ms, delay;
  css_transition_item timing;
  aval from, to;
  /* for turning round halfway: where it would lead back to, and how much of
   * the full way this one goes */
  aval origin;
  float portion;
} running;

struct css_anim {
  uint32_t n, cap;
  running *r;
};

void css_anim_free(css_anim *a) {
  if (a == NULL)
    return;
  ui_mem_free(a->r);
  ui_mem_free(a);
}

static float bezier(float a, float b, float s) {
  float u = 1 - s;
  return 3 * u * u * s * a + 3 * u * s * s * b + s * s * s;
}

/* The timing function: progress for a fraction of the time. */
static float ease(const css_transition_item *i, float x) {
  if (x >= 1)
    return 1;
  if (i->steps > 0) {
    int jumps = i->steps - 1 + i->jump_start + i->jump_end;
    int k = (int)floorf(x * (float)i->steps) + i->jump_start;
    return jumps > 0 ? (float)k / (float)jumps : 1;
  }
  if (x <= 0)
    return 0;
  float lo = 0, hi = 1, s = x;
  for (int k = 0; k < 24; ++k) { /* x grows with s */
    float at = bezier(i->x1, i->x2, s);
    if (fabsf(at - x) < 1e-5f)
      break;
    if (at < x)
      lo = s;
    else
      hi = s;
    s = (lo + hi) / 2;
  }
  return bezier(i->y1, i->y2, s);
}

/* Progress at `now`; *over once the end is reached. */
static float progress(const running *r, double now, int *over) {
  double t = now - r->start - r->delay;
  *over = t >= r->ms;
  if (t < 0)
    return 0;
  return *over ? 1 : ease(&r->timing, (float)(t / r->ms));
}

static const css_transition_item *item_at(const style_transition_list *l,
                                          uint32_t i) {
  return l != NULL && l->n > 0 ? &l->item[i % l->n] : NULL;
}

/* Which entry of the transition lists is for this property: the last. */
static int entry_for(const style_computed *c, css_prop p, uint32_t *entry) {
  const style_transition_list *l = c->transition_property;
  int found = 0;
  for (uint32_t i = 0; l != NULL && i < l->n; ++i)
    if (l->item[i].mask[p / 32] >> (p % 32) & 1) {
      *entry = i;
      found = 1;
    }
  return found;
}

/* Sets r up to go from r->from to `to` as `c` says; 0: at once. */
static int start(running *r, const struct field *f, const style_computed *c,
                 aval *to, const running *old, double now) {
  uint32_t i;
  if (!entry_for(c, (css_prop)f->prop, &i))
    return 0;
  const css_transition_item *dur = item_at(c->transition_duration, i);
  const css_transition_item *del = item_at(c->transition_delay, i);
  const css_transition_item *tim = item_at(c->transition_timing, i);
  r->ms = dur ? dur->ms : 0;
  r->delay = del ? del->ms : 0;
  if (r->ms + r->delay <= 0 || !match((anim_kind)f->kind, &r->from, to))
    return 0;
  if (tim != NULL)
    r->timing = *tim;
  else
    curve(&r->timing, 0.25f, 0.1f, 0.25f, 1);
  r->to = *to;
  r->start = now;
  r->origin = r->from;
  r->portion = 1;
  if (old != NULL && same((anim_kind)f->kind, &old->origin, to)) {
    /* back to where the last one came from: only as long as it got */
    int over;
    float p = progress(old, now, &over) * old->portion + (1 - old->portion);
    p = p < 0 ? 0 : p > 1 ? 1 : p;
    r->ms *= p;
    if (r->delay < 0)
      r->delay *= p;
    r->origin = old->to;
    r->portion = p;
  }
  return 1;
}

int css_anim_update(css_anim **anim, const style_computed *shown,
                    style_computed *c, double now, css_keep_fn keep, void *ud) {
  css_anim *a = *anim;
  if (a == NULL && (c->transition_property == NULL ||
                    c->transition_duration == NULL))
    return 1;
  for (size_t i = 0; i < NFIELDS; ++i) {
    const struct field *f = &k_fields[i];
    anim_kind kind = (anim_kind)f->kind;
    running *r = NULL;
    for (uint32_t k = 0; a != NULL && k < a->n && r == NULL; ++k)
      if (a->r[k].field == i)
        r = &a->r[k];
    aval target, v;
    get(c, f, &target);
    int over = 0;
    running next;
    memset(&next, 0, sizeof next);
    next.field = (uint16_t)i;
    if (r != NULL) {
      float p = progress(r, now, &over);
      mix(f, &r->from, &r->to, p, &next.from);
      aval end = r->to, t = target;
      match(kind, &t, &end); /* 0px may have become 0% */
      if (same(kind, &t, &end)) { /* on its way there already */
        if (over)
          *r = a->r[--a->n];
        else if (!set(c, f, &next.from, keep, ud))
          return 0;
        continue;
      }
    } else {
      get(shown, f, &next.from);
      if (same(kind, &next.from, &target))
        continue;
    }
    if (!start(&next, f, c, &target, r, now)) {
      if (r != NULL)
        *r = a->r[--a->n];
      continue;
    }
    if (r == NULL) {
      if (a == NULL && (a = *anim = ui_mem_calloc(1, sizeof *a)) == NULL)
        return 0;
      if (a->n == a->cap) {
        uint32_t cap = a->cap ? a->cap * 2 : 4;
        running *q = ui_mem_realloc(a->r, cap * sizeof *q);
        if (q == NULL)
          return 0;
        a->r = q;
        a->cap = cap;
      }
      r = &a->r[a->n++];
    }
    *r = next;
    mix(f, &r->from, &r->to, progress(r, now, &over), &v);
    if (!set(c, f, &v, keep, ud))
      return 0;
  }
  if (a != NULL && a->n == 0) {
    css_anim_free(a);
    *anim = NULL;
  }
  return 1;
}
