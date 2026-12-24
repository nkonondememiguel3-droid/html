/*
 * css_selector.c - selector parsing, specificity and right-to-left matching.
 */
#include "css_selector.h"
#include "style.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIMPLES 32
#define MAX_COMPOUNDS 32
#define MAX_LIST 256 /* a reset sheet names every element in one list */

/* --- parser state ------------------------------------------------------- */

typedef struct {
  const css_token *t, *end;
  css_arena **arena;
  css_sel_result err; /* first error; INVALID unless set otherwise */
  int depth;          /* :not/:is nesting */
  uint8_t element; /* the selector at hand ends in ::before or ::after */
} sel_parser;

static const css_token *peek(sel_parser *p) {
  return p->t < p->end ? p->t : NULL;
}

static int at_type(sel_parser *p, css_token_type type) {
  const css_token *t = peek(p);
  return t != NULL && t->type == type;
}

static int at_delim(sel_parser *p, uint32_t d) {
  const css_token *t = peek(p);
  return t != NULL && t->type == CSS_TOK_DELIM && t->delim == d;
}

static int skip_ws(sel_parser *p) {
  int any = 0;
  while (at_type(p, CSS_TOK_WHITESPACE)) {
    ++p->t;
    any = 1;
  }
  return any;
}

static int fail(sel_parser *p, css_sel_result r) {
  if (p->err == CSS_SEL_OK)
    p->err = r;
  return 0;
}

static const char *dup_lower(sel_parser *p, const char *s, size_t n) {
  char buf[256];
  if (n >= sizeof buf)
    return css_arena_strdup(p->arena, s, n); /* rare: keep as is */
  for (size_t i = 0; i < n; ++i)
    buf[i] = (s[i] >= 'A' && s[i] <= 'Z') ? (char)(s[i] + 32) : s[i];
  return css_arena_strdup(p->arena, buf, n);
}

static const char *dup(sel_parser *p, const char *s, size_t n) {
  return css_arena_strdup(p->arena, s, n);
}

/* --- an+b --------------------------------------------------------------- */

/* Builds the argument text back from tokens and parses an+b from it. */
static int parse_nth(sel_parser *p, const css_token *b, const css_token *e,
                     int *a_out, int *b_out) {
  char buf[64];
  size_t n = 0;
  (void)p;
  for (const css_token *t = b; t < e; ++t) {
    char tmp[48];
    int len = 0;
    switch (t->type) {
    case CSS_TOK_WHITESPACE:
      continue; /* whitespace is allowed around + and - */
    case CSS_TOK_IDENT:
      len = (int)(t->len < sizeof tmp ? t->len : 0);
      memcpy(tmp, t->str, (size_t)len);
      break;
    case CSS_TOK_NUMBER:
      if (!t->is_integer || t->number > 100000 || t->number < -100000)
        return 0;
      if (n > 0 && (buf[n - 1] == '+' || buf[n - 1] == '-')) {
        /* "2n - 1": the sign came as a delim; the number must be bare. */
        if (t->number < 0)
          return 0;
        len = snprintf(tmp, sizeof tmp, "%d", (int)t->number);
      } else {
        len = snprintf(tmp, sizeof tmp, "%+d", (int)t->number);
      }
      break;
    case CSS_TOK_DIMENSION:
      if (!t->is_integer || t->number > 100000 || t->number < -100000 ||
          t->len >= 24)
        return 0;
      len = snprintf(tmp, sizeof tmp, "%d%.*s", (int)t->number, (int)t->len,
                     t->str);
      break;
    case CSS_TOK_DELIM:
      if (t->delim != '+' && t->delim != '-')
        return 0;
      tmp[0] = (char)t->delim;
      len = 1;
      break;
    default:
      return 0;
    }
    if (len <= 0 || n + (size_t)len >= sizeof buf)
      return 0;
    memcpy(buf + n, tmp, (size_t)len);
    n += (size_t)len;
  }
  buf[n] = '\0';
  for (size_t i = 0; i < n; ++i)
    if (buf[i] >= 'A' && buf[i] <= 'Z')
      buf[i] = (char)(buf[i] + 32);

  if (strcmp(buf, "odd") == 0) {
    *a_out = 2;
    *b_out = 1;
    return 1;
  }
  if (strcmp(buf, "even") == 0) {
    *a_out = 2;
    *b_out = 0;
    return 1;
  }
  const char *s = buf;
  int a = 0, bb = 0, sign = 1;
  if (*s == '+' || *s == '-') {
    sign = *s == '-' ? -1 : 1;
    ++s;
  }
  const char *digits = s;
  long v = 0;
  while (*s >= '0' && *s <= '9') {
    v = v * 10 + (*s - '0');
    if (v > 100000)
      return 0;
    ++s;
  }
  int have_digits = s > digits;
  if (*s == 'n') {
    a = sign * (have_digits ? (int)v : 1);
    ++s;
    if (*s == '\0') {
      bb = 0;
    } else {
      int bsign;
      if (*s == '+')
        bsign = 1;
      else if (*s == '-')
        bsign = -1;
      else
        return 0;
      ++s;
      if (*s < '0' || *s > '9')
        return 0;
      long w = 0;
      while (*s >= '0' && *s <= '9') {
        w = w * 10 + (*s - '0');
        if (w > 100000)
          return 0;
        ++s;
      }
      if (*s != '\0')
        return 0;
      bb = bsign * (int)w;
    }
  } else {
    if (!have_digits || *s != '\0')
      return 0;
    a = 0;
    bb = sign * (int)v;
  }
  *a_out = a;
  *b_out = bb;
  return 1;
}

