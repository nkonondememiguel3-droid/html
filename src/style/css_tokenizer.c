/*
 * css_tokenizer.c - CSS Syntax Level 3, section 4 ("Tokenization").
 *
 * Works on UTF-8 bytes: every byte >= 0x80 is a "non-ASCII code point" for
 * the purpose of name characters, which is exactly what the spec's
 * definition needs, so multi-byte sequences pass through untouched.
 */
#include "ui_mem.h"
#include "css_tokenizer.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* --- storage: one arena per token list ----------------------------------- */

static char *chunk_alloc(css_tokens *t, size_t n) {
  return ui_arena_push(&t->mem, n, 1);
}

void css_tokens_free(css_tokens *t) {
  ui_arena_destroy(&t->mem);
  memset(t, 0, sizeof *t);
}

int css_str_ieq(const char *s, size_t len, const char *lower) {
  for (size_t i = 0; i < len; ++i) {
    unsigned char c = (unsigned char)s[i];
    if (c >= 'A' && c <= 'Z')
      c = (unsigned char)(c + 32);
    if (lower[i] == '\0' || c != (unsigned char)lower[i])
      return 0;
  }
  return lower[len] == '\0';
}

/* --- reader ------------------------------------------------------------- */

typedef struct {
  const char *s;
  size_t len, pos;
  uint32_t line, col;
  css_tokens *out;
  int failed;
} lexer;

static int at(const lexer *L, size_t k) {
  return L->pos + k < L->len ? (unsigned char)L->s[L->pos + k] : -1;
}

static void advance(lexer *L, size_t n) {
  while (n-- > 0 && L->pos < L->len) {
    char c = L->s[L->pos++];
    if (c == '\n' || c == '\f' ||
        (c == '\r' && !(L->pos < L->len && L->s[L->pos] == '\n'))) {
      ++L->line;
      L->col = 1;
    } else if (((unsigned char)c & 0xC0) != 0x80) {
      ++L->col; /* count code points, not continuation bytes */
    }
  }
}

