/*
 * css_media.c - media queries, evaluated straight from their tokens: they
 * are few, and looked at only when a sheet or the viewport changes.
 *
 * Results have a third value for features we do not know: "not (unknown)"
 * is unknown too, and a query that ends up unknown does not apply.
 */
#include "css_media.h"

#include "css_calc.h"

#include <string.h>

typedef enum mq { MQ_FALSE, MQ_TRUE, MQ_UNKNOWN, MQ_INVALID } mq;

typedef struct mqp {
  const css_token *t, *e;
  const css_media_env *env;
  int depth;
} mqp;

static void ws(mqp *p) {
  while (p->t < p->e && p->t->type == CSS_TOK_WHITESPACE)
    ++p->t;
}

static int at_ident(mqp *p, const char *lower) {
  ws(p);
  return p->t < p->e && p->t->type == CSS_TOK_IDENT &&
         css_str_ieq(p->t->str, p->t->len, lower);
}

static int take_ident(mqp *p, const char *lower) {
  if (!at_ident(p, lower))
    return 0;
  ++p->t;
  return 1;
}

static int take_delim(mqp *p, uint32_t c) {
  if (p->t >= p->e || p->t->type != CSS_TOK_DELIM || p->t->delim != c)
    return 0;
  ++p->t;
  return 1;
}

static mq mq_not(mq v) {
  return v == MQ_TRUE ? MQ_FALSE : v == MQ_FALSE ? MQ_TRUE : v;
}

static mq mq_and(mq a, mq b) {
  if (a == MQ_INVALID || b == MQ_INVALID)
    return MQ_INVALID;
  if (a == MQ_FALSE || b == MQ_FALSE)
    return MQ_FALSE;
  return a == MQ_TRUE && b == MQ_TRUE ? MQ_TRUE : MQ_UNKNOWN;
}

static mq mq_or(mq a, mq b) { return mq_not(mq_and(mq_not(a), mq_not(b))); }

/* --- features -------------------------------------------------------------- */

/* A comparison value: a length in px, a number, or a ratio. */
typedef struct mval {
  enum { V_NONE, V_LENGTH, V_NUMBER, V_IDENT } kind;
  double v;
  const css_token *ident;
} mval;

static int take_value(mqp *p, mval *out) {
  ws(p);
  if (p->t >= p->e)
    return 0;
  const css_token *t = p->t++;
  uint8_t unit;
  double scale;
  switch (t->type) {
  case CSS_TOK_IDENT:
    out->kind = V_IDENT;
    out->ident = t;
    return 1;
  case CSS_TOK_NUMBER:
    out->kind = V_NUMBER;
    out->v = t->number;
    ws(p);
    if (take_delim(p, '/')) { /* a ratio */
      ws(p);
      if (p->t >= p->e || p->t->type != CSS_TOK_NUMBER || p->t->number <= 0)
        return 0;
      out->v /= (p->t++)->number;
    }
    return 1;
  case CSS_TOK_DIMENSION:
    if (!css_length_unit(t->str, t->len, &unit, &scale))
      return 0;
    out->kind = V_LENGTH;
    out->v = t->number * scale;
    /* font-relative units mean the initial font size here */
    if (unit == CSS_UNIT_EM || unit == CSS_UNIT_REM)
      out->v *= 16;
    else if (unit != CSS_UNIT_PX)
      return 0;
    return 1;
  default:
    return 0;
  }
}

typedef enum { OP_EQ, OP_LT, OP_LE, OP_GT, OP_GE } cmp_op;

static int take_op(mqp *p, cmp_op *op) {
  ws(p);
  if (take_delim(p, '<'))
    *op = take_delim(p, '=') ? OP_LE : OP_LT;
  else if (take_delim(p, '>'))
    *op = take_delim(p, '=') ? OP_GE : OP_GT;
  else if (take_delim(p, '='))
    *op = OP_EQ;
  else
    return 0;
  return 1;
}

static int compare(double a, cmp_op op, double b) {
  const double eps = 1e-4; /* viewports are floats */
  switch (op) {
  case OP_LT: return a < b - eps;
  case OP_LE: return a <= b + eps;
  case OP_GT: return a > b + eps;
  case OP_GE: return a >= b - eps;
  default: return a > b - eps && a < b + eps;
  }
}

