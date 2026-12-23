#include "css_tokenizer.h"
#include "ut.h"

#include <math.h>
#include <string.h>

static css_tokens toks;

static void lex(const char *src) {
  css_tokens_free(&toks);
  UT_ASSERT(css_tokenize(src, strlen(src), &toks));
}

static const css_token *tok(size_t i) {
  UT_ASSERT(i < toks.count);
  return &toks.items[i];
}

static void expect_str(size_t i, css_token_type type, const char *str) {
  const css_token *t = tok(i);
  UT_ASSERT_EQ_INT(type, t->type);
  UT_ASSERT_EQ_UINT(strlen(str), t->len);
  UT_ASSERT(memcmp(t->str, str, t->len) == 0);
}

static void expect(size_t i, css_token_type type) {
  UT_ASSERT_EQ_INT(type, tok(i)->type);
}

static void expect_num(size_t i, css_token_type type, double v) {
  UT_ASSERT_EQ_INT(type, tok(i)->type);
  UT_ASSERT(fabs(tok(i)->number - v) < 1e-9);
}

static void done(void) { css_tokens_free(&toks); }

UT_TEST(empty_input_is_just_eof) {
  lex("");
  UT_ASSERT_EQ_UINT(1, toks.count);
  expect(0, CSS_TOK_EOF);
  done();
}

UT_TEST(simple_rule) {
  lex("a.b > #c:hover { color: red; }");
  expect_str(0, CSS_TOK_IDENT, "a");
  UT_ASSERT_EQ_UINT('.', tok(1)->delim);
  expect_str(2, CSS_TOK_IDENT, "b");
  expect(3, CSS_TOK_WHITESPACE);
  UT_ASSERT_EQ_UINT('>', tok(4)->delim);
  expect(5, CSS_TOK_WHITESPACE);
  expect_str(6, CSS_TOK_HASH, "c");
  UT_ASSERT(tok(6)->is_id);
  expect(7, CSS_TOK_COLON);
  expect_str(8, CSS_TOK_IDENT, "hover");
  expect(9, CSS_TOK_WHITESPACE);
  expect(10, CSS_TOK_LBRACE);
  expect_str(12, CSS_TOK_IDENT, "color");
  expect(13, CSS_TOK_COLON);
  expect_str(15, CSS_TOK_IDENT, "red");
  expect(16, CSS_TOK_SEMICOLON);
  expect(18, CSS_TOK_RBRACE);
  expect(19, CSS_TOK_EOF);
  done();
}

UT_TEST(comments_vanish_and_whitespace_collapses) {
  lex("a/* x */b  \n\t c/* unterminated");
  expect_str(0, CSS_TOK_IDENT, "a");
  expect_str(1, CSS_TOK_IDENT, "b");
  expect(2, CSS_TOK_WHITESPACE);
  expect_str(3, CSS_TOK_IDENT, "c");
  expect(4, CSS_TOK_EOF);
  done();
}

UT_TEST(numbers_percentages_dimensions) {
  lex("12 -3.5 +.25 1e3 2E-2 50% 10px 1.5em -0 7.");
  expect_num(0, CSS_TOK_NUMBER, 12);
  UT_ASSERT(tok(0)->is_integer);
  expect_num(2, CSS_TOK_NUMBER, -3.5);
  UT_ASSERT(!tok(2)->is_integer);
  expect_num(4, CSS_TOK_NUMBER, 0.25);
  expect_num(6, CSS_TOK_NUMBER, 1000);
  UT_ASSERT(!tok(6)->is_integer);
  expect_num(8, CSS_TOK_NUMBER, 0.02);
  expect_num(10, CSS_TOK_PERCENTAGE, 50);
  expect_num(12, CSS_TOK_DIMENSION, 10);
  UT_ASSERT_EQ_UINT(2, tok(12)->len);
  UT_ASSERT(memcmp(tok(12)->str, "px", 2) == 0);
  expect_num(14, CSS_TOK_DIMENSION, 1.5);
  expect_num(16, CSS_TOK_NUMBER, 0);
  /* "7." is the number 7 followed by a '.' delim. */
  expect_num(18, CSS_TOK_NUMBER, 7);
  UT_ASSERT_EQ_UINT('.', tok(19)->delim);
  done();
}