/* --- grammar ------------------------------------------------------------ */

static int parse_list_into(sel_parser *p, const css_token *b,
                           const css_token *e, css_selector_list *out);

typedef struct {
  const char *name;
  uint8_t pseudo;
  uint8_t functional; /* 1 = nth, 2 = selector list, 0 = none */
} pseudo_info;

static const pseudo_info k_pseudos[] = {
    {"hover", CSS_PC_HOVER, 0},
    {"active", CSS_PC_ACTIVE, 0},
    {"focus", CSS_PC_FOCUS, 0},
    {"focus-visible", CSS_PC_FOCUS, 0},
    {"focus-within", CSS_PC_FOCUS_WITHIN, 0},
    {"checked", CSS_PC_CHECKED, 0},
    {"disabled", CSS_PC_DISABLED, 0},
    {"enabled", CSS_PC_ENABLED, 0},
    {"link", CSS_PC_LINK, 0},
    {"any-link", CSS_PC_LINK, 0},
    {"visited", CSS_PC_VISITED, 0},
    {"root", CSS_PC_ROOT, 0},
    {"empty", CSS_PC_EMPTY, 0},
    {"popover-open", CSS_PC_POPOVER_OPEN, 0},
    {"modal", CSS_PC_MODAL, 0},
    {"open", CSS_PC_OPEN, 0},
    {"first-child", CSS_PC_FIRST_CHILD, 0},
    {"last-child", CSS_PC_LAST_CHILD, 0},
    {"only-child", CSS_PC_ONLY_CHILD, 0},
    {"first-of-type", CSS_PC_FIRST_OF_TYPE, 0},
    {"last-of-type", CSS_PC_LAST_OF_TYPE, 0},
    {"only-of-type", CSS_PC_ONLY_OF_TYPE, 0},
    {"nth-child", CSS_PC_NTH_CHILD, 1},
    {"nth-last-child", CSS_PC_NTH_LAST_CHILD, 1},
    {"nth-of-type", CSS_PC_NTH_OF_TYPE, 1},
    {"nth-last-of-type", CSS_PC_NTH_LAST_OF_TYPE, 1},
    {"not", CSS_PC_NOT, 2},
    {"is", CSS_PC_IS, 2},
    {"matches", CSS_PC_IS, 2},
    {"where", CSS_PC_WHERE, 2},
};

/* Finds the RPAREN closing a function token at t; NULL if unbalanced. */
static const css_token *matching_paren(const css_token *t,
                                       const css_token *end) {
  int depth = 0;
  for (; t < end; ++t) {
    if (t->type == CSS_TOK_FUNCTION || t->type == CSS_TOK_LPAREN)
      ++depth;
    else if (t->type == CSS_TOK_RPAREN && --depth == 0)
      return t;
  }
  return NULL;
}