/* Features with a size: the value now, and the kind it compares with. */
static int size_feature(const mqp *p, const char *s, size_t len, double *v,
                        int *kind) {
  double w = p->env->width, h = p->env->height;
  if (css_str_ieq(s, len, "width"))
    return *v = w, *kind = V_LENGTH, 1;
  if (css_str_ieq(s, len, "height"))
    return *v = h, *kind = V_LENGTH, 1;
  if (css_str_ieq(s, len, "aspect-ratio"))
    return *v = h > 0 ? w / h : 0, *kind = V_NUMBER, 1;
  return 0;
}

static mq size_compare(const mqp *p, const css_token *name, cmp_op op,
                       const mval *v) {
  double now;
  int kind;
  if (!size_feature(p, name->str, name->len, &now, &kind))
    return MQ_UNKNOWN;
  if (v->kind != (unsigned)kind &&
      !(kind == V_LENGTH && v->kind == V_NUMBER && v->v == 0))
    return MQ_INVALID;
  return compare(now, op, v->v) ? MQ_TRUE : MQ_FALSE;
}

/* Features with a keyword: what this platform answers. */
static const char *keyword_feature(const mqp *p, const css_token *name) {
  const char *s = name->str;
  size_t n = name->len;
  if (css_str_ieq(s, n, "orientation"))
    return p->env->height >= p->env->width ? "portrait" : "landscape";
  if (css_str_ieq(s, n, "prefers-color-scheme"))
    return "light";
  if (css_str_ieq(s, n, "prefers-reduced-motion"))
    return "no-preference";
  if (css_str_ieq(s, n, "hover") || css_str_ieq(s, n, "any-hover"))
    return "hover";
  if (css_str_ieq(s, n, "pointer") || css_str_ieq(s, n, "any-pointer"))
    return "fine";
  return NULL;
}

static cmp_op flip(cmp_op op) {
  return op == OP_LT   ? OP_GT
         : op == OP_LE ? OP_GE
         : op == OP_GT ? OP_LT
         : op == OP_GE ? OP_LE
                       : op;
}

/* What is between the parentheses of a feature. */
static mq feature(mqp *p) {
  mval a, b;
  cmp_op op;
  memset(&a, 0, sizeof a);
  memset(&b, 0, sizeof b);
  if (!take_value(p, &a))
    return MQ_INVALID;
  if (a.kind != V_IDENT) { /* 400px <= width [< 800px] */
    if (!take_op(p, &op) || !take_value(p, &b) || b.kind != V_IDENT)
      return MQ_INVALID;
    mq r = size_compare(p, b.ident, flip(op), &a);
    cmp_op op2;
    if (!take_op(p, &op2))
      return r;
    mval c;
    memset(&c, 0, sizeof c);
    int up = op == OP_LT || op == OP_LE, up2 = op2 == OP_LT || op2 == OP_LE;
    if (op == OP_EQ || op2 == OP_EQ || up != up2 || !take_value(p, &c))
      return MQ_INVALID;
    return mq_and(r, size_compare(p, b.ident, op2, &c));
  }
  const css_token *name = a.ident;
  ws(p);
  if (p->t >= p->e) { /* (hover): has it any value but "none" or 0? */
    double v;
    int kind;
    const char *k = keyword_feature(p, name);
    if (k != NULL)
      return strcmp(k, "no-preference") == 0 ? MQ_FALSE : MQ_TRUE;
    if (size_feature(p, name->str, name->len, &v, &kind))
      return v != 0 ? MQ_TRUE : MQ_FALSE;
    return MQ_UNKNOWN;
  }
  if (p->t->type != CSS_TOK_COLON) { /* width >= 600px */
    if (!take_op(p, &op) || !take_value(p, &b))
      return MQ_INVALID;
    return size_compare(p, name, op, &b);
  }
  ++p->t;
  if (!take_value(p, &b))
    return MQ_INVALID;
  const char *k = keyword_feature(p, name);
  if (k != NULL)
    return b.kind != V_IDENT ? MQ_INVALID
           : css_str_ieq(b.ident->str, b.ident->len, k) ? MQ_TRUE
                                                        : MQ_FALSE;
  css_token base = *name;
  op = OP_EQ;
  if (name->len > 4) {
    css_token prefix = *name;
    prefix.len = 4;
    if (css_str_ieq(prefix.str, 4, "min-"))
      op = OP_GE;
    else if (css_str_ieq(prefix.str, 4, "max-"))
      op = OP_LE;
    if (op != OP_EQ) {
      base.str += 4;
      base.len -= 4;
    }
  }
  return size_compare(p, &base, op, &b);
}