UT_TEST(e_without_digits_is_a_unit) {
  lex("3em 3e 3e+");
  expect_num(0, CSS_TOK_DIMENSION, 3);
  expect_num(2, CSS_TOK_DIMENSION, 3); /* unit "e" */
  UT_ASSERT_EQ_UINT(1, tok(2)->len);
  expect_num(4, CSS_TOK_DIMENSION, 3); /* unit "e", then delim '+' */
  UT_ASSERT_EQ_UINT('+', tok(5)->delim);
  done();
}

UT_TEST(strings_with_escapes) {
  lex("\"a\\\"b\" 'c\\41 d' \"line\\\ncont\" 'caf\\e9'");
  expect_str(0, CSS_TOK_STRING, "a\"b");
  expect_str(2, CSS_TOK_STRING, "cAd"); /* hex escape eats one space */
  expect_str(4, CSS_TOK_STRING, "linecont"); /* escaped newline vanishes */
  expect_str(6, CSS_TOK_STRING, "caf\xC3\xA9");
  done();
}

UT_TEST(unterminated_and_bad_strings) {
  lex("'abc\n x 'tail");
  expect(0, CSS_TOK_BAD_STRING);
  expect(1, CSS_TOK_WHITESPACE);
  expect_str(2, CSS_TOK_IDENT, "x");
  expect_str(4, CSS_TOK_STRING, "tail"); /* EOF ends a string */
  done();
}

UT_TEST(functions_and_urls) {
  lex("rgb(1,2,3) url(img/a.png) url( \"q.png\" ) URL(x y) url(a\"b)");
  expect_str(0, CSS_TOK_FUNCTION, "rgb");
  expect_num(1, CSS_TOK_NUMBER, 1);
  expect(2, CSS_TOK_COMMA);
  expect(6, CSS_TOK_RPAREN);
  expect_str(8, CSS_TOK_URL, "img/a.png");
  expect_str(10, CSS_TOK_FUNCTION, "url"); /* quoted: a function */
  expect(11, CSS_TOK_WHITESPACE);
  expect_str(12, CSS_TOK_STRING, "q.png");
  expect(14, CSS_TOK_RPAREN);
  expect(16, CSS_TOK_BAD_URL);
  expect(18, CSS_TOK_BAD_URL);
  expect(19, CSS_TOK_EOF);
  done();
}

UT_TEST(idents_with_escapes_dashes_and_unicode) {
  lex("--main-color -webkit-x \\31 23 caf\xC3\xA9 _u -\\-x");
  expect_str(0, CSS_TOK_IDENT, "--main-color");
  expect_str(2, CSS_TOK_IDENT, "-webkit-x");
  expect_str(4, CSS_TOK_IDENT, "123");
  expect_str(6, CSS_TOK_IDENT, "caf\xC3\xA9");
  expect_str(8, CSS_TOK_IDENT, "_u");
  expect_str(10, CSS_TOK_IDENT, "--x");
  done();
}

UT_TEST(hash_tokens) {
  lex("#fff #1a2b3c #-x #");
  expect_str(0, CSS_TOK_HASH, "fff");
  UT_ASSERT(tok(0)->is_id);
  expect_str(2, CSS_TOK_HASH, "1a2b3c");
  UT_ASSERT(!tok(2)->is_id); /* starts with a digit */
  expect_str(4, CSS_TOK_HASH, "-x");
  UT_ASSERT_EQ_UINT('#', tok(6)->delim);
  done();
}

