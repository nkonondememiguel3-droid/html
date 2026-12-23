/*
 * layout_test.c - geometry tests. With the built-in measurer and a 10px
 * font every character is 5px wide and a line is 12px tall (ascent 8,
 * descent 2, gap 2), with the baseline 9px below the line top.
 */
#include "layout.h"
#include "ut.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static dom_document *doc;
static style_engine *styles;
static layout_engine *lay;

static const char k_base[] = "html, body { margin: 0 } html { font-size: 10px }";

static void teardown(void) {
  layout_destroy(lay);
  style_engine_destroy(styles);
  dom_destroy(doc);
  lay = NULL;
  styles = NULL;
  doc = NULL;
}

static void relayout(void) {
  UT_ASSERT_EQ_INT(STYLE_OK, style_compute(styles, NULL));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 0, NULL));
  dom_clear_dirty_subtree(dom_root(doc));
}

static void setup(const char *html, const char *css) {
  teardown();
  UT_ASSERT_EQ_INT(DOM_OK, dom_parse(html, strlen(html), &doc));
  UT_ASSERT_EQ_INT(STYLE_OK, style_engine_create(doc, &styles));
  UT_ASSERT_EQ_INT(STYLE_OK, style_add_sheet(styles, "base", k_base,
                                             strlen(k_base), NULL));
  if (css != NULL)
    UT_ASSERT_EQ_INT(STYLE_OK,
                     style_add_sheet(styles, "test", css, strlen(css), NULL));
  style_set_viewport(styles, 800, 600);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_create(doc, styles, &lay));
  relayout();
}

static layout_box_info box(const char *id) {
  layout_box_info b;
  memset(&b, 0, sizeof b);
  dom_node *n = dom_get_by_id(doc, id);
  UT_ASSERT_NOT_NULL(n);
  if (!layout_box(lay, n, &b)) {
    fprintf(stderr, "    no box for #%s\n", id);
    UT_ASSERT_MSG(0, "%s", "element has no box");
  }
  return b;
}

static int near(float a, float b) { return fabsf(a - b) < 0.01f; }

