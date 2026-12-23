/*
 * css_calc.c - math functions: parsing with constant folding, and the
 * evaluation of what is left once the percentage base is known.
 */
#include "css_calc.h"

#include <math.h>
#include <string.h>

#define MAX_DEPTH 32
/* A long sum is as deep as it has terms, and is walked by recursion. */
#define MAX_NODES 1024

int css_length_unit(const char *name, size_t len, uint8_t *unit,
                    double *scale) {
  static const struct {
    const char *name;
    uint8_t unit;
    double scale; /* to px for absolute units */
  } units[] = {
      {"px", CSS_UNIT_PX, 1},          {"em", CSS_UNIT_EM, 1},
      {"rem", CSS_UNIT_REM, 1},        {"ex", CSS_UNIT_EX, 1},
      {"ch", CSS_UNIT_CH, 1},          {"vw", CSS_UNIT_VW, 1},
      {"vh", CSS_UNIT_VH, 1},          {"vmin", CSS_UNIT_VMIN, 1},
      {"vmax", CSS_UNIT_VMAX, 1},      {"pt", CSS_UNIT_PX, 96.0 / 72.0},
      {"pc", CSS_UNIT_PX, 16.0},       {"in", CSS_UNIT_PX, 96.0},
      {"cm", CSS_UNIT_PX, 96.0 / 2.54}, {"mm", CSS_UNIT_PX, 96.0 / 25.4},
      {"q", CSS_UNIT_PX, 96.0 / 101.6},
  };
  for (size_t i = 0; i < sizeof units / sizeof units[0]; ++i)
    if (css_str_ieq(name, len, units[i].name)) {
      *unit = units[i].unit;
      *scale = units[i].scale;
      return 1;
    }
  return 0;
}

static const char *const k_unit_names[] = {
    [CSS_UNIT_PX] = "px", [CSS_UNIT_EM] = "em",     [CSS_UNIT_REM] = "rem",
    [CSS_UNIT_EX] = "ex", [CSS_UNIT_CH] = "ch",     [CSS_UNIT_VW] = "vw",
    [CSS_UNIT_VH] = "vh", [CSS_UNIT_VMIN] = "vmin", [CSS_UNIT_VMAX] = "vmax"};

/* --- parsing -------------------------------------------------------------- */

/* A partial result: a plain number (node NULL) or a length-percentage. */
typedef struct term {
  const style_calc *node;
  double num;
} term;

typedef struct mparser {
  const css_token *t, *e;
  css_arena **arena;
  int depth;
  int nodes;
  int nomem;
} mparser;

static int is_math(const css_token *t) {
  return t->type == CSS_TOK_FUNCTION &&
         (css_str_ieq(t->str, t->len, "calc") ||
          css_str_ieq(t->str, t->len, "min") ||
          css_str_ieq(t->str, t->len, "max") ||
          css_str_ieq(t->str, t->len, "clamp"));
}

static int skip_ws(mparser *p) {
  int any = 0;
  while (p->t < p->e && p->t->type == CSS_TOK_WHITESPACE)
    ++p->t, any = 1;
  return any;
}

/* NULL when out of memory (then p->nomem is set) or too much of it. */
static const style_calc *mknode(mparser *p, calc_op op, uint8_t unit,
                                double value, const style_calc *a,
                                const style_calc *b) {
  if (++p->nodes > MAX_NODES || !isfinite((float)value))
    return NULL;
  style_calc *c = css_arena_alloc(p->arena, sizeof *c);
  if (c == NULL) {
    p->nomem = 1;
    return NULL;
  }
  memset(c, 0, sizeof *c);
  c->op = (uint8_t)op;
  c->unit = unit;
  c->value = (float)value;
  c->a = a;
  c->b = b;
  return c;
}

static int is_leaf(const style_calc *c) { return c->op <= CALC_PERCENT; }

static int same_leaf(const style_calc *a, const style_calc *b) {
  return is_leaf(a) && a->op == b->op && a->unit == b->unit;
}

static const style_calc *scale(mparser *p, const style_calc *c, double by) {
  if (is_leaf(c))
    return mknode(p, (calc_op)c->op, c->unit, c->value * by, NULL, NULL);
  return mknode(p, CALC_MUL, 0, by, c, NULL);
}

