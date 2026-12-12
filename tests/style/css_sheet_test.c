#include "css_sheet.h"
#include "style.h"
#include "ut.h"

#include <stdio.h>
#include <string.h>

static css_sheet sheet;

typedef struct {
  char text[2048];
  size_t len;
  int count;
} logbuf;

static logbuf logs;

static void on_log(unsigned line, unsigned col, const char *msg, void *ud) {
  logbuf *l = ud;
  ++l->count;
  int n = snprintf(l->text + l->len, sizeof l->text - l->len, "%u:%u %s\n",
                   line, col, msg);
  if (n > 0 && l->len + (size_t)n < sizeof l->text)
    l->len += (size_t)n;
}

static void parse(const char *css) {
  css_sheet_free(&sheet);
  memset(&logs, 0, sizeof logs);
  UT_ASSERT(css_sheet_parse(css, strlen(css), &sheet, on_log, &logs));
}

static const css_decl *rule_decl(size_t rule, size_t i) {
  UT_ASSERT(rule < sheet.rule_count);
  UT_ASSERT(i < sheet.rules[rule].decl_count);
  return &sheet.decls.items[sheet.rules[rule].decl_begin + i];
}

static int logged(const char *needle) {
  return strstr(logs.text, needle) != NULL;
}

static void done(void) { css_sheet_free(&sheet); }

UT_TEST(empty_and_whitespace_sheets) {
  parse("");
  UT_ASSERT_EQ_UINT(0, sheet.rule_count);
  parse("  \n /* only a comment */ <!-- -->  ");
  UT_ASSERT_EQ_UINT(0, sheet.rule_count);
  UT_ASSERT_EQ_INT(0, logs.count);
  done();
}

UT_TEST(rules_and_declarations) {
  parse("p { color: red; margin: 0 }\n"
        "#a .b, li:hover { width: 10px !important; display: block; }");
  UT_ASSERT_EQ_UINT(3, sheet.rule_count); /* the list gives two rules */
  UT_ASSERT_EQ_UINT(5, sheet.rules[0].decl_count); /* color + 4 margins */
  UT_ASSERT_EQ_INT(CSS_PROP_COLOR, rule_decl(0, 0)->prop);
  UT_ASSERT_EQ_UINT(2, sheet.rules[1].decl_count);
  UT_ASSERT(rule_decl(1, 0)->important);
  UT_ASSERT(!rule_decl(1, 1)->important);
  /* Both selectors share the same declarations. */
  UT_ASSERT_EQ_UINT(sheet.rules[1].decl_begin, sheet.rules[2].decl_begin);
  UT_ASSERT(sheet.rules[0].order < sheet.rules[1].order);
  UT_ASSERT(sheet.flags & CSS_SEL_F_STATE);
  UT_ASSERT_EQ_INT(0, logs.count);
  done();
}

UT_TEST(important_variants) {
  parse("a { color: red ! IMPORTANT; width: 1px!important }");
  UT_ASSERT(rule_decl(0, 0)->important);
  UT_ASSERT(rule_decl(0, 1)->important);
  parse("a { color: red !importantx; }");
  UT_ASSERT_EQ_UINT(0, sheet.rules[0].decl_count);
  UT_ASSERT(logged("invalid value"));
  done();
}

UT_TEST(bad_declarations_are_dropped_individually) {
  parse("a {\n  colour: red;\n  width: -1px;\n  color: blue;\n"
        "  : x;\n  height 10px;\n  display: block\n}");
  UT_ASSERT_EQ_UINT(2, sheet.rules[0].decl_count);
  UT_ASSERT_EQ_INT(CSS_PROP_COLOR, rule_decl(0, 0)->prop);
  UT_ASSERT_EQ_INT(CSS_PROP_DISPLAY, rule_decl(0, 1)->prop);
  UT_ASSERT(logged("2:3 unknown property 'colour'"));
  UT_ASSERT(logged("3:3 invalid value for 'width'"));
  UT_ASSERT(logged("5:3 expected a property name"));
  UT_ASSERT(logged("6:3 expected ':' after 'height'"));
  UT_ASSERT_EQ_INT(4, logs.count);
  done();
}

UT_TEST(bad_selectors_drop_the_whole_rule) {
  parse("a, b!! { color: red }\np { color: blue }\n"
        "q::before { content: 'x' }\n");
  UT_ASSERT_EQ_UINT(1, sheet.rule_count);
  UT_ASSERT(logged("1:1 invalid selector"));
  UT_ASSERT(logged("3:1 unsupported selector"));
  done();
}

