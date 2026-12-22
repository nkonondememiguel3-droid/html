#include "css_selector.h"
#include "style.h"
#include "ut.h"

#include <stdio.h>
#include <string.h>

static css_arena *arena;
static dom_document *doc;
static unsigned states[64];
static dom_node *state_nodes[64];
static size_t n_states;
static const dom_node *focused;

static unsigned state_of(const dom_node *el, void *ud) {
  (void)ud;
  for (size_t i = 0; i < n_states; ++i)
    if (state_nodes[i] == el)
      return states[i];
  return 0;
}

static void set_state(const char *id, unsigned s) {
  state_nodes[n_states] = dom_get_by_id(doc, id);
  states[n_states++] = s;
}

static css_sel_result parse(const char *text, css_selector_list *out) {
  css_tokens toks;
  UT_ASSERT(css_tokenize(text, strlen(text), &toks));
  css_sel_result r = css_parse_selectors(
      toks.items, toks.items + toks.count - 1, &arena, out);
  css_tokens_free(&toks);
  return r;
}

static void load(const char *html) {
  dom_destroy(doc);
  doc = NULL;
  n_states = 0;
  focused = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_parse(html, strlen(html), &doc));
}

/* Does `selector` match the element with this id? */
static int matches(const char *selector, const char *id) {
  css_selector_list list;
  css_sel_result r = parse(selector, &list);
  if (r != CSS_SEL_OK)
    fprintf(stderr, "    could not parse '%s' (%d)\n", selector, (int)r);
  UT_ASSERT_EQ_INT(CSS_SEL_OK, r);
  dom_node *el = dom_get_by_id(doc, id);
  UT_ASSERT_NOT_NULL(el);
  css_match_ctx ctx = {state_of, NULL, focused};
  for (size_t i = 0; i < list.count; ++i)
    if (css_selector_matches(&list.items[i], el, &ctx))
      return 1;
  return 0;
}

static uint32_t spec(const char *selector) {
  css_selector_list list;
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse(selector, &list));
  UT_ASSERT_EQ_UINT(1, list.count);
  return list.items[0].specificity;
}

#define SPEC(a, b, c) ((uint32_t)(a) << 20 | (uint32_t)(b) << 10 | (uint32_t)(c))

static void cleanup(void) {
  dom_destroy(doc);
  doc = NULL;
  css_arena_free(&arena);
}

/* --- parsing ------------------------------------------------------------ */

UT_TEST(parses_valid_selectors) {
  static const char *const ok[] = {
      "*", "div", "#a", ".b", "div.b#a", "a > b", "a b", "a+b", "a ~ b",
      "[href]", "[type=text]", "[lang|=en]", "[class~=x i]", "a:hover",
      "li:nth-child(2n+1)", "li:nth-child(odd)", "li:nth-last-child(-n+3)",
      ":not(.x, #y)", ":is(h1, h2) span", ":where(.a)", "a, b , c",
      "input:checked + label", ":root", "p:first-child:last-child",
      "[data-x=\"quoted value\"]", "  div  ", "li:nth-of-type( 2n - 1 )"};
  for (size_t i = 0; i < sizeof ok / sizeof ok[0]; ++i) {
    css_selector_list list;
    css_sel_result r = parse(ok[i], &list);
    if (r != CSS_SEL_OK)
      fprintf(stderr, "    rejected '%s'\n", ok[i]);
    UT_ASSERT_EQ_INT(CSS_SEL_OK, r);
  }
  cleanup();
}