/* ADD, MIN or MAX of two terms of one type. (Percentage bases are never
 * negative, so percentages compare like their numbers.) */
static int combine(mparser *p, calc_op op, term a, term b, term *out) {
  if ((a.node == NULL) != (b.node == NULL))
    return 0; /* a number and a length do not mix */
  out->node = NULL;
  out->num = 0;
  double x = a.node ? a.node->value : a.num, y = b.node ? b.node->value : b.num;
  double folded = op == CALC_ADD   ? x + y
                  : op == CALC_MIN ? (y < x ? y : x)
                                   : (y > x ? y : x);
  if (a.node == NULL) {
    out->num = folded;
    return 1;
  }
  out->node = same_leaf(a.node, b.node)
                  ? mknode(p, (calc_op)a.node->op, a.node->unit, folded, NULL,
                           NULL)
                  : mknode(p, op, 0, 0, a.node, b.node);
  return out->node != NULL;
}

static int parse_sum(mparser *p, term *out);

/* The arguments of the function at p->t, up to and past its ')'. */
static int parse_function(mparser *p, term *out) {
  const css_token *f = p->t++;
  term arg[3], acc = {NULL, 0};
  int n = 0;
  int is_min = css_str_ieq(f->str, f->len, "min");
  int is_max = css_str_ieq(f->str, f->len, "max");
  int is_clamp = css_str_ieq(f->str, f->len, "clamp");
  for (;;) {
    term v;
    if (!parse_sum(p, &v))
      return 0;
    if (n < 3)
      arg[n] = v;
    if (n == 0)
      acc = v;
    else if ((is_min || is_max) &&
             !combine(p, is_min ? CALC_MIN : CALC_MAX, acc, v, &acc))
      return 0;
    ++n;
    if (p->t == p->e) /* unclosed at the end: allowed */
      break;
    if (p->t->type == CSS_TOK_RPAREN) {
      ++p->t;
      break;
    }
    if (p->t->type != CSS_TOK_COMMA)
      return 0;
    ++p->t;
  }
  if (is_clamp) /* max(lo, min(v, hi)) */
    return n == 3 && combine(p, CALC_MIN, arg[1], arg[2], &acc) &&
           combine(p, CALC_MAX, arg[0], acc, out);
  if (!is_min && !is_max && n != 1)
    return 0;
  *out = acc;
  return 1;
}

static int parse_value(mparser *p, term *out) {
  skip_ws(p);
  out->node = NULL;
  out->num = 0;
  if (p->t >= p->e)
    return 0;
  const css_token *t = p->t;
  uint8_t unit;
  double factor;
  switch (t->type) {
  case CSS_TOK_NUMBER:
    out->num = t->number;
    ++p->t;
    return 1;
  case CSS_TOK_PERCENTAGE:
    ++p->t;
    out->node = mknode(p, CALC_PERCENT, 0, t->number, NULL, NULL);
    return out->node != NULL;
  case CSS_TOK_DIMENSION:
    if (!css_length_unit(t->str, t->len, &unit, &factor))
      return 0;
    ++p->t;
    out->node = mknode(p, CALC_LENGTH, unit, t->number * factor, NULL, NULL);
    return out->node != NULL;
  case CSS_TOK_LPAREN:
  case CSS_TOK_FUNCTION: {
    if (t->type == CSS_TOK_FUNCTION && !is_math(t))
      return 0;
    if (++p->depth > MAX_DEPTH)
      return 0;
    int ok;
    if (t->type == CSS_TOK_FUNCTION) {
      ok = parse_function(p, out);
    } else {
      ++p->t;
      ok = parse_sum(p, out) &&
           (p->t == p->e || (p->t++)->type == CSS_TOK_RPAREN);
    }
    --p->depth;
    return ok;
  }
  default:
    return 0;
  }
}

static int parse_product(mparser *p, term *out) {
  if (!parse_value(p, out))
    return 0;
  for (;;) {
    const css_token *back = p->t;
    skip_ws(p);
    if (p->t >= p->e || p->t->type != CSS_TOK_DELIM ||
        (p->t->delim != '*' && p->t->delim != '/')) {
      p->t = back; /* '+' needs to see the space before it */
      return 1;
    }
    int div = (p->t++)->delim == '/';
    term r;
    if (!parse_value(p, &r))
      return 0;
    if (div) {
      if (r.node != NULL || r.num == 0)
        return 0;
      r.num = 1 / r.num;
    }
    if (out->node != NULL && r.node != NULL)
      return 0; /* length * length */
    if (out->node == NULL && r.node == NULL) {
      out->num *= r.num;
      continue;
    }
    double by = out->node ? r.num : out->num;
    out->node = scale(p, out->node ? out->node : r.node, by);
    if (out->node == NULL)
      return 0;
  }
}

