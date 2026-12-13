/*
 * textedit_test.c - the text field editing model.
 */
#include "textedit.h"
#include "ut.h"

#include <string.h>

static textedit te;

static void teardown(void) { te_free(&te); }

static void start(const char *text, int multiline) {
  te_free(&te);
  te_init(&te, multiline);
  UT_ASSERT(te_set(&te, text, strlen(text)));
}

static void type(const char *s) { te_insert(&te, s, strlen(s)); }

UT_TEST(typing_inserts_at_the_caret) {
  start("", 0);
  UT_ASSERT_EQ_STR("", te.text);
  type("helo");
  UT_ASSERT_EQ_STR("helo", te.text);
  te_move(&te, -1, 0, 0);
  type("l");
  UT_ASSERT_EQ_STR("hello", te.text);
  UT_ASSERT_EQ_UINT(4, te.caret);
  te_set_caret(&te, 0, 0);
  type("\xC2\xBF"); /* inverted question mark, 2 bytes */
  UT_ASSERT_EQ_STR("\xC2\xBFhello", te.text);
  UT_ASSERT_EQ_UINT(2, te.caret);
  UT_ASSERT_EQ_UINT(6, te_chars(&te));
  teardown();
}

UT_TEST(set_puts_the_caret_at_the_end) {
  start("abc", 0);
  UT_ASSERT_EQ_UINT(3, te.caret);
  UT_ASSERT_EQ_UINT(3, te.anchor);
  size_t a, b;
  UT_ASSERT(!te_selection(&te, &a, &b));
  teardown();
}

UT_TEST(a_selection_is_replaced) {
  start("hello world", 0);
  te_set_caret(&te, 0, 0);
  te_set_caret(&te, 5, 1);
  size_t a, b;
  UT_ASSERT(te_selection(&te, &a, &b));
  UT_ASSERT_EQ_UINT(0, a);
  UT_ASSERT_EQ_UINT(5, b);
  type("goodbye");
  UT_ASSERT_EQ_STR("goodbye world", te.text);
  UT_ASSERT(!te_selection(&te, &a, &b));
  /* a backwards selection, deleted */
  te_set_caret(&te, 13, 0);
  te_set_caret(&te, 7, 1);
  UT_ASSERT(te_delete(&te, -1, 0));
  UT_ASSERT_EQ_STR("goodbye", te.text);
  UT_ASSERT_EQ_UINT(7, te.caret);
  teardown();
}

UT_TEST(moves_collapse_a_selection_to_its_edge) {
  start("abcdef", 0);
  te_set_caret(&te, 2, 0);
  te_set_caret(&te, 4, 1);
  te_move(&te, -1, 0, 0);
  UT_ASSERT_EQ_UINT(2, te.caret);
  te_set_caret(&te, 4, 1);
  te_move(&te, 1, 0, 0);
  UT_ASSERT_EQ_UINT(4, te.caret);
  UT_ASSERT_EQ_UINT(4, te.anchor);
  /* shift+arrows grow it */
  te_move(&te, 1, 0, 1);
  te_move(&te, 1, 0, 1);
  size_t a, b;
  UT_ASSERT(te_selection(&te, &a, &b));
  UT_ASSERT(a == 4 && b == 6);
  te_move(&te, 1, 0, 1); /* at the end: stays */
  UT_ASSERT_EQ_UINT(6, te.caret);
  te_select_all(&te);
  UT_ASSERT(te_selection(&te, &a, &b));
  UT_ASSERT(a == 0 && b == 6);
  teardown();
}

UT_TEST(characters_include_their_combining_marks) {
  /* e + combining acute, a flag (two regional indicators are separate
   * code points but U+FE0F and ZWJ sequences stay together) */
  start("e\xCC\x81x", 0); /* 4 bytes: e, U+0301 (2), x */
  UT_ASSERT_EQ_UINT(3, te_prev(&te, 4));
  UT_ASSERT_EQ_UINT(0, te_prev(&te, 3));
  UT_ASSERT_EQ_UINT(3, te_next(&te, 0));
  UT_ASSERT(te_delete(&te, -1, 0)); /* x */
  UT_ASSERT(te_delete(&te, -1, 0)); /* e + accent together */
  UT_ASSERT_EQ_STR("", te.text);
  /* woman + ZWJ + laptop: one character */
  start("a\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB", 0);
  te_set_caret(&te, 1, 0);
  te_move(&te, 1, 0, 0);
  UT_ASSERT_EQ_UINT(te.len, te.caret);
  /* a caret inside a character snaps to its start */
  te_set_caret(&te, 3, 0);
  UT_ASSERT_EQ_UINT(1, te.caret);
  teardown();
}