static int parse_pseudo(sel_parser *p, css_simple *s) {
  const css_token *t = peek(p);
  if (t == NULL)
    return fail(p, CSS_SEL_INVALID);
  int two = t->type == CSS_TOK_COLON;
  if (two && (++p->t, t = peek(p)) == NULL)
    return fail(p, CSS_SEL_INVALID);
  /* ::before, or :before as it was once written. It ends the selector and
   * leaves no simple selector behind. */
  if (t->type == CSS_TOK_IDENT && (css_str_ieq(t->str, t->len, "before") ||
                                   css_str_ieq(t->str, t->len, "after") ||
                                   (two && css_str_ieq(t->str, t->len,
                                                       "backdrop")))) {
    if (p->depth > 0)
      return fail(p, CSS_SEL_INVALID); /* :not(::before) */
    p->element = css_str_ieq(t->str, t->len, "after")      ? STYLE_AFTER + 1
                 : css_str_ieq(t->str, t->len, "backdrop") ? STYLE_BACKDROP + 1
                                                           : STYLE_BEFORE + 1;
    ++p->t;
    return 1;
  }
  if (two)
    return fail(p, CSS_SEL_UNSUPPORTED); /* another ::pseudo-element */
  if (t->type != CSS_TOK_IDENT && t->type != CSS_TOK_FUNCTION)
    return fail(p, CSS_SEL_INVALID);
  const pseudo_info *info = NULL;
  for (size_t i = 0; i < sizeof k_pseudos / sizeof k_pseudos[0]; ++i)
    if (css_str_ieq(t->str, t->len, k_pseudos[i].name)) {
      info = &k_pseudos[i];
      break;
    }
  /* Legacy single-colon pseudo-elements. */
  if (info == NULL && t->type == CSS_TOK_IDENT &&
      (css_str_ieq(t->str, t->len, "first-line") ||
       css_str_ieq(t->str, t->len, "first-letter")))
    return fail(p, CSS_SEL_UNSUPPORTED);
  if (info == NULL || (info->functional != 0) != (t->type == CSS_TOK_FUNCTION))
    return fail(p, CSS_SEL_INVALID);

  s->kind = CSS_SEL_PSEUDO;
  s->pseudo = info->pseudo;
  if (!info->functional) {
    ++p->t;
    return 1;
  }
  const css_token *close = matching_paren(t, p->end);
  if (close == NULL)
    return fail(p, CSS_SEL_INVALID);
  if (info->functional == 1) {
    /* "an+b of S" is not supported. */
    if (!parse_nth(p, t + 1, close, &s->nth_a, &s->nth_b))
      return fail(p, CSS_SEL_INVALID);
  } else {
    if (p->depth > 8)
      return fail(p, CSS_SEL_INVALID);
    css_selector_list *list = css_arena_alloc(p->arena, sizeof *list);
    if (list == NULL)
      return fail(p, CSS_SEL_NOMEM);
    ++p->depth;
    int ok = parse_list_into(p, t + 1, close, list);
    --p->depth;
    if (!ok)
      return 0;
    s->args = list;
  }
  p->t = close + 1;
  return 1;
}

static int parse_attr(sel_parser *p, css_simple *s) {
  ++p->t; /* [ */
  skip_ws(p);
  const css_token *t = peek(p);
  if (t == NULL || t->type != CSS_TOK_IDENT)
    return fail(p, at_delim(p, '|') || at_delim(p, '*') ? CSS_SEL_UNSUPPORTED
                                                        : CSS_SEL_INVALID);
  s->kind = CSS_SEL_ATTR;
  s->name = dup_lower(p, t->str, t->len);
  s->name_len = t->len;
  if (s->name == NULL)
    return fail(p, CSS_SEL_NOMEM);
  ++p->t;
  skip_ws(p);
  if (at_type(p, CSS_TOK_RBRACKET)) {
    s->op = CSS_ATTR_EXISTS;
    ++p->t;
    return 1;
  }
  t = peek(p);
  if (t == NULL || t->type != CSS_TOK_DELIM)
    return fail(p, CSS_SEL_INVALID);
  if (t->delim == '=') {
    s->op = CSS_ATTR_EQ;
    ++p->t;
  } else {
    switch (t->delim) {
    case '~': s->op = CSS_ATTR_INCLUDES; break;
    case '|': s->op = CSS_ATTR_DASH; break;
    case '^': s->op = CSS_ATTR_PREFIX; break;
    case '$': s->op = CSS_ATTR_SUFFIX; break;
    case '*': s->op = CSS_ATTR_SUBSTR; break;
    default: return fail(p, CSS_SEL_INVALID);
    }
    ++p->t;
    if (!at_delim(p, '='))
      return fail(p, CSS_SEL_INVALID);
    ++p->t;
  }
  skip_ws(p);
  t = peek(p);
  if (t == NULL || (t->type != CSS_TOK_IDENT && t->type != CSS_TOK_STRING))
    return fail(p, CSS_SEL_INVALID);
  s->value = dup(p, t->str, t->len);
  s->value_len = t->len;
  if (s->value == NULL)
    return fail(p, CSS_SEL_NOMEM);
  ++p->t;
  skip_ws(p);
  t = peek(p);
  if (t != NULL && t->type == CSS_TOK_IDENT) {
    if (css_str_ieq(t->str, t->len, "i"))
      s->icase = 1;
    else if (!css_str_ieq(t->str, t->len, "s"))
      return fail(p, CSS_SEL_INVALID);
    ++p->t;
    skip_ws(p);
  }
  if (!at_type(p, CSS_TOK_RBRACKET))
    return fail(p, CSS_SEL_INVALID);
  ++p->t;
  return 1;
}