static int parse_sum(mparser *p, term *out) {
  if (!parse_product(p, out))
    return 0;
  for (;;) {
    int space = skip_ws(p);
    if (p->t >= p->e || p->t->type != CSS_TOK_DELIM ||
        (p->t->delim != '+' && p->t->delim != '-'))
      return 1;
    int minus = (p->t++)->delim == '-';
    if (!space || p->t >= p->e || p->t->type != CSS_TOK_WHITESPACE)
      return 0; /* the operators need spaces around them */
    term r;
    if (!parse_product(p, &r))
      return 0;
    if (minus) {
      r.num = -r.num;
      if (r.node != NULL && (r.node = scale(p, r.node, -1)) == NULL)
        return 0;
    }
    if (!combine(p, CALC_ADD, *out, r, out))
      return 0;
  }
}

int css_has_math(const css_token *b, const css_token *e) {
  for (; b < e; ++b)
    if (is_math(b))
      return 1;
  return 0;
}

css_fold css_fold_math(const css_token *b, const css_token *e, css_token *out,
                       size_t *n, css_arena **arena) {
  *n = 0;
  while (b < e) {
    if (!is_math(b)) {
      out[(*n)++] = *b++;
      continue;
    }
    mparser p = {b, e, arena, 0, 0, 0};
    term r;
    int ok = parse_function(&p, &r);
    if (p.nomem)
      return CSS_FOLD_NOMEM;
    if (!ok)
      return CSS_FOLD_INVALID;
    css_token t = *b; /* keeps the position */
    t.str = NULL;
    t.len = 0;
    t.calc = 1;
    if (r.node == NULL) {
      if (!isfinite(r.num))
        return CSS_FOLD_INVALID;
      t.type = CSS_TOK_NUMBER;
      t.number = r.num;
      t.is_integer = r.num == floor(r.num);
    } else if (r.node->op == CALC_PERCENT) {
      t.type = CSS_TOK_PERCENTAGE;
      t.number = r.node->value;
    } else if (r.node->op == CALC_LENGTH) {
      t.type = CSS_TOK_DIMENSION;
      t.number = r.node->value;
      t.str = k_unit_names[r.node->unit];
      t.len = strlen(t.str);
    } else {
      t.type = CSS_TOK_CALC;
      t.math = r.node;
    }
    out[(*n)++] = t;
    b = p.t;
  }
  return CSS_FOLD_OK;
}

/* --- evaluation ----------------------------------------------------------- */

int css_calc_has_percent(const style_calc *c) {
  return c != NULL && (c->op == CALC_PERCENT || css_calc_has_percent(c->a) ||
                       css_calc_has_percent(c->b));
}

/* Of a computed expression: every length is in px. */
static float eval(const style_calc *c, float base) {
  float a, b;
  switch ((calc_op)c->op) {
  case CALC_LENGTH:
    return c->value;
  case CALC_PERCENT:
    return c->value * base / 100.0f;
  case CALC_MUL:
    return eval(c->a, base) * c->value;
  default:
    a = eval(c->a, base);
    b = eval(c->b, base);
    return c->op == CALC_ADD   ? a + b
           : c->op == CALC_MIN ? (b < a ? b : a)
                               : (b > a ? b : a);
  }
}

float css_px_limit(float px) {
  return px > CSS_MAX_PX    ? CSS_MAX_PX
         : px >= -CSS_MAX_PX ? px
         : px < -CSS_MAX_PX  ? -CSS_MAX_PX
                             : 0; /* not a number */
}

float style_length_px(style_length l, float percent_base) {
  switch ((style_unit)l.unit) {
  case STYLE_UNIT_PX:
    return l.value;
  case STYLE_UNIT_PERCENT:
    return css_px_limit(l.value * percent_base / 100.0f);
  case STYLE_UNIT_CALC:
    return css_px_limit(eval(l.calc, percent_base));
  default:
    return 0;
  }
}
