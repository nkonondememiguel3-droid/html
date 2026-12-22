/*
 * css_media.h - media queries (internal).
 */
#ifndef CSS_MEDIA_H
#define CSS_MEDIA_H

#include "css_tokenizer.h"

/* What the queries ask about. */
typedef struct css_media_env {
  float width, height; /* the viewport, CSS px */
} css_media_env;

/* Evaluates a media query list (the prelude of @media): 1 if it applies.
 * *invalid (may be NULL) is set when a query does not parse; as CSS says,
 * that query is then false and the others of the list still count. */
int css_media_matches(const css_token *b, const css_token *e,
                      const css_media_env *env, int *invalid);

#endif /* CSS_MEDIA_H */