#define ASSERT_NEAR(expected, actual)                                          \
  do {                                                                         \
    float e_ = (float)(expected), a_ = (float)(actual);                        \
    if (!near(e_, a_)) {                                                       \
      fprintf(stderr, "    %s: expected %g, got %g\n", #actual, e_, a_);       \
      UT_ASSERT_MSG(0, "%s", "value differs");                                                \
    }                                                                          \
  } while (0)

#define ASSERT_RECT(r, X, Y, W, H)                                             \
  do {                                                                         \
    ASSERT_NEAR(X, (r).x);                                                     \
    ASSERT_NEAR(Y, (r).y);                                                     \
    ASSERT_NEAR(W, (r).w);                                                     \
    ASSERT_NEAR(H, (r).h);                                                     \
  } while (0)

static size_t runs(const layout_text_run **out) {
  return layout_text_runs(lay, out);
}

static int run_is(const layout_text_run *r, const char *text) {
  return r->len == strlen(text) && memcmp(r->text, text, r->len) == 0;
}

#define ASSERT_RUN(r, TEXT, X, BASELINE, W)                                    \
  do {                                                                         \
    if (!run_is(&(r), TEXT)) {                                                 \
      fprintf(stderr, "    run text: expected '%s', got '%.*s'\n", TEXT,       \
              (int)(r).len, (r).text);                                         \
      UT_ASSERT_MSG(0, "%s", "run text differs");                                             \
    }                                                                          \
    ASSERT_NEAR(X, (r).x);                                                     \
    ASSERT_NEAR(BASELINE, (r).baseline);                                       \
    ASSERT_NEAR(W, (r).width);                                                 \
  } while (0)

/* --- API ---------------------------------------------------------------- */

UT_TEST(rejects_bad_arguments) {
  layout_engine *e = (layout_engine *)1;
  UT_ASSERT_EQ_INT(LAYOUT_ERR_INVALID_ARG, layout_create(NULL, NULL, &e));
  UT_ASSERT_NULL(e);
  layout_destroy(NULL);
  UT_ASSERT_EQ_INT(LAYOUT_ERR_INVALID_ARG, layout_run(NULL, 1, 1, 0, NULL));
  UT_ASSERT_NULL(layout_hit_test(NULL, 0, 0));
  UT_ASSERT_EQ_INT(0, layout_box(NULL, NULL, NULL));
  UT_ASSERT_EQ_STR("out of memory", layout_status_str(LAYOUT_ERR_NOMEM));
}

/* --- block flow --------------------------------------------------------- */

UT_TEST(block_fills_its_container) {
  setup("<div id=d></div>",
        "#d { margin: 10px; padding: 5px; border: 1px solid }");
  layout_box_info b = box("d");
  ASSERT_RECT(b.border_box, 10, 10, 780, 12);
  ASSERT_RECT(b.padding_box, 11, 11, 778, 10);
  ASSERT_RECT(b.content_box, 16, 16, 768, 0);
  ASSERT_NEAR(10, b.margin[STYLE_LEFT]);
  ASSERT_NEAR(1, b.border[STYLE_TOP]);
  ASSERT_NEAR(5, b.padding[STYLE_RIGHT]);
  teardown();
}

UT_TEST(auto_margins_and_box_sizing) {
  setup("<div id=a></div><div id=b></div><div id=c></div>",
        "div { height: 10px }"
        "#a { width: 200px; margin: 0 auto }"
        "#b { width: 200px; padding: 10px; border: 5px solid;"
        "     box-sizing: border-box; margin-left: auto }"
        "#c { width: 200px; padding: 10px }");
  ASSERT_NEAR(300, box("a").border_box.x);
  ASSERT_NEAR(200, box("a").border_box.w);
  ASSERT_NEAR(600, box("b").border_box.x);
  ASSERT_NEAR(200, box("b").border_box.w);
  ASSERT_NEAR(170, box("b").content_box.w);
  ASSERT_NEAR(220, box("c").border_box.w);
  teardown();
}

UT_TEST(percentages_and_min_max_widths) {
  setup("<div id=p></div><div id=q></div><div id=r></div><div id=s></div>",
        "#p { width: 50% } #q { width: 10%; min-width: 100px }"
        "#r { width: 90%; max-width: 500px }"
        "#s { width: 50%; max-width: 100px; min-width: 200px }");
  ASSERT_NEAR(400, box("p").border_box.w);
  ASSERT_NEAR(100, box("q").border_box.w);
  ASSERT_NEAR(500, box("r").border_box.w);
  ASSERT_NEAR(200, box("s").border_box.w); /* min wins over max */
  teardown();
}

UT_TEST(blocks_stack_and_parents_grow) {
  setup("<div id=o><div id=a></div><div id=b></div></div><div id=m></div>",
        "#a { height: 50px } #b { height: 30px }"
        "#m { height: 5px; min-height: 20px; max-height: 10px }");
  ASSERT_NEAR(0, box("a").border_box.y);
  ASSERT_NEAR(50, box("b").border_box.y);
  ASSERT_NEAR(80, box("o").border_box.h);
  ASSERT_NEAR(80, box("m").border_box.y);
  ASSERT_NEAR(20, box("m").border_box.h); /* min wins over max */
  ASSERT_NEAR(100, layout_document_height(lay));
  ASSERT_NEAR(800, layout_document_width(lay));
  teardown();
}

UT_TEST(sibling_margins_collapse) {
  setup("<div id=a></div><div id=b></div><div id=c></div><div id=d></div>",
        "div { height: 10px }"
        "#a { margin-bottom: 20px } #b { margin-top: 30px }"
        "#c { margin-top: -10px }"
        "#d { margin-top: -5px } #c { margin-bottom: 15px }");
  ASSERT_NEAR(40, box("b").border_box.y);  /* max(20, 30) */
  ASSERT_NEAR(40, box("c").border_box.y);  /* 50 - 10 */
  ASSERT_NEAR(60, box("d").border_box.y);  /* 50 + 15 - 5 */
  teardown();
}

UT_TEST(parent_and_child_margins_collapse) {
  setup("<div id=o><div id=i></div></div><div id=n></div>"
        "<div id=o2><div id=i2></div></div>",
        "#o { margin-top: 5px; margin-bottom: 4px }"
        "#i { margin: 20px 0 15px; height: 10px }"
        "#n { height: 10px }"
        "#o2 { margin-top: 5px; border-top: 1px solid }"
        "#i2 { margin-top: 20px; height: 10px }");
  ASSERT_NEAR(20, box("o").border_box.y); /* max(5, 20) through the top */
  ASSERT_NEAR(20, box("i").border_box.y);
  ASSERT_NEAR(10, box("o").border_box.h); /* child's margins stick out */
  ASSERT_NEAR(45, box("n").border_box.y); /* 30 + max(15, 4) */
  /* A border stops collapsing. */
  ASSERT_NEAR(60, box("o2").border_box.y);
  ASSERT_NEAR(81, box("i2").border_box.y);
  ASSERT_NEAR(31, box("o2").border_box.h);
  teardown();
}

UT_TEST(empty_blocks_collapse_through) {
  setup("<div id=a></div><div id=e></div><div id=b></div>",
        "#a { height: 10px; margin-bottom: 10px } #e { margin: 20px 0 }"
        "#b { height: 10px; margin-top: 5px }");
  ASSERT_NEAR(30, box("b").border_box.y);
  teardown();
}

/* --- inline formatting -------------------------------------------------- */

UT_TEST(text_wraps_into_lines) {
  setup("<div id=t>aaaa bbbb cccc</div>", "#t { width: 50px }");
  ASSERT_NEAR(24, box("t").border_box.h);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(2, runs(&r));
  ASSERT_RUN(r[0], "aaaa bbbb", 0, 9, 45);
  ASSERT_RUN(r[1], "cccc", 0, 21, 20);
  ASSERT_NEAR(8, r[0].ascent);
  ASSERT_NEAR(2, r[0].descent);
  UT_ASSERT(r[0].node != NULL && dom_type(r[0].node) == DOM_NODE_TEXT);
  teardown();
}

UT_TEST(text_align) {
  setup("<div id=c>aaaa bbbb cccc</div><div id=r>aaaa bbbb cccc</div>",
        "div { width: 50px } #c { text-align: center }"
        "#r { text-align: right }");
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(4, runs(&r));
  ASSERT_NEAR(2.5, r[0].x);
  ASSERT_NEAR(15, r[1].x);
  ASSERT_NEAR(5, r[2].x);
  ASSERT_NEAR(30, r[3].x);
  teardown();
}

UT_TEST(white_space_modes) {
  setup("<div id=p>a  b\nc</div><div id=n>aaaa bbbb</div>"
        "<div id=c>  a   \n  b  </div><div id=w>aa  bb</div>",
        "#p { white-space: pre } #n { width: 20px; white-space: nowrap }"
        "#w { width: 20px; white-space: pre-wrap }");
  const layout_text_run *r;
  size_t n = runs(&r);
  UT_ASSERT_EQ_UINT(6, n);
  ASSERT_RUN(r[0], "a  b", 0, 9, 20);
  ASSERT_RUN(r[1], "c", 0, 21, 5);
  ASSERT_NEAR(24, box("p").border_box.h);
  ASSERT_RUN(r[2], "aaaa bbbb", 0, 24 + 9, 45); /* nowrap overflows */
  ASSERT_NEAR(12, box("n").border_box.h);
  ASSERT_RUN(r[3], "a b", 0, 36 + 9, 15); /* collapsed and trimmed */
  ASSERT_RUN(r[4], "aa", 0, 48 + 9, 10);  /* pre-wrap breaks at spaces */
  ASSERT_RUN(r[5], "bb", 0, 60 + 9, 10);
  teardown();
}

UT_TEST(inline_elements_take_horizontal_space) {
  setup("<div id=t>aa <span id=s>bb</span> cc</div>",
        "#s { padding: 0 5px; border-left: 2px solid }");
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(3, runs(&r));
  ASSERT_RUN(r[0], "aa ", 0, 9, 15);
  ASSERT_RUN(r[1], "bb", 22, 9, 10);
  ASSERT_RUN(r[2], " cc", 37, 9, 15);
  ASSERT_RECT(box("s").border_box, 15, 1, 22, 10);
  ASSERT_NEAR(12, box("t").border_box.h);
  teardown();
}

UT_TEST(words_break_across_inline_elements) {
  setup("<div id=t>aaaa <b id=b>bb</b>cc dd</div>", "#t { width: 40px }");
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(3, runs(&r));
  ASSERT_RUN(r[0], "aaaa", 0, 9, 20);
  ASSERT_RUN(r[1], "bb", 0, 21, 10); /* "bbcc" moves as one word */
  ASSERT_RUN(r[2], "cc dd", 10, 21, 25);
  ASSERT_RECT(box("b").border_box, 0, 13, 10, 10);
  teardown();
}

UT_TEST(inline_block_shrinks_to_fit_and_sits_on_baseline) {
  setup("<div id=t>xx <span id=ib>aaaa bbbb</span> yy</div>",
        "#ib { display: inline-block; padding: 2px }");
  ASSERT_RECT(box("ib").border_box, 15, 0, 49, 16);
  ASSERT_NEAR(16, box("t").border_box.h);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(3, runs(&r));
  ASSERT_RUN(r[0], "xx ", 0, 11, 15);
  ASSERT_RUN(r[1], "aaaa bbbb", 17, 11, 45);
  ASSERT_RUN(r[2], " yy", 64, 11, 15);
  teardown();
}

UT_TEST(mixed_content_gets_anonymous_blocks) {
  setup("<div id=t>aa<p id=p>bb</p>cc</div>", "p { margin: 0 }");
  ASSERT_NEAR(12, box("p").border_box.y);
  ASSERT_NEAR(36, box("t").border_box.h);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(3, runs(&r));
  ASSERT_NEAR(9, r[0].baseline);
  ASSERT_NEAR(21, r[1].baseline);
  ASSERT_NEAR(33, r[2].baseline);
  teardown();
}

UT_TEST(line_height) {
  setup("<div id=a>x</div><div id=b>x</div><div id=c>x</div>",
        "#a { line-height: 20px } #b { line-height: 2 }"
        "#c { line-height: 50% }");
  ASSERT_NEAR(20, box("a").border_box.h);
  ASSERT_NEAR(20, box("b").border_box.h);
  ASSERT_NEAR(5, box("c").border_box.h);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(3, runs(&r));
  ASSERT_NEAR(13, r[0].baseline); /* half-leading 5 + ascent 8 */
  teardown();
}

/* --- flexbox ------------------------------------------------------------ */

UT_TEST(flex_row_places_items) {
  setup("<div id=f><div id=a></div><div id=b></div><div id=c></div></div>",
        "#f { display: flex } #f > div { width: 100px } #c { height: 30px }");
  ASSERT_NEAR(0, box("a").border_box.x);
  ASSERT_NEAR(100, box("b").border_box.x);
  ASSERT_NEAR(200, box("c").border_box.x);
  ASSERT_NEAR(30, box("a").border_box.h); /* stretched */
  ASSERT_NEAR(30, box("f").border_box.h);
  teardown();
}

UT_TEST(flex_justify_content_and_gap) {
  setup("<div id=f><div id=a></div><div id=b></div></div>"
        "<div id=g><div id=c></div><div id=d></div></div>"
        "<div id=h><div id=e></div><div id=k></div></div>"
        "<div id=m><div id=n></div><div id=o></div></div>",
        "#f, #g, #h, #m { display: flex } #f div, #g div, #h div, #m div"
        "{ width: 100px; height: 10px }"
        "#f { justify-content: center } #g { justify-content: space-between }"
        "#h { gap: 10px } #m { justify-content: space-evenly }");
  ASSERT_NEAR(300, box("a").border_box.x);
  ASSERT_NEAR(400, box("b").border_box.x);
  ASSERT_NEAR(0, box("c").border_box.x);
  ASSERT_NEAR(700, box("d").border_box.x);
  ASSERT_NEAR(110, box("k").border_box.x);
  ASSERT_NEAR(200, box("n").border_box.x);
  ASSERT_NEAR(500, box("o").border_box.x);
  teardown();
}

UT_TEST(flex_grow_and_shrink) {
  setup("<div class=f><div id=a></div><div id=b></div></div>"
        "<div class=f><div id=c></div><div id=d></div></div>"
        "<div class=f><div id=e></div><div id=g></div></div>"
        "<div class=f><div id=h></div><div id=i></div></div>",
        ".f { display: flex; width: 600px }"
        "#a { flex: 1 } #b { flex: 2 }"
        "#c, #d { width: 400px } #e { width: 200px } #g { width: 600px }"
        "#h { width: 400px; min-width: 350px } #i { width: 400px }");
  ASSERT_NEAR(200, box("a").border_box.w);
  ASSERT_NEAR(400, box("b").border_box.w);
  ASSERT_NEAR(200, box("b").border_box.x);
  ASSERT_NEAR(300, box("c").border_box.w);
  ASSERT_NEAR(300, box("d").border_box.w);
  ASSERT_NEAR(150, box("e").border_box.w); /* shrink weighted by basis */
  ASSERT_NEAR(450, box("g").border_box.w);
  ASSERT_NEAR(350, box("h").border_box.w); /* frozen at min-width */
  ASSERT_NEAR(250, box("i").border_box.w);
  teardown();
}

UT_TEST(flex_cross_axis_alignment) {
  setup("<div class=f id=f1><div id=a></div></div>"
        "<div class=f id=f2><div id=b></div></div>"
        "<div class=f id=f3><div id=c></div><div id=d></div></div>",
        ".f { display: flex; height: 100px } .f div { width: 10px }"
        "#f1 { align-items: center } #a { height: 20px }"
        "#f2 { align-items: flex-end } #b { height: 20px }"
        "#d { align-self: flex-start; height: 5px }");
  ASSERT_NEAR(40, box("a").border_box.y);
  ASSERT_NEAR(100 + 80, box("b").border_box.y);
  ASSERT_NEAR(100, box("c").border_box.h); /* stretch */
  ASSERT_NEAR(5, box("d").border_box.h);
  ASSERT_NEAR(200, box("d").border_box.y);
  teardown();
}

UT_TEST(flex_column_wrap_and_order) {
  setup("<div id=col><div id=a></div><div id=b></div></div>"
        "<div id=w><div id=c></div><div id=d></div><div id=e></div></div>"
        "<div id=o><div id=x></div><div id=y></div></div>",
        "#col { display: flex; flex-direction: column }"
        "#a { height: 10px } #b { height: 20px; margin-top: 5px }"
        "#w { display: flex; flex-wrap: wrap; width: 250px; row-gap: 4px }"
        "#w div { width: 100px; height: 10px }"
        "#o { display: flex } #o div { width: 10px; height: 10px }"
        "#y { order: -1 }");
  ASSERT_NEAR(0, box("a").border_box.y);
  ASSERT_NEAR(15, box("b").border_box.y);
  ASSERT_NEAR(800, box("a").border_box.w); /* stretched across */
  ASSERT_NEAR(35, box("col").border_box.h);
  ASSERT_NEAR(35, box("c").border_box.y);
  ASSERT_NEAR(100, box("d").border_box.x);
  ASSERT_NEAR(0, box("e").border_box.x);
  ASSERT_NEAR(35 + 14, box("e").border_box.y);
  ASSERT_NEAR(24, box("w").border_box.h);
  ASSERT_NEAR(10, box("x").border_box.x);
  ASSERT_NEAR(0, box("y").border_box.x);
  teardown();
}

UT_TEST(flex_items_size_to_content) {
  setup("<div id=f><span id=s>aaaa bbbb</span><div id=g></div></div>"
        "<div id=n><span id=t>aaaa bbbb</span></div>",
        "#f, #n { display: flex } #g { flex: 1 } #n { width: 10px }");
  ASSERT_NEAR(45, box("s").border_box.w);
  ASSERT_NEAR(45, box("g").border_box.x);
  ASSERT_NEAR(755, box("g").border_box.w);
  ASSERT_NEAR(20, box("t").border_box.w); /* not below min-content */
  ASSERT_NEAR(24, box("t").border_box.h);
  teardown();
}

UT_TEST(flex_column_items_shrink_below_specified_height) {
  setup("<div id=c><div id=a></div><div id=b>x</div></div>",
        "#c { display: flex; flex-direction: column; height: 100px }"
        "#a, #b { height: 80px }");
  ASSERT_NEAR(50, box("a").border_box.h);
  ASSERT_NEAR(50, box("b").border_box.h);
  ASSERT_NEAR(50, box("b").border_box.y);
  teardown();
}

UT_TEST(flex_auto_margins) {
  setup("<div id=f><div id=a></div><div id=b></div></div>",
        "#f { display: flex; height: 50px } #f div { width: 10px;"
        " height: 10px } #b { margin-left: auto; margin-top: auto }");
  ASSERT_NEAR(0, box("a").border_box.x);
  ASSERT_NEAR(790, box("b").border_box.x);
  ASSERT_NEAR(40, box("b").border_box.y);
  teardown();
}

/* --- positioning -------------------------------------------------------- */

UT_TEST(relative_and_absolute_positioning) {
  setup("<div id=r></div><div id=after></div>"
        "<div id=cb><div id=a1></div><div id=a2></div><div id=a3></div>"
        "<div id=flow></div><div id=a4></div></div>"
        "<div id=fx></div>",
        "#r { position: relative; top: 5px; left: 10px; height: 10px }"
        "#after { height: 10px }"
        "#cb { position: relative; margin-top: 30px; width: 300px;"
        "      height: 200px; border: 2px solid }"
        "#a1 { position: absolute; top: 10px; right: 20px; width: 50px;"
        "      height: 50px }"
        "#a2 { position: absolute; left: 10px; right: 10px; height: 5px }"
        "#a3 { position: absolute; bottom: 0; height: 20px; width: 1px }"
        "#flow { height: 7px }"
        "#a4 { position: absolute; width: 1px; height: 1px }"
        "#fx { position: fixed; bottom: 0; left: 0; right: 0; height: 10px }");
  ASSERT_RECT(box("r").border_box, 10, 5, 800, 10);
  ASSERT_NEAR(10, box("after").border_box.y); /* r's space is kept */
  /* cb border box: y 50, x 0, padding box starts at (2, 52) */
  ASSERT_RECT(box("a1").border_box, 2 + 300 - 20 - 50, 52 + 10, 50, 50);
  ASSERT_NEAR(12, box("a2").border_box.x);
  ASSERT_NEAR(280, box("a2").border_box.w);
  ASSERT_NEAR(52, box("a2").border_box.y); /* static position */
  ASSERT_NEAR(52 + 200 - 20, box("a3").border_box.y);
  ASSERT_NEAR(52, box("flow").border_box.y); /* abspos take no space */
  ASSERT_NEAR(59, box("a4").border_box.y);   /* static: after #flow */
  ASSERT_NEAR(2, box("a4").border_box.x);
  ASSERT_RECT(box("fx").border_box, 0, 590, 800, 10);
  teardown();
}

UT_TEST(percentage_heights) {
  setup("<div id=h></div><div id=o><div id=i></div></div>",
        "html, body { height: 100% } #h { height: 50% }"
        "#i { height: 50% }");
  ASSERT_NEAR(300, box("h").border_box.h);
  ASSERT_NEAR(0, box("i").border_box.h); /* parent height is auto */
  teardown();
}

UT_TEST(display_none_has_no_box) {
  setup("<div id=a>hidden</div><div id=b>x</div>", "#a { display: none }");
  layout_box_info b;
  UT_ASSERT_EQ_INT(0, layout_box(lay, dom_get_by_id(doc, "a"), &b));
  ASSERT_NEAR(0, box("b").border_box.y);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(1, runs(&r));
  teardown();
}

UT_TEST(list_markers) {
  setup("<ul id=u><li id=l>aa</li></ul><ol><li>x</li><li>y</li></ol>"
        "<ul id=n><li>z</li></ul><ul id=in><li>w</li></ul>",
        "ul, ol { margin: 0; padding-left: 20px } #n { list-style: none }"
        "#in { list-style-position: inside }");
  const layout_text_run *r;
  size_t n = runs(&r);
  UT_ASSERT_EQ_UINT(9, n);
  UT_ASSERT_NULL(r[0].node); /* marker first, same baseline as text */
  UT_ASSERT(r[0].x + r[0].width <= 20);
  ASSERT_NEAR(r[1].baseline, r[0].baseline);
  ASSERT_RUN(r[1], "aa", 20, 9, 10);
  UT_ASSERT(run_is(&r[2], "1."));
  UT_ASSERT(run_is(&r[4], "2."));
  ASSERT_RUN(r[6], "z", 20, 45, 5);
  UT_ASSERT_NULL(r[7].node); /* inside marker starts the line */
  ASSERT_NEAR(20, r[7].x);
  UT_ASSERT(r[8].x > 20);
  teardown();
}

/* --- hit testing and painting ------------------------------------------- */

UT_TEST(hit_testing) {
  setup("<div id=a><span id=s>text</span></div>"
        "<div id=clip><div id=inner></div></div><div id=over></div>",
        "#a { height: 50px }"
        "#clip { height: 20px; overflow: hidden }"
        "#inner { height: 100px }"
        "#over { position: absolute; top: 0; left: 100px; width: 50px;"
        " height: 50px }");
  UT_ASSERT(layout_hit_test(lay, 2, 2) == dom_get_by_id(doc, "s"));
  UT_ASSERT(layout_hit_test(lay, 50, 30) == dom_get_by_id(doc, "a"));
  UT_ASSERT(layout_hit_test(lay, 110, 10) == dom_get_by_id(doc, "over"));
  UT_ASSERT(layout_hit_test(lay, 10, 60) == dom_get_by_id(doc, "inner"));
  /* #inner reaches y=150, but #clip cuts it at 70. */
  UT_ASSERT(layout_hit_test(lay, 10, 90) == dom_html(doc));
  UT_ASSERT(layout_hit_test(lay, 10, 590) == dom_html(doc));
  UT_ASSERT_NULL(layout_hit_test(lay, -1, 10));
  teardown();
}

static int count_cmds(const dl_list *l, dl_cmd_type t) {
  int n = 0;
  for (size_t i = 0; i < dl_count(l); ++i)
    n += dl_commands(l)[i].type == t;
  return n;
}

typedef struct {
  int calls;
  float x, baseline;
  dl_color color;
} text_log;

static void paint_text(dl_list *list, const layout_text_run *run,
                       dl_color color, void *ud) {
  (void)list;
  text_log *t = ud;
  if (t->calls++ == 0) {
    t->x = run->x;
    t->baseline = run->baseline;
    t->color = color;
  }
}

UT_TEST(painting) {
  setup("<div id=a>hi</div><div id=b></div><div id=c><i></i></div>"
        "<div id=v></div><div id=z2></div><div id=z1></div>",
        "#a { background: red; color: blue; height: 20px }"
        "#b { border: 1px solid green; border-radius: 4px; height: 10px;"
        "     background: rgb(0, 0, 0) }"
        "#c { overflow: hidden; height: 10px }"
        "#c i { display: block; height: 30px; background: lime }"
        "#v { visibility: hidden; background: red; height: 5px }"
        "#z2 { position: relative; z-index: 2; background: #000002;"
        "      height: 5px }"
        "#z1 { position: relative; z-index: 1; background: #000001;"
        "      height: 5px }");
  dl_list *l = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&l));
  text_log t = {0};
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 0, 1, paint_text, &t));
  UT_ASSERT_EQ_INT(DL_OK, dl_error(l));
  const dl_cmd *c = dl_commands(l);
  size_t n = dl_count(l);
  UT_ASSERT(n >= 6);
  /* #a's background comes first, full width. */
  UT_ASSERT_EQ_INT(DL_CMD_FILL, c[0].type);
  ASSERT_RECT(c[0].rect, 0, 0, 800, 20);
  UT_ASSERT_EQ_UINT(255, c[0].color.r);
  UT_ASSERT_EQ_INT(1, count_cmds(l, DL_CMD_BORDER));
  UT_ASSERT_EQ_INT(1, count_cmds(l, DL_CMD_PUSH_CLIP));
  UT_ASSERT_EQ_INT(1, count_cmds(l, DL_CMD_POP_CLIP));
  /* No fill for the hidden element; z-index 1 before 2 at the end. */
  int red = 0;
  for (size_t i = 0; i < n; ++i)
    red += c[i].type == DL_CMD_FILL && c[i].color.r == 255;
  UT_ASSERT_EQ_INT(1, red);
  UT_ASSERT_EQ_UINT(1, c[n - 2].color.b);
  UT_ASSERT_EQ_UINT(2, c[n - 1].color.b);
  UT_ASSERT_EQ_INT(1, t.calls);
  ASSERT_NEAR(9, t.baseline);
  UT_ASSERT_EQ_UINT(255, t.color.b);
  /* Scale and scroll apply to every coordinate. */
  dl_reset(l);
  text_log t2 = {0};
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 5, 2, paint_text, &t2));
  ASSERT_RECT(dl_commands(l)[0].rect, 0, -10, 1600, 40);
  ASSERT_NEAR(8, t2.baseline);
  dl_destroy(l);
  teardown();
}

