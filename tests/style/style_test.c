#include "style.h"
#include "ut.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- helpers ------------------------------------------------------------ */

static dom_document *doc;
static style_engine *eng;

typedef struct {
  int count;
  char text[2048];
  size_t len;
} logbuf;
static logbuf logs;

static void on_log(const char *where, unsigned line, unsigned col,
                   const char *msg, void *ud) {
  logbuf *l = ud;
  ++l->count;
  int n = snprintf(l->text + l->len, sizeof l->text - l->len, "%s:%u:%u %s\n",
                   where, line, col, msg);
  if (n > 0 && l->len + (size_t)n < sizeof l->text)
    l->len += (size_t)n;
}

static void setup(const char *html) {
  style_engine_destroy(eng);
  dom_destroy(doc);
  eng = NULL;
  doc = NULL;
  memset(&logs, 0, sizeof logs);
  UT_ASSERT_EQ_INT(DOM_OK, dom_parse(html, strlen(html), &doc));
  UT_ASSERT_EQ_INT(STYLE_OK, style_engine_create(doc, &eng));
  style_set_log(eng, on_log, &logs);
  style_set_viewport(eng, 800, 600);
}

static void teardown(void) {
  style_engine_destroy(eng);
  dom_destroy(doc);
  eng = NULL;
  doc = NULL;
}

static size_t compute(void) {
  size_t n = 0;
  UT_ASSERT_EQ_INT(STYLE_OK, style_compute(eng, &n));
  return n;
}

static const style_computed *cs(const char *id) {
  dom_node *n = dom_get_by_id(doc, id);
  UT_ASSERT_NOT_NULL(n);
  const style_computed *c = style_get(eng, n);
  UT_ASSERT_NOT_NULL(c);
  return c;
}

static int near(float a, float b) { return fabsf(a - b) < 0.01f; }

static int is_color(style_color c, uint8_t r, uint8_t g, uint8_t b,
                    uint8_t a) {
  return c.r == r && c.g == g && c.b == b && c.a == a;
}

static int sheet(const char *css) {
  int id = -1;
  UT_ASSERT_EQ_INT(STYLE_OK,
                   style_add_sheet(eng, "test.css", css, strlen(css), &id));
  return id;
}

/* --- defaults ----------------------------------------------------------- */

UT_TEST(engine_rejects_bad_arguments) {
  style_engine *e = (style_engine *)1;
  UT_ASSERT_EQ_INT(STYLE_ERR_INVALID_ARG, style_engine_create(NULL, &e));
  UT_ASSERT_NULL(e);
  style_engine_destroy(NULL);
  UT_ASSERT_NULL(style_get(NULL, NULL));
  UT_ASSERT_EQ_INT(STYLE_ERR_INVALID_ARG, style_compute(NULL, NULL));
}

UT_TEST(nothing_before_first_compute) {
  setup("<p id=p>x</p>");
  UT_ASSERT_NULL(style_get(eng, dom_get_by_id(doc, "p")));
  teardown();
}

UT_TEST(user_agent_defaults) {
  setup("<div id=d><p id=p>t</p><span id=s>s</span><h1 id=h>H</h1>"
        "<ul id=u><li id=li>i</li></ul><b id=b>b</b>"
        "<a id=a href=x>a</a></div>");
  compute();
  UT_ASSERT_EQ_INT(STYLE_DISPLAY_BLOCK, cs("d")->display);
  UT_ASSERT_EQ_INT(STYLE_DISPLAY_INLINE, cs("s")->display);
  UT_ASSERT_EQ_INT(STYLE_DISPLAY_LIST_ITEM, cs("li")->display);
  UT_ASSERT_EQ_INT(STYLE_DISPLAY_NONE, style_get(eng, dom_head(doc))->display);
  UT_ASSERT_EQ_INT(STYLE_DISPLAY_BLOCK, style_get(eng, dom_html(doc))->display);
  /* body margin 8px; p margins 1em = 16px */
  const style_computed *body = style_get(eng, dom_body(doc));
  UT_ASSERT(near(body->margin[STYLE_LEFT].value, 8));
  UT_ASSERT(near(cs("p")->margin[STYLE_TOP].value, 16));
  UT_ASSERT_EQ_INT(STYLE_UNIT_PX, cs("p")->margin[STYLE_TOP].unit);
  /* h1: 2em font, bold, margins .67em of its own size */
  UT_ASSERT(near(cs("h")->font_size, 32));
  UT_ASSERT_EQ_UINT(700, cs("h")->font_weight);
  UT_ASSERT(near(cs("h")->margin[STYLE_TOP].value, 21.44f));
  UT_ASSERT(near(cs("u")->padding[STYLE_LEFT].value, 40));
  UT_ASSERT_EQ_UINT(700, cs("b")->font_weight);
  UT_ASSERT(is_color(cs("a")->color, 0, 0, 0xEE, 255));
  UT_ASSERT(cs("a")->text_decoration & STYLE_DECORATION_UNDERLINE);
  UT_ASSERT_EQ_INT(STYLE_CURSOR_POINTER, cs("a")->cursor);
  UT_ASSERT_EQ_UINT(STYLE_LIST_DISC, cs("li")->list_style_type);
  /* initial values */
  const style_computed *s = cs("s");
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, s->width.unit);
  UT_ASSERT_EQ_INT(STYLE_UNIT_NONE, s->max_width.unit);
  UT_ASSERT(near(s->opacity, 1));
  UT_ASSERT(near(s->flex_shrink, 1));
  UT_ASSERT(s->z_index_auto);
  UT_ASSERT(is_color(s->background_color, 0, 0, 0, 0));
  UT_ASSERT(is_color(s->color, 0, 0, 0, 255));
  UT_ASSERT(near(s->border_width[STYLE_TOP], 0)); /* style none => 0 */
  UT_ASSERT_EQ_STR("sans-serif", s->font_family);
  UT_ASSERT(near(s->font_size, 16));
  UT_ASSERT_EQ_INT(STYLE_UNIT_NORMAL, s->line_height.unit);
  teardown();
}