UT_TEST(unsupported_features_are_reported_not_fatal) {
  parse("@import url(x.css);\n"
        "@media (max-width: 600px) { p { color: red } }\n"
        "a { box-shadow: 0 0 1px red; --brand: red; color: var(--brand);"
        " width: calc(100% - 4px); color: green }\n");
  UT_ASSERT_EQ_UINT(1, sheet.rule_count);
  UT_ASSERT_EQ_UINT(1, sheet.rules[0].decl_count); /* color: green */
  UT_ASSERT(logged("1:1 @import is not supported"));
  UT_ASSERT(logged("2:1 @media is not supported"));
  UT_ASSERT(logged("'box-shadow' is not supported"));
  UT_ASSERT(logged("'width' uses a value that is not supported"));
  done();
}

UT_TEST(recovers_from_unbalanced_input) {
  parse("a { color: red; ] } b { color: blue }"); /* stray closer */
  UT_ASSERT_EQ_UINT(2, sheet.rule_count);
  UT_ASSERT_EQ_UINT(1, sheet.rules[1].decl_count);

  /* An open '(' swallows the rest of the sheet, as in browsers. */
  parse("a { color: red; ( } b { color: blue }");
  UT_ASSERT_EQ_UINT(1, sheet.rule_count);
  UT_ASSERT_EQ_UINT(1, sheet.rules[0].decl_count);

  parse("a { width: 1px; } } c { color: red }"); /* stray '}' */
  UT_ASSERT_EQ_UINT(1, sheet.rule_count);        /* "} c {...}" is junk */

  parse("a { color: red"); /* EOF closes the block */
  UT_ASSERT_EQ_UINT(1, sheet.rule_count);
  UT_ASSERT_EQ_UINT(1, sheet.rules[0].decl_count);

  parse("a { b { color: red } color: blue; }"); /* nesting: not supported */
  UT_ASSERT_EQ_UINT(1, sheet.rule_count);
  UT_ASSERT_EQ_UINT(1, sheet.rules[0].decl_count); /* color: blue kept */
  UT_ASSERT(logged("nested"));

  parse("a"); /* prelude without a block */
  UT_ASSERT_EQ_UINT(0, sheet.rule_count);
  UT_ASSERT(logged("expected '{'"));

  parse("a { color: \"unterminated\n; width: 1px }");
  UT_ASSERT_EQ_UINT(1, sheet.rule_count);
  done();
}

UT_TEST(inline_style_attribute) {
  css_decl_list list = {0};
  css_arena *arena = NULL;
  memset(&logs, 0, sizeof logs);
  const char *css = "color: red; padding: 1px 2px; bogus: 1; ";
  UT_ASSERT(css_parse_inline(css, strlen(css), &list, &arena, on_log, &logs));
  UT_ASSERT_EQ_UINT(5, list.count);
  UT_ASSERT_EQ_INT(1, logs.count);
  css_decl_list_free(&list);
  UT_ASSERT(css_parse_inline("", 0, &list, &arena, NULL, NULL));
  UT_ASSERT_EQ_UINT(0, list.count);
  css_decl_list_free(&list);
  css_arena_free(&arena);
}

UT_TEST(no_log_callback_is_fine) {
  css_sheet s;
  const char *css = "a { colour: red } ::x {}";
  UT_ASSERT(css_sheet_parse(css, strlen(css), &s, NULL, NULL));
  UT_ASSERT_EQ_UINT(2, s.problems);
  css_sheet_free(&s);
}

UT_TEST(large_sheet) {
  static char css[200 * 1024];
  size_t n = 0;
  for (int i = 0; i < 2000; ++i)
    n += (size_t)snprintf(css + n, sizeof css - n,
                          ".c%d > li:nth-child(odd), #i%d { margin: %dpx; "
                          "color: #%06x; }\n",
                          i, i, i % 40, i * 997 % 0xFFFFFF);
  parse(css);
  UT_ASSERT_EQ_UINT(4000, sheet.rule_count);
  UT_ASSERT_EQ_INT(0, logs.count);
  done();
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(empty_and_whitespace_sheets),
      UT_CASE(rules_and_declarations),
      UT_CASE(important_variants),
      UT_CASE(bad_declarations_are_dropped_individually),
      UT_CASE(bad_selectors_drop_the_whole_rule),
      UT_CASE(unsupported_features_are_reported_not_fatal),
      UT_CASE(recovers_from_unbalanced_input),
      UT_CASE(inline_style_attribute),
      UT_CASE(no_log_callback_is_fine),
      UT_CASE(large_sheet),
  };
  ut_set_teardown(done);
  return ut_run("css_sheet", cases, UT_COUNT(cases));
}