/* Fills of one colour in the list, and where the first one is. */
static int fills_of(dl_list *l, uint8_t r, uint8_t g, uint8_t b,
                    dl_rect *first) {
  int n = 0;
  for (size_t i = 0; i < dl_count(l); ++i) {
    const dl_cmd *c = &dl_commands(l)[i];
    if (c->type == DL_CMD_FILL && c->color.r == r && c->color.g == g &&
        c->color.b == b && n++ == 0 && first != NULL)
      *first = c->rect;
  }
  return n;
}

/* CSS 2.1 14.2: the root's background covers the whole canvas, first;
 * an HTML root with none takes body's. Neither is painted twice. */
UT_TEST(the_root_background_fills_the_canvas) {
  dl_list *l = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&l));
  dl_rect r;
  setup("<p>short</p>",
        "html { background: rgb(1, 2, 3) } body { background: rgb(4, 5, 6);"
        " margin: 8px; height: 40px } p { margin: 0 }");
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 0, 2, NULL, NULL));
  UT_ASSERT_EQ_INT(1, fills_of(l, 1, 2, 3, &r));
  ASSERT_RECT(r, 0, 0, 1600, 1200); /* the viewport, scaled */
  UT_ASSERT_EQ_INT(DL_CMD_FILL, dl_commands(l)[0].type);
  UT_ASSERT_EQ_INT(1, fills_of(l, 4, 5, 6, &r)); /* body: its own box */
  ASSERT_RECT(r, 16, 16, 1568, 80);
  dl_reset(l);
  /* scrolled: the canvas still covers the viewport */
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 30, 1, NULL, NULL));
  UT_ASSERT_EQ_INT(1, fills_of(l, 1, 2, 3, &r));
  ASSERT_RECT(r, 0, 0, 800, 600);
  teardown();

  setup("<p>short</p>", "body { background: rgb(4, 5, 6); height: 40px }");
  dl_reset(l);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 0, 1, NULL, NULL));
  UT_ASSERT_EQ_INT(1, fills_of(l, 4, 5, 6, &r)); /* body's, once */
  ASSERT_RECT(r, 0, 0, 800, 600);
  teardown();

  setup("<p>short</p>", "p { background: rgb(7, 8, 9) }");
  dl_reset(l);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 0, 1, NULL, NULL));
  UT_ASSERT_EQ_INT(1, fills_of(l, 7, 8, 9, NULL)); /* no canvas colour */
  UT_ASSERT_EQ_INT(1, (int)dl_count(l));
  teardown();
  dl_destroy(l);
}

/* --- engine behavior ---------------------------------------------------- */

UT_TEST(relayout_only_when_something_changed) {
  setup("<div id=a>x</div>", "#a { height: 10px } #a.big { height: 50px }");
  int changed = -1;
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 0, &changed));
  UT_ASSERT_EQ_INT(0, changed);
  UT_ASSERT_EQ_INT(DOM_OK, dom_add_class(dom_get_by_id(doc, "a"), "big"));
  style_compute(styles, NULL);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 0, &changed));
  UT_ASSERT_EQ_INT(1, changed);
  ASSERT_NEAR(50, box("a").border_box.h);
  dom_clear_dirty_subtree(dom_root(doc));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 400, 600, 0, &changed));
  UT_ASSERT_EQ_INT(1, changed);
  ASSERT_NEAR(400, box("a").border_box.w);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 400, 600, 1, &changed));
  UT_ASSERT_EQ_INT(1, changed);
  teardown();
}

UT_TEST(text_edits_relayout) {
  setup("<div id=a>x</div>", "#a { width: 20px }");
  const char *t = "aaaa bbbb";
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_text(dom_get_by_id(doc, "a"), t, 9));
  relayout();
  ASSERT_NEAR(24, box("a").border_box.h);
  teardown();
}

static float fixed_advance(const char *s, size_t len,
                           const style_computed *cs, void *ud) {
  (void)s;
  (void)cs;
  (void)ud;
  return 10.0f * (float)len;
}

static layout_font_metrics fixed_metrics(const style_computed *cs, void *ud) {
  (void)cs;
  (void)ud;
  layout_font_metrics m = {10, 5, 0};
  return m;
}

UT_TEST(custom_measurer) {
  setup("<div id=a>ab</div>", NULL);
  layout_text_measurer m = {fixed_advance, fixed_metrics, NULL};
  layout_set_measurer(lay, &m);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(1, runs(&r));
  ASSERT_RUN(r[0], "ab", 0, 10, 20);
  ASSERT_NEAR(15, box("a").border_box.h);
  layout_set_measurer(lay, NULL);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
  ASSERT_NEAR(12, box("a").border_box.h);
  teardown();
}

/* --- measured text cache --------------------------------------------------
 * The engine keeps measurements by font and bytes across runs: a measurer
 * is asked once per distinct word and font, until a new one is set. */

static int n_advance, n_metrics, n_breaks;

static float counting_advance(const char *s, size_t len,
                              const style_computed *cs, void *ud) {
  (void)s;
  (void)ud;
  ++n_advance;
  return (float)len * cs->font_size / 2;
}

static layout_font_metrics counting_metrics(const style_computed *cs,
                                            void *ud) {
  (void)ud;
  ++n_metrics;
  layout_font_metrics m = {cs->font_size, cs->font_size / 4, 0};
  return m;
}

static void counting_breaks(const char *s, size_t len, uint8_t *out,
                            void *ud) {
  (void)s;
  (void)ud;
  ++n_breaks;
  for (size_t i = 0; i < len; ++i)
    out[i] = (uint8_t)(i > 0 && s[i - 1] == '-');
}

static void use_counting_measurer(void) {
  layout_text_measurer m = {0};
  m.advance = counting_advance;
  m.metrics = counting_metrics;
  m.breaks = counting_breaks;
  layout_set_measurer(lay, &m);
  n_advance = n_metrics = n_breaks = 0;
}

