/*
 * css_effects.h - box-shadow, content, transform, and the transition and
 * animation properties: parsing, and running transitions and animations
 * (internal).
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

/* One function of `transform`. */
typedef struct css_transform_fn {
  uint8_t kind;     /* style_transform_kind */
  css_value len[2]; /* translations */
  float v[6];       /* the others: as in style_transform_fn */
} css_transform_fn;

/* Items of box-shadow (css_shadow), content (css_content_part) or transform
 * (css_transform_fn). */
typedef struct css_items {
  const void *items;
  uint32_t n;
} css_items;

typedef struct css_transition_item {
  uint32_t mask[CSS_MASK_WORDS]; /* transition-property */
  const char *name;              /* animation-name; NULL: none */
  float count;                   /* -iteration-count; INFINITY: for ever */
  float ms;                      /* -duration, -delay */
  float x1, y1, x2, y2;          /* -timing-function: cubic-bezier */
  int steps;                     /* .. or steps(); 0: the curve */
  uint8_t jump_start, jump_end;
  uint8_t reverse, alternate;    /* -direction */
  uint8_t before, after;         /* -fill-mode: backwards, forwards */
  uint8_t paused;                /* -play-state */
} css_transition_item;

/* The list of one transition-* or animation-* property. */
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

/* The animation shorthand, in the order of style_computed.animation. */
css_effect_result css_animation_expand(const css_token *b,
                                       const css_token *e, css_value v[8],
                                       css_arena **arena);

/* --- values in between -------------------------------------------------------- */

/* Blocks that a style points to are made with one of these. */
typedef const void *(*css_keep_fn)(void *ud, const void *data, size_t size);

/* Sets a longhand of `out` to the value a fraction t of the way from a's to
 * b's. Returns 0 if there is nothing between them (out is unchanged), -1
 * when out of memory. */
int css_mix_prop(css_prop prop, const style_computed *a,
                 const style_computed *b, float t, style_computed *out,
                 css_keep_fn keep, void *ud);
/* A timing function: progress for a fraction of the time. */
float css_ease(const css_transition_item *timing, float x);

/* --- running transitions ----------------------------------------------------- */

typedef struct css_anim css_anim; /* those of one element; NULL: none */

/* `c` is an element's newly computed style, `shown` what it had until now.
 * Starts, continues and ends transitions and puts the values for the time
 * `now` into `c`. Blocks that `c` points to are made with `keep`. Returns
 * 0 when out of memory. *anim is NULL when nothing runs any more. */
int css_anim_update(css_anim **anim, const style_computed *shown,
                    style_computed *c, double now, css_keep_fn keep, void *ud);
void css_anim_free(css_anim *anim); /* accepts NULL */

/* --- running animations ------------------------------------------------------- */

typedef struct css_play css_play; /* those of one element; NULL: none */

/* Starts the animations that `c` names and *play has not, and ends those it
 * no longer names. Returns 0 when out of memory. */
int css_play_update(css_play **play, const style_computed *c, double now);
/* Where animation i of `c` is in its keyframes (0..1); 0 if it has no
 * effect now. *goes_on is set if that will change with time. */
int css_play_progress(const css_play *play, const style_computed *c,
                      uint32_t i, double now, float *at, int *goes_on);
void css_play_free(css_play *play); /* accepts NULL */
/* The entry of a list for animation i: lists repeat. NULL: no list. */
const css_transition_item *css_list_item(const style_transition_list *list,
                                         uint32_t i);

#endif /* CSS_EFFECTS_H */