/* --- conditions ------------------------------------------------------------ */

static mq condition(mqp *p, int allow_or);

/* The closer of the '(' or function at t. */
static const css_token *closer(const css_token *t, const css_token *e) {
  int depth = 0;
  for (; t < e; ++t) {
    if (t->type == CSS_TOK_LPAREN || t->type == CSS_TOK_FUNCTION)
      ++depth;
    else if (t->type == CSS_TOK_RPAREN && --depth == 0)
      return t;
  }
  return NULL;
}

static mq in_parens(mqp *p) {
  ws(p);
  if (p->t >= p->e ||
      (p->t->type != CSS_TOK_LPAREN && p->t->type != CSS_TOK_FUNCTION))
    return MQ_INVALID;
  const css_token *close = closer(p->t, p->e);
  if (close == NULL)
    return MQ_INVALID;
  mqp in = {p->t + 1, close, p->env, p->depth + 1};
  int function = p->t->type == CSS_TOK_FUNCTION;
  p->t = close + 1;
  if (function || in.depth > 16)
    return MQ_UNKNOWN;
  ws(&in);
  mq r = in.t < in.e && (in.t->type == CSS_TOK_LPAREN ||
                         in.t->type == CSS_TOK_FUNCTION || at_ident(&in, "not"))
             ? condition(&in, 1)
             : feature(&in);
  ws(&in);
  return in.t == in.e || r == MQ_UNKNOWN ? r : MQ_INVALID;
}

/* not X | X and Y and ... | X or Y or ... */
static mq condition(mqp *p, int allow_or) {
  if (take_ident(p, "not"))
    return mq_not(in_parens(p));
  mq r = in_parens(p);
  if (at_ident(p, "and")) {
    while (take_ident(p, "and"))
      r = mq_and(r, in_parens(p));
  } else if (allow_or && at_ident(p, "or")) {
    while (take_ident(p, "or"))
      r = mq_or(r, in_parens(p));
  }
  return r;
}

static mq query(mqp *p) {
  ws(p);
  if (p->t >= p->e)
    return MQ_INVALID;
  const css_token *start = p->t;
  int negate = take_ident(p, "not");
  if (!negate)
    take_ident(p, "only");
  ws(p);
  mq r;
  if (p->t < p->e && p->t->type == CSS_TOK_IDENT) {
    if (at_ident(p, "and") || at_ident(p, "or"))
      return MQ_INVALID;
    r = at_ident(p, "all") || at_ident(p, "screen") ? MQ_TRUE : MQ_FALSE;
    ++p->t;
    if (take_ident(p, "and"))
      r = mq_and(r, condition(p, 0));
    if (negate)
      r = mq_not(r);
  } else {
    p->t = start;
    r = condition(p, 1);
  }
  ws(p);
  return p->t == p->e ? r : MQ_INVALID;
}

int css_media_matches(const css_token *b, const css_token *e,
                      const css_media_env *env, int *invalid) {
  if (invalid != NULL)
    *invalid = 0;
  while (b < e && b->type == CSS_TOK_WHITESPACE)
    ++b;
  if (b == e)
    return 1; /* @media { ... }: always */
  int any = 0;
  while (b <= e) {
    const css_token *q = b;
    int depth = 0;
    for (; q < e && !(depth == 0 && q->type == CSS_TOK_COMMA); ++q)
      depth += q->type == CSS_TOK_LPAREN || q->type == CSS_TOK_FUNCTION ? 1
               : q->type == CSS_TOK_RPAREN                              ? -1
                                                                        : 0;
    mqp p = {b, q, env, 0};
    mq r = query(&p);
    any |= r == MQ_TRUE;
    if (r == MQ_INVALID && invalid != NULL)
      *invalid = 1;
    b = q + 1;
  }
  return any;
}