UT_TEST(measured_text_is_cached_across_runs) {
  setup("<p>one two-three one</p><p>one two-three one</p>", NULL);
  use_counting_measurer();
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
  /* "one", " ", "two-", "three": each word measured once */
  UT_ASSERT_EQ_INT(4, n_advance);
  UT_ASSERT_EQ_INT(1, n_metrics);    /* one font */
  UT_ASSERT_EQ_INT(2, n_breaks);     /* "one", "two-three" */
  const layout_text_run *r;
  size_t n = runs(&r);
  UT_ASSERT(n > 0);
  float w0 = r[0].width;
  /* a forced relayout and a resize measure nothing again */
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 300, 600, 0, NULL));
  UT_ASSERT_EQ_INT(4, n_advance);
  UT_ASSERT_EQ_INT(1, n_metrics);
  UT_ASSERT_EQ_INT(2, n_breaks);
  UT_ASSERT_EQ_UINT(n, runs(&r));
  ASSERT_NEAR(w0, r[0].width);
  /* setting a measurer drops what the old one measured */
  use_counting_measurer();
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
  UT_ASSERT_EQ_INT(4, n_advance);
  teardown();
}

UT_TEST(measured_text_is_cached_per_font) {
  setup("<span id=a style='font-size:10px'>ab</span>"
        "<span id=b style='font-size:20px'>ab</span>"
        "<span id=c style='font-size:20px;font-weight:bold'>ab</span>"
        "<span id=d style='font-size:20px;font-style:italic'>ab</span>"
        "<span id=e style='font-size:20px;letter-spacing:1px'>ab</span>"
        "<span id=f style='font-size:20px;font-family:serif'>ab</span>",
        NULL);
  use_counting_measurer();
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
  UT_ASSERT_EQ_INT(6, n_advance); /* one per font */
  UT_ASSERT_EQ_INT(6, n_metrics);
  ASSERT_NEAR(10, box("a").border_box.w);
  ASSERT_NEAR(20, box("b").border_box.w);
  teardown();
}

/* --- bidi and line breaks ------------------------------------------------
 * A toy bidi algorithm keeps these tests free of fonts and Unicode data:
 * upper-case letters are right-to-left, lower-case left-to-right, and
 * anything else takes the direction of the strong letters around it when
 * they agree, else the paragraph's. */

static int toy_class(unsigned char c) {
  if (c >= 'A' && c <= 'Z')
    return 1;
  if (c >= 'a' && c <= 'z')
    return 0;
  return -1;
}

static void toy_bidi(const char *s, size_t len, int base, uint8_t *levels,
                     void *ud) {
  (void)ud;
  for (size_t i = 0; i < len; ++i) {
    int k = toy_class((unsigned char)s[i]);
    if (k < 0) {
      int before = base, after = base;
      for (size_t j = i; j-- > 0;)
        if (toy_class((unsigned char)s[j]) >= 0) {
          before = toy_class((unsigned char)s[j]);
          break;
        }
      for (size_t j = i + 1; j < len; ++j)
        if (toy_class((unsigned char)s[j]) >= 0) {
          after = toy_class((unsigned char)s[j]);
          break;
        }
      k = before == after ? before : base;
    }
    /* level: the lowest of the right parity at or above the base */
    levels[i] = (uint8_t)(k == base ? base : base + 1);
  }
}

static void toy_breaks(const char *s, size_t len, uint8_t *out, void *ud) {
  (void)ud;
  for (size_t i = 0; i < len; ++i)
    out[i] = (uint8_t)(i > 0 && s[i - 1] == '-');
}

static void use_toy_unicode(void) {
  layout_text_measurer m = {0};
  m.advance = fixed_advance;
  m.metrics = fixed_metrics;
  m.bidi = toy_bidi;
  m.breaks = toy_breaks;
  layout_set_measurer(lay, &m);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
}

/* fixed metrics: 10px per byte, ascent 10, descent 5: baseline 10 */

UT_TEST(rtl_paragraph_starts_at_the_right) {
  setup("<div dir=rtl>AB CD</div>", NULL);
  use_toy_unicode();
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(1, runs(&r));
  ASSERT_RUN(r[0], "AB CD", 750, 10, 50);
  UT_ASSERT_EQ_UINT(1, r[0].level);
  teardown();
}

UT_TEST(rtl_text_inside_ltr_keeps_its_block_together) {
  setup("<div>ab CD EF gh</div>", NULL);
  use_toy_unicode();
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(3, runs(&r));
  ASSERT_RUN(r[0], "ab ", 0, 10, 30);
  ASSERT_RUN(r[1], "CD EF", 30, 10, 50);
  ASSERT_RUN(r[2], " gh", 80, 10, 30);
  UT_ASSERT_EQ_UINT(0, r[0].level);
  UT_ASSERT_EQ_UINT(1, r[1].level);
  UT_ASSERT_EQ_UINT(0, r[2].level);
  teardown();
}

UT_TEST(ltr_text_inside_rtl_is_reordered) {
  setup("<div dir=rtl>AB cd ef GH</div>", NULL);
  use_toy_unicode();
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(3, runs(&r)); /* logical order */
  ASSERT_RUN(r[0], "AB ", 770, 10, 30);
  ASSERT_RUN(r[1], "cd ef", 720, 10, 50);
  ASSERT_RUN(r[2], " GH", 690, 10, 30);
  UT_ASSERT_EQ_UINT(1, r[0].level);
  UT_ASSERT_EQ_UINT(2, r[1].level);
  UT_ASSERT_EQ_UINT(1, r[2].level);
  teardown();
}

UT_TEST(rtl_lines_break_in_logical_order) {
  setup("<div dir=rtl style='width:50px'>AB CD EF</div>", NULL);
  use_toy_unicode();
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(2, runs(&r));
  ASSERT_RUN(r[0], "AB CD", 0, 10, 50);
  ASSERT_RUN(r[1], "EF", 30, 25, 20);
  teardown();
}

UT_TEST(atomic_inlines_take_part_in_reordering) {
  setup("<div dir=rtl>AB<span id=ib style='display:inline-block;"
        "width:10px;height:10px'></span>CD</div>",
        NULL);
  use_toy_unicode();
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(2, runs(&r));
  ASSERT_RUN(r[0], "AB", 780, 10, 20);
  ASSERT_RUN(r[1], "CD", 750, 10, 20);
  ASSERT_NEAR(770, box("ib").border_box.x);
  teardown();
}

UT_TEST(inline_boxes_follow_their_text_in_rtl) {
  setup("<div dir=rtl>AB <b id=b>CD</b> EF</div>", NULL);
  use_toy_unicode();
  ASSERT_NEAR(750, box("b").border_box.x);
  ASSERT_NEAR(20, box("b").border_box.w);
  teardown();
}

UT_TEST(inline_box_edges_stay_on_their_physical_side_in_rtl) {
  /* margin-left stays on the left, padding-right on the right */
  setup("<div dir=rtl>AB<b id=b style='margin-left:10px;padding-right:5px'>"
        "CD</b></div>",
        NULL);
  use_toy_unicode();
  ASSERT_NEAR(755, box("b").border_box.x);
  ASSERT_NEAR(25, box("b").border_box.w);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(2, runs(&r));
  ASSERT_RUN(r[1], "CD", 755, 10, 20);
  teardown();
}

UT_TEST(start_and_end_follow_the_direction) {
  setup("<div id=s dir=rtl>AB</div><div dir=rtl style='text-align:end'>AB"
        "</div><div dir=rtl style='text-align:left'>AB</div>"
        "<div style='text-align:end'>ab</div>",
        NULL);
  use_toy_unicode();
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(4, runs(&r));
  ASSERT_NEAR(780, r[0].x);
  ASSERT_NEAR(0, r[1].x);
  ASSERT_NEAR(0, r[2].x);
  ASSERT_NEAR(780, r[3].x);
  teardown();
}

UT_TEST(measurer_breaks_split_words) {
  setup("<div style='width:50px'>aaa-bbb</div>", NULL);
  use_toy_unicode();
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(2, runs(&r));
  ASSERT_RUN(r[0], "aaa-", 0, 10, 40);
  ASSERT_RUN(r[1], "bbb", 0, 25, 30);
  /* no break callback: one unbreakable word */
  layout_text_measurer m = {fixed_advance, fixed_metrics, NULL};
  layout_set_measurer(lay, &m);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
  UT_ASSERT_EQ_UINT(1, runs(&r));
  teardown();
}

UT_TEST(nowrap_ignores_measurer_breaks) {
  setup("<div style='width:50px;white-space:nowrap'>aaa-bbb</div>", NULL);
  use_toy_unicode();
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(1, runs(&r));
  teardown();
}

/* --- scrolling ------------------------------------------------------------ */

static const char k_scroller[] =
    "<div id=s style='height:50px;overflow:auto'>"
    "<div id=a style='height:30px'></div>"
    "<div id=b style='height:100px'></div></div><div id=after>x</div>";

static layout_scroll scroll_of(const char *id) {
  layout_scroll sc;
  memset(&sc, 0, sizeof sc);
  UT_ASSERT(layout_scroll_get(lay, dom_get_by_id(doc, id), &sc));
  return sc;
}

static void scroll_to(const char *id, float x, float y) {
  UT_ASSERT_EQ_INT(LAYOUT_OK,
                   layout_scroll_set(lay, dom_get_by_id(doc, id), x, y));
  int changed = 0;
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 0, &changed));
  UT_ASSERT(changed);
}

UT_TEST(scroll_containers_report_their_range) {
  setup(k_scroller, NULL);
  layout_scroll sc = scroll_of("s");
  ASSERT_NEAR(0, sc.y);
  ASSERT_NEAR(80, sc.max_y); /* 130 of content in 50 */
  ASSERT_NEAR(0, sc.max_x);
  ASSERT_RECT(sc.viewport, 0, 0, 800, 50);
  /* elements that do not clip are not scroll containers */
  UT_ASSERT(!layout_scroll_get(lay, dom_get_by_id(doc, "a"), &sc));
  UT_ASSERT_EQ_INT(LAYOUT_ERR_INVALID_ARG,
                   layout_scroll_set(lay, dom_get_by_id(doc, "a"), 0, 5));
  teardown();
}

UT_TEST(scrolling_moves_the_contents_only) {
  setup(k_scroller, NULL);
  scroll_to("s", 0, 20);
  ASSERT_NEAR(20, scroll_of("s").y);
  ASSERT_NEAR(0, box("s").border_box.y);
  ASSERT_NEAR(-20, box("a").border_box.y);
  ASSERT_NEAR(10, box("b").border_box.y);
  ASSERT_NEAR(50, box("after").border_box.y); /* outside: unmoved */
  ASSERT_NEAR(100, box("b").border_box.h); /* size unchanged */
  teardown();
}

UT_TEST(scroll_offsets_are_clamped) {
  setup(k_scroller, NULL);
  scroll_to("s", 30, 500);
  ASSERT_NEAR(80, scroll_of("s").y);
  ASSERT_NEAR(0, scroll_of("s").x);
  ASSERT_NEAR(-50, box("b").border_box.y);
  scroll_to("s", 0, -10);
  ASSERT_NEAR(0, scroll_of("s").y);
  teardown();
}

UT_TEST(hit_testing_follows_scrolling) {
  setup(k_scroller, NULL);
  UT_ASSERT(layout_hit_test(lay, 5, 5) == dom_get_by_id(doc, "a"));
  scroll_to("s", 0, 40);
  UT_ASSERT(layout_hit_test(lay, 5, 5) == dom_get_by_id(doc, "b"));
  /* b reaches below the scroller, but is clipped there */
  UT_ASSERT(layout_hit_test(lay, 5, 55) == dom_get_by_id(doc, "after"));
  teardown();
}

UT_TEST(viewport_hit_testing_scrolls_all_but_fixed_boxes) {
  setup("<div id=f style='position:fixed;top:0;left:0;width:50px;"
        "height:50px'></div><div id=a style='height:300px'></div>"
        "<div id=b style='height:900px'></div>",
        NULL);
  /* viewport point (100, 10) with the page scrolled 320 down is b */
  UT_ASSERT(layout_hit_test_viewport(lay, 100, 10, 320) ==
            dom_get_by_id(doc, "b"));
  UT_ASSERT(layout_hit_test_viewport(lay, 100, 10, 0) ==
            dom_get_by_id(doc, "a"));
  /* the fixed box stays under the pointer whatever the scroll */
  UT_ASSERT(layout_hit_test_viewport(lay, 10, 10, 320) ==
            dom_get_by_id(doc, "f"));
  UT_ASSERT(layout_hit_test_viewport(lay, 10, 10, 0) ==
            dom_get_by_id(doc, "f"));
  teardown();
}