/* --- cascade ------------------------------------------------------------ */

UT_TEST(specificity_and_source_order) {
  setup("<p id=p class='a b'>x</p>");
  sheet("p { color: red }  .a { color: green }  p { color: blue }"
        "#p { width: 10px } p.a.b { width: 20px } .a { width: 30px }");
  compute();
  UT_ASSERT(is_color(cs("p")->color, 0, 128, 0, 255)); /* .a beats p */
  UT_ASSERT(near(cs("p")->width.value, 10));            /* id wins */
  teardown();
}

UT_TEST(later_sheets_win_ties) {
  setup("<style>p { color: red }</style><p id=p>x</p>");
  sheet("p { color: blue }");
  compute();
  UT_ASSERT(is_color(cs("p")->color, 0, 0, 255, 255));
  teardown();
}

UT_TEST(important_and_inline_ordering) {
  setup("<p id=p style='color: red; width: 5px !important; height: 7px'>"
        "</p>");
  sheet("#p { color: green; width: 50px !important; height: 70px "
        "!important }"
        "p { margin-top: 3px !important } #p { margin-top: 9px }");
  compute();
  UT_ASSERT(is_color(cs("p")->color, 255, 0, 0, 255)); /* inline > #id */
  UT_ASSERT(near(cs("p")->width.value, 5));  /* inline !imp > author !imp */
  UT_ASSERT(near(cs("p")->height.value, 70)); /* author !imp > inline */
  UT_ASSERT(near(cs("p")->margin[STYLE_TOP].value, 3)); /* !imp > id */
  teardown();
}

UT_TEST(last_declaration_in_a_block_wins) {
  setup("<p id=p></p>");
  sheet("p { color: red; color: lime; margin: 1px; margin-left: 4px }");
  compute();
  UT_ASSERT(is_color(cs("p")->color, 0, 255, 0, 255));
  UT_ASSERT(near(cs("p")->margin[STYLE_LEFT].value, 4));
  UT_ASSERT(near(cs("p")->margin[STYLE_RIGHT].value, 1));
  teardown();
}

UT_TEST(inheritance_and_global_keywords) {
  setup("<div id=d><p id=p><span id=s>x</span></p></div>");
  sheet("#d { color: rgb(1,2,3); width: 50px; font-family: Georgia, serif; "
        "border: 1px solid }"
        "#p { width: inherit; border-color: inherit; color: initial }"
        "#s { color: unset; width: unset }");
  compute();
  UT_ASSERT(is_color(cs("p")->color, 0, 0, 0, 255)); /* initial */
  UT_ASSERT(near(cs("p")->width.value, 50));          /* inherit */
  UT_ASSERT_EQ_STR("Georgia, serif", cs("s")->font_family);
  UT_ASSERT(is_color(cs("s")->color, 0, 0, 0, 255)); /* unset = inherit */
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, cs("s")->width.unit); /* unset=initial */
  /* border-color inherits the parent's *computed* (currentColor -> rgb) */
  UT_ASSERT(is_color(cs("p")->border_color[STYLE_TOP], 1, 2, 3, 255));
  teardown();
}

UT_TEST(current_color_resolves_per_element) {
  setup("<div id=d><p id=p></p></div>");
  sheet("#d { color: red; border: 2px solid; background: currentColor }"
        "#p { color: blue; border: 1px solid }");
  compute();
  UT_ASSERT(is_color(cs("d")->border_color[STYLE_LEFT], 255, 0, 0, 255));
  UT_ASSERT(is_color(cs("d")->background_color, 255, 0, 0, 255));
  UT_ASSERT(is_color(cs("p")->border_color[STYLE_LEFT], 0, 0, 255, 255));
  UT_ASSERT(near(cs("p")->border_width[STYLE_LEFT], 1));
  teardown();
}