static int is_newline(int c) { return c == '\n' || c == '\r' || c == '\f'; }
static int is_ws(int c) { return c == ' ' || c == '\t' || is_newline(c); }
static int is_digit(int c) { return c >= '0' && c <= '9'; }
static int is_hex(int c) {
  return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static int is_name_start(int c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
         c >= 0x80;
}
static int is_name(int c) { return is_name_start(c) || is_digit(c) || c == '-'; }

static int valid_escape_at(const lexer *L, size_t k) {
  return at(L, k) == '\\' && !is_newline(at(L, k + 1)) && at(L, k + 1) != -1;
}

static int starts_ident_at(const lexer *L, size_t k) {
  int c = at(L, k);
  if (c == '-') {
    int d = at(L, k + 1);
    return is_name_start(d) || d == '-' || valid_escape_at(L, k + 1);
  }
  return is_name_start(c) || valid_escape_at(L, k);
}

static int starts_number_at(const lexer *L, size_t k) {
  int c = at(L, k);
  if (c == '+' || c == '-')
    return is_digit(at(L, k + 1)) ||
           (at(L, k + 1) == '.' && is_digit(at(L, k + 2)));
  if (c == '.')
    return is_digit(at(L, k + 1));
  return is_digit(c);
}

/* --- building values ---------------------------------------------------- */

/* A value is built either as a slice of the source (no escapes) or, on the
 * first escape, copied into a growable scratch buffer. */
typedef struct {
  const char *start; /* source slice while !copying */
  size_t len;
  char *buf;
  size_t cap;
  int copying;
} valbuf;

static void vb_begin(valbuf *v, const lexer *L) {
  v->start = L->s + L->pos;
  v->len = 0;
  v->copying = 0;
}

static int vb_reserve(valbuf *v, size_t extra) {
  if (v->len + extra <= v->cap)
    return 1;
  size_t cap = v->cap ? v->cap : 64;
  while (cap < v->len + extra)
    cap *= 2;
  char *b = ui_mem_realloc(v->buf, cap);
  if (b == NULL)
    return 0;
  v->buf = b;
  v->cap = cap;
  return 1;
}

static int vb_to_copy(valbuf *v) {
  if (v->copying)
    return 1;
  size_t n = v->len;
  v->len = 0;
  if (!vb_reserve(v, n + 8))
    return 0;
  memcpy(v->buf, v->start, n);
  v->len = n;
  v->copying = 1;
  return 1;
}

/* Appends source bytes that were just consumed (n bytes ending at pos). */
static int vb_raw(valbuf *v, const lexer *L, size_t n) {
  if (!v->copying) {
    v->len += n;
    return 1;
  }
  if (!vb_reserve(v, n))
    return 0;
  memcpy(v->buf + v->len, L->s + L->pos - n, n);
  v->len += n;
  return 1;
}

static int vb_utf8(valbuf *v, uint32_t cp) {
  if (!vb_to_copy(v) || !vb_reserve(v, 4))
    return 0;
  char *p = v->buf + v->len;
  if (cp < 0x80) {
    p[0] = (char)cp;
    v->len += 1;
  } else if (cp < 0x800) {
    p[0] = (char)(0xC0 | (cp >> 6));
    p[1] = (char)(0x80 | (cp & 0x3F));
    v->len += 2;
  } else if (cp < 0x10000) {
    p[0] = (char)(0xE0 | (cp >> 12));
    p[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    p[2] = (char)(0x80 | (cp & 0x3F));
    v->len += 3;
  } else {
    p[0] = (char)(0xF0 | (cp >> 18));
    p[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    p[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    p[3] = (char)(0x80 | (cp & 0x3F));
    v->len += 4;
  }
  return 1;
}

/* Finalizes into the token: a source slice or a stable copy. */
static int vb_finish(valbuf *v, lexer *L, css_token *tok) {
  if (!v->copying) {
    tok->str = v->start;
    tok->len = v->len;
    return 1;
  }
  char *p = chunk_alloc(L->out, v->len + 1);
  if (p == NULL)
    return 0;
  memcpy(p, v->buf, v->len);
  p[v->len] = '\0';
  tok->str = p;
  tok->len = v->len;
  return 1;
}

/* Consumes an escape (the backslash is current). Section 4.3.7. */
static int consume_escape(lexer *L, valbuf *v) {
  advance(L, 1); /* '\' */
  int c = at(L, 0);
  if (c == -1)
    return vb_utf8(v, 0xFFFD);
  if (is_hex(c)) {
    uint32_t cp = 0;
    for (int i = 0; i < 6 && is_hex(at(L, 0)); ++i) {
      int h = at(L, 0);
      cp = cp * 16 + (uint32_t)(is_digit(h) ? h - '0' : (h | 32) - 'a' + 10);
      advance(L, 1);
    }
    if (at(L, 0) == '\r' && at(L, 1) == '\n')
      advance(L, 2);
    else if (is_ws(at(L, 0)))
      advance(L, 1);
    if (cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF)
      cp = 0xFFFD;
    return vb_utf8(v, cp);
  }
  /* Any other code point stands for itself (copy its UTF-8 bytes). */
  if (!vb_to_copy(v))
    return 0;
  size_t n = 1, most = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
  while (n < most && at(L, n) != -1 && (at(L, n) & 0xC0) == 0x80)
    ++n; /* it may be cut short */
  advance(L, n);
  return vb_raw(v, L, n);
}

/* Consumes a name (section 4.3.11) into v. */
static int consume_name(lexer *L, valbuf *v) {
  vb_begin(v, L);
  for (;;) {
    int c = at(L, 0);
    if (is_name(c)) {
      advance(L, 1);
      if (!vb_raw(v, L, 1))
        return 0;
    } else if (valid_escape_at(L, 0)) {
      if (!consume_escape(L, v))
        return 0;
    } else {
      return 1;
    }
  }
}

/* Numbers beyond this are brought back to it, so that what is computed from
 * them stays finite. (A z-index can be as large as an int.) */
#define MAX_NUMBER 1e10

static double pow10i(int e) {
  /* exact for small exponents; pow() for the rest */
  static const double p[] = {1e0, 1e1, 1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                             1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};
  if (e >= 0 && e < 16)
    return p[e];
  if (e < 0 && e > -16)
    return 1.0 / p[-e];
  return pow(10.0, e);
}

/* Section 4.3.12, locale-independent. */
static double consume_number(lexer *L, int *is_integer) {
  double sign = 1;
  *is_integer = 1;
  if (at(L, 0) == '+' || at(L, 0) == '-') {
    if (at(L, 0) == '-')
      sign = -1;
    advance(L, 1);
  }
  double value = 0;
  while (is_digit(at(L, 0))) {
    value = value * 10 + (at(L, 0) - '0');
    advance(L, 1);
  }
  if (at(L, 0) == '.' && is_digit(at(L, 1))) {
    *is_integer = 0;
    advance(L, 1);
    double scale = 0.1;
    while (is_digit(at(L, 0))) {
      value += (at(L, 0) - '0') * scale;
      scale *= 0.1;
      advance(L, 1);
    }
  }
  int c = at(L, 0);
  if (c == 'e' || c == 'E') {
    size_t k = 1;
    int esign = 1;
    if (at(L, 1) == '+' || at(L, 1) == '-') {
      esign = at(L, 1) == '-' ? -1 : 1;
      k = 2;
    }
    if (is_digit(at(L, k))) {
      *is_integer = 0;
      advance(L, k);
      int e = 0;
      while (is_digit(at(L, 0))) {
        if (e < 10000)
          e = e * 10 + (at(L, 0) - '0');
        advance(L, 1);
      }
      if (value != 0) /* 0e999 is 0, not 0 times infinity */
        value *= pow10i(esign * e);
    }
  }
  if (value > MAX_NUMBER) /* like browsers: huge is as good as endless */
    value = MAX_NUMBER;
  return sign * value;
}

/* --- token output ------------------------------------------------------- */

static css_token *emit(lexer *L, css_token_type type, uint32_t line,
                       uint32_t col) {
  css_tokens *t = L->out;
  if (t->count == t->capacity) {
    size_t cap = t->capacity ? t->capacity * 2 : 64;
    css_token *items = ui_arena_grow(&t->mem, t->items,
                                     t->capacity * sizeof *items,
                                     cap * sizeof *items, _Alignof(css_token));
    if (items == NULL) {
      L->failed = 1;
      return NULL;
    }
    t->items = items;
    t->capacity = cap;
  }
  css_token *tok = &t->items[t->count++];
  memset(tok, 0, sizeof *tok);
  tok->type = type;
  tok->line = line;
  tok->col = col;
  return tok;
}

static void consume_comments(lexer *L) {
  while (at(L, 0) == '/' && at(L, 1) == '*') {
    advance(L, 2);
    while (at(L, 0) != -1 && !(at(L, 0) == '*' && at(L, 1) == '/'))
      advance(L, 1);
    advance(L, 2); /* no-op past the end */
  }
}

static void consume_string(lexer *L, valbuf *v, uint32_t line, uint32_t col) {
  int quote = at(L, 0);
  advance(L, 1);
  vb_begin(v, L);
  for (;;) {
    int c = at(L, 0);
    if (c == quote || c == -1) {
      advance(L, 1);
      break;
    }
    if (is_newline(c)) { /* not consumed */
      if (emit(L, CSS_TOK_BAD_STRING, line, col) == NULL)
        return;
      return;
    }
    if (c == '\\') {
      if (at(L, 1) == -1) {
        advance(L, 1);
      } else if (is_newline(at(L, 1))) {
        if (!vb_to_copy(v)) {
          L->failed = 1;
          return;
        }
        advance(L, (at(L, 1) == '\r' && at(L, 2) == '\n') ? 3 : 2);
      } else if (!consume_escape(L, v)) {
        L->failed = 1;
        return;
      }
      continue;
    }
    advance(L, 1);
    if (!vb_raw(v, L, 1)) {
      L->failed = 1;
      return;
    }
  }
  css_token *tok = emit(L, CSS_TOK_STRING, line, col);
  if (tok != NULL && !vb_finish(v, L, tok))
    L->failed = 1;
}

/* Section 4.3.6: "url(" has been consumed and whitespace skipped. */
static void consume_url(lexer *L, valbuf *v, uint32_t line, uint32_t col) {
  while (is_ws(at(L, 0)))
    advance(L, 1);
  vb_begin(v, L);
  for (;;) {
    int c = at(L, 0);
    if (c == ')' || c == -1) {
      css_token *tok = emit(L, CSS_TOK_URL, line, col);
      if (tok != NULL && !vb_finish(v, L, tok))
        L->failed = 1;
      advance(L, 1);
      return;
    }
    if (is_ws(c)) {
      while (is_ws(at(L, 0)))
        advance(L, 1);
      if (at(L, 0) == ')' || at(L, 0) == -1)
        continue; /* trailing whitespace: finish above */
      goto bad;
    }
    if (c == '"' || c == '\'' || c == '(' || c < 0x20 || c == 0x7F)
      goto bad;
    if (c == '\\') {
      if (!valid_escape_at(L, 0))
        goto bad;
      if (!consume_escape(L, v)) {
        L->failed = 1;
        return;
      }
      continue;
    }
    advance(L, 1);
    if (!vb_raw(v, L, 1)) {
      L->failed = 1;
      return;
    }
  }
bad:
  /* Consume the remnants of a bad url (section 4.3.14). */
  while (at(L, 0) != -1 && at(L, 0) != ')') {
    if (valid_escape_at(L, 0))
      advance(L, 2);
    else
      advance(L, 1);
  }
  advance(L, 1);
  emit(L, CSS_TOK_BAD_URL, line, col);
}

static void consume_numeric(lexer *L, valbuf *v, uint32_t line, uint32_t col) {
  int is_int;
  double num = consume_number(L, &is_int);
  css_token *tok;
  if (starts_ident_at(L, 0)) {
    if (!consume_name(L, v)) {
      L->failed = 1;
      return;
    }
    tok = emit(L, CSS_TOK_DIMENSION, line, col);
    if (tok != NULL && !vb_finish(v, L, tok))
      L->failed = 1;
  } else if (at(L, 0) == '%') {
    advance(L, 1);
    tok = emit(L, CSS_TOK_PERCENTAGE, line, col);
  } else {
    tok = emit(L, CSS_TOK_NUMBER, line, col);
  }
  if (tok != NULL) {
    tok->number = num;
    tok->is_integer = (uint8_t)is_int;
  }
}

static void consume_ident_like(lexer *L, valbuf *v, uint32_t line,
                               uint32_t col) {
  if (!consume_name(L, v)) {
    L->failed = 1;
    return;
  }
  if (at(L, 0) != '(') {
    css_token *tok = emit(L, CSS_TOK_IDENT, line, col);
    if (tok != NULL && !vb_finish(v, L, tok))
      L->failed = 1;
    return;
  }
  int is_url = v->copying ? css_str_ieq(v->buf, v->len, "url")
                          : css_str_ieq(v->start, v->len, "url");
  css_token *tok = emit(L, CSS_TOK_FUNCTION, line, col);
  if (tok == NULL || !vb_finish(v, L, tok)) {
    L->failed = 1;
    return;
  }
  advance(L, 1); /* '(' */
  if (!is_url)
    return;
  /* Leave one whitespace before a quote, as the spec does. */
  while (is_ws(at(L, 0)) && is_ws(at(L, 1)))
    advance(L, 1);
  int c = at(L, 0);
  if (c == '"' || c == '\'' ||
      (is_ws(c) && (at(L, 1) == '"' || at(L, 1) == '\'')))
    return; /* url("...") stays a function */
  /* It was a url token after all: replace the function token. */
  --L->out->count;
  consume_url(L, v, line, col);
}

static uint32_t decode_utf8(const lexer *L, size_t *n) {
  int c = at(L, 0);
  uint32_t cp;
  size_t k;
  if (c < 0x80) {
    *n = 1;
    return (uint32_t)c;
  } else if (c >= 0xF0) {
    cp = (uint32_t)(c & 0x07);
    k = 4;
  } else if (c >= 0xE0) {
    cp = (uint32_t)(c & 0x0F);
    k = 3;
  } else if (c >= 0xC0) {
    cp = (uint32_t)(c & 0x1F);
    k = 2;
  } else {
    *n = 1;
    return 0xFFFD;
  }
  for (size_t i = 1; i < k; ++i) {
    int d = at(L, i);
    if (d < 0 || (d & 0xC0) != 0x80) {
      *n = i;
      return 0xFFFD;
    }
    cp = (cp << 6) | (uint32_t)(d & 0x3F);
  }
  *n = k;
  return cp;
}

int css_tokenize(const char *src, size_t len, css_tokens *out) {
  memset(out, 0, sizeof *out);
  if (src == NULL)
    len = 0;
  /* Address space only: every token takes at least one source byte, and
   * strings are at most as long as their source, so this bounds the
   * items (with the copies left by doubling) and the strings. */
  size_t per_byte = 4 * sizeof(css_token) + 8;
  size_t reserve = len < (SIZE_MAX - ((size_t)1 << 20)) / per_byte
                       ? (len + 2) * per_byte + ((size_t)1 << 20)
                       : 0;
  if (reserve == 0 || !ui_arena_init(&out->mem, reserve))
    return 0;
  lexer L = {src ? src : "", len, 0, 1, 1, out, 0};
  valbuf v = {0};

  while (!L.failed) {
    consume_comments(&L);
    uint32_t line = L.line, col = L.col;
    int c = at(&L, 0);
    if (c == -1)
      break;

    if (is_ws(c)) {
      while (is_ws(at(&L, 0)))
        advance(&L, 1);
      emit(&L, CSS_TOK_WHITESPACE, line, col);
    } else if (c == '"' || c == '\'') {
      consume_string(&L, &v, line, col);
    } else if (c == '#') {
      if (is_name(at(&L, 1)) || valid_escape_at(&L, 1)) {
        int id = starts_ident_at(&L, 1);
        advance(&L, 1);
        if (!consume_name(&L, &v)) {
          L.failed = 1;
          break;
        }
        css_token *tok = emit(&L, CSS_TOK_HASH, line, col);
        if (tok != NULL) {
          tok->is_id = (uint8_t)id;
          if (!vb_finish(&v, &L, tok))
            L.failed = 1;
        }
      } else {
        advance(&L, 1);
        css_token *tok = emit(&L, CSS_TOK_DELIM, line, col);
        if (tok)
          tok->delim = '#';
      }
    } else if (c == '+' || c == '.') {
      if (starts_number_at(&L, 0)) {
        consume_numeric(&L, &v, line, col);
      } else {
        advance(&L, 1);
        css_token *tok = emit(&L, CSS_TOK_DELIM, line, col);
        if (tok)
          tok->delim = (uint32_t)c;
      }
    } else if (c == '-') {
      if (starts_number_at(&L, 0)) {
        consume_numeric(&L, &v, line, col);
      } else if (at(&L, 1) == '-' && at(&L, 2) == '>') {
        advance(&L, 3);
        emit(&L, CSS_TOK_CDC, line, col);
      } else if (starts_ident_at(&L, 0)) {
        consume_ident_like(&L, &v, line, col);
      } else {
        advance(&L, 1);
        css_token *tok = emit(&L, CSS_TOK_DELIM, line, col);
        if (tok)
          tok->delim = '-';
      }
    } else if (c == '<' && at(&L, 1) == '!' && at(&L, 2) == '-' &&
               at(&L, 3) == '-') {
      advance(&L, 4);
      emit(&L, CSS_TOK_CDO, line, col);
    } else if (c == '@') {
      if (starts_ident_at(&L, 1)) {
        advance(&L, 1);
        if (!consume_name(&L, &v)) {
          L.failed = 1;
          break;
        }
        css_token *tok = emit(&L, CSS_TOK_AT_KEYWORD, line, col);
        if (tok != NULL && !vb_finish(&v, &L, tok))
          L.failed = 1;
      } else {
        advance(&L, 1);
        css_token *tok = emit(&L, CSS_TOK_DELIM, line, col);
        if (tok)
          tok->delim = '@';
      }
    } else if (c == '\\') {
      if (valid_escape_at(&L, 0)) {
        consume_ident_like(&L, &v, line, col);
      } else {
        advance(&L, 1);
        css_token *tok = emit(&L, CSS_TOK_DELIM, line, col);
        if (tok)
          tok->delim = '\\';
      }
    } else if (is_digit(c)) {
      consume_numeric(&L, &v, line, col);
    } else if (is_name_start(c)) {
      consume_ident_like(&L, &v, line, col);
    } else {
      css_token_type type = CSS_TOK_DELIM;
      switch (c) {
      case '(': type = CSS_TOK_LPAREN; break;
      case ')': type = CSS_TOK_RPAREN; break;
      case '[': type = CSS_TOK_LBRACKET; break;
      case ']': type = CSS_TOK_RBRACKET; break;
      case '{': type = CSS_TOK_LBRACE; break;
      case '}': type = CSS_TOK_RBRACE; break;
      case ',': type = CSS_TOK_COMMA; break;
      case ':': type = CSS_TOK_COLON; break;
      case ';': type = CSS_TOK_SEMICOLON; break;
      default: break;
      }
      size_t n = 1;
      uint32_t cp = type == CSS_TOK_DELIM ? decode_utf8(&L, &n) : 0;
      advance(&L, n);
      css_token *tok = emit(&L, type, line, col);
      if (tok)
        tok->delim = cp;
    }
  }
  ui_mem_free(v.buf);
  if (!L.failed && emit(&L, CSS_TOK_EOF, L.line, L.col) != NULL)
    return 1;
  css_tokens_free(out);
  return 0;
}