UT_TEST(rejects_invalid_selectors) {
  static const char *const bad[] = {
      "",      ",a",       "a,",      "a >",       "> a",     "a > > b",
      "#",     ".",        "[",       "[=x]",      "[a=]",    "a:nope",
      ":nth-child(x)", ":not()", "a b ,, c", "[a=b x]", "{", "div#"};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
    css_selector_list list;
    css_sel_result r = parse(bad[i], &list);
    if (r != CSS_SEL_INVALID)
      fprintf(stderr, "    accepted '%s' (%d)\n", bad[i], (int)r);
    UT_ASSERT_EQ_INT(CSS_SEL_INVALID, r);
  }
  css_selector_list list;
  UT_ASSERT_EQ_INT(CSS_SEL_UNSUPPORTED, parse("p::marker", &list));
  UT_ASSERT_EQ_INT(CSS_SEL_INVALID, parse("p::before b", &list));
  UT_ASSERT_EQ_INT(CSS_SEL_INVALID, parse("p::before:hover", &list));
  UT_ASSERT_EQ_INT(CSS_SEL_INVALID, parse("p:not(::before)", &list));
  UT_ASSERT_EQ_INT(CSS_SEL_UNSUPPORTED, parse("svg|rect", &list));
  cleanup();
}

UT_TEST(specificity) {
  UT_ASSERT_EQ_UINT(SPEC(0, 0, 0), spec("*"));
  UT_ASSERT_EQ_UINT(SPEC(0, 0, 1), spec("li"));
  UT_ASSERT_EQ_UINT(SPEC(0, 0, 2), spec("ul li"));
  UT_ASSERT_EQ_UINT(SPEC(0, 1, 1), spec("li.x"));
  UT_ASSERT_EQ_UINT(SPEC(1, 0, 0), spec("#a"));
  UT_ASSERT_EQ_UINT(SPEC(1, 1, 1), spec("div#a:hover"));
  UT_ASSERT_EQ_UINT(SPEC(0, 1, 1), spec("a[href]"));
  UT_ASSERT_EQ_UINT(SPEC(1, 0, 1), spec("p:not(#a, .b)")); /* max of args */
  UT_ASSERT_EQ_UINT(SPEC(0, 1, 0), spec(":is(.a, p)"));
  UT_ASSERT_EQ_UINT(SPEC(0, 0, 1), spec(":where(#a) p"));
  UT_ASSERT_EQ_UINT(SPEC(0, 1, 1), spec("li:nth-child(2n)"));
  cleanup();
}

UT_TEST(flags_and_keys) {
  css_selector_list list;
  const char *key;
  size_t len;
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse("ul li.x#y", &list));
  UT_ASSERT_EQ_INT(CSS_KEY_ID, css_selector_key(&list.items[0], &key, &len));
  UT_ASSERT(len == 1 && key[0] == 'y');
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse("li.x.z", &list));
  UT_ASSERT_EQ_INT(CSS_KEY_CLASS, css_selector_key(&list.items[0], &key, &len));
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse("#a LI", &list));
  UT_ASSERT_EQ_INT(CSS_KEY_TYPE, css_selector_key(&list.items[0], &key, &len));
  UT_ASSERT(len == 2 && memcmp(key, "li", 2) == 0); /* lower-cased */
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse(".a > *:hover", &list));
  UT_ASSERT_EQ_INT(CSS_KEY_UNIVERSAL,
                   css_selector_key(&list.items[0], &key, &len));
  UT_ASSERT(list.items[0].flags & CSS_SEL_F_STATE);
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse("a + b", &list));
  UT_ASSERT(list.items[0].flags & CSS_SEL_F_SIBLING);
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse("li:last-child", &list));
  UT_ASSERT(list.items[0].flags & CSS_SEL_F_STRUCTURAL);
  UT_ASSERT(!(list.items[0].flags & CSS_SEL_F_SIBLING));
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse("div:focus-within", &list));
  UT_ASSERT(list.items[0].flags & CSS_SEL_F_FOCUS_WITHIN);
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse(":not(:focus) [x]", &list));
  UT_ASSERT(list.items[0].flags & CSS_SEL_F_STATE);
  UT_ASSERT(list.items[0].flags & CSS_SEL_F_ATTR);
  cleanup();
}

/* --- matching ----------------------------------------------------------- */