/* Parses one compound into the arena. Returns 0 if none was there (without
 * error) or on error (p->err set). */
static int parse_compound(sel_parser *p, css_compound *out) {
  css_simple tmp[MAX_SIMPLES];
  size_t n = 0;
  memset(tmp, 0, sizeof tmp);

  const css_token *t = peek(p);
  if (t != NULL && t->type == CSS_TOK_IDENT) {
    tmp[n].kind = CSS_SEL_TYPE;
    tmp[n].name = dup_lower(p, t->str, t->len);
    tmp[n].name_len = t->len;
    if (tmp[n].name == NULL)
      return fail(p, CSS_SEL_NOMEM);
    ++n;
    ++p->t;
  } else if (at_delim(p, '*')) {
    tmp[n++].kind = CSS_SEL_UNIVERSAL;
    ++p->t;
  }
  if (at_delim(p, '|'))
    return fail(p, CSS_SEL_UNSUPPORTED); /* namespaces */

  for (;;) {
    t = peek(p);
    if (t == NULL)
      break;
    if (n == MAX_SIMPLES)
      return fail(p, CSS_SEL_INVALID);
    css_simple *s = &tmp[n];
    if (t->type == CSS_TOK_HASH) {
      if (!t->is_id)
        return fail(p, CSS_SEL_INVALID);
      s->kind = CSS_SEL_ID;
      s->name = dup(p, t->str, t->len);
      s->name_len = t->len;
      if (s->name == NULL)
        return fail(p, CSS_SEL_NOMEM);
      ++p->t;
    } else if (t->type == CSS_TOK_DELIM && t->delim == '.') {
      ++p->t;
      t = peek(p);
      if (t == NULL || t->type != CSS_TOK_IDENT)
        return fail(p, CSS_SEL_INVALID);
      s->kind = CSS_SEL_CLASS;
      s->name = dup(p, t->str, t->len);
      s->name_len = t->len;
      if (s->name == NULL)
        return fail(p, CSS_SEL_NOMEM);
      ++p->t;
    } else if (t->type == CSS_TOK_LBRACKET) {
      if (!parse_attr(p, s))
        return 0;
    } else if (t->type == CSS_TOK_COLON) {
      ++p->t;
      if (!parse_pseudo(p, s))
        return 0;
      if (p->element) { /* "::before" alone is "*::before" */
        if (n > 0)
          break;
        memset(s, 0, sizeof *s);
        s->kind = CSS_SEL_UNIVERSAL;
        n = 1;
        break;
      }
    } else if (t->type == CSS_TOK_DELIM && t->delim == '|') {
      return fail(p, CSS_SEL_UNSUPPORTED);
    } else {
      break;
    }
    ++n;
  }
  if (n == 0)
    return 0;
  css_simple *simples = css_arena_alloc(p->arena, n * sizeof *simples);
  if (simples == NULL)
    return fail(p, CSS_SEL_NOMEM);
  memcpy(simples, tmp, n * sizeof *simples);
  out->simples = simples;
  out->count = n;
  out->combinator = CSS_COMB_NONE;
  return 1;
}

static uint32_t list_max_specificity(const css_selector_list *l) {
  uint32_t best = 0;
  for (size_t i = 0; i < l->count; ++i)
    if (l->items[i].specificity > best)
      best = l->items[i].specificity;
  return best;
}

static uint8_t list_flags(const css_selector_list *l) {
  uint8_t f = 0;
  for (size_t i = 0; i < l->count; ++i)
    f |= l->items[i].flags;
  return f;
}

