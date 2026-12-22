/*
 * css_sheet.c - CSS Syntax Level 3 rule and declaration parsing on top of
 * the tokenizer, with spec-style error recovery.
 */
#include "ui_mem.h"
#include "css_sheet.h"
#include "css_vars.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  const css_token *t, *end;
  css_log_fn log;
  void *userdata;
  size_t *problems;
  int nomem;
} parser;

static void report(parser *p, const css_token *at, const char *fmt,
                   const char *arg, size_t arg_len) {
  ++*p->problems;
  if (p->log == NULL)
    return;
  char msg[256];
  if (arg != NULL) {
    int n = (int)(arg_len > 64 ? 64 : arg_len);
    snprintf(msg, sizeof msg, fmt, n, arg);
  } else {
    snprintf(msg, sizeof msg, "%s", fmt);
  }
  p->log(at ? at->line : 0, at ? at->col : 0, msg, p->userdata);
}

static int is_open(const css_token *t) {
  return t->type == CSS_TOK_FUNCTION || t->type == CSS_TOK_LPAREN ||
         t->type == CSS_TOK_LBRACKET || t->type == CSS_TOK_LBRACE;
}

static css_token_type closer_of(const css_token *t) {
  return t->type == CSS_TOK_LBRACKET ? CSS_TOK_RBRACKET
         : t->type == CSS_TOK_LBRACE ? CSS_TOK_RBRACE
                                     : CSS_TOK_RPAREN;
}

/* Skips the block opened at t (consume a simple block / function).
 * Returns the token after the closer, or end. */
static const css_token *skip_block(const css_token *t, const css_token *end) {
  /* A stack of expected closers: nesting depth is bounded in practice;
   * beyond 64 levels we only track the outermost closer. */
  css_token_type stack[64];
  int depth = 0;
  stack[depth++] = closer_of(t);
  for (++t; t < end; ++t) {
    if (is_open(t)) {
      if (depth < 64)
        stack[depth] = closer_of(t);
      ++depth;
    } else if (depth <= 64 && t->type == stack[depth - 1]) {
      if (--depth == 0)
        return t + 1;
    } else if (depth > 64 &&
               (t->type == CSS_TOK_RPAREN || t->type == CSS_TOK_RBRACKET ||
                t->type == CSS_TOK_RBRACE)) {
      --depth;
    }
  }
  return end;
}

static int add_rule(css_sheet *s, const css_selector *sel, size_t begin,
                    size_t count, uint32_t order, int media) {
  if (s->rule_count == s->rule_cap) {
    size_t cap = s->rule_cap ? s->rule_cap * 2 : 16;
    css_rule *r = ui_mem_realloc(s->rules, cap * sizeof *r);
    if (r == NULL)
      return 0;
    s->rules = r;
    s->rule_cap = cap;
  }
  css_rule *r = &s->rules[s->rule_count++];
  r->selector = *sel;
  r->decl_begin = begin;
  r->decl_count = count;
  r->order = order;
  r->media = media;
  s->flags |= sel->flags;
  return 1;
}

/* One declaration in [b, e) (no ';'). */
static void parse_one_declaration(parser *p, const css_token *b,
                                  const css_token *e, css_decl_list *out,
                                  css_arena **arena) {
  while (b < e && b->type == CSS_TOK_WHITESPACE)
    ++b;
  while (e > b && (e - 1)->type == CSS_TOK_WHITESPACE)
    --e;
  if (b == e)
    return; /* empty: ";;" */
  if (b->type != CSS_TOK_IDENT) {
    report(p, b, "expected a property name", NULL, 0);
    return;
  }
  const css_token *name = b++;
  while (b < e && b->type == CSS_TOK_WHITESPACE)
    ++b;
  if (b == e || b->type != CSS_TOK_COLON) {
    report(p, name, "expected ':' after '%.*s'", name->str, name->len);
    return;
  }
  ++b;

  /* "!important" at the end, with optional whitespace. */
  int important = 0;
  const css_token *v_end = e;
  if (v_end > b && (v_end - 1)->type == CSS_TOK_IDENT &&
      css_str_ieq((v_end - 1)->str, (v_end - 1)->len, "important")) {
    const css_token *q = v_end - 2;
    while (q >= b && q->type == CSS_TOK_WHITESPACE)
      --q;
    if (q >= b && q->type == CSS_TOK_DELIM && q->delim == '!') {
      important = 1;
      v_end = q;
    }
  }

  css_parse_result r = css_parse_declaration(name->str, name->len, b, v_end,
                                             important, out, arena);
  switch (r) {
  case CSS_DECL_OK:
    break;
  case CSS_DECL_UNKNOWN_PROPERTY:
    report(p, name, "unknown property '%.*s'", name->str, name->len);
    break;
  case CSS_DECL_UNSUPPORTED:
    if (css_property_known(name->str, name->len))
      report(p, name,
             "'%.*s' uses a value that is not supported yet (env(), attr()); "
             "ignored",
             name->str, name->len);
    else
      report(p, name, "'%.*s' is not supported yet; ignored", name->str,
             name->len);
    break;
  case CSS_DECL_INVALID_VALUE:
    report(p, name, "invalid value for '%.*s'", name->str, name->len);
    break;
  case CSS_DECL_NOMEM:
    p->nomem = 1;
    break;
  }
}