UT_TEST(word_moves_and_deletes) {
  start("one two  three", 0);
  te_set_caret(&te, 0, 0);
  te_move(&te, 1, 1, 0);
  UT_ASSERT_EQ_UINT(4, te.caret); /* start of "two" */
  te_move(&te, 1, 1, 0);
  UT_ASSERT_EQ_UINT(9, te.caret); /* start of "three" */
  te_move(&te, 1, 1, 0);
  UT_ASSERT_EQ_UINT(14, te.caret); /* the end */
  te_move(&te, -1, 1, 0);
  UT_ASSERT_EQ_UINT(9, te.caret);
  te_move(&te, -1, 1, 0);
  UT_ASSERT_EQ_UINT(4, te.caret);
  /* ctrl+backspace: back to the start of the word */
  te_set_caret(&te, 7, 0);
  UT_ASSERT(te_delete(&te, -1, 1));
  UT_ASSERT_EQ_STR("one   three", te.text);
  /* ctrl+delete: to the start of the next word */
  te_set_caret(&te, 0, 0);
  UT_ASSERT(te_delete(&te, 1, 1));
  UT_ASSERT_EQ_STR("three", te.text);
  /* punctuation is a word of its own */
  start("a.b", 0);
  te_set_caret(&te, 0, 0);
  te_move(&te, 1, 1, 0);
  UT_ASSERT_EQ_UINT(1, te.caret);
  teardown();
}

UT_TEST(nothing_to_delete) {
  start("ab", 0);
  te_set_caret(&te, 0, 0);
  UT_ASSERT(!te_delete(&te, -1, 0));
  te_set_caret(&te, 2, 0);
  UT_ASSERT(!te_delete(&te, 1, 0));
  UT_ASSERT(!te_insert(&te, "", 0));
  UT_ASSERT_EQ_STR("ab", te.text);
  teardown();
}

UT_TEST(single_line_filters_line_breaks) {
  start("", 0);
  type("a\r\nb\nc\td\x01");
  UT_ASSERT_EQ_STR("a b c d", te.text);
  start("", 1);
  type("a\r\nb\rc\td");
  UT_ASSERT_EQ_STR("a\nb\nc\td", te.text);
  teardown();
}

UT_TEST(invalid_utf8_becomes_replacement_characters) {
  start("", 0);
  type("a\xFF" "b\xE2\x82");
  UT_ASSERT_EQ_STR("a\xEF\xBF\xBD" "b\xEF\xBF\xBD", te.text);
  teardown();
}

UT_TEST(max_chars_cuts_what_is_typed) {
  start("abc", 0);
  te.max_chars = 5;
  type("\xC3\xA9\xC3\xA9\xC3\xA9"); /* three e-acute: two fit */
  UT_ASSERT_EQ_STR("abc\xC3\xA9\xC3\xA9", te.text);
  UT_ASSERT(!te_insert(&te, "z", 1));
  /* replacing a selection frees room */
  te_set_caret(&te, 0, 0);
  te_set_caret(&te, 1, 1);
  UT_ASSERT(te_insert(&te, "xy", 2));
  UT_ASSERT_EQ_STR("xbc\xC3\xA9\xC3\xA9", te.text);
  teardown();
}

UT_TEST(long_text_grows_the_buffer) {
  start("", 1);
  for (int i = 0; i < 1000; ++i)
    type("0123456789");
  UT_ASSERT_EQ_UINT(10000, te.len);
  UT_ASSERT_EQ_UINT(10000, strlen(te.text));
  te_select_all(&te);
  UT_ASSERT(te_delete(&te, 1, 0));
  UT_ASSERT_EQ_UINT(0, te.len);
  teardown();
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(typing_inserts_at_the_caret),
      UT_CASE(set_puts_the_caret_at_the_end),
      UT_CASE(a_selection_is_replaced),
      UT_CASE(moves_collapse_a_selection_to_its_edge),
      UT_CASE(characters_include_their_combining_marks),
      UT_CASE(word_moves_and_deletes),
      UT_CASE(nothing_to_delete),
      UT_CASE(single_line_filters_line_breaks),
      UT_CASE(invalid_utf8_becomes_replacement_characters),
      UT_CASE(max_chars_cuts_what_is_typed),
      UT_CASE(long_text_grows_the_buffer),
  };
  ut_set_teardown(teardown);
  return ut_run("textedit", cases, UT_COUNT(cases));
}
