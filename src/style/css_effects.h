/*
 * css_effects.h - box-shadow, content and the transition properties:
 * parsing, and running transitions (internal).
 */
#ifndef CSS_EFFECTS_H
#define CSS_EFFECTS_H

#include "css_props.h"
#include "style.h"

/* --- specified values ------------------------------------------------------ */

typedef struct css_shadow {
  css_value len[4]; /* x, y, blur, spread */
  css_value color;
  uint8_t inset;
} css_shadow;

/* One part of `content`. */
typedef struct css_content_part {
  const char *str; /* the text, or the attribute's name */
  uint8_t attr;
} css_content_part;

/* Items of box-shadow (css_shadow) or content (css_content_part). */
typedef struct css_items {
  const void *items;
  uint32_t n;
} css_items;

#define CSS_MASK_WORDS 3 /* a bit per css_prop */
typedef struct css_transition_item {
  uint32_t mask[CSS_MASK_WORDS]; /* transition-property */
  float ms;                      /* -duration, -delay */
  float x1, y1, x2, y2;          /* -timing-function: cubic-bezier */
  int steps;                     /* .. or steps(); 0: the curve */
  uint8_t jump_start, jump_end;
} css_transition_item;

/* The list of one transition-* property. */
struct style_transition_list {
  uint32_t n;
  css_transition_item item[];
};

int css_effect_prop(css_prop prop);

typedef enum css_effect_result {
  CSS_EFFECT_OK,
  CSS_EFFECT_INVALID,
  CSS_EFFECT_NOMEM
} css_effect_result;

/* One longhand's value from [b, e) (trimmed, not empty). */
css_effect_result css_effect_parse(css_prop prop, const css_token *b,
                                   const css_token *e, css_value *v,
                                   css_arena **arena);
/* The transition shorthand: property, duration, timing function, delay. */
css_effect_result css_transition_expand(const css_token *b,
                                        const css_token *e, css_value v[4],
                                        css_arena **arena);

/* --- running transitions ----------------------------------------------------- */

typedef struct css_anim css_anim; /* those of one element; NULL: none */

/* `c` is an element's newly computed style, `shown` what it had until now.
 * Starts, continues and ends transitions and puts the values for the time
 * `now` into `c`. Blocks that `c` points to are made with `keep`. Returns
 * 0 when out of memory. *anim is NULL when nothing runs any more. */
typedef const void *(*css_keep_fn)(void *ud, const void *data, size_t size);
int css_anim_update(css_anim **anim, const style_computed *shown,
                    style_computed *c, double now, css_keep_fn keep, void *ud);
void css_anim_free(css_anim *anim); /* accepts NULL */

#endif /* CSS_EFFECTS_H */