/* A declaration list in [b, e): declarations separated by ';'. Nested
 * rules and at-rules are skipped with a message. */
static void parse_declarations(parser *p, const css_token *b,
                               const css_token *e, css_decl_list *out,
                               css_arena **arena) {
  while (b < e && !p->nomem) {
    if (b->type == CSS_TOK_WHITESPACE || b->type == CSS_TOK_SEMICOLON) {
      ++b;
      continue;
    }
    if (b->type == CSS_TOK_AT_KEYWORD) {
      report(p, b, "@%.*s inside a rule is not supported; skipped", b->str,
             b->len);
      while (b < e && b->type != CSS_TOK_SEMICOLON) {
        if (b->type == CSS_TOK_LBRACE) {
          b = skip_block(b, e);
          break;
        }
        b = is_open(b) ? skip_block(b, e) : b + 1;
      }
      continue;
    }
    /* Find the end of this item: ';' at depth 0, or a nested rule's
     * '{...}' block. */
    const css_token *start = b, *q = b;
    int nested = 0;
    while (q < e && q->type != CSS_TOK_SEMICOLON) {
      if (q->type == CSS_TOK_LBRACE) {
        nested = 1;
        break;
      }
      q = is_open(q) ? skip_block(q, e) : q + 1;
    }
    if (nested) {
      report(p, start, "nested rules are not supported; skipped", NULL, 0);
      b = skip_block(q, e);
      continue;
    }
    parse_one_declaration(p, start, q, out, arena);
    b = q;
  }
}

static void parse_rule(parser *p, css_sheet *s, const css_token *prelude_b,
                       const css_token *prelude_e, const css_token *block_b,
                       const css_token *block_e, uint32_t *order, int media) {
  css_selector_list list;
  css_sel_result sr =
      css_parse_selectors(prelude_b, prelude_e, &s->arena, &list);
  const css_token *at = prelude_b;
  while (at < prelude_e && at->type == CSS_TOK_WHITESPACE)
    ++at;
  if (sr == CSS_SEL_NOMEM) {
    p->nomem = 1;
    return;
  }
  if (sr == CSS_SEL_UNSUPPORTED) {
    report(p, at,
           "unsupported selector (pseudo-elements and namespaces are not "
           "supported yet); rule skipped",
           NULL, 0);
    return;
  }
  if (sr != CSS_SEL_OK) {
    report(p, at, "invalid selector; rule skipped", NULL, 0);
    return;
  }
  size_t begin = s->decls.count;
  parse_declarations(p, block_b, block_e, &s->decls, &s->arena);
  size_t count = s->decls.count - begin;
  for (size_t i = 0; i < list.count && !p->nomem; ++i)
    if (!add_rule(s, &list.items[i], begin, count, (*order)++, media))
      p->nomem = 1;
}

/* Makes room for one more item in an array that doubles; 0: no memory. */
static int room_for_one(void **items, size_t count, size_t *cap,
                        size_t size) {
  if (count < *cap)
    return 1;
  size_t n = *cap ? *cap * 2 : 8;
  void *q = ui_mem_realloc(*items, n * size);
  if (q == NULL)
    return 0;
  *items = q;
  *cap = n;
  return 1;
}

/* The offset a keyframe selector stands for, or -1. */
static float frame_offset(const css_token *t) {
  if (t->type == CSS_TOK_IDENT && css_str_ieq(t->str, t->len, "from"))
    return 0;
  if (t->type == CSS_TOK_IDENT && css_str_ieq(t->str, t->len, "to"))
    return 1;
  if (t->type == CSS_TOK_PERCENTAGE && t->number >= 0 && t->number <= 100)
    return (float)(t->number / 100);
  return -1;
}