static void finish_selector(css_selector *sel) {
  uint32_t a = 0, b = 0, c = 0;
  uint8_t flags = 0;
  for (size_t i = 0; i < sel->count; ++i) {
    const css_compound *cp = &sel->compounds[i];
    if (cp->combinator == CSS_COMB_NEXT ||
        cp->combinator == CSS_COMB_SUBSEQUENT)
      flags |= CSS_SEL_F_SIBLING;
    for (size_t j = 0; j < cp->count; ++j) {
      const css_simple *s = &cp->simples[j];
      switch (s->kind) {
      case CSS_SEL_ID:
        ++a;
        break;
      case CSS_SEL_CLASS:
        ++b;
        break;
      case CSS_SEL_ATTR:
        ++b;
        flags |= CSS_SEL_F_ATTR;
        break;
      case CSS_SEL_TYPE:
        ++c;
        break;
      case CSS_SEL_PSEUDO:
        if (s->args != NULL) {
          flags |= list_flags(s->args);
          if (s->pseudo != CSS_PC_WHERE) {
            uint32_t m = list_max_specificity(s->args);
            a += m >> 20;
            b += (m >> 10) & 1023;
            c += m & 1023;
          }
        } else {
          ++b;
        }
        switch (s->pseudo) {
        case CSS_PC_FOCUS_WITHIN:
          flags |= CSS_SEL_F_STATE | CSS_SEL_F_FOCUS_WITHIN;
          break;
        case CSS_PC_HOVER:
        case CSS_PC_ACTIVE:
        case CSS_PC_FOCUS:
        case CSS_PC_CHECKED:
          flags |= CSS_SEL_F_STATE;
          break;
        case CSS_PC_FIRST_CHILD:
        case CSS_PC_LAST_CHILD:
        case CSS_PC_ONLY_CHILD:
        case CSS_PC_FIRST_OF_TYPE:
        case CSS_PC_LAST_OF_TYPE:
        case CSS_PC_ONLY_OF_TYPE:
        case CSS_PC_NTH_CHILD:
        case CSS_PC_NTH_LAST_CHILD:
        case CSS_PC_NTH_OF_TYPE:
        case CSS_PC_NTH_LAST_OF_TYPE:
        case CSS_PC_EMPTY:
          flags |= CSS_SEL_F_STRUCTURAL;
          break;
        default:
          break;
        }
        break;
      default:
        break;
      }
    }
  }
  if (a > 1023) a = 1023;
  if (b > 1023) b = 1023;
  if (c > 1023) c = 1023;
  sel->specificity = a << 20 | b << 10 | c;
  sel->flags = flags;
}

/* One complex selector, ending at a comma or the end. */
static int parse_complex(sel_parser *p, css_selector *out) {
  css_compound tmp[MAX_COMPOUNDS];
  size_t n = 0;
  skip_ws(p);
  uint8_t comb = CSS_COMB_NONE;
  if (p->depth == 0)
    p->element = 0;
  for (;;) {
    if (n == MAX_COMPOUNDS)
      return fail(p, CSS_SEL_INVALID);
    if (!parse_compound(p, &tmp[n]))
      return fail(p, CSS_SEL_INVALID); /* keeps an earlier, more exact err */
    tmp[n].combinator = n == 0 ? CSS_COMB_NONE : comb;
    ++n;
    int ws = skip_ws(p);
    const css_token *t = peek(p);
    if (p->element && t != NULL && t->type != CSS_TOK_COMMA)
      return fail(p, CSS_SEL_INVALID); /* nothing can follow it */
    if (t == NULL || t->type == CSS_TOK_COMMA)
      break;
    if (t->type == CSS_TOK_DELIM &&
        (t->delim == '>' || t->delim == '+' || t->delim == '~')) {
      comb = t->delim == '>'   ? CSS_COMB_CHILD
             : t->delim == '+' ? CSS_COMB_NEXT
                               : CSS_COMB_SUBSEQUENT;
      ++p->t;
      skip_ws(p);
    } else if (ws) {
      comb = CSS_COMB_DESCENDANT;
    } else {
      return fail(p, CSS_SEL_INVALID);
    }
  }
  css_compound *compounds = css_arena_alloc(p->arena, n * sizeof *compounds);
  if (compounds == NULL)
    return fail(p, CSS_SEL_NOMEM);
  memcpy(compounds, tmp, n * sizeof *compounds);
  out->compounds = compounds;
  out->count = n;
  finish_selector(out);
  out->element = 0;
  if (p->depth == 0 && p->element) {
    out->element = p->element;
    out->flags |= CSS_SEL_F_ELEMENT;
    if ((out->specificity & 1023) < 1023)
      ++out->specificity; /* counts like a type */
  }
  return 1;
}

static int parse_list_into(sel_parser *outer, const css_token *b,
                           const css_token *e, css_selector_list *out) {
  sel_parser p = {b, e, outer->arena, CSS_SEL_OK, outer->depth};
  css_selector tmp[MAX_LIST];
  size_t n = 0;
  for (;;) {
    if (n == MAX_LIST)
      return fail(outer, CSS_SEL_INVALID);
    if (!parse_complex(&p, &tmp[n]))
      return fail(outer, p.err);
    ++n;
    if (peek(&p) == NULL)
      break;
    ++p.t; /* comma */
    skip_ws(&p);
    if (peek(&p) == NULL)
      return fail(outer, CSS_SEL_INVALID); /* trailing comma */
  }
  css_selector *items = css_arena_alloc(outer->arena, n * sizeof *items);
  if (items == NULL)
    return fail(outer, CSS_SEL_NOMEM);
  memcpy(items, tmp, n * sizeof *items);
  out->items = items;
  out->count = n;
  return 1;
}

