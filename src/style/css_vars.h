/*
 * css_vars.h - custom properties and var() (internal).
 *
 * An element's custom properties form a css_env: those declared for it, on
 * top of its parent's. Elements that declare none share the parent's, so
 * environments are counted references.
 */
#ifndef CSS_VARS_H
#define CSS_VARS_H

#include "css_props.h"

typedef struct css_env css_env;

css_env *css_env_ref(css_env *env); /* accepts NULL */
void css_env_unref(css_env *env);   /* accepts NULL */

/* Builds the environment of an element from the winning declarations of
 * its custom properties (values of kind CSS_V_TOKENS or a global keyword).
 * n > 0. Returns NULL when out of memory. */
css_env *css_env_create(css_env *parent, const css_decl *const *decls,
                        size_t n);

/* Whether [b, e) contains var(), and whether every one is well formed. */
int css_has_var(const css_token *b, const css_token *e);
int css_vars_valid(const css_token *b, const css_token *e);

typedef struct css_token_buf {
  css_token *items;
  size_t count, capacity;
} css_token_buf;

typedef enum css_subst {
  CSS_SUBST_OK,
  CSS_SUBST_INVALID, /* a variable without a value and without a fallback */
  CSS_SUBST_NOMEM
} css_subst;

/* Appends [b, e) to `out` with each var() replaced by its value. The
 * tokens' strings stay owned by the sheet and the environment. */
css_subst css_substitute(const css_env *env, const css_token *b,
                         const css_token *e, css_token_buf *out);

/* Copies tokens and their strings into the arena; NULL when out of memory
 * (never for n == 0). */
const css_token *css_tokens_copy(css_arena **arena, const css_token *t,
                                 size_t n);

#endif /* CSS_VARS_H */