/* --- units -------------------------------------------------------------- */

UT_TEST(relative_units) {
  setup("<div id=d><p id=p><span id=s></span></p></div>");
  sheet("html { font-size: 20px }"
        "#d { font-size: 2em; width: 50vw; height: 10vh; margin-left: 2rem;"
        "     padding-top: 1vmin; padding-bottom: 1vmax }"
        "#p { font-size: 50%; width: 3em; line-height: 150% }"
        "#s { font-size: smaller; line-height: 1.2; letter-spacing: .1em }");
  compute();
  UT_ASSERT(near(cs("d")->font_size, 40));
  UT_ASSERT(near(cs("d")->width.value, 400));
  UT_ASSERT(near(cs("d")->height.value, 60));
  UT_ASSERT(near(cs("d")->margin[STYLE_LEFT].value, 40)); /* rem = 20 */
  UT_ASSERT(near(cs("d")->padding[STYLE_TOP].value, 6));
  UT_ASSERT(near(cs("d")->padding[STYLE_BOTTOM].value, 8));
  UT_ASSERT(near(cs("p")->font_size, 20));
  UT_ASSERT(near(cs("p")->width.value, 60)); /* em of its own font-size */
  UT_ASSERT_EQ_INT(STYLE_UNIT_PX, cs("p")->line_height.unit);
  UT_ASSERT(near(cs("p")->line_height.value, 30));
  UT_ASSERT(near(cs("s")->font_size, 20 / 1.2f));
  UT_ASSERT_EQ_INT(STYLE_UNIT_NUMBER, cs("s")->line_height.unit);
  UT_ASSERT(near(cs("s")->letter_spacing, 20 / 1.2f * 0.1f));
  teardown();
}

UT_TEST(percentages_stay_percentages) {
  setup("<div id=d></div>");
  sheet("#d { width: 50%; margin: 10%; border-radius: 50%; flex-basis: 25% }");
  compute();
  UT_ASSERT_EQ_INT(STYLE_UNIT_PERCENT, cs("d")->width.unit);
  UT_ASSERT(near(cs("d")->width.value, 50));
  UT_ASSERT_EQ_INT(STYLE_UNIT_PERCENT, cs("d")->margin[STYLE_TOP].unit);
  UT_ASSERT_EQ_INT(STYLE_UNIT_PERCENT,
                   cs("d")->border_radius[STYLE_TOP_LEFT].unit);
  UT_ASSERT_EQ_INT(STYLE_UNIT_PERCENT, cs("d")->flex_basis.unit);
  teardown();
}

UT_TEST(font_weight_bolder_lighter) {
  setup("<div id=a><b id=b><b id=c>x</b></b></div><p id=l>y</p>");
  sheet("#a { font-weight: 300 } #l { font-weight: lighter }");
  compute();
  UT_ASSERT_EQ_UINT(400, cs("b")->font_weight); /* bolder than 300 */
  UT_ASSERT_EQ_UINT(700, cs("c")->font_weight); /* bolder than 400 */
  UT_ASSERT_EQ_UINT(100, cs("l")->font_weight); /* lighter than 400 */
  teardown();
}

UT_TEST(display_blockification) {
  setup("<div id=f><span id=i>a</span><a id=ib>b</a></div>"
        "<span id=abs>c</span>");
  sheet("#f { display: flex } #ib { display: inline-flex }"
        "#abs { position: absolute }");
  compute();
  UT_ASSERT_EQ_INT(STYLE_DISPLAY_BLOCK, cs("i")->display);
  UT_ASSERT_EQ_INT(STYLE_DISPLAY_FLEX, cs("ib")->display);
  UT_ASSERT_EQ_INT(STYLE_DISPLAY_BLOCK, cs("abs")->display);
  teardown();
}