UT_TEST(scroll_survives_relayout) {
  setup(k_scroller, NULL);
  scroll_to("s", 0, 20);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 700, 600, 1, NULL));
  ASSERT_NEAR(20, scroll_of("s").y);
  ASSERT_NEAR(-20, box("a").border_box.y);
  teardown();
}

UT_TEST(text_in_a_scroller_scrolls_and_counts) {
  /* 5 lines of 12px in 20px: 40px to scroll; a long line is wider */
  setup("<div id=t style='height:20px;width:50px;overflow:scroll;"
        "white-space:pre'>one\ntwo\nthree\nfour\nfive five five</div>",
        NULL);
  layout_scroll sc = scroll_of("t");
  ASSERT_NEAR(40, sc.max_y);
  ASSERT_NEAR(20, sc.max_x); /* "five five five": 70px in 50 */
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(5, runs(&r));
  ASSERT_NEAR(9, r[0].baseline);
  scroll_to("t", 10, 12);
  UT_ASSERT_EQ_UINT(5, runs(&r));
  ASSERT_NEAR(-3, r[0].baseline);
  ASSERT_NEAR(-10, r[0].x);
  teardown();
}

UT_TEST(scrollbars_are_drawn_for_auto_and_scroll_only) {
  setup("<div id=a style='height:20px;overflow:auto'><div style='height:"
        "100px'></div></div>"
        "<div id=h style='height:20px;overflow:hidden'><div style='height:"
        "100px'></div></div>"
        "<div id=n style='height:20px;overflow:auto'></div>",
        NULL);
  dl_list *list = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, list, 0, 1, NULL, NULL));
  size_t fills = 0;
  const dl_cmd *c = dl_commands(list);
  dl_rect thumb = {0};
  for (size_t i = 0; i < dl_count(list); ++i)
    if (c[i].type == DL_CMD_FILL) {
      ++fills;
      thumb = c[i].rect;
    }
  UT_ASSERT_EQ_UINT(1, fills); /* one thumb: #a's */
  /* at the right edge, a fifth of the height (20 of 100 visible) */
  UT_ASSERT(thumb.x > 780 && thumb.x + thumb.w <= 800);
  UT_ASSERT(thumb.y >= 0 && thumb.h <= 20 && thumb.h >= 4);
  dl_destroy(list);
  teardown();
}

/* --- replaced elements ------------------------------------------------------ */

static int size_calls;
static char painted[256];

/* Natural sizes from "w<W>h<H>" in the alt attribute. */
static int fake_size(void *ud, const dom_node *el, float *w, float *h) {
  (void)ud;
  ++size_calls;
  size_t len = 0;
  const char *tag = dom_tag(el, &len);
  if (len == 6 && memcmp(tag, "button", 6) == 0)
    return 0; /* not replaced: lays out its children */
  int img = len == 3 && memcmp(tag, "img", 3) == 0;
  int input = len == 5 && memcmp(tag, "input", 5) == 0;
  const char *alt = dom_attr(el, "alt", &len);
  int iw = img ? 0 : -1, ih = iw; /* broken image: 0 x 0; others: none */
  if (alt != NULL)
    sscanf(alt, "w%dh%d", &iw, &ih);
  *w = (float)iw;
  *h = (float)ih;
  return input ? LAYOUT_REPLACED_NO_RATIO : LAYOUT_REPLACED;
}

static void fake_paint(void *ud, const dom_node *el, dl_list *list,
                       dl_rect rect, dl_radii radii, float opacity) {
  (void)ud;
  (void)radii;
  size_t len = 0;
  const char *id = dom_attr(el, "id", &len);
  size_t used = strlen(painted);
  snprintf(painted + used, sizeof painted - used, "%.*s@%g,%g,%gx%g/%g ",
           (int)len, id ? id : "?", (double)rect.x, (double)rect.y,
           (double)rect.w, (double)rect.h, (double)opacity);
  dl_color c = {1, 2, 3, 255};
  dl_fill_rect(list, rect, c);
}

static void use_replaced(void) {
  layout_replaced_handler h = {fake_size, fake_paint, NULL};
  layout_set_replaced(lay, &h);
  size_calls = 0;
  painted[0] = '\0';
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
}

UT_TEST(replaced_elements_take_their_natural_size) {
  setup("<p id=p><img id=a alt=w40h20><img id=b alt=w40h20 width=80>"
        "<img id=c alt=w40h20 style='height:10px'>"
        "<img id=d alt=w40h20 style='width:10px;height:30px'></p>",
        NULL);
  use_replaced();
  ASSERT_NEAR(40, box("a").border_box.w);
  ASSERT_NEAR(20, box("a").border_box.h);
  ASSERT_NEAR(80, box("b").border_box.w); /* attribute: ratio kept */
  ASSERT_NEAR(40, box("b").border_box.h);
  ASSERT_NEAR(20, box("c").border_box.w); /* from the height */
  ASSERT_NEAR(10, box("d").border_box.w); /* both given */
  ASSERT_NEAR(30, box("d").border_box.h);
  /* inline: side by side on one line, bottoms on the baseline */
  ASSERT_NEAR(0, box("a").border_box.x);
  ASSERT_NEAR(40, box("b").border_box.x);
  ASSERT_NEAR(box("a").border_box.y + 20, box("b").border_box.y + 40);
  teardown();
}

UT_TEST(replaced_sizes_respect_min_max_padding_and_borders) {
  setup("<img id=a alt=w200h100 style='max-width:50px'>"
        "<img id=b alt=w20h10 style='min-height:30px'>"
        "<img id=c alt=w40h20 style='padding:5px;border:2px solid'>"
        "<img id=d alt=w40h20 style='width:50%'>"
        "<img id=e alt=w200h100 style='display:block;max-width:50px'>"
        "<img id=f alt=w20h10 style='display:block;min-height:30px'>",
        NULL);
  use_replaced();
  ASSERT_NEAR(60, box("b").border_box.w); /* widened with the ratio */
  ASSERT_NEAR(25, box("e").border_box.h); /* blocks too */
  ASSERT_NEAR(60, box("f").border_box.w);
  ASSERT_NEAR(50, box("a").border_box.w);
  ASSERT_NEAR(25, box("a").border_box.h); /* the ratio follows */
  ASSERT_NEAR(30, box("b").border_box.h);
  ASSERT_NEAR(54, box("c").border_box.w);
  ASSERT_NEAR(34, box("c").border_box.h);
  ASSERT_RECT(box("c").content_box, box("c").border_box.x + 7,
              box("c").border_box.y + 7, 40, 20);
  ASSERT_NEAR(400, box("d").border_box.w);
  ASSERT_NEAR(200, box("d").border_box.h);
  teardown();
}

UT_TEST(replaced_without_natural_size) {
  setup("<img id=a><img id=b width=30><canvas id=c></canvas>"
        "<img id=d alt=w0h0 height=12>",
        NULL);
  use_replaced();
  ASSERT_NEAR(0, box("a").border_box.w); /* nothing to show */
  ASSERT_NEAR(0, box("a").border_box.h);
  ASSERT_NEAR(30, box("b").border_box.w);
  ASSERT_NEAR(300, box("c").border_box.w); /* the CSS default object */
  ASSERT_NEAR(150, box("c").border_box.h);
  ASSERT_NEAR(12, box("d").border_box.h);
  teardown();
}

UT_TEST(controls_have_no_aspect_ratio) {
  setup("<div style='display:flex;flex-direction:column;width:300px'>"
        "<input id=a alt=w100h20><img id=b alt=w100h20></div>"
        "<input id=c alt=w100h20 style='width:50px'>",
        NULL);
  use_replaced();
  ASSERT_NEAR(300, box("a").border_box.w); /* stretched */
  ASSERT_NEAR(26, box("a").border_box.h); /* its own (+ UA padding, border) */
  ASSERT_NEAR(60, box("b").border_box.h); /* an image keeps its ratio */
  ASSERT_NEAR(26, box("c").border_box.h);
  teardown();
}

UT_TEST(block_replaced_elements_do_not_stretch) {
  setup("<img id=a alt=w100h50 style='display:block;margin:0 auto'>"
        "<div id=s style='display:inline-block'><img id=b alt=w60h30>"
        "</div>",
        NULL);
  use_replaced();
  ASSERT_RECT(box("a").border_box, 350, 0, 100, 50);
  ASSERT_NEAR(60, box("s").border_box.w); /* shrink-to-fit sees it */
  teardown();
}

UT_TEST(replaced_children_are_not_laid_out) {
  setup("<textarea id=t alt=w100h40>default text</textarea>"
        "<button id=b>OK</button><video alt=w10h10><div id=in>x</div>"
        "</video>",
        NULL);
  use_replaced();
  layout_box_info info;
  UT_ASSERT(!layout_box(lay, dom_get_by_id(doc, "in"), &info));
  ASSERT_NEAR(100, box("t").content_box.w); /* UA padding, border */
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(1, runs(&r)); /* only the button's "OK" */
  /* only candidate tags are asked: textarea, button and video here */
  UT_ASSERT_EQ_INT(3, size_calls);
  teardown();
}

UT_TEST(replaced_content_is_painted_by_the_handler) {
  setup("<div style='height:100px'></div>"
        "<img id=a alt=w40h20 style='padding:2px;background:red;"
        "opacity:0.5'>",
        NULL);
  use_replaced();
  dl_list *list = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, list, 10, 2, NULL, NULL));
  /* content box (2, 102) 40x20, scrolled up 10, at scale 2 */
  UT_ASSERT_EQ_STR("a@4,184,80x40/0.5 ", painted);
  /* after the background */
  const dl_cmd *c = dl_commands(list);
  size_t n = dl_count(list);
  UT_ASSERT(n >= 2);
  UT_ASSERT(c[n - 1].color.r == 1 && c[n - 2].color.r == 255);
  UT_ASSERT(layout_hit_test(lay, 10, 110) == dom_get_by_id(doc, "a"));
  dl_destroy(list);
  teardown();
}

UT_TEST(without_a_handler_images_use_their_attributes) {
  setup("<img id=a width=40 height=30><img id=b>", NULL);
  ASSERT_NEAR(40, box("a").border_box.w);
  ASSERT_NEAR(30, box("a").border_box.h);
  ASSERT_NEAR(0, box("b").border_box.w);
  teardown();
}

UT_TEST(destroy_order_does_not_matter) {
  setup("<div id=a>x</div>", NULL);
  style_engine_destroy(styles);
  styles = NULL;
  layout_destroy(lay); /* must not touch the style engine */
  lay = NULL;
  teardown();
}

UT_TEST(large_document) {
  size_t cap = 3000 * 90 + 64, len = 0;
  char *html = malloc(cap);
  UT_ASSERT_NOT_NULL(html);
  len += (size_t)snprintf(html, cap, "<div id=list>");
  for (int i = 0; i < 3000; ++i)
    len += (size_t)snprintf(html + len, cap - len,
                            "<div class=row><b>%d</b> some item text</div>",
                            i);
  html[len] = '\0';
  setup(html, "#list { display: flex; flex-direction: column }"
              ".row { display: flex; gap: 4px; padding: 2px }");
  free(html);
  ASSERT_NEAR(3000 * 16, box("list").border_box.h);
  teardown();
}

/* --- math that waits for layout ----------------------------------------- */

