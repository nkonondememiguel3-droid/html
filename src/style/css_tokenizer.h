/*
 * css_tokenizer.h - CSS Syntax Level 3 tokenizer (internal).
 *
 * Input is UTF-8. Token strings point into the source when they need no
 * unescaping, otherwise into memory owned by the token list; either way
 * they stay valid until css_tokens_free.
 */
#ifndef CSS_TOKENIZER_H
#define CSS_TOKENIZER_H

#include <stddef.h>

#include "ui_arena.h"
#include <stdint.h>

typedef enum css_token_type {
  CSS_TOK_EOF = 0,
  CSS_TOK_IDENT,
  CSS_TOK_FUNCTION,   /* str = name, without "(" */
  CSS_TOK_AT_KEYWORD, /* str = name, without "@" */
  CSS_TOK_HASH,       /* str = name, without "#"; is_id when a valid ident */
  CSS_TOK_STRING,     /* str = value, quotes removed, escapes resolved */
  CSS_TOK_BAD_STRING,
  CSS_TOK_URL, /* str = value of an unquoted url(...) */
  CSS_TOK_BAD_URL,
  CSS_TOK_DELIM, /* delim = the code point */
  CSS_TOK_NUMBER,
  CSS_TOK_PERCENTAGE, /* number = the value before '%' */
  CSS_TOK_DIMENSION,  /* number + str = unit */
  CSS_TOK_WHITESPACE,
  CSS_TOK_CDO, /* <!-- */
  CSS_TOK_CDC, /* --> */
  CSS_TOK_COLON,
  CSS_TOK_SEMICOLON,
  CSS_TOK_COMMA,
  CSS_TOK_LBRACKET,
  CSS_TOK_RBRACKET,
  CSS_TOK_LPAREN,
  CSS_TOK_RPAREN,
  CSS_TOK_LBRACE,
  CSS_TOK_RBRACE,
  CSS_TOK_CALC /* made by css_fold_math, never by the tokenizer: math */
} css_token_type;

typedef struct css_token {
  css_token_type type;
  const char *str;
  size_t len;
  double number;
  uint32_t delim;
  uint8_t is_integer; /* NUMBER/PERCENTAGE/DIMENSION written without . or e */
  uint8_t is_id;      /* HASH */
  uint8_t calc;       /* the result of a math function (css_calc.h) */
  uint32_t line, col; /* 1-based position of the token's first byte */
  const struct style_calc *math; /* CALC */
} css_token;

/* Tokens and their unescaped strings live in one arena (ui_arena.h):
 * they are used while a sheet or selector is parsed, then dropped
 * together by css_tokens_free. */
typedef struct css_tokens {
  css_token *items; /* always ends with one CSS_TOK_EOF */
  size_t count;     /* including the EOF token */
  size_t capacity;
  ui_arena mem;
} css_tokens;

/* Returns 0 on allocation failure (the list is then empty but valid). */
int css_tokenize(const char *src, size_t len, css_tokens *out);
void css_tokens_free(css_tokens *t);

/* ASCII case-insensitive compare of a token string with a lower-case
 * literal. */
int css_str_ieq(const char *s, size_t len, const char *lower);

#endif /* CSS_TOKENIZER_H */