css_sel_result css_parse_selectors(const css_token *begin,
                                   const css_token *end, css_arena **arena,
                                   css_selector_list *out) {
  out->items = NULL;
  out->count = 0;
  while (begin < end && begin->type == CSS_TOK_WHITESPACE)
    ++begin;
  while (end > begin && (end - 1)->type == CSS_TOK_WHITESPACE)
    --end;
  if (begin == end)
    return CSS_SEL_INVALID;
  sel_parser p = {begin, end, arena, CSS_SEL_OK, 0};
  if (!parse_list_into(&p, begin, end, out)) {
    out->items = NULL;
    out->count = 0;
    return p.err == CSS_SEL_OK ? CSS_SEL_INVALID : p.err;
  }
  return CSS_SEL_OK;
}

css_key_kind css_selector_key(const css_selector *sel, const char **key,
                              size_t *len) {
  const css_compound *c = &sel->compounds[sel->count - 1];
  const css_simple *cls = NULL, *type = NULL;
  for (size_t i = 0; i < c->count; ++i) {
    const css_simple *s = &c->simples[i];
    if (s->kind == CSS_SEL_ID) {
      *key = s->name;
      *len = s->name_len;
      return CSS_KEY_ID;
    }
    if (s->kind == CSS_SEL_CLASS && cls == NULL)
      cls = s;
    if (s->kind == CSS_SEL_TYPE)
      type = s;
  }
  if (cls != NULL) {
    *key = cls->name;
    *len = cls->name_len;
    return CSS_KEY_CLASS;
  }
  if (type != NULL) {
    *key = type->name;
    *len = type->name_len;
    return CSS_KEY_TYPE;
  }
  *key = NULL;
  *len = 0;
  return CSS_KEY_UNIVERSAL;
}

/* --- matching ----------------------------------------------------------- */

static int is_el(const dom_node *n) {
  return n != NULL && dom_type(n) == DOM_NODE_ELEMENT;
}

static const dom_node *prev_el(const dom_node *n) {
  do
    n = dom_prev_sibling(n);
  while (n != NULL && !is_el(n));
  return n;
}

static const dom_node *next_el(const dom_node *n) {
  do
    n = dom_next_sibling(n);
  while (n != NULL && !is_el(n));
  return n;
}

static int same_tag(const dom_node *a, const dom_node *b) {
  size_t la, lb;
  const char *ta = dom_tag(a, &la), *tb = dom_tag(b, &lb);
  return la == lb && memcmp(ta, tb, la) == 0;
}

static int tag_is(const dom_node *n, const char *tag) {
  size_t len;
  const char *t = dom_tag(n, &len);
  return t != NULL && len == strlen(tag) && memcmp(t, tag, len) == 0;
}

/* 1-based position among element siblings (optionally of the same type),
 * counted from the start or the end. */
static int position(const dom_node *el, int from_end, int same_type) {
  int pos = 1;
  for (const dom_node *s = from_end ? next_el(el) : prev_el(el); s != NULL;
       s = from_end ? next_el(s) : prev_el(s))
    if (!same_type || same_tag(s, el))
      ++pos;
  return pos;
}

static int child_position(const dom_node *el, int from_end,
                          const css_match_ctx *ctx) {
  if (ctx != NULL && ctx->position != NULL) {
    int pos = ctx->position(el, from_end, ctx->userdata);
    if (pos > 0)
      return pos;
  }
  return position(el, from_end, 0);
}

static int nth_matches(int a, int b, int pos) {
  if (a == 0)
    return pos == b;
  /* pos = a*n + b for some n >= 0 */
  int d = pos - b;
  return d % a == 0 && d / a >= 0;
}

static int lower_eq(const char *a, const char *b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    char x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z')
      x = (char)(x + 32);
    if (y >= 'A' && y <= 'Z')
      y = (char)(y + 32);
    if (x != y)
      return 0;
  }
  return 1;
}

static int bytes_eq(const char *a, const char *b, size_t n, int icase) {
  return icase ? lower_eq(a, b, n) : memcmp(a, b, n) == 0;
}