UT_TEST(simple_and_compound_matching) {
  load("<div id=d class='card big' title=Hi><p id=p class=x>t</p></div>");
  UT_ASSERT(matches("div", "d"));
  UT_ASSERT(matches("DIV", "d"));
  UT_ASSERT(matches("*", "d"));
  UT_ASSERT(matches("#d", "d"));
  UT_ASSERT(!matches("#D", "d")); /* ids are case-sensitive */
  UT_ASSERT(matches(".card.big", "d"));
  UT_ASSERT(!matches(".card.small", "d"));
  UT_ASSERT(matches("div.card#d", "d"));
  UT_ASSERT(!matches("p.card", "d"));
  UT_ASSERT(matches("span, .card", "d"));
  cleanup();
}

UT_TEST(attribute_matching) {
  load("<a id=a href='https://x.org/page.html' lang=en-US "
       "class='one two' data-k=Value></a>");
  UT_ASSERT(matches("[href]", "a"));
  UT_ASSERT(matches("[HREF]", "a"));
  UT_ASSERT(!matches("[src]", "a"));
  UT_ASSERT(matches("[data-k=Value]", "a"));
  UT_ASSERT(!matches("[data-k=value]", "a"));
  UT_ASSERT(matches("[data-k=value i]", "a"));
  UT_ASSERT(matches("[class~=two]", "a"));
  UT_ASSERT(!matches("[class~=tw]", "a"));
  UT_ASSERT(matches("[lang|=en]", "a"));
  UT_ASSERT(!matches("[lang|=e]", "a"));
  UT_ASSERT(matches("[href^='https:']", "a"));
  UT_ASSERT(matches("[href$=\".html\"]", "a"));
  UT_ASSERT(matches("[href*=x\\.org]", "a"));
  UT_ASSERT(!matches("[href^='']", "a")); /* empty value never matches */
  cleanup();
}

UT_TEST(combinators) {
  load("<ul id=u><li id=a></li><li id=b><span id=s></span></li>"
       "<li id=c></li></ul><p id=p></p>");
  UT_ASSERT(matches("ul li", "a"));
  UT_ASSERT(matches("ul span", "s"));
  UT_ASSERT(matches("ul > li > span", "s"));
  UT_ASSERT(!matches("ul > span", "s"));
  UT_ASSERT(matches("#a + li", "b"));
  UT_ASSERT(!matches("#a + li", "c"));
  UT_ASSERT(matches("#a ~ li", "c"));
  UT_ASSERT(!matches("#c ~ li", "a"));
  UT_ASSERT(matches("ul + p", "p"));
  UT_ASSERT(matches("body > ul li span", "s"));
  UT_ASSERT(matches("html span", "s"));
  /* Backtracking: the first ancestor <li> does not satisfy "li > ul". */
  load("<div id=o class=x><ul><li><div><span id=s></span></div></li></ul>"
       "</div>");
  UT_ASSERT(matches(".x > ul span", "s"));
  UT_ASSERT(!matches(".x > div span", "s"));
  cleanup();
}

UT_TEST(structural_pseudo_classes) {
  load("<ul><li id=a></li><!--c--><li id=b></li>text<li id=c></li></ul>"
       "<div><p id=p1></p><span id=s></span><p id=p2></p></div>"
       "<section id=e><!-- only a comment --></section>"
       "<section id=f> </section>");
  UT_ASSERT(matches(":first-child", "a"));
  UT_ASSERT(!matches(":first-child", "b"));
  UT_ASSERT(matches(":last-child", "c"));
  UT_ASSERT(!matches(":only-child", "a"));
  UT_ASSERT(matches("li:nth-child(2)", "b"));
  UT_ASSERT(matches(":nth-child(odd)", "a"));
  UT_ASSERT(matches(":nth-child(odd)", "c"));
  UT_ASSERT(!matches(":nth-child(even)", "c"));
  UT_ASSERT(matches(":nth-child(2n+1)", "c"));
  UT_ASSERT(matches(":nth-child(-n+2)", "b"));
  UT_ASSERT(!matches(":nth-child(-n+2)", "c"));
  UT_ASSERT(matches(":nth-last-child(1)", "c"));
  UT_ASSERT(matches(":nth-last-child(3)", "a"));
  UT_ASSERT(matches("p:first-of-type", "p1"));
  UT_ASSERT(matches("p:last-of-type", "p2"));
  UT_ASSERT(matches("span:only-of-type", "s"));
  UT_ASSERT(matches("p:nth-of-type(2)", "p2"));
  UT_ASSERT(matches("p:nth-last-of-type(2)", "p1"));
  UT_ASSERT(matches(":empty", "e"));  /* comments do not count */
  UT_ASSERT(!matches(":empty", "f")); /* whitespace text does */
  UT_ASSERT(!matches(":root", "a"));
  cleanup();
}