UT_TEST(flex_and_box_properties) {
  setup("<div id=d></div>");
  sheet("#d { display: flex; flex-flow: column wrap; justify-content: center;"
        " align-items: flex-end; gap: 4px 2em; flex: 2 0 auto; order: -1;"
        " overflow: hidden; box-sizing: border-box; z-index: 3;"
        " opacity: .5; border-radius: 4px 8px; inset: 1px auto }");
  compute();
  const style_computed *c = cs("d");
  UT_ASSERT_EQ_INT(STYLE_FLEX_COLUMN, c->flex_direction);
  UT_ASSERT_EQ_INT(STYLE_FLEX_WRAP, c->flex_wrap);
  UT_ASSERT_EQ_INT(STYLE_ALIGN_CENTER, c->justify_content);
  UT_ASSERT_EQ_INT(STYLE_ALIGN_END, c->align_items);
  UT_ASSERT(near(c->row_gap.value, 4));
  UT_ASSERT(near(c->column_gap.value, 32));
  UT_ASSERT(near(c->flex_grow, 2));
  UT_ASSERT(near(c->flex_shrink, 0));
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, c->flex_basis.unit);
  UT_ASSERT_EQ_INT(-1, c->order);
  UT_ASSERT_EQ_INT(STYLE_OVERFLOW_HIDDEN, c->overflow_y);
  UT_ASSERT_EQ_INT(STYLE_BOX_BORDER, c->box_sizing);
  UT_ASSERT(!c->z_index_auto);
  UT_ASSERT_EQ_INT(3, c->z_index);
  UT_ASSERT(near(c->opacity, .5f));
  UT_ASSERT(near(c->border_radius[STYLE_BOTTOM_RIGHT].value, 4));
  UT_ASSERT(near(c->border_radius[STYLE_BOTTOM_LEFT].value, 8));
  UT_ASSERT(near(c->inset[STYLE_TOP].value, 1));
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, c->inset[STYLE_RIGHT].unit);
  teardown();
}

/* --- interaction state and incremental updates -------------------------- */

UT_TEST(state_changes_restyle_affected_elements) {
  setup("<div id=box><button id=b>Go</button><i id=i>x</i></div>");
  sheet("button { color: black } button:hover { color: red }"
        "#box:focus-within { background: blue }"
        "button:hover + i { color: green }");
  compute();
  dom_clear_dirty_subtree(dom_root(doc));
  UT_ASSERT(is_color(cs("b")->color, 0, 0, 0, 255));

  dom_node *b = dom_get_by_id(doc, "b");
  style_set_state(eng, b, STYLE_STATE_HOVER | STYLE_STATE_FOCUS);
  UT_ASSERT_EQ_UINT(STYLE_STATE_HOVER | STYLE_STATE_FOCUS, style_state(eng, b));
  size_t n = compute();
  UT_ASSERT(n >= 1);
  UT_ASSERT(is_color(cs("b")->color, 255, 0, 0, 255));
  UT_ASSERT(is_color(cs("i")->color, 0, 128, 0, 255)); /* sibling rule */
  UT_ASSERT(is_color(cs("box")->background_color, 0, 0, 255, 255));

  dom_clear_dirty_subtree(dom_root(doc));
  style_set_state(eng, b, 0);
  compute();
  UT_ASSERT(is_color(cs("b")->color, 0, 0, 0, 255));
  UT_ASSERT(is_color(cs("i")->color, 0, 0, 0, 255));
  UT_ASSERT(is_color(cs("box")->background_color, 0, 0, 0, 0));
  teardown();
}

UT_TEST(sibling_combinators_restyle_following_siblings) {
  setup("<ul><li id=a>a</li><li id=b>b</li><li id=c>c</li></ul><p id=p></p>");
  sheet(".on + li { color: red } .on ~ li { width: 5px }");
  compute();
  dom_clear_dirty_subtree(dom_root(doc));
  UT_ASSERT_EQ_INT(DOM_OK, dom_add_class(dom_get_by_id(doc, "a"), "on"));
  size_t n = compute();
  UT_ASSERT(is_color(cs("b")->color, 255, 0, 0, 255));
  UT_ASSERT(!is_color(cs("c")->color, 255, 0, 0, 255));
  UT_ASSERT(near(cs("c")->width.value, 5));
  UT_ASSERT_EQ_UINT(3, n); /* a, b, c: not the <p> outside the list */
  teardown();
}

UT_TEST(incremental_compute_touches_only_dirty_subtrees) {
  setup("<div id=a><p>1</p><p>2</p></div><div id=b><p id=bp>3</p><p>4</p>"
        "</div>");
  sheet(".hot { color: red } .hot p { color: orange }");
  size_t first = compute();
  UT_ASSERT(first >= 9); /* html head body div p p div p p */
  dom_clear_dirty_subtree(dom_root(doc));
  uint32_t gen = style_generation(eng);
  UT_ASSERT(gen > 0);
  UT_ASSERT_EQ_UINT(0, compute()); /* nothing changed */
  UT_ASSERT_EQ_UINT(gen, style_generation(eng));

  dom_node *b = dom_get_by_id(doc, "b");
  UT_ASSERT_EQ_INT(DOM_OK, dom_add_class(b, "hot"));
  UT_ASSERT_EQ_UINT(3, compute()); /* #b and its two <p> */
  UT_ASSERT(is_color(cs("bp")->color, 255, 165, 0, 255));
  dom_clear_dirty_subtree(dom_root(doc));

  /* A new element is styled; its siblings are not. */
  dom_node *p = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_element(doc, "p", &p));
  UT_ASSERT_EQ_INT(DOM_OK, dom_append(dom_get_by_id(doc, "a"), p));
  UT_ASSERT_EQ_UINT(1, compute());
  UT_ASSERT_NOT_NULL(style_get(eng, p));
  teardown();
}