static int attr_matches(const css_simple *s, const dom_node *el) {
  char name[256];
  if (s->name_len >= sizeof name)
    return 0;
  memcpy(name, s->name, s->name_len);
  name[s->name_len] = '\0';
  size_t vl;
  const char *v = dom_attr(el, name, &vl);
  if (v == NULL)
    return 0;
  const char *want = s->value;
  size_t wl = s->value_len;
  switch ((css_attr_op)s->op) {
  case CSS_ATTR_EXISTS:
    return 1;
  case CSS_ATTR_EQ:
    return vl == wl && bytes_eq(v, want, wl, s->icase);
  case CSS_ATTR_INCLUDES: {
    if (wl == 0)
      return 0;
    for (size_t i = 0; i < wl; ++i)
      if (strchr(" \t\n\r\f", want[i]))
        return 0;
    size_t i = 0;
    while (i < vl) {
      while (i < vl && strchr(" \t\n\r\f", v[i]))
        ++i;
      size_t start = i;
      while (i < vl && !strchr(" \t\n\r\f", v[i]))
        ++i;
      if (i - start == wl && bytes_eq(v + start, want, wl, s->icase))
        return 1;
    }
    return 0;
  }
  case CSS_ATTR_DASH:
    return (vl == wl && bytes_eq(v, want, wl, s->icase)) ||
           (vl > wl && v[wl] == '-' && bytes_eq(v, want, wl, s->icase));
  case CSS_ATTR_PREFIX:
    return wl > 0 && vl >= wl && bytes_eq(v, want, wl, s->icase);
  case CSS_ATTR_SUFFIX:
    return wl > 0 && vl >= wl && bytes_eq(v + vl - wl, want, wl, s->icase);
  case CSS_ATTR_SUBSTR:
    if (wl == 0 || vl < wl)
      return 0;
    for (size_t i = 0; i + wl <= vl; ++i)
      if (bytes_eq(v + i, want, wl, s->icase))
        return 1;
    return 0;
  }
  return 0;
}

static int is_form_control(const dom_node *el) {
  return tag_is(el, "button") || tag_is(el, "input") ||
         tag_is(el, "select") || tag_is(el, "textarea") ||
         tag_is(el, "optgroup") || tag_is(el, "option") ||
         tag_is(el, "fieldset");
}

static int is_empty_el(const dom_node *el) {
  for (const dom_node *c = dom_first_child(el); c; c = dom_next_sibling(c)) {
    dom_node_type t = dom_type(c);
    if (t == DOM_NODE_ELEMENT)
      return 0;
    if (t == DOM_NODE_TEXT) {
      size_t len;
      dom_data(c, &len);
      if (len > 0)
        return 0;
    }
  }
  return 1;
}

static int list_matches(const css_selector_list *l, const dom_node *el,
                        const css_match_ctx *ctx) {
  for (size_t i = 0; i < l->count; ++i)
    if (css_selector_matches(&l->items[i], el, ctx))
      return 1;
  return 0;
}

static unsigned state_of(const dom_node *el, const css_match_ctx *ctx) {
  return ctx != NULL && ctx->state != NULL ? ctx->state(el, ctx->userdata)
                                           : 0;
}

static int has_attr(const dom_node *el, const char *name) {
  size_t len;
  return dom_attr(el, name, &len) != NULL;
}

static int pseudo_matches(const css_simple *s, const dom_node *el,
                          const css_match_ctx *ctx) {
  switch ((css_pseudo)s->pseudo) {
  case CSS_PC_HOVER:
    return (state_of(el, ctx) & STYLE_STATE_HOVER) != 0;
  case CSS_PC_ACTIVE:
    return (state_of(el, ctx) & STYLE_STATE_ACTIVE) != 0;
  case CSS_PC_FOCUS:
    return (state_of(el, ctx) & STYLE_STATE_FOCUS) != 0;
  case CSS_PC_FOCUS_WITHIN:
    for (const dom_node *n = ctx ? ctx->focused : NULL; n; n = dom_parent(n))
      if (n == el)
        return 1;
    return 0;
  case CSS_PC_CHECKED: {
    if (state_of(el, ctx) & STYLE_STATE_CHECKED)
      return 1;
    size_t len;
    return (tag_is(el, "input") && dom_attr(el, "checked", &len) != NULL) ||
           (tag_is(el, "option") && dom_attr(el, "selected", &len) != NULL);
  }
  case CSS_PC_DISABLED:
  case CSS_PC_ENABLED: {
    if (!is_form_control(el))
      return 0;
    size_t len;
    int disabled = dom_attr(el, "disabled", &len) != NULL;
    return s->pseudo == CSS_PC_DISABLED ? disabled : !disabled;
  }
  case CSS_PC_LINK: {
    size_t len;
    return (tag_is(el, "a") || tag_is(el, "area")) &&
           dom_attr(el, "href", &len) != NULL;
  }
  case CSS_PC_VISITED:
    return 0;
  case CSS_PC_ROOT:
    return dom_type(dom_parent(el)) == DOM_NODE_DOCUMENT;
  case CSS_PC_EMPTY:
    return is_empty_el(el);
  case CSS_PC_POPOVER_OPEN: /* (set by src/ui/ui_popup.c) */
    return has_attr(el, "data-ui-shown");
  case CSS_PC_MODAL:
    return has_attr(el, "data-ui-modal");
  case CSS_PC_OPEN:
    return has_attr(el, "open");
  case CSS_PC_FIRST_CHILD:
    return prev_el(el) == NULL;
  case CSS_PC_LAST_CHILD:
    return next_el(el) == NULL;
  case CSS_PC_ONLY_CHILD:
    return prev_el(el) == NULL && next_el(el) == NULL;
  case CSS_PC_FIRST_OF_TYPE:
    return position(el, 0, 1) == 1;
  case CSS_PC_LAST_OF_TYPE:
    return position(el, 1, 1) == 1;
  case CSS_PC_ONLY_OF_TYPE:
    return position(el, 0, 1) == 1 && position(el, 1, 1) == 1;
  case CSS_PC_NTH_CHILD:
    return nth_matches(s->nth_a, s->nth_b, child_position(el, 0, ctx));
  case CSS_PC_NTH_LAST_CHILD:
    return nth_matches(s->nth_a, s->nth_b, child_position(el, 1, ctx));
  case CSS_PC_NTH_OF_TYPE:
    return nth_matches(s->nth_a, s->nth_b, position(el, 0, 1));
  case CSS_PC_NTH_LAST_OF_TYPE:
    return nth_matches(s->nth_a, s->nth_b, position(el, 1, 1));
  case CSS_PC_NOT:
    return !list_matches(s->args, el, ctx);
  case CSS_PC_IS:
  case CSS_PC_WHERE:
    return list_matches(s->args, el, ctx);
  }
  return 0;
}