/* One "from, 50% { ... }": [b, q) are its offsets. */
static void parse_keyframe(parser *p, css_sheet *s, const css_token *b,
                           const css_token *q, const css_token *block_e) {
  const css_token *at = b;
  float offset[32];
  size_t n = 0;
  int comma = 1; /* expecting an offset */
  for (; b < q; ++b) {
    if (b->type == CSS_TOK_WHITESPACE)
      continue;
    if (comma ? (n == 32 || (offset[n++] = frame_offset(b)) < 0)
              : b->type != CSS_TOK_COMMA)
      break;
    comma = !comma;
  }
  if (b < q || comma) {
    report(p, at, "invalid keyframe selector; skipped", NULL, 0);
    return;
  }
  size_t begin = s->decls.count, keep = begin;
  parse_declarations(p, q + 1, block_e, &s->decls, &s->arena);
  for (size_t i = begin; i < s->decls.count; ++i)
    if (!s->decls.items[i].important) /* CSS: those are ignored here */
      s->decls.items[keep++] = s->decls.items[i];
  s->decls.count = keep;
  for (size_t i = 0; i < n && !p->nomem; ++i) {
    if (!room_for_one((void **)&s->frames, s->frame_count, &s->frame_cap,
                      sizeof *s->frames)) {
      p->nomem = 1;
      return;
    }
    css_keyframe f = {offset[i], begin, keep - begin};
    /* by offset, those of one offset in the order they were written */
    size_t k = s->frame_count++;
    size_t first = s->keyframes[s->keyframes_count - 1].begin;
    for (; k > first && s->frames[k - 1].offset > f.offset; --k)
      s->frames[k] = s->frames[k - 1];
    s->frames[k] = f;
  }
}

/* @keyframes name { ... }: t is the at-keyword, q the '{'. */
static void parse_keyframes(parser *p, css_sheet *s, const css_token *t,
                            const css_token *q, const css_token *end,
                            int media) {
  const css_token *b = t + 1, *e = q;
  while (b < e && b->type == CSS_TOK_WHITESPACE)
    ++b;
  while (e > b && e[-1].type == CSS_TOK_WHITESPACE)
    --e;
  if (e - b != 1 || (b->type != CSS_TOK_IDENT && b->type != CSS_TOK_STRING)) {
    report(p, t, "@keyframes needs one name; skipped", NULL, 0);
    return;
  }
  const char *name = css_arena_strdup(&s->arena, b->str, b->len);
  if (name == NULL ||
      !room_for_one((void **)&s->keyframes, s->keyframes_count,
                    &s->keyframes_cap, sizeof *s->keyframes)) {
    p->nomem = 1;
    return;
  }
  css_keyframes *k = &s->keyframes[s->keyframes_count++];
  k->name = name;
  k->media = media;
  k->begin = s->frame_count;
  for (b = q + 1; b < end && !p->nomem;) {
    if (b->type == CSS_TOK_WHITESPACE) {
      ++b;
      continue;
    }
    const css_token *open = b;
    while (open < end && open->type != CSS_TOK_LBRACE)
      open = is_open(open) ? skip_block(open, end) : open + 1;
    if (open >= end) {
      report(p, b, "expected '{' after the keyframe selector", NULL, 0);
      break;
    }
    const css_token *next = skip_block(open, end);
    parse_keyframe(p, s, b, open,
                   next[-1].type == CSS_TOK_RBRACE ? next - 1 : next);
    b = next;
  }
  k->count = s->frame_count - k->begin;
}

static void parse_rules(parser *p, css_sheet *out, const css_token *t,
                        const css_token *end, uint32_t *order, int media,
                        int depth);

/* @media: its rules carry the condition. t is the at-keyword, [q, ...) its
 * block. */
static void parse_media(parser *p, css_sheet *s, const css_token *t,
                        const css_token *q, const css_token *inner_end,
                        uint32_t *order, int outer, int depth) {
  const css_media_env any = {800, 600};
  int invalid;
  css_media_matches(t + 1, q, &any, &invalid);
  if (invalid)
    report(p, t, "invalid media query; it never applies", NULL, 0);
  if (!room_for_one((void **)&s->media, s->media_count, &s->media_cap,
                    sizeof *s->media)) {
    p->nomem = 1;
    return;
  }
  int index = (int)s->media_count;
  css_media *m = &s->media[s->media_count++];
  memset(m, 0, sizeof *m);
  m->n = (size_t)(q - (t + 1));
  m->t = css_tokens_copy(&s->arena, t + 1, m->n);
  m->outer = outer;
  if (m->t == NULL) {
    p->nomem = 1;
    return;
  }
  parse_rules(p, s, q + 1, inner_end, order, index, depth + 1);
}

