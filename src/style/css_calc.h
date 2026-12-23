/*
 * css_calc.h - calc(), min(), max() and clamp() (internal).
 *
 * css_fold_math rewrites a declaration's tokens before its value is parsed:
 * a math function that comes down to one number, percentage or length turns
 * into that token (marked `calc`), anything else into one CSS_TOK_CALC
 * token holding an expression. So the value parsers never see a function.
 */
#ifndef CSS_CALC_H
#define CSS_CALC_H

#include "css_props.h"
#include "css_tokenizer.h"
#include "style.h"

typedef enum calc_op {
  CALC_LENGTH = 0, /* value + unit (css_unit) */
  CALC_PERCENT,    /* value */
  CALC_ADD,        /* a + b */
  CALC_MUL,        /* a * value */
  CALC_MIN,
  CALC_MAX
} calc_op;

struct style_calc {
  const style_calc *a, *b;
  float value;
  uint8_t op, unit;
};

/* Is there a math function in [b, e)? */
int css_has_math(const css_token *b, const css_token *e);

typedef enum css_fold { CSS_FOLD_OK, CSS_FOLD_INVALID, CSS_FOLD_NOMEM } css_fold;

/* Copies [b, e) to `out` (room for e - b tokens), math functions folded;
 * *n is the new count. Expressions are allocated in the arena. */
css_fold css_fold_math(const css_token *b, const css_token *e, css_token *out,
                       size_t *n, css_arena **arena);

int css_calc_has_percent(const style_calc *c);

/* No length is longer than this, as in browsers: layout adds and multiplies
 * them, and must not end up with infinities. */
#define CSS_MAX_PX 33554432.0f
float css_px_limit(float px);

/* A length unit by name: its css_unit and the factor to px for absolute
 * ones. */
int css_length_unit(const char *name, size_t len, uint8_t *unit,
                    double *scale);

#endif /* CSS_CALC_H */