UT_TEST(calc_resolves_against_the_container) {
  setup("<div id=o><div id=a>x</div><div id=b>y</div></div>"
        "<div id=f><div id=g>x</div><div id=h>y</div></div>",
        "#o { width: 400px }"
        "#a { width: calc(100% - 50px); margin-left: calc(10% + 1px);"
        "     height: 10px }"
        "#b { max-width: min(50%, 300px); padding: 0 calc(1% + 1px) }"
        "#f { display: flex; width: 300px }"
        "#g { flex: 0 0 calc(100% / 3) } #h { flex: 1 }");
  UT_ASSERT(box("a").border_box.w == 350);
  UT_ASSERT(box("a").border_box.x == 41);
  UT_ASSERT(box("b").border_box.w == 210); /* 200 + 2 * 5 of padding */
  UT_ASSERT(fabsf(box("g").border_box.w - 100) < 0.01f);
  UT_ASSERT(fabsf(box("h").border_box.w - 200) < 0.01f);
}

/* --- grid ----------------------------------------------------------------- */

/* Asserts an element's border box. */
#define AT(id, X, Y, W, H)                                                     \
  do {                                                                         \
    layout_rect r_ = box(id).border_box;                                       \
    UT_ASSERT_MSG(fabsf(r_.x - (float)(X)) < 0.05f &&                          \
                      fabsf(r_.y - (float)(Y)) < 0.05f &&                      \
                      fabsf(r_.w - (float)(W)) < 0.05f &&                      \
                      fabsf(r_.h - (float)(H)) < 0.05f,                        \
                  "#%s: expected %g,%g %gx%g, got %g,%g %gx%g", id,            \
                  (double)(X), (double)(Y), (double)(W), (double)(H),          \
                  (double)r_.x, (double)r_.y, (double)r_.w, (double)r_.h);     \
  } while (0)

/* <div id=g> with children a, b, c, ... of one character each. */
static void grid(int children, const char *css) {
  char html[2048] = "<div id=g>";
  for (int i = 0; i < children; ++i)
    snprintf(html + strlen(html), sizeof html - strlen(html),
             "<div id=%c>x</div>", 'a' + i);
  strcat(html, "</div>");
  char full[2048];
  snprintf(full, sizeof full, "#g { display: grid; width: 300px } %s", css);
  setup(html, full);
}

UT_TEST(grid_fixed_and_flexible_columns) {
  grid(4, "#g { grid-template-columns: 100px 1fr 3fr; gap: 10px 20px }");
  AT("a", 0, 0, 100, 12); /* 300 - 100 - 2 * 20 = 160 for 4fr */
  AT("b", 120, 0, 40, 12);
  AT("c", 180, 0, 120, 12);
  AT("d", 0, 22, 100, 12); /* the next row, made as needed */
  UT_ASSERT(box("g").border_box.h == 34);
}

UT_TEST(grid_without_a_template_stacks) {
  grid(2, "#b { height: 30px }");
  AT("a", 0, 0, 300, 12);
  AT("b", 0, 12, 300, 30);
}

UT_TEST(grid_fr_respects_content_and_small_sums) {
  /* 1fr never gets narrower than its content: 50 characters, 250px */
  setup("<div id=g><div id=a>"
        "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx</div>"
        "<div id=b>x</div></div>",
        "#g { display: grid; width: 300px; grid-template-columns: 1fr 1fr }");
  AT("a", 0, 0, 250, 12);
  AT("b", 250, 0, 50, 12);
  /* ... unless told it may */
  setup("<div id=g><div id=a>"
        "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx</div>"
        "<div id=b>x</div></div>",
        "#g { display: grid; width: 300px;"
        "     grid-template-columns: repeat(2, minmax(0, 1fr)) }");
  AT("a", 0, 0, 150, 12);
  /* factors below 1 leave space over */
  grid(2, "#g { grid-template-columns: 0.25fr 0.5fr }");
  AT("a", 0, 0, 75, 12);
  AT("b", 75, 0, 150, 12);
}

UT_TEST(grid_content_sized_columns) {
  setup("<div id=g><div id=a>xx xxxx</div><div id=b>xx xxxx</div>"
        "<div id=c>xx xxxx</div><div id=d>x</div></div>",
        "#g { display: grid; width: 300px; grid-template-columns: "
        "min-content max-content fit-content(25px) 1fr }");
  AT("a", 0, 0, 20, 24); /* the longest word; wraps */
  AT("b", 20, 0, 35, 24);
  AT("c", 55, 0, 25, 24);
  AT("d", 80, 0, 220, 24);
}

UT_TEST(grid_auto_columns_share_what_is_left) {
  setup("<div id=g><div id=a>xx</div><div id=b>xxxx</div></div>",
        "#g { display: grid; width: 300px; grid-template-columns: auto auto }");
  AT("a", 0, 0, 145, 12); /* 10 + 135 */
  AT("b", 145, 0, 155, 12);
  setup("<div id=g><div id=a>xx</div><div id=b>xxxx</div></div>",
        "#g { display: grid; width: 300px; grid-template-columns: auto auto;"
        "     justify-content: end }");
  AT("a", 270, 0, 10, 12);
  AT("b", 280, 0, 20, 12);
}

UT_TEST(grid_minmax_and_percentages) {
  grid(3, "#g { grid-template-columns: minmax(50px, 100px) 50% "
          "calc(25% - 5px) }");
  AT("a", 0, 0, 80, 12); /* 300 - 150 - 70 */
  AT("b", 80, 0, 150, 12);
  AT("c", 230, 0, 70, 12);
}

UT_TEST(grid_repeat_fills_and_fits) {
  grid(5, "#g { grid-template-columns: repeat(auto-fill, 90px); gap: 10px }");
  AT("c", 200, 0, 90, 12); /* three fit: 3 * 90 + 2 * 10 <= 300 */
  AT("d", 0, 22, 90, 12);
  /* the responsive card grid */
  grid(2, "#g { grid-template-columns: repeat(auto-fill, minmax(60px, 1fr)) }");
  AT("b", 60, 0, 60, 12); /* five columns, three of them empty */
  grid(2, "#g { grid-template-columns: repeat(auto-fit, minmax(60px, 1fr)) }");
  AT("b", 150, 0, 150, 12); /* the empty ones are dropped */
  grid(3, "#g { grid-template-columns: 50px repeat(auto-fill, 40px 60px) }");
  AT("c", 90, 0, 60, 12);
  grid(3, "#g { grid-template-columns: repeat(2, 20px 30px) }");
  AT("c", 50, 0, 20, 12);
}

UT_TEST(grid_items_on_lines) {
  grid(5, "#g { grid-template-columns: repeat(4, 50px);"
          "     grid-template-rows: 20px 20px }"
          "#a { grid-column: 2 / 4; grid-row: 2 }"
          "#b { grid-column: 1 / -1 }"
          "#c { grid-column: span 2; grid-row: 1 / span 2 }"
          "#d { grid-area: 1 / 4 / 3 / 5 }"
          "#e { grid-column: 4 / 2; grid-row: 1 }");
  AT("a", 50, 20, 100, 20);
  AT("d", 150, 0, 50, 40);
  AT("e", 50, 0, 100, 20); /* swapped */
  /* c needs rows 1 and 2, two columns side by side: none are free, so it
   * goes after what is there: columns 5 and 6 do not exist, but implicit
   * ones appear */
  AT("c", 200, 0, 100, 40);
  AT("b", 0, 40, 200, 12); /* -1 is the end of the template */
}

UT_TEST(grid_negative_and_implicit_lines) {
  grid(3, "#g { grid-template-columns: 50px 50px; grid-auto-columns: 30px 10px }"
          "#a { grid-column: -4; grid-row: 1 }" /* one before the first */
          "#b { grid-column: 3 / 5; grid-row: 1 }"
          "#c { grid-column: 1; grid-row: 1 }");
  AT("a", 0, 0, 10, 12); /* the pattern goes backwards: ... 10px */
  AT("c", 10, 0, 50, 12);
  AT("b", 110, 0, 40, 12);
}

UT_TEST(grid_named_areas) {
  setup("<div id=g><div id=m>m</div><div id=h>h</div><div id=s>s</div>"
        "<div id=f>f</div></div>",
        "#g { display: grid; width: 300px; height: 200px;"
        "     grid-template: 'head head' 30px 'side main' 1fr "
        "                    '. foot' 20px / 80px 1fr }"
        "#h { grid-area: head } #s { grid-area: side }"
        "#m { grid-area: main } #f { grid-area: foot }");
  AT("h", 0, 0, 300, 30);
  AT("s", 0, 30, 80, 150);
  AT("m", 80, 30, 220, 150);
  AT("f", 80, 180, 220, 20);
}

UT_TEST(grid_named_lines) {
  grid(4, "#g { grid-template-columns: [full-start] 20px [main-start] 100px "
          "     [main-end] 20px [full-end] }"
          "#a { grid-column: full } #b { grid-column: main }"
          "#c { grid-column: main-start / full-end }"
          "#d { grid-column: main-end }");
  AT("a", 0, 0, 140, 12);
  AT("b", 20, 12, 100, 12);
  AT("c", 20, 24, 120, 12);
  AT("d", 120, 36, 20, 12);
  grid(2, "#g { grid-template-columns: repeat(3, [col] 40px) }"
          /* from the 2nd to the 4th, which is an implicit line: past the end
           * every line has every name */
          "#a { grid-column: col 2 / span col 2 }"
          "#b { grid-column: col -1 }");
  AT("a", 40, 0, 260, 12);
  AT("b", 80, 12, 40, 12);
}

UT_TEST(grid_auto_flow) {
  grid(4, "#g { grid-template-rows: 20px 20px; grid-auto-flow: column;"
          "     grid-auto-columns: 50px }");
  AT("b", 0, 20, 50, 20);
  AT("c", 50, 0, 50, 20);
  /* sparse leaves the gap before a wide item, dense fills it */
  grid(3, "#g { grid-template-columns: repeat(3, 50px) }"
          "#b { grid-column: span 3 }");
  AT("b", 0, 12, 150, 12);
  AT("c", 0, 24, 50, 12);
  grid(3, "#g { grid-template-columns: repeat(3, 50px);"
          "     grid-auto-flow: row dense } #b { grid-column: span 3 }");
  AT("c", 50, 0, 50, 12);
}

UT_TEST(grid_order_places_items) {
  grid(3, "#g { grid-template-columns: repeat(3, 50px) } #c { order: -1 }");
  AT("c", 0, 0, 50, 12);
  AT("a", 50, 0, 50, 12);
}

UT_TEST(grid_rows_follow_content_and_height) {
  setup("<div id=g><div id=a>xx xx xx xx</div><div id=b>x</div>"
        "<div id=c>x</div></div>",
        "#g { display: grid; width: 40px; grid-template-columns: 10px 1fr }");
  AT("a", 0, 0, 10, 48); /* four lines */
  AT("b", 10, 0, 30, 48);
  AT("c", 0, 48, 10, 12);
  grid(3, "#g { grid-template-rows: auto 1fr auto; height: 100px }");
  AT("b", 0, 12, 300, 76);
  AT("c", 0, 88, 300, 12);
  /* the page skeleton: min-height is room too */
  grid(3, "#g { grid-template-rows: auto 1fr auto; min-height: 100px }");
  AT("b", 0, 12, 300, 76);
  UT_ASSERT(box("g").border_box.h == 100);
  grid(2, "#g { height: 100px }"); /* auto rows stretch */
  AT("b", 0, 50, 300, 50);
  grid(2, "#g { height: 100px; align-content: start; grid-auto-rows: 20px }");
  AT("b", 0, 20, 300, 20);
}

UT_TEST(grid_spanning_items_widen_tracks) {
  setup("<div id=g><div id=a>xxxxxxxxxxxxxxxxxxxx</div>"
        "<div id=b>xx</div><div id=c>xx</div></div>",
        "#g { display: inline-grid; grid-template-columns: auto auto; }"
        "#a { grid-column: span 2 }");
  AT("g", 0, 0, 100, 24); /* as wide as its content */
  AT("b", 0, 12, 50, 12);
  AT("c", 50, 12, 50, 12);
}