/* The rules in [t, end): a sheet, or the inside of an @media block. */
static void parse_rules(parser *p, css_sheet *out, const css_token *t,
                        const css_token *end, uint32_t *order, int media,
                        int depth) {
  while (t < end && !p->nomem) {
    if (t->type == CSS_TOK_WHITESPACE || t->type == CSS_TOK_CDO ||
        t->type == CSS_TOK_CDC) {
      ++t;
      continue;
    }
    /* The prelude runs up to '{', for an at-rule also up to ';'. */
    int at_rule = t->type == CSS_TOK_AT_KEYWORD;
    const css_token *prelude = t, *q = at_rule ? t + 1 : t;
    while (q < end && q->type != CSS_TOK_LBRACE &&
           !(at_rule && q->type == CSS_TOK_SEMICOLON))
      q = is_open(q) ? skip_block(q, end) : q + 1;
    if (q >= end || q->type == CSS_TOK_SEMICOLON) {
      if (at_rule)
        report(p, t, "@%.*s is not supported yet; skipped", t->str, t->len);
      else
        report(p, prelude, "expected '{' after the selector", NULL, 0);
      t = q < end ? q + 1 : end;
      continue;
    }
    const css_token *block_end = skip_block(q, end);
    const css_token *inner_end =
        (block_end > q + 1 && (block_end - 1)->type == CSS_TOK_RBRACE)
            ? block_end - 1
            : block_end;
    if (!at_rule)
      parse_rule(p, out, prelude, q, q + 1, inner_end, order, media);
    else if (css_str_ieq(t->str, t->len, "media") && depth < 16)
      parse_media(p, out, t, q, inner_end, order, media, depth);
    else if (css_str_ieq(t->str, t->len, "keyframes") ||
             css_str_ieq(t->str, t->len, "-webkit-keyframes"))
      parse_keyframes(p, out, t, q, inner_end, media);
    else
      report(p, t, "@%.*s is not supported yet; skipped", t->str, t->len);
    t = block_end;
  }
}

int css_sheet_parse(const char *css, size_t len, css_sheet *out,
                    css_log_fn log, void *userdata) {
  memset(out, 0, sizeof *out);
  css_tokens toks;
  if (!css_tokenize(css, len, &toks))
    return 0;
  parser p = {toks.items, toks.items + toks.count - 1, log, userdata,
              &out->problems, 0};
  uint32_t order = 0;
  parse_rules(&p, out, p.t, p.end, &order, -1, 0);
  css_tokens_free(&toks);
  if (p.nomem) {
    css_sheet_free(out);
    return 0;
  }
  return 1;
}

int css_sheet_eval_media(css_sheet *s, const css_media_env *env) {
  int changed = 0;
  for (size_t i = 0; i < s->media_count; ++i) { /* outer ones come first */
    css_media *m = &s->media[i];
    uint8_t now = (uint8_t)((m->outer < 0 || s->media[m->outer].applies) &&
                            css_media_matches(m->t, m->t + m->n, env, NULL));
    changed |= now != m->applies;
    m->applies = now;
  }
  return changed;
}

void css_sheet_free(css_sheet *sheet) {
  ui_mem_free(sheet->rules);
  ui_mem_free(sheet->media);
  ui_mem_free(sheet->keyframes);
  ui_mem_free(sheet->frames);
  css_decl_list_free(&sheet->decls);
  css_arena_free(&sheet->arena);
  memset(sheet, 0, sizeof *sheet);
}

int css_parse_inline(const char *css, size_t len, css_decl_list *out,
                     css_arena **arena, css_log_fn log, void *userdata) {
  css_tokens toks;
  if (!css_tokenize(css, len, &toks))
    return 0;
  size_t problems = 0;
  parser p = {toks.items, toks.items + toks.count - 1, log, userdata,
              &problems, 0};
  parse_declarations(&p, p.t, p.end, out, arena);
  css_tokens_free(&toks);
  return !p.nomem;
}
