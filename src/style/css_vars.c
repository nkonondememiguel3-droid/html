/*
 * css_vars.c - see css_vars.h.
 */
#include "ui_mem.h"
#include "css_vars.h"

#include <string.h>

/* A value may double another several times over: beyond this many tokens it
 * is taken as invalid instead of filling the memory. */
#define MAX_TOKENS 65536
#define MAX_DEPTH 64

typedef struct var {
  const char *name;
  size_t len;
  const css_token *t; /* var()-free */
  size_t n;
  int invalid; /* no value: hides the parent's */
} var;

struct css_env {
  unsigned refs;
  css_env *parent;
  css_arena *arena;
  var *vars;
  size_t n;
};

css_env *css_env_ref(css_env *env) {
  if (env != NULL)
    ++env->refs;
  return env;
}

void css_env_unref(css_env *env) {
  while (env != NULL && --env->refs == 0) {
    css_env *parent = env->parent;
    css_arena_free(&env->arena);
    ui_mem_free(env->vars);
    ui_mem_free(env);
    env = parent;
  }
}

const css_token *css_tokens_copy(css_arena **arena, const css_token *t,
                                 size_t n) {
  css_token *c = css_arena_alloc(arena, (n ? n : 1) * sizeof *c);
  if (c == NULL)
    return NULL;
  for (size_t i = 0; i < n; ++i) {
    c[i] = t[i];
    if (t[i].str != NULL &&
        (c[i].str = css_arena_strdup(arena, t[i].str, t[i].len)) == NULL)
      return NULL;
  }
  return c;
}

/* --- var() syntax ----------------------------------------------------------- */

static int is_var(const css_token *t) {
  return t->type == CSS_TOK_FUNCTION && css_str_ieq(t->str, t->len, "var");
}

/* Past the function at t: its closer is the token before. */
static const css_token *skip_function(const css_token *t, const css_token *e) {
  int depth = 0;
  for (; t < e; ++t) {
    switch (t->type) {
    case CSS_TOK_FUNCTION:
    case CSS_TOK_LPAREN:
    case CSS_TOK_LBRACKET:
    case CSS_TOK_LBRACE:
      ++depth;
      break;
    case CSS_TOK_RPAREN:
    case CSS_TOK_RBRACKET:
    case CSS_TOK_RBRACE:
      if (--depth == 0)
        return t + 1;
      break;
    default:
      break;
    }
  }
  return e;
}

typedef struct var_ref {
  const css_token *name;
  const css_token *fb, *fb_end; /* the fallback; fb NULL if there is none */
  const css_token *next;        /* past the ')' */
} var_ref;

static int read_var(const css_token *t, const css_token *e, var_ref *r) {
  r->next = skip_function(t, e);
  const css_token *in = r->next;
  if (in > t + 1 && in[-1].type == CSS_TOK_RPAREN)
    --in;
  for (++t; t < in && t->type == CSS_TOK_WHITESPACE; ++t) {
  }
  if (t >= in || t->type != CSS_TOK_IDENT || t->len < 3 ||
      memcmp(t->str, "--", 2) != 0)
    return 0;
  r->name = t++;
  while (t < in && t->type == CSS_TOK_WHITESPACE)
    ++t;
  r->fb = r->fb_end = NULL;
  if (t < in) {
    if (t->type != CSS_TOK_COMMA)
      return 0;
    r->fb = t + 1;
    r->fb_end = in;
  }
  return 1;
}

int css_has_var(const css_token *b, const css_token *e) {
  for (; b < e; ++b)
    if (is_var(b))
      return 1;
  return 0;
}

int css_vars_valid(const css_token *b, const css_token *e) {
  var_ref r;
  for (; b < e; ++b) /* fallbacks are walked too: no skipping */
    if (is_var(b) && !read_var(b, e, &r))
      return 0;
  return 1;
}

/* --- substitution ------------------------------------------------------------ */

static css_subst push(css_token_buf *out, const css_token *t, size_t n) {
  if (n > MAX_TOKENS - out->count)
    return CSS_SUBST_INVALID;
  if (out->count + n > out->capacity) {
    size_t cap = out->capacity ? out->capacity * 2 : 32;
    while (cap < out->count + n)
      cap *= 2;
    css_token *v = ui_mem_realloc(out->items, cap * sizeof *v);
    if (v == NULL)
      return CSS_SUBST_NOMEM;
    out->items = v;
    out->capacity = cap;
  }
  if (n > 0)
    memcpy(out->items + out->count, t, n * sizeof *t);
  out->count += n;
  return CSS_SUBST_OK;
}

/* Finds a variable's value: 1 and the tokens, 0 if it has none, -1 when out
 * of memory. */
typedef struct lookup {
  int (*get)(void *ud, const css_token *name, const css_token **t, size_t *n);
  void *ud;
} lookup;