static int compound_matches(const css_compound *c, const dom_node *el,
                            const css_match_ctx *ctx) {
  if (!is_el(el))
    return 0;
  for (size_t i = 0; i < c->count; ++i) {
    const css_simple *s = &c->simples[i];
    switch ((css_simple_kind)s->kind) {
    case CSS_SEL_UNIVERSAL:
      break;
    case CSS_SEL_TYPE: {
      size_t len;
      const char *tag = dom_tag(el, &len);
      if (len != s->name_len || memcmp(tag, s->name, len) != 0)
        return 0;
      break;
    }
    case CSS_SEL_ID: {
      size_t len;
      const char *id = dom_attr(el, "id", &len);
      if (id == NULL || len != s->name_len || memcmp(id, s->name, len) != 0)
        return 0;
      break;
    }
    case CSS_SEL_CLASS: {
      char cls[256];
      if (s->name_len >= sizeof cls)
        return 0;
      memcpy(cls, s->name, s->name_len);
      cls[s->name_len] = '\0';
      if (!dom_has_class(el, cls))
        return 0;
      break;
    }
    case CSS_SEL_ATTR:
      if (!attr_matches(s, el))
        return 0;
      break;
    case CSS_SEL_PSEUDO:
      if (!pseudo_matches(s, el, ctx))
        return 0;
      break;
    }
  }
  return 1;
}

/* Matches compounds [0, idx] with compound idx at `el`. Backtracks over
 * descendant and subsequent-sibling combinators. 1: it matches; 0: not from
 * here; NOWHERE: nor from any element further up or before, because all
 * ancestors were tried for some compound. Without that, a long chain of
 * descendant combinators tries every way to choose ancestors. */
enum { NOWHERE = -1 };
static int match_from(const css_selector *sel, size_t idx, const dom_node *el,
                      const css_match_ctx *ctx) {
  const css_compound *c = &sel->compounds[idx];
  if (!compound_matches(c, el, ctx))
    return 0;
  if (idx == 0)
    return 1;
  const dom_node *n;
  switch ((css_combinator)c->combinator) {
  case CSS_COMB_CHILD:
    n = dom_parent(el);
    return is_el(n) ? match_from(sel, idx - 1, n, ctx) : NOWHERE;
  case CSS_COMB_DESCENDANT:
    for (n = dom_parent(el); is_el(n); n = dom_parent(n)) {
      int r = match_from(sel, idx - 1, n, ctx);
      if (r != 0)
        return r;
    }
    return NOWHERE;
  case CSS_COMB_NEXT:
    n = prev_el(el);
    return n != NULL ? match_from(sel, idx - 1, n, ctx) : 0;
  case CSS_COMB_SUBSEQUENT:
    for (n = prev_el(el); n != NULL; n = prev_el(n)) {
      int r = match_from(sel, idx - 1, n, ctx);
      if (r != 0)
        return r;
    }
    return 0;
  case CSS_COMB_NONE:
    break;
  }
  return 0;
}

int css_selector_matches(const css_selector *sel, const dom_node *element,
                         const css_match_ctx *ctx) {
  if (sel == NULL || sel->count == 0)
    return 0;
  return match_from(sel, sel->count - 1, element, ctx) == 1;
}