UT_TEST(grid_alignment) {
  grid(4, "#g { grid-template: 40px 40px / 100px 100px; place-items: center }"
          "#a, #b, #c, #d { width: 20px; height: 10px }"
          "#b { place-self: end start }"
          "#c { margin-left: auto; margin-top: auto }"
          "#d { justify-self: stretch; width: auto; height: 50% }");
  AT("a", 40, 15, 20, 10);
  AT("b", 100, 30, 20, 10);
  AT("c", 80, 70, 20, 10);
  AT("d", 100, 50, 100, 20);
  grid(4, "#g { grid-template: 20px 20px / 50px 50px; height: 100px;"
          "     place-content: space-between center }");
  AT("a", 100, 0, 50, 20);
  AT("d", 150, 80, 50, 20);
}

UT_TEST(grid_margins_and_padding) {
  grid(2, "#g { grid-template-columns: 1fr 1fr; padding: 10px; width: 280px }"
          "#a { margin: 5px } #b { padding: 3px }");
  AT("a", 15, 15, 130, 12);
  AT("b", 150, 10, 140, 22);
  UT_ASSERT(box("g").border_box.h == 42);
}

UT_TEST(grid_nested_and_in_flex) {
  setup("<div id=f><div id=g><div id=a>x</div><div id=n><div id=x>x</div>"
        "<div id=y>y</div></div></div><div id=z>z</div></div>",
        "#f { display: flex; width: 300px } #z { width: 100px }"
        "#g { display: grid; flex: 1; grid-template-columns: 50px 1fr }"
        "#n { display: grid; grid-template-columns: 1fr 2fr }");
  AT("g", 0, 0, 200, 12);
  AT("x", 50, 0, 50, 12);
  AT("y", 100, 0, 100, 12);
}

UT_TEST(grid_right_to_left) {
  grid(2, "#g { grid-template-columns: 100px 50px; direction: rtl }"
          "#b { width: 20px; justify-self: start }");
  AT("a", 200, 0, 100, 12);
  AT("b", 180, 0, 20, 12);
}

UT_TEST(grid_text_and_absolute_children) {
  setup("<div id=g>some text<div id=a>x</div><div id=p>p</div></div>",
        "#g { display: grid; width: 300px; position: relative;"
        "     grid-template-columns: 1fr 1fr }"
        "#p { position: absolute; right: 0; bottom: 0; width: 10px }");
  AT("a", 150, 0, 150, 12); /* the text is an item too */
  AT("p", 290, 0, 10, 12);
}

UT_TEST(grid_survives_extremes) {
  grid(0, "#g { grid-template-columns: 1fr }");
  UT_ASSERT(box("g").border_box.h == 0);
  grid(3, "#g { grid-template-columns: repeat(100000, 1px) }"
          "#a { grid-column: 99999999 } #b { grid-row: -99999999 }"
          "#c { grid-column: span 5000 / span 7 }");
  grid(3, "#g { width: 0; grid-template-columns: repeat(auto-fill, 0px) }");
  grid(2, "#g { grid-template-columns: 200px 200px 1fr }"); /* overflows */
  AT("b", 200, 0, 200, 12);
}

/* --- generated content ------------------------------------------------------ */

UT_TEST(generated_boxes_are_laid_out) {
  setup("<p id=a>b</p><div id=f><span id=x>x</span></div>",
        "p { margin: 0 } #a::before { content: 'aaaa' }"
        "#a::after { content: ''; display: block; height: 7px }"
        "#f { display: flex; width: 100px } #f::before { content: ''; flex: 1 }"
        "#x { width: 30px }");
  UT_ASSERT(box("a").border_box.h == 19);
  AT("x", 70, 19, 30, 12); /* pushed over by the ::before item */
  const layout_text_run *run;
  UT_ASSERT(layout_text_runs(lay, &run) >= 2);
  UT_ASSERT(run[0].node == NULL && run[0].len == 4 && run[0].x == 0);
  UT_ASSERT(run[1].x == 20); /* the text follows it on the line */
  /* a click on generated content is one on the element */
  UT_ASSERT(layout_hit_test(lay, 5, 5) == dom_get_by_id(doc, "a"));
  UT_ASSERT(layout_hit_test(lay, 10, 25) == dom_get_by_id(doc, "f"));
}

UT_TEST(generated_boxes_can_be_positioned) {
  setup("<div id=a>x</div>",
        "#a { position: relative; width: 50px; height: 20px }"
        "#a::after { content: ''; position: absolute; left: 100%; top: 5px;"
        "            width: 10px; height: 10px; background: red }");
  dl_list *l = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&l));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 0, 1, NULL, NULL));
  const dl_cmd *c = dl_commands(l);
  int found = 0;
  for (size_t i = 0; i < dl_count(l); ++i)
    found |= c[i].type == DL_CMD_FILL && c[i].rect.x == 50 &&
             c[i].rect.y == 5 && c[i].rect.w == 10;
  dl_destroy(l);
  UT_ASSERT(found);
}

UT_TEST(shadows_are_painted_around_and_inside) {
  setup("<div id=a></div>",
        "#a { width: 50px; height: 20px; border: 2px solid; background: white;"
        "     border-radius: 6px; box-shadow: 1px 2px 3px 4px red,"
        "     inset 5px 6px 7px blue, 9px 9px green }");
  dl_list *l = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&l));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 0, 2, NULL, NULL));
  const dl_cmd *c = dl_commands(l);
  size_t n = dl_count(l);
  int types[8] = {0};
  for (size_t i = 0; i < n && i < 8; ++i)
    types[i] = (int)c[i].type;
  int order = n == 5 && types[0] == DL_CMD_SHADOW &&
              types[1] == DL_CMD_SHADOW && types[2] == DL_CMD_FILL &&
              types[3] == DL_CMD_SHADOW && types[4] == DL_CMD_BORDER;
  int green_first = order && c[0].color.g == 128;
  int scaled = order && c[1].shadow.dx == 2 && c[1].shadow.blur == 6 &&
               c[1].shadow.spread == 8;
  int inner = order && c[3].shadow.inset && c[3].rect.x == 4 &&
              c[3].rect.w == 100 && c[3].radii.tl == 8;
  dl_destroy(l);
  UT_ASSERT(order);
  UT_ASSERT(green_first);
  UT_ASSERT(scaled);
  UT_ASSERT(inner);
}

static layout_rect bounds(const char *id) {
  layout_rect r = {0, 0, 0, 0};
  UT_ASSERT(layout_bounding_box(lay, dom_get_by_id(doc, id), &r));
  return r;
}

UT_TEST(transforms_move_what_is_seen_not_the_layout) {
  setup("<div id=a></div><div id=b></div>",
        "div { width: 100px; height: 40px }"
        "#a { transform: translate(50px, 10px) scale(2) }");
  ASSERT_RECT(box("a").border_box, 0, 0, 100, 40);
  ASSERT_RECT(box("b").border_box, 0, 40, 100, 40); /* unmoved */
  ASSERT_RECT(bounds("a"), 0, -10, 200, 80); /* about its middle */
  UT_ASSERT(layout_hit_test(lay, 190, 60) == dom_get_by_id(doc, "a"));
  UT_ASSERT(layout_hit_test(lay, 90, 75) == dom_get_by_id(doc, "b"));
  UT_ASSERT(layout_hit_test(lay, 90, 45) == dom_get_by_id(doc, "a")); /* on top */
  float x = 0, y = -10;
  UT_ASSERT(layout_to_local(lay, dom_get_by_id(doc, "a"), &x, &y));
  ASSERT_NEAR(0, x);
  ASSERT_NEAR(0, y);
}

UT_TEST(turned_boxes_are_hit_where_they_show) {
  setup("<div id=a><div id=b></div></div>",
        "#a { width: 100px; height: 20px; transform: rotate(90deg);"
        "     transform-origin: 0 0; margin-left: 50px }"
        "#b { width: 10px; height: 20px; margin-left: 90px }");
  ASSERT_RECT(bounds("a"), 30, 0, 20, 100);
  ASSERT_RECT(bounds("b"), 30, 90, 20, 10);
  UT_ASSERT(layout_hit_test(lay, 40, 95) == dom_get_by_id(doc, "b"));
  UT_ASSERT(layout_hit_test(lay, 40, 50) == dom_get_by_id(doc, "a"));
  UT_ASSERT(layout_hit_test(lay, 100, 10) == dom_html(doc) ||
            layout_hit_test(lay, 100, 10) == dom_body(doc));
}

UT_TEST(transformed_boxes_hold_positioned_ones) {
  setup("<div id=a><p><i id=f></i><i id=g></i></p></div>",
        "p { margin: 0 } #a { margin: 30px; width: 200px; height: 100px;"
        "     border: 5px solid; transform: translate(10px, 0) }"
        "i { position: absolute; width: 10px; height: 10px; top: 0; right: 0 }"
        "#f { position: fixed; top: auto; bottom: 0 }");
  ASSERT_RECT(box("g").border_box, 225, 35, 10, 10);
  ASSERT_RECT(box("f").border_box, 225, 125, 10, 10); /* fixed, but in #a */
  ASSERT_RECT(bounds("f"), 235, 125, 10, 10);
  /* with the page scrolled it goes along */
  UT_ASSERT(layout_hit_test_viewport(lay, 240, 30, 100) ==
            dom_get_by_id(doc, "f"));
}

UT_TEST(transforms_count_for_scrolling_and_clips) {
  setup("<div id=o><div id=a></div></div><div id=w></div>",
        "#o { width: 100px; height: 100px; overflow: hidden }"
        "#a { width: 50px; height: 50px; transform: translateY(200px) }"
        "#w { width: 10px; height: 10px; transform: translate(900px, 0) }");
  layout_scroll s;
  UT_ASSERT(layout_scroll_get(lay, dom_get_by_id(doc, "o"), &s));
  ASSERT_NEAR(150, s.max_y);
  ASSERT_NEAR(910, layout_document_width(lay));
  UT_ASSERT(layout_hit_test(lay, 10, 210) != dom_get_by_id(doc, "a"));
  UT_ASSERT_EQ_INT(LAYOUT_OK,
                   layout_scroll_set(lay, dom_get_by_id(doc, "o"), 0, 150));
  relayout();
  UT_ASSERT(layout_hit_test(lay, 10, 60) == dom_get_by_id(doc, "a"));
  UT_ASSERT(layout_hit_test(lay, 10, 40) != dom_get_by_id(doc, "a"));
}

UT_TEST(transforms_are_painted) {
  setup("<div id=a>x</div><div id=n>y</div>",
        "#a { width: 100px; height: 20px; background: red;"
        "     transform: rotate(90deg) }"
        "#n { transform: scale(0); background: blue }");
  dl_list *l;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&l));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 10, 2, NULL, NULL));
  const dl_cmd *c = dl_commands(l);
  UT_ASSERT_EQ_UINT(3, dl_count(l)); /* and nothing of #n */
  UT_ASSERT_EQ_INT(DL_CMD_PUSH_TRANSFORM, c[0].type);
  UT_ASSERT_EQ_INT(DL_CMD_FILL, c[1].type);
  UT_ASSERT_EQ_INT(DL_CMD_POP_TRANSFORM, c[2].type);
  /* the middle, (50, 10) scrolled by 10 and doubled, stays */
  dl_matrix m = c[0].matrix;
  ASSERT_NEAR(100, m.a * 100 + m.c * 0 + m.e);
  ASSERT_NEAR(0, m.b * 100 + m.d * 0 + m.f);
  dl_destroy(l);
}

UT_TEST(radii_follow_each_side) {
  setup("<div id=a></div>", "#a { width: 100px; height: 40px;"
                            "     background: red; border-radius: 50% }");
  dl_list *l;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&l));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, l, 0, 1, NULL, NULL));
  ASSERT_NEAR(50, dl_commands(l)[0].radii.tl);
  ASSERT_NEAR(20, dl_commands(l)[0].radii.tl_y);
  dl_destroy(l);
}

/* --- limits ---------------------------------------------------------------- */