UT_TEST(structural_rules_restyle_siblings_on_change) {
  setup("<ul id=u><li id=a>a</li><li id=b>b</li></ul>");
  sheet("li:last-child { color: red }");
  compute();
  UT_ASSERT(is_color(cs("b")->color, 255, 0, 0, 255));
  dom_clear_dirty_subtree(dom_root(doc));
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove(dom_get_by_id(doc, "b")));
  compute();
  UT_ASSERT(is_color(cs("a")->color, 255, 0, 0, 255));
  teardown();
}

UT_TEST(nth_child_follows_tree_changes) {
  setup("<ul id=u><li id=a>a</li><li id=b>b</li><li id=c>c</li></ul>");
  sheet("li:nth-child(odd) { color: red } li:nth-last-child(1) { width: 1px }");
  compute();
  UT_ASSERT(is_color(cs("a")->color, 255, 0, 0, 255));
  UT_ASSERT(!is_color(cs("b")->color, 255, 0, 0, 255));
  UT_ASSERT(near(cs("c")->width.value, 1));
  dom_clear_dirty_subtree(dom_root(doc));
  dom_node *li = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_element(doc, "li", &li));
  UT_ASSERT_EQ_INT(DOM_OK, dom_insert_before(dom_get_by_id(doc, "a"), li));
  compute();
  UT_ASSERT(is_color(style_get(eng, li)->color, 255, 0, 0, 255));
  UT_ASSERT(!is_color(cs("a")->color, 255, 0, 0, 255)); /* now 2nd */
  UT_ASSERT(is_color(cs("b")->color, 255, 0, 0, 255));  /* now 3rd */
  UT_ASSERT(near(cs("c")->width.value, 1));
  teardown();
}

UT_TEST(style_elements_and_sheet_updates) {
  setup("<style id=st>p { color: red }</style><p id=p>x</p>");
  compute();
  UT_ASSERT(is_color(cs("p")->color, 255, 0, 0, 255));
  dom_clear_dirty_subtree(dom_root(doc));

  /* Editing the <style> text restyles the page. */
  const char *css = "p { color: lime }";
  UT_ASSERT_EQ_INT(DOM_OK,
                   dom_set_text(dom_get_by_id(doc, "st"), css, strlen(css)));
  compute();
  UT_ASSERT(is_color(cs("p")->color, 0, 255, 0, 255));
  dom_clear_dirty_subtree(dom_root(doc));

  /* API sheets can be replaced and removed (hot reload). */
  int id = sheet("p { color: blue }");
  compute();
  UT_ASSERT(is_color(cs("p")->color, 0, 0, 255, 255));
  const char *v2 = "p { color: navy }";
  UT_ASSERT_EQ_INT(STYLE_OK, style_replace_sheet(eng, id, v2, strlen(v2)));
  compute();
  UT_ASSERT(is_color(cs("p")->color, 0, 0, 128, 255));
  UT_ASSERT_EQ_INT(STYLE_OK, style_remove_sheet(eng, id));
  compute();
  UT_ASSERT(is_color(cs("p")->color, 0, 255, 0, 255));
  UT_ASSERT_EQ_INT(STYLE_ERR_NOT_FOUND, style_remove_sheet(eng, id));
  UT_ASSERT_EQ_INT(STYLE_ERR_NOT_FOUND, style_replace_sheet(eng, 999, "", 0));

  /* Removing the <style> element drops its rules. */
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove(dom_get_by_id(doc, "st")));
  compute();
  UT_ASSERT(is_color(cs("p")->color, 0, 0, 0, 255));
  teardown();
}

UT_TEST(inline_style_changes) {
  setup("<p id=p style='width: 10px'>x</p>");
  compute();
  UT_ASSERT(near(cs("p")->width.value, 10));
  dom_clear_dirty_subtree(dom_root(doc));
  UT_ASSERT_EQ_INT(DOM_OK,
                   dom_set_attr(dom_get_by_id(doc, "p"), "style", "width: 3em"));
  compute();
  UT_ASSERT(near(cs("p")->width.value, 48));
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove_attr(dom_get_by_id(doc, "p"), "style"));
  compute();
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, cs("p")->width.unit);
  teardown();
}

UT_TEST(viewport_changes_restyle) {
  setup("<div id=d></div>");
  sheet("#d { width: 10vw }");
  compute();
  UT_ASSERT(near(cs("d")->width.value, 80));
  dom_clear_dirty_subtree(dom_root(doc));
  style_set_viewport(eng, 1000, 600);
  compute();
  UT_ASSERT(near(cs("d")->width.value, 100));
  teardown();
}