UT_TEST(at_keywords_cdo_cdc_and_punctuation) {
  lex("@media <!-- --> [a=b] (x) @ ; ,");
  expect_str(0, CSS_TOK_AT_KEYWORD, "media");
  expect(2, CSS_TOK_CDO);
  expect(4, CSS_TOK_CDC);
  expect(6, CSS_TOK_LBRACKET);
  expect_str(7, CSS_TOK_IDENT, "a");
  UT_ASSERT_EQ_UINT('=', tok(8)->delim);
  expect(10, CSS_TOK_RBRACKET);
  expect(12, CSS_TOK_LPAREN);
  expect(14, CSS_TOK_RPAREN);
  UT_ASSERT_EQ_UINT('@', tok(16)->delim);
  expect(18, CSS_TOK_SEMICOLON);
  expect(20, CSS_TOK_COMMA);
  done();
}

UT_TEST(delims_carry_utf8_code_points) {
  lex("\xE2\x82\xAC!");
  /* A non-ASCII code point starts an ident. */
  expect_str(0, CSS_TOK_IDENT, "\xE2\x82\xAC");
  UT_ASSERT_EQ_UINT('!', tok(1)->delim);
  done();
}

UT_TEST(positions_are_line_and_column) {
  lex("a {\n  color: red;\r\n}");
  UT_ASSERT_EQ_UINT(1, tok(0)->line);
  UT_ASSERT_EQ_UINT(1, tok(0)->col);
  expect_str(4, CSS_TOK_IDENT, "color");
  UT_ASSERT_EQ_UINT(2, tok(4)->line);
  UT_ASSERT_EQ_UINT(3, tok(4)->col);
  const css_token *last = tok(toks.count - 2);
  UT_ASSERT_EQ_INT(CSS_TOK_RBRACE, last->type);
  UT_ASSERT_EQ_UINT(3, last->line); /* \r\n counts once */
  done();
}

UT_TEST(case_insensitive_compare) {
  UT_ASSERT(css_str_ieq("ReD", 3, "red"));
  UT_ASSERT(!css_str_ieq("red", 3, "re"));
  UT_ASSERT(!css_str_ieq("rex", 3, "red"));
}

UT_TEST(many_tokens_and_free_is_idempotent) {
  char big[64 * 1024];
  size_t n = 0;
  while (n + 8 < sizeof big) {
    memcpy(big + n, "a\\62 c ", 7); /* forces escaped copies */
    n += 7;
  }
  big[n] = '\0';
  lex(big);
  UT_ASSERT(toks.count > 9000);
  expect_str(0, CSS_TOK_IDENT, "abc");
  done();
  done();
}

UT_TEST(cut_short_characters_and_huge_numbers) {
  /* an escape before the first byte of a longer character, at the end */
  UT_ASSERT(css_tokenize("\\\xF0", 2, &toks));
  expect_str(0, CSS_TOK_IDENT, "\xF0");
  done();
  lex("\\\xE2}");
  expect_str(0, CSS_TOK_IDENT, "\xE2");
  expect(1, CSS_TOK_RBRACE);
  lex("0e999 1e999 -1e999px 2147483647");
  UT_ASSERT(tok(0)->number == 0);
  UT_ASSERT(isfinite(tok(2)->number) && tok(2)->number > 1e9);
  UT_ASSERT(isfinite(tok(4)->number) && tok(4)->number < -1e9);
  expect_num(6, CSS_TOK_NUMBER, 2147483647);
  done();
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(empty_input_is_just_eof),
      UT_CASE(simple_rule),
      UT_CASE(comments_vanish_and_whitespace_collapses),
      UT_CASE(numbers_percentages_dimensions),
      UT_CASE(e_without_digits_is_a_unit),
      UT_CASE(strings_with_escapes),
      UT_CASE(unterminated_and_bad_strings),
      UT_CASE(functions_and_urls),
      UT_CASE(idents_with_escapes_dashes_and_unicode),
      UT_CASE(hash_tokens),
      UT_CASE(at_keywords_cdo_cdc_and_punctuation),
      UT_CASE(delims_carry_utf8_code_points),
      UT_CASE(positions_are_line_and_column),
      UT_CASE(case_insensitive_compare),
      UT_CASE(many_tokens_and_free_is_idempotent),
      UT_CASE(cut_short_characters_and_huge_numbers),
  };
  return ut_run("css_tokenizer", cases, UT_COUNT(cases));
}