UT_TEST(root_and_negation) {
  load("<p id=p class=x></p><p id=q></p>");
  dom_node *html = dom_html(doc);
  css_selector_list list;
  UT_ASSERT_EQ_INT(CSS_SEL_OK, parse(":root", &list));
  css_match_ctx ctx = {state_of, NULL, NULL};
  UT_ASSERT(css_selector_matches(&list.items[0], html, &ctx));
  UT_ASSERT(matches("p:not(.x)", "q"));
  UT_ASSERT(!matches("p:not(.x)", "p"));
  UT_ASSERT(matches(":not(#q, span)", "p"));
  UT_ASSERT(matches(":is(span, .x)", "p"));
  UT_ASSERT(!matches(":where(span, #q)", "p"));
  UT_ASSERT(matches("body :is(p)", "q"));
  cleanup();
}

UT_TEST(state_pseudo_classes) {
  load("<div id=box><button id=b>Go</button><input id=i disabled>"
       "<input id=c type=checkbox checked><a id=l href=x>l</a><a id=n>n</a>"
       "</div>");
  UT_ASSERT(!matches("button:hover", "b"));
  set_state("b", STYLE_STATE_HOVER | STYLE_STATE_ACTIVE);
  UT_ASSERT(matches("button:hover", "b"));
  UT_ASSERT(matches("button:active", "b"));
  UT_ASSERT(!matches("button:focus", "b"));
  set_state("i", STYLE_STATE_FOCUS);
  UT_ASSERT(matches(":focus", "i"));
  UT_ASSERT(matches(":focus-visible", "i"));
  focused = dom_get_by_id(doc, "i");
  UT_ASSERT(matches(":focus-within", "box"));
  UT_ASSERT(matches(":focus-within", "i"));
  UT_ASSERT(!matches(":focus-within", "b"));
  UT_ASSERT(matches(":disabled", "i"));
  UT_ASSERT(matches(":enabled", "b"));
  UT_ASSERT(!matches(":enabled", "box")); /* not a form control */
  UT_ASSERT(matches(":checked", "c"));
  UT_ASSERT(matches(":link", "l"));
  UT_ASSERT(matches(":any-link", "l"));
  UT_ASSERT(!matches(":link", "n"));
  UT_ASSERT(!matches(":visited", "l"));
  cleanup();
}

UT_TEST(many_selectors_share_the_arena) {
  css_selector_list list;
  char buf[64];
  for (int i = 0; i < 2000; ++i) {
    snprintf(buf, sizeof buf, "div#id%d > .cls%d:hover, li:nth-child(%dn)",
             i, i, i % 7 + 1);
    UT_ASSERT_EQ_INT(CSS_SEL_OK, parse(buf, &list));
    UT_ASSERT_EQ_UINT(2, list.count);
  }
  cleanup();
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(parses_valid_selectors),
      UT_CASE(rejects_invalid_selectors),
      UT_CASE(specificity),
      UT_CASE(flags_and_keys),
      UT_CASE(simple_and_compound_matching),
      UT_CASE(attribute_matching),
      UT_CASE(combinators),
      UT_CASE(structural_pseudo_classes),
      UT_CASE(root_and_negation),
      UT_CASE(state_pseudo_classes),
      UT_CASE(many_selectors_share_the_arena),
  };
  ut_set_teardown(cleanup);
  return ut_run("css_selector", cases, UT_COUNT(cases));
}