UT_TEST(nested_containers_do_not_multiply) {
  /* measured and then placed at each level, 40 levels would never end */
  static const char *const css[] = {
      "div{display:flex}", "div{display:flex;flex-direction:column}",
      "div{display:grid}",
      "div{display:flex;flex-direction:column}"
      "div>div>div{display:grid}div>div>div>div{display:flex}"};
  char html[40 * 5 + 32] = "";
  for (int i = 0; i < 40; ++i)
    strcat(html, "<div>");
  strcat(html, "<p id=a>abc");
  for (size_t i = 0; i < sizeof css / sizeof css[0]; ++i) {
    setup(html, css[i]);
    relayout();
    ASSERT_NEAR(12, box("a").border_box.h);
  }
}

UT_TEST(deep_documents_do_not_exhaust_the_stack) {
  enum { DEEP = 20000 };
  char *html = malloc(DEEP * 5 + 16);
  UT_ASSERT_NOT_NULL(html);
  for (int i = 0; i < DEEP; ++i)
    memcpy(html + i * 5, "<div>", 5);
  strcpy(html + DEEP * 5, "x");
  setup(html, NULL);
  free(html);
}

UT_TEST(many_nested_clips_are_painted) {
  char html[100 * 5 + 16] = "";
  for (int i = 0; i < 100; ++i)
    strcat(html, "<div>");
  strcat(html, "<p>x");
  setup(html, "div{overflow:hidden} div:nth-child(1){transform:scale(1)}"
              "p{height:9px;background:red}");
  dl_list *list = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
  layout_status st = layout_paint(lay, list, 0, 1, NULL, NULL);
  dl_destroy(list);
  UT_ASSERT_EQ_INT(LAYOUT_OK, st);
}

UT_TEST(repeat_after_too_many_tracks) {
  setup("<div id=g><p id=a style='grid-column:a'>x</div>",
        "#g{display:grid;grid-template-columns:repeat(1000,1px)"
        " repeat(auto-fill,[a] 10px)}");
  box("a");
}

UT_TEST(list_numbers) {
  setup("<ol start=-1><li>x<li>x<li style='list-style:none'>x<li>x</ol>"
        "<ol style='list-style:lower-alpha' start=26><li>x<li>x</ol>"
        "<ol style='list-style:upper-roman' start=3999><li>x<ol><li>x</ol>"
        "<li>x</ol>",
        NULL);
  static const char *const want[] = {"-1.", "0.",         "2.", "z.",
                                     "aa.", "MMMCMXCIX.", "1.", "4000."};
  const layout_text_run *r;
  size_t n = runs(&r), k = 0;
  for (size_t i = 0; i < n; ++i)
    if (r[i].node == NULL) {
      UT_ASSERT(k < sizeof want / sizeof want[0]);
      UT_ASSERT(r[i].len == strlen(want[k]) &&
                memcmp(r[i].text, want[k], r[i].len) == 0);
      ++k;
    }
  UT_ASSERT_EQ_UINT(sizeof want / sizeof want[0], k);
}

/* --- positioned boxes in scroll containers ----------------------------------- */

static void scroll(const char *id, float y) {
  UT_ASSERT_EQ_INT(LAYOUT_OK,
                   layout_scroll_set(lay, dom_get_by_id(doc, id), 0, y));
  relayout();
}

UT_TEST(fixed_boxes_ignore_scroll_containers_around_them) {
  setup("<div id=s><div id=tall></div><div id=f></div><div id=a></div>"
        "<div id=r><div id=in></div></div></div>",
        "#s{width:100px;height:50px;overflow:auto}#tall{height:400px}"
        "#f{position:fixed;left:200px;top:10px;width:20px;height:20px}"
        "#a{position:absolute;left:300px;top:10px;width:20px;height:20px}"
        "#r{position:relative;height:10px}"
        "#in{position:absolute;top:2px;left:0;width:5px;height:5px}");
  layout_scroll sc;
  UT_ASSERT(layout_scroll_get(lay, dom_get_by_id(doc, "s"), &sc));
  ASSERT_NEAR(360, sc.max_y); /* neither makes it longer */
  float before = box("in").border_box.y;
  scroll("s", 30);
  ASSERT_RECT(box("f").border_box, 200, 10, 20, 20);
  ASSERT_RECT(box("a").border_box, 300, 10, 20, 20);
  ASSERT_NEAR(before - 30, box("in").border_box.y); /* its block scrolls */
  /* and are not cut off by them */
  UT_ASSERT(layout_hit_test(lay, 210, 20) == dom_get_by_id(doc, "f"));
  UT_ASSERT(layout_hit_test(lay, 310, 20) == dom_get_by_id(doc, "a"));
}

/* How many clips are open where the first fill of this colour is. */
static int clips_around(uint8_t red) {
  dl_list *list = NULL;
  int depth = 0, found = -1;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_paint(lay, list, 0, 1, NULL, NULL));
  const dl_cmd *c = dl_commands(list);
  for (size_t i = 0; i < dl_count(list) && found < 0; ++i) {
    depth += c[i].type == DL_CMD_PUSH_CLIP;
    depth -= c[i].type == DL_CMD_POP_CLIP;
    if (c[i].type == DL_CMD_FILL && c[i].color.r == red)
      found = depth;
  }
  dl_destroy(list);
  return found;
}

UT_TEST(fixed_boxes_are_painted_outside_the_clips_around_them) {
  setup("<div class=c><div class=c><div id=f></div><div id=n></div></div>"
        "</div>",
        ".c{position:relative;width:100px;height:50px;overflow:hidden}"
        "#f{position:fixed;left:200px;top:0;width:9px;height:9px;"
        "background:rgb(77,0,0)}"
        "#n{height:5px;background:rgb(78,0,0)}");
  UT_ASSERT_EQ_INT(0, clips_around(77));
  UT_ASSERT(clips_around(78) > 0);
}

UT_TEST(scroll_containers_in_fixed_boxes_scroll) {
  setup("<div id=f><div id=s><div id=tall></div></div></div>",
        "#f{position:fixed;top:0;left:0;width:100px}"
        "#s{height:50px;overflow:auto}#tall{height:400px}");
  layout_scroll sc;
  UT_ASSERT(layout_scroll_get(lay, dom_get_by_id(doc, "s"), &sc));
  ASSERT_NEAR(350, sc.max_y);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(rejects_bad_arguments),
      UT_CASE(block_fills_its_container),
      UT_CASE(auto_margins_and_box_sizing),
      UT_CASE(percentages_and_min_max_widths),
      UT_CASE(blocks_stack_and_parents_grow),
      UT_CASE(sibling_margins_collapse),
      UT_CASE(parent_and_child_margins_collapse),
      UT_CASE(empty_blocks_collapse_through),
      UT_CASE(text_wraps_into_lines),
      UT_CASE(text_align),
      UT_CASE(white_space_modes),
      UT_CASE(inline_elements_take_horizontal_space),
      UT_CASE(words_break_across_inline_elements),
      UT_CASE(inline_block_shrinks_to_fit_and_sits_on_baseline),
      UT_CASE(mixed_content_gets_anonymous_blocks),
      UT_CASE(line_height),
      UT_CASE(flex_row_places_items),
      UT_CASE(flex_justify_content_and_gap),
      UT_CASE(flex_grow_and_shrink),
      UT_CASE(flex_cross_axis_alignment),
      UT_CASE(flex_column_wrap_and_order),
      UT_CASE(flex_items_size_to_content),
      UT_CASE(flex_column_items_shrink_below_specified_height),
      UT_CASE(flex_auto_margins),
      UT_CASE(relative_and_absolute_positioning),
      UT_CASE(percentage_heights),
      UT_CASE(display_none_has_no_box),
      UT_CASE(list_markers),
      UT_CASE(hit_testing),
      UT_CASE(painting),
      UT_CASE(the_root_background_fills_the_canvas),
      UT_CASE(relayout_only_when_something_changed),
      UT_CASE(text_edits_relayout),
      UT_CASE(custom_measurer),
      UT_CASE(measured_text_is_cached_across_runs),
      UT_CASE(measured_text_is_cached_per_font),
      UT_CASE(rtl_paragraph_starts_at_the_right),
      UT_CASE(rtl_text_inside_ltr_keeps_its_block_together),
      UT_CASE(ltr_text_inside_rtl_is_reordered),
      UT_CASE(rtl_lines_break_in_logical_order),
      UT_CASE(atomic_inlines_take_part_in_reordering),
      UT_CASE(inline_boxes_follow_their_text_in_rtl),
      UT_CASE(inline_box_edges_stay_on_their_physical_side_in_rtl),
      UT_CASE(start_and_end_follow_the_direction),
      UT_CASE(measurer_breaks_split_words),
      UT_CASE(nowrap_ignores_measurer_breaks),
      UT_CASE(scroll_containers_report_their_range),
      UT_CASE(scrolling_moves_the_contents_only),
      UT_CASE(scroll_offsets_are_clamped),
      UT_CASE(hit_testing_follows_scrolling),
      UT_CASE(scroll_survives_relayout),
      UT_CASE(viewport_hit_testing_scrolls_all_but_fixed_boxes),
      UT_CASE(text_in_a_scroller_scrolls_and_counts),
      UT_CASE(scrollbars_are_drawn_for_auto_and_scroll_only),
      UT_CASE(replaced_elements_take_their_natural_size),
      UT_CASE(replaced_sizes_respect_min_max_padding_and_borders),
      UT_CASE(replaced_without_natural_size),
      UT_CASE(controls_have_no_aspect_ratio),
      UT_CASE(block_replaced_elements_do_not_stretch),
      UT_CASE(replaced_children_are_not_laid_out),
      UT_CASE(replaced_content_is_painted_by_the_handler),
      UT_CASE(without_a_handler_images_use_their_attributes),
      UT_CASE(destroy_order_does_not_matter),
      UT_CASE(large_document),
      UT_CASE(calc_resolves_against_the_container),
      UT_CASE(grid_fixed_and_flexible_columns),
      UT_CASE(grid_without_a_template_stacks),
      UT_CASE(grid_fr_respects_content_and_small_sums),
      UT_CASE(grid_content_sized_columns),
      UT_CASE(grid_auto_columns_share_what_is_left),
      UT_CASE(grid_minmax_and_percentages),
      UT_CASE(grid_repeat_fills_and_fits),
      UT_CASE(grid_items_on_lines),
      UT_CASE(grid_negative_and_implicit_lines),
      UT_CASE(grid_named_areas),
      UT_CASE(grid_named_lines),
      UT_CASE(grid_auto_flow),
      UT_CASE(grid_order_places_items),
      UT_CASE(grid_rows_follow_content_and_height),
      UT_CASE(grid_spanning_items_widen_tracks),
      UT_CASE(grid_alignment),
      UT_CASE(grid_margins_and_padding),
      UT_CASE(grid_nested_and_in_flex),
      UT_CASE(grid_right_to_left),
      UT_CASE(grid_text_and_absolute_children),
      UT_CASE(grid_survives_extremes),
      UT_CASE(generated_boxes_are_laid_out),
      UT_CASE(generated_boxes_can_be_positioned),
      UT_CASE(shadows_are_painted_around_and_inside),
      UT_CASE(transforms_move_what_is_seen_not_the_layout),
      UT_CASE(turned_boxes_are_hit_where_they_show),
      UT_CASE(transformed_boxes_hold_positioned_ones),
      UT_CASE(transforms_count_for_scrolling_and_clips),
      UT_CASE(transforms_are_painted),
      UT_CASE(radii_follow_each_side),
      UT_CASE(nested_containers_do_not_multiply),
      UT_CASE(deep_documents_do_not_exhaust_the_stack),
      UT_CASE(many_nested_clips_are_painted),
      UT_CASE(repeat_after_too_many_tracks),
      UT_CASE(list_numbers),
      UT_CASE(fixed_boxes_ignore_scroll_containers_around_them),
      UT_CASE(fixed_boxes_are_painted_outside_the_clips_around_them),
      UT_CASE(scroll_containers_in_fixed_boxes_scroll),
  };
  ut_set_teardown(teardown);
  return ut_run("layout", cases, UT_COUNT(cases));
}