UT_TEST(problems_are_logged_with_sheet_names) {
  setup("<style>p { colr: red }</style><p style='widht: 1px'>x</p>");
  sheet("@page print { }\n  q { color: rgb(1,2) }");
  compute();
  UT_ASSERT(strstr(logs.text, "<style>:1:5 unknown property 'colr'") != NULL);
  UT_ASSERT(strstr(logs.text, "inline:1:1 unknown property 'widht'") != NULL);
  UT_ASSERT(strstr(logs.text, "test.css:1:1 @page") != NULL);
  UT_ASSERT(strstr(logs.text, "test.css:2:7 invalid value for 'color'") !=
            NULL);
  teardown();
}

UT_TEST(layout_slot_and_cleanup_on_removal) {
  setup("<div id=d><p id=p>x</p></div>");
  compute();
  void **slot = style_layout_slot(eng, dom_get_by_id(doc, "p"));
  UT_ASSERT_NOT_NULL(slot);
  UT_ASSERT_NULL(*slot);
  static int marker;
  *slot = &marker;
  UT_ASSERT(*style_layout_slot(eng, dom_get_by_id(doc, "p")) == &marker);
  UT_ASSERT_NULL(style_layout_slot(eng, dom_root(doc)));
  /* Removing elements frees their style records (leak-checked). */
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove(dom_get_by_id(doc, "d")));
  compute();
  teardown();
}

UT_TEST(engine_can_be_destroyed_before_document) {
  setup("<p id=p style='color: red'>x</p>");
  compute();
  style_engine_destroy(eng);
  eng = NULL;
  UT_ASSERT_NULL(dom_userdata(dom_get_by_id(doc, "p")));
  dom_destroy(doc);
  doc = NULL;
}

UT_TEST(large_document_performance) {
  size_t cap = 3000 * 96 + 64, len = 0;
  char *html = malloc(cap);
  UT_ASSERT_NOT_NULL(html);
  len += (size_t)snprintf(html, cap, "<ul id=list>");
  for (int i = 0; i < 3000; ++i)
    len += (size_t)snprintf(html + len, cap - len,
                            "<li class='row r%d'><b>%d</b> item</li>", i % 5,
                            i);
  html[len] = '\0';
  setup(html);
  free(html);
  sheet(".row { padding: 4px 8px; border-bottom: 1px solid #ddd }"
        ".row:nth-child(odd) { background: #f8f8f8 }"
        ".r1 b, .r3 b { color: red } ul > li.row:hover { color: blue }"
        "#list { display: flex; flex-direction: column }");
  size_t n = compute();
  UT_ASSERT(n >= 6000); /* every li and b, plus the page */
  dom_clear_dirty_subtree(dom_root(doc));
  dom_node *rows[1];
  UT_ASSERT(dom_get_by_class(doc, "r1", rows, 1) > 0);
  style_set_state(eng, rows[0], STYLE_STATE_HOVER);
  UT_ASSERT(compute() <= 3); /* the row, its <b>, and maybe a sibling */
  teardown();
}

UT_TEST(compiled_selectors_match_single_elements) {
  setup("<ul id=l><li id=a class=x>1</li><li id=b>2</li></ul>");
  compute();
  style_selector *s = NULL;
  UT_ASSERT_EQ_INT(STYLE_OK, style_selector_parse(" ul > .x , #b:hover ", &s));
  UT_ASSERT(style_selector_matches(eng, s, dom_get_by_id(doc, "a")));
  UT_ASSERT(!style_selector_matches(eng, s, dom_get_by_id(doc, "b")));
  UT_ASSERT(!style_selector_matches(eng, s, dom_get_by_id(doc, "l")));
  style_set_state(eng, dom_get_by_id(doc, "b"), STYLE_STATE_HOVER);
  UT_ASSERT(style_selector_matches(eng, s, dom_get_by_id(doc, "b")));
  /* text nodes and NULL never match */
  UT_ASSERT(!style_selector_matches(
      eng, s, dom_first_child(dom_get_by_id(doc, "a"))));
  UT_ASSERT(!style_selector_matches(eng, s, NULL));
  UT_ASSERT(!style_selector_matches(eng, NULL, dom_get_by_id(doc, "a")));
  style_selector_free(s);
  style_selector_free(NULL);
  s = (style_selector *)1;
  UT_ASSERT_EQ_INT(STYLE_ERR_INVALID_ARG, style_selector_parse("li >", &s));
  UT_ASSERT(s == NULL);
  UT_ASSERT_EQ_INT(STYLE_ERR_INVALID_ARG, style_selector_parse("  ", &s));
  UT_ASSERT_EQ_INT(STYLE_ERR_INVALID_ARG, style_selector_parse(NULL, &s));
  teardown();
}

static dom_node *released[8];
static int nreleased;
static void on_released(dom_node *el, void *ud) {
  UT_ASSERT(ud == &nreleased);
  if (nreleased < 8)
    released[nreleased] = el;
  ++nreleased;
}