static css_subst subst(const lookup *lk, const css_token *b,
                       const css_token *e, css_token_buf *out, int depth) {
  if (depth > MAX_DEPTH)
    return CSS_SUBST_INVALID;
  while (b < e) {
    css_subst st;
    if (!is_var(b)) {
      if ((st = push(out, b++, 1)) != CSS_SUBST_OK)
        return st;
      continue;
    }
    var_ref r;
    if (!read_var(b, e, &r))
      return CSS_SUBST_INVALID;
    const css_token *t = NULL;
    size_t n = 0;
    int found = lk->get(lk->ud, r.name, &t, &n);
    if (found < 0)
      return CSS_SUBST_NOMEM;
    st = found        ? push(out, t, n)
         : r.fb != NULL ? subst(lk, r.fb, r.fb_end, out, depth + 1)
                        : CSS_SUBST_INVALID;
    if (st != CSS_SUBST_OK)
      return st;
    b = r.next;
  }
  return CSS_SUBST_OK;
}

static int env_get(void *ud, const css_token *name, const css_token **t,
                   size_t *n) {
  for (const css_env *env = ud; env != NULL; env = env->parent)
    for (size_t i = 0; i < env->n; ++i) {
      const var *v = &env->vars[i];
      if (v->len == name->len && memcmp(v->name, name->str, v->len) == 0) {
        *t = v->t;
        *n = v->n;
        return !v->invalid;
      }
    }
  return 0;
}

css_subst css_substitute(const css_env *env, const css_token *b,
                         const css_token *e, css_token_buf *out) {
  lookup lk = {env_get, (void *)env};
  return subst(&lk, b, e, out, 0);
}

/* --- building an environment -------------------------------------------------- */

/* The declarations of one element may refer to each other in any order:
 * each is resolved when first needed. Those that refer to themselves, even
 * in a round, have no value. */
enum { TODO, ACTIVE, DONE };

typedef struct builder {
  css_env *env;
  const css_decl *const *decls;
  size_t n;
  uint8_t *state, *cyclic;
  size_t *stack;
  size_t depth;
} builder;

static css_subst resolve(builder *b, size_t i);

static int builder_get(void *ud, const css_token *name, const css_token **t,
                       size_t *n) {
  builder *b = ud;
  for (size_t i = 0; i < b->n; ++i) {
    const css_tokens_value *v = b->decls[i]->value.tokens;
    if (v->name_len != name->len ||
        memcmp(v->name, name->str, name->len) != 0)
      continue;
    if (b->state[i] == ACTIVE) { /* everything from it to here is a round */
      for (size_t k = b->depth; k-- > 0;) {
        b->cyclic[b->stack[k]] = 1;
        if (b->stack[k] == i)
          break;
      }
      return 0;
    }
    if (b->state[i] == TODO && resolve(b, i) == CSS_SUBST_NOMEM)
      return -1;
    const var *r = &b->env->vars[i];
    *t = r->t;
    *n = r->n;
    return !r->invalid;
  }
  return env_get(b->env->parent, name, t, n);
}

static css_subst resolve(builder *b, size_t i) {
  const css_value *val = &b->decls[i]->value;
  var *v = &b->env->vars[i];
  b->state[i] = ACTIVE;
  b->stack[b->depth++] = i;
  css_subst st = CSS_SUBST_OK;
  if (val->kind == CSS_V_INHERIT || val->kind == CSS_V_UNSET) {
    css_token name = {0};
    name.str = v->name;
    name.len = v->len;
    v->invalid = !env_get(b->env->parent, &name, &v->t, &v->n);
  } else if (val->kind != CSS_V_TOKENS) {
    v->invalid = 1; /* initial */
  } else {
    css_token_buf buf = {0};
    lookup lk = {builder_get, b};
    const css_tokens_value *src = val->tokens;
    st = subst(&lk, src->t, src->t + src->n, &buf,
               b->depth > MAX_DEPTH ? MAX_DEPTH + 1 : 0);
    v->invalid = st != CSS_SUBST_OK || b->cyclic[i];
    if (!v->invalid) {
      v->n = buf.count;
      v->t = css_tokens_copy(&b->env->arena, buf.items, buf.count);
      if (v->t == NULL)
        st = CSS_SUBST_NOMEM;
    }
    ui_mem_free(buf.items);
  }
  --b->depth;
  b->state[i] = DONE;
  return st;
}

css_env *css_env_create(css_env *parent, const css_decl *const *decls,
                        size_t n) {
  css_env *env = ui_mem_calloc(1, sizeof *env);
  if (env == NULL)
    return NULL;
  env->refs = 1;
  env->parent = css_env_ref(parent);
  env->n = n;
  env->vars = ui_mem_calloc(n, sizeof *env->vars);
  builder b = {env, decls, n, NULL, NULL, NULL, 0};
  b.stack = ui_mem_malloc(n * (sizeof *b.stack + 2));
  int ok = env->vars != NULL && b.stack != NULL;
  if (ok) {
    b.state = (uint8_t *)(b.stack + n);
    b.cyclic = b.state + n;
    memset(b.state, 0, 2 * n);
  }
  for (size_t i = 0; ok && i < n; ++i) {
    const css_tokens_value *v = decls[i]->value.tokens;
    env->vars[i].len = v->name_len;
    env->vars[i].name = css_arena_strdup(&env->arena, v->name, v->name_len);
    ok = env->vars[i].name != NULL;
  }
  for (size_t i = 0; ok && i < n; ++i)
    if (b.state[i] == TODO)
      ok = resolve(&b, i) != CSS_SUBST_NOMEM;
  ui_mem_free(b.stack);
  if (!ok) {
    css_env_unref(env);
    return NULL;
  }
  return env;
}