UT_TEST(release_listener_hears_freed_elements_and_focus_is_readable) {
  setup("<div id=a><p id=b>t</p></div><p id=c></p>");
  compute();
  dom_node *a = dom_get_by_id(doc, "a"), *b = dom_get_by_id(doc, "b");
  UT_ASSERT(style_focused(eng) == NULL);
  style_set_state(eng, b, STYLE_STATE_FOCUS);
  UT_ASSERT(style_focused(eng) == b);
  nreleased = 0;
  style_set_release_listener(eng, on_released, &nreleased);
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove(a));
  UT_ASSERT_EQ_INT(2, nreleased); /* elements only: a and b, not text */
  UT_ASSERT((released[0] == a && released[1] == b) ||
            (released[0] == b && released[1] == a));
  UT_ASSERT(style_focused(eng) == NULL);
  style_set_release_listener(eng, NULL, NULL);
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove(dom_get_by_id(doc, "c")));
  UT_ASSERT_EQ_INT(2, nreleased);
  UT_ASSERT(style_focused(NULL) == NULL);
  teardown();
}

UT_TEST(query_finds_matching_elements_in_document_order) {
  setup("<div id=a class=x><p class=x id=b>t</p><span id=c></span></div>"
        "<p id=d class='x y'></p>");
  compute();
  dom_node *out[8];
  size_t n = 0;
  UT_ASSERT_EQ_INT(STYLE_OK, style_query(eng, NULL, ".x", out, 8, &n));
  UT_ASSERT_EQ_UINT(3, n);
  UT_ASSERT(out[0] == dom_get_by_id(doc, "a"));
  UT_ASSERT(out[1] == dom_get_by_id(doc, "b"));
  UT_ASSERT(out[2] == dom_get_by_id(doc, "d"));
  /* a list, a combinator, a root, and a small buffer */
  UT_ASSERT_EQ_INT(STYLE_OK, style_query(eng, NULL, "#c, div > p", out, 1, &n));
  UT_ASSERT_EQ_UINT(2, n); /* total, though only one was written */
  UT_ASSERT(out[0] == dom_get_by_id(doc, "b"));
  UT_ASSERT_EQ_INT(STYLE_OK, style_query(eng, dom_get_by_id(doc, "a"), "p",
                                         NULL, 0, &n));
  UT_ASSERT_EQ_UINT(1, n);
  /* states are matched too */
  style_set_state(eng, dom_get_by_id(doc, "d"), STYLE_STATE_HOVER);
  UT_ASSERT_EQ_INT(STYLE_OK, style_query(eng, NULL, "p:hover", out, 8, &n));
  UT_ASSERT_EQ_UINT(1, n);
  UT_ASSERT(out[0] == dom_get_by_id(doc, "d"));
  /* bad input */
  UT_ASSERT_EQ_INT(STYLE_ERR_INVALID_ARG,
                   style_query(eng, NULL, "p >", out, 8, &n));
  UT_ASSERT_EQ_UINT(0, n);
  UT_ASSERT_EQ_INT(STYLE_ERR_INVALID_ARG,
                   style_query(eng, NULL, "", out, 8, &n));
  UT_ASSERT_EQ_INT(STYLE_ERR_INVALID_ARG,
                   style_query(NULL, NULL, "p", out, 8, &n));
}

UT_TEST(direction_from_dir_attribute_and_css) {
  setup("<div id=r dir=rtl><p id=p>t</p><p id=l dir=ltr>l</p>"
        "<p id=c class=c>c</p></div><p id=n>n</p>");
  sheet(".c { direction: ltr }");
  compute();
  UT_ASSERT_EQ_INT(STYLE_DIR_RTL, cs("r")->direction);
  UT_ASSERT_EQ_INT(STYLE_DIR_RTL, cs("p")->direction); /* inherited */
  UT_ASSERT_EQ_INT(STYLE_DIR_LTR, cs("l")->direction);
  UT_ASSERT_EQ_INT(STYLE_DIR_LTR, cs("c")->direction);
  UT_ASSERT_EQ_INT(STYLE_DIR_LTR, cs("n")->direction); /* initial */
}

/* --- extremes ------------------------------------------------------------- */

UT_TEST(integers_are_kept_exactly) {
  setup("<p id=a style='z-index:2147483647'><p id=b style='z-index:16777217'>"
        "<p id=c style='z-index:-99999999999;order:-3'>");
  compute();
  UT_ASSERT_EQ_INT(2147483647, cs("a")->z_index);
  UT_ASSERT_EQ_INT(16777217, cs("b")->z_index);
  UT_ASSERT_EQ_INT(-2147483647 - 1, cs("c")->z_index);
  UT_ASSERT_EQ_INT(-3, cs("c")->order);
}

UT_TEST(lengths_stay_finite) {
  setup("<p id=a style='width:1e39px;height:0e999px;margin-left:-1e30em'>"
        "<p id=b style='width:calc(1e30px * 1e30 + 1%)'>");
  compute();
  UT_ASSERT(isfinite(cs("a")->width.value) && cs("a")->width.value > 1e6f);
  UT_ASSERT(cs("a")->height.value == 0);
  UT_ASSERT(isfinite(cs("a")->margin[STYLE_LEFT].value));
  UT_ASSERT(isfinite(style_length_px(cs("b")->width, 100)));
}

UT_TEST(long_sums_do_not_exhaust_the_stack) {
  enum { TERMS = 200000 };
  char *css = malloc(TERMS * 12 + 64);
  UT_ASSERT_NOT_NULL(css);
  size_t n = (size_t)sprintf(css, "p{color:red;width:calc(1px");
  for (int i = 0; i < TERMS; ++i)
    n += (size_t)sprintf(css + n, " + 1%% + 1px");
  strcpy(css + n, ")}");
  setup("<p id=a>");
  sheet(css);
  free(css);
  compute();
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, cs("a")->width.unit); /* refused */
  UT_ASSERT(is_color(cs("a")->color, 255, 0, 0, 255));
}

UT_TEST(long_selectors_match_quickly) {
  /* without giving up early, 60 elements in each other and 9 compounds are
   * billions of ways to choose ancestors */
  char html[60 * 5 + 32] = "";
  for (int i = 0; i < 60; ++i)
    strcat(html, "<div>");
  strcat(html, "<p id=a>");
  setup(html);
  sheet(".no div div div div div div div div p{color:red}"
        "div div > div p{opacity:0.5}");
  compute();
  UT_ASSERT(is_color(cs("a")->color, 0, 0, 0, 255));
  UT_ASSERT(near(cs("a")->opacity, 0.5f));
}

UT_TEST(long_selector_lists) {
  char css[1024] = "x0";
  for (int i = 1; i < 100; ++i)
    sprintf(css + strlen(css), ",x%d", i);
  strcat(css, ",p{color:red}");
  setup("<p id=a>");
  sheet(css);
  compute();
  UT_ASSERT(is_color(cs("a")->color, 255, 0, 0, 255));
  UT_ASSERT_EQ_INT(0, logs.count);
}

UT_TEST(emptied_elements_restyle_their_siblings) {
  setup("<style>div:empty + p{color:red}</style>"
        "<section><div id=d>x</div><p id=a></section>");
  compute();
  UT_ASSERT(is_color(cs("a")->color, 0, 0, 0, 255));
  dom_clear_dirty_subtree(dom_root(doc));
  dom_set_text(dom_get_by_id(doc, "d"), "", 0);
  compute();
  UT_ASSERT(is_color(cs("a")->color, 255, 0, 0, 255));
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(engine_rejects_bad_arguments),
      UT_CASE(nothing_before_first_compute),
      UT_CASE(user_agent_defaults),
      UT_CASE(direction_from_dir_attribute_and_css),
      UT_CASE(query_finds_matching_elements_in_document_order),
      UT_CASE(compiled_selectors_match_single_elements),
      UT_CASE(release_listener_hears_freed_elements_and_focus_is_readable),
      UT_CASE(specificity_and_source_order),
      UT_CASE(later_sheets_win_ties),
      UT_CASE(important_and_inline_ordering),
      UT_CASE(last_declaration_in_a_block_wins),
      UT_CASE(inheritance_and_global_keywords),
      UT_CASE(current_color_resolves_per_element),
      UT_CASE(relative_units),
      UT_CASE(percentages_stay_percentages),
      UT_CASE(font_weight_bolder_lighter),
      UT_CASE(display_blockification),
      UT_CASE(flex_and_box_properties),
      UT_CASE(state_changes_restyle_affected_elements),
      UT_CASE(sibling_combinators_restyle_following_siblings),
      UT_CASE(incremental_compute_touches_only_dirty_subtrees),
      UT_CASE(structural_rules_restyle_siblings_on_change),
      UT_CASE(nth_child_follows_tree_changes),
      UT_CASE(style_elements_and_sheet_updates),
      UT_CASE(inline_style_changes),
      UT_CASE(viewport_changes_restyle),
      UT_CASE(problems_are_logged_with_sheet_names),
      UT_CASE(layout_slot_and_cleanup_on_removal),
      UT_CASE(engine_can_be_destroyed_before_document),
      UT_CASE(large_document_performance),
      UT_CASE(integers_are_kept_exactly),
      UT_CASE(lengths_stay_finite),
      UT_CASE(long_sums_do_not_exhaust_the_stack),
      UT_CASE(long_selectors_match_quickly),
      UT_CASE(long_selector_lists),
      UT_CASE(emptied_elements_restyle_their_siblings),
  };
  ut_set_teardown(teardown);
  return ut_run("style", cases, UT_COUNT(cases));
}
