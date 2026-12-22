/*
 * css_values_test.c - math functions, custom properties and media queries,
 * through the style engine.
 */
#include "style.h"
#include "ut.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static dom_document *doc;
static style_engine *eng;
static char logs[2048];

static void on_log(const char *where, unsigned line, unsigned col,
                   const char *msg, void *ud) {
  (void)ud;
  size_t used = strlen(logs);
  snprintf(logs + used, sizeof logs - used, "%s:%u:%u %s\n", where, line, col,
           msg);
}

static void teardown(void) {
  style_engine_destroy(eng);
  dom_destroy(doc);
  eng = NULL;
  doc = NULL;
}

static void compute(void) {
  UT_ASSERT_EQ_INT(STYLE_OK, style_compute(eng, NULL));
}

/* A document with this sheet, styled for a viewport of 800 x 600. */
static void setup(const char *css, const char *html) {
  teardown();
  logs[0] = '\0';
  UT_ASSERT_EQ_INT(DOM_OK, dom_parse(html, strlen(html), &doc));
  UT_ASSERT_EQ_INT(STYLE_OK, style_engine_create(doc, &eng));
  style_set_log(eng, on_log, NULL);
  style_set_viewport(eng, 800, 600);
  UT_ASSERT_EQ_INT(STYLE_OK,
                   style_add_sheet(eng, "t.css", css, strlen(css), NULL));
  compute();
}

static const style_computed *cs(const char *id) {
  const style_computed *c = style_get(eng, dom_get_by_id(doc, id));
  UT_ASSERT_NOT_NULL(c);
  return c;
}

/* The width of <p id=p style="width: css">, percentages of 200px;
 * -1 if the declaration was refused. */
static float width(const char *css) {
  char html[1024];
  snprintf(html, sizeof html,
           "<div style='font-size:10px'><p id=p style='width:%s'>x", css);
  setup("", html);
  style_length l = cs("p")->width;
  return l.unit == STYLE_UNIT_AUTO ? -1 : style_length_px(l, 200);
}

#define NEAR(want, got)                                                        \
  do {                                                                         \
    float g_ = (got);                                                          \
    UT_ASSERT_MSG(fabsf((float)(want) - g_) < 0.01f, "%s: expected %g, got %g", \
                  #got, (double)(want), (double)g_);                           \
  } while (0)

static int rgb(style_color c, unsigned v) {
  return ((unsigned)c.r << 16 | (unsigned)c.g << 8 | c.b) == v;
}

/* --- math ------------------------------------------------------------------ */

UT_TEST(calc_adds_and_scales) {
  NEAR(30, width("calc(10px + 20px)"));
  NEAR(25, width("calc(10px + 1.5em)"));
  NEAR(60, width("calc(10px * 2 * 3)"));
  NEAR(60, width("calc(2 * (10px + 20px))"));
  NEAR(5, width("calc(20px / 4)"));
  NEAR(40, width("calc(10px + 5px * 6)"));
  NEAR(1, width("calc(10px - 5px - 4px)"));
  NEAR(96, width("calc(1in)"));
  NEAR(80, width("calc(10vw)"));
  NEAR(12, width("CALC( (4px + 2px)*2 )"));
}

UT_TEST(percentages_wait_for_layout) {
  NEAR(180, width("calc(100% - 20px)"));
  UT_ASSERT_EQ_INT(STYLE_UNIT_CALC, cs("p")->width.unit);
  NEAR(980, style_length_px(cs("p")->width, 1000));
  NEAR(100, width("calc(25% + 25%)")); /* one percentage again */
  UT_ASSERT_EQ_INT(STYLE_UNIT_PERCENT, cs("p")->width.unit);
  NEAR(60, width("calc((100% - 20px) / 3)"));
  NEAR(0, width("calc(10% - 100px)")); /* a width is never negative */
}

UT_TEST(min_max_clamp) {
  NEAR(100, width("min(50%, 600px)"));
  NEAR(150, width("max(50%, 150px, 1em)"));
  NEAR(100, width("clamp(20px, 50%, 300px)"));
  NEAR(120, width("clamp(120px, 50%, 300px)"));
  NEAR(80, width("clamp(20px, 50%, 80px)"));
  NEAR(120, width("clamp(120px, 50%, 80px)")); /* the minimum wins */
  NEAR(110, width("calc(min(100%, 100px) + 10px)"));
  NEAR(110, width("min(100%, 100px + 10px)"));
  NEAR(12, width("calc(max(1, 2, 3) * 4px)"));
}

UT_TEST(math_errors_are_refused) {
  static const char *const bad[] = {
      "calc()",           "calc(1px+2px)",    "calc(1px +2px)",
      "calc(1px + 2)",    "calc(1px * 2px)",  "calc(10px / 0)",
      "calc(4 / 2px)",    "calc(5)",          "calc(0)",
      "calc(1px, 2px)",   "clamp(1px, 2px)",  "min()",
      "calc(1s + 2px)",   "calc(1px 2px)",    "calc(red)"};
  for (size_t i = 0; i < UT_COUNT(bad); ++i) {
    float w = width(bad[i]);
    UT_ASSERT_MSG(w == -1, "%s was accepted: %g", bad[i], (double)w);
    UT_ASSERT(strstr(logs, "invalid value for 'width'") != NULL);
  }
}

UT_TEST(math_in_other_properties) {
  setup("#a { opacity: calc(1 / 4); z-index: calc(7 / 2); "
        "flex: calc(1 + 1) 0 calc(50% - 10px); margin: calc(1px + 1px) "
        "calc(-1 * 5px); padding: calc(0px - 5px); border: calc(1px * 3) "
        "solid rgb(calc(250 + 5) 0 0); font-weight: calc(400 + 300);"
        "border-radius: calc(50% - 1px) }"
        "#b { font-size: calc(1em + 50%); line-height: calc(100% + 4px); "
        "letter-spacing: calc(1em / 10) }",
        "<div style='font-size:20px'><p id=a>x<p id=b>y");
  const style_computed *a = cs("a"), *b = cs("b");
  UT_ASSERT_EQ_STR("", logs);
  NEAR(0.25, a->opacity);
  UT_ASSERT_EQ_INT(4, a->z_index); /* rounded */
  NEAR(2, a->flex_grow);
  NEAR(90, style_length_px(a->flex_basis, 200));
  NEAR(2, a->margin[STYLE_TOP].value);
  NEAR(-5, a->margin[STYLE_LEFT].value);
  NEAR(0, a->padding[STYLE_TOP].value);
  NEAR(3, a->border_width[STYLE_TOP]);
  UT_ASSERT(rgb(a->border_color[STYLE_TOP], 0xFF0000));
  UT_ASSERT_EQ_INT(700, a->font_weight);
  NEAR(49, style_length_px(a->border_radius[0], 100));
  NEAR(30, b->font_size); /* of the parent's 20px */
  UT_ASSERT_EQ_INT(STYLE_UNIT_PX, b->line_height.unit);
  NEAR(34, b->line_height.value);
  NEAR(3, b->letter_spacing);
}

UT_TEST(math_follows_the_viewport) {
  setup("#p { width: calc(100% - 10vw) }", "<p id=p>x");
  NEAR(120, style_length_px(cs("p")->width, 200));
  for (int i = 1; i <= 50; ++i) { /* old values are given back */
    style_set_viewport(eng, 800.0f + (float)i, 600);
    compute();
  }
  NEAR(115, style_length_px(cs("p")->width, 200));
}

/* --- custom properties ----------------------------------------------------- */

UT_TEST(variables_are_inherited_and_overridden) {
  setup(":root { --accent: rgb(1, 2, 3); --gap: 4px }"
        "#a, #b { color: var(--accent); margin: var(--gap) calc(2 * var(--gap))"
        " }"
        ".alt { --accent: #ff0000 }",
        "<div id=a>x</div><div class=alt><p id=b>y</p></div>");
  UT_ASSERT_EQ_STR("", logs);
  UT_ASSERT(rgb(cs("a")->color, 0x010203));
  UT_ASSERT(rgb(cs("b")->color, 0xFF0000));
  NEAR(4, cs("a")->margin[STYLE_TOP].value);
  NEAR(8, cs("a")->margin[STYLE_LEFT].value);
}

UT_TEST(variables_cascade_like_other_properties) {
  setup("#a { --c: blue } p { --c: red } p { --d: red !important }"
        "#a { --d: blue } p { color: var(--c); background: var(--d) }",
        "<p id=a>x</p><p id=b style='--c: lime'>y</p>");
  UT_ASSERT(rgb(cs("a")->color, 0x0000FF));
  UT_ASSERT(rgb(cs("a")->background_color, 0xFF0000));
  UT_ASSERT(rgb(cs("b")->color, 0x00FF00));
}

UT_TEST(fallbacks_and_missing_variables) {
  setup("p { color: red }"
        "#a { color: var(--none, lime) }"
        "#b { color: var(--none, var(--nor-this, blue)) }"
        "#c { color: var(--none) }"         /* as unset: inherited */
        "#d { width: var(--none); --x: 5 }" /* as unset: auto */
        "#e { --n: 12; width: var(--n) }"   /* 12 is no width */
        "#f { font-family: var(--none, Arial, serif) }"
        "#g { color: var(--none,) }",
        "<div style='color:rgb(9,9,9)'><p id=a>.<p id=b>.<p id=c>.<p id=d>."
        "<p id=e>.<p id=f>.<p id=g>.</div>");
  UT_ASSERT(rgb(cs("a")->color, 0x00FF00));
  UT_ASSERT(rgb(cs("b")->color, 0x0000FF));
  UT_ASSERT(rgb(cs("c")->color, 0x090909));
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, cs("d")->width.unit);
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, cs("e")->width.unit);
  UT_ASSERT_EQ_STR("Arial, serif", cs("f")->font_family);
  UT_ASSERT(rgb(cs("g")->color, 0x090909));
}

UT_TEST(variables_use_variables) {
  setup("#a { --size: calc(var(--unit) * 3); --unit: 7px; "
        "--border: 2px solid var(--line); --line: rgb(0, 0, 255); "
        "width: var(--size); border: var(--border) }",
        "<div id=a>x</div>");
  NEAR(21, cs("a")->width.value);
  NEAR(2, cs("a")->border_width[STYLE_LEFT]);
  UT_ASSERT(rgb(cs("a")->border_color[STYLE_LEFT], 0x0000FF));
}

UT_TEST(circular_variables_have_no_value) {
  setup("#a { --a: var(--b, 1px); --b: var(--c); --c: var(--a, 2px); "
        "--self: var(--self, 3px); --ok: 4px; "
        "width: var(--a, 10px); height: var(--self, 20px); "
        "padding: var(--c, var(--ok)) }",
        "<div style='--a: 99px; --self: 99px'><div id=a>x</div></div>");
  NEAR(10, cs("a")->width.value);
  NEAR(20, cs("a")->height.value);
  NEAR(4, cs("a")->padding[STYLE_TOP].value);
}

UT_TEST(global_keywords_on_variables) {
  setup("#o { --a: 1px; --b: 2px; --c: 3px }"
        "#a { --a: initial; --b: inherit; --c: unset;"
        " width: var(--a, 9px); height: var(--b, 9px); top: var(--c, 9px) }",
        "<div id=o><div id=a>x</div></div>");
  NEAR(9, cs("a")->width.value);
  NEAR(2, cs("a")->height.value);
  NEAR(3, cs("a")->inset[STYLE_TOP].value);
}

UT_TEST(variable_names_are_case_sensitive) {
  setup("#a { --Size: 5px; --size: 6px; width: var(--Size);"
        " height: VAR(--size) }",
        "<div id=a>x</div>");
  NEAR(5, cs("a")->width.value);
  NEAR(6, cs("a")->height.value);
}

UT_TEST(malformed_var_is_refused) {
  setup("p { width: var(); width: var(x); height: var(--a b); --z: var(1) }"
        "p { width: 7px }",
        "<p id=p>x");
  NEAR(7, cs("p")->width.value);
  UT_ASSERT(strstr(logs, "invalid value for 'width'") != NULL);
  UT_ASSERT(strstr(logs, "invalid value for 'height'") != NULL);
  UT_ASSERT(strstr(logs, "invalid value for '--z'") != NULL);
}

UT_TEST(changing_a_variable_restyles_what_uses_it) {
  setup("p { width: var(--w) } .big { --w: 50px } #o:hover { --w: 60px }",
        "<div id=o style='--w: 10px'><div><p id=p>x</p></div></div>");
  NEAR(10, cs("p")->width.value);
  dom_node *o = dom_get_by_id(doc, "o");
  dom_clear_dirty_subtree(dom_root(doc));
  dom_set_attr(o, "style", "--w: 20px");
  compute();
  NEAR(20, cs("p")->width.value);
  dom_clear_dirty_subtree(dom_root(doc));
  dom_set_attr(o, "style", "");
  dom_add_class(o, "big");
  compute();
  NEAR(50, cs("p")->width.value);
  dom_clear_dirty_subtree(dom_root(doc));
  style_set_state(eng, o, STYLE_STATE_HOVER);
  compute();
  NEAR(60, cs("p")->width.value);
}

UT_TEST(explosive_variables_are_cut_off) {
  char css[2048] = "#p { --v0: 1px 1px 1px 1px;";
  for (int i = 1; i < 40; ++i) {
    size_t n = strlen(css);
    snprintf(css + n, sizeof css - n, "--v%d:var(--v%d) var(--v%d);", i,
             i - 1, i - 1);
  }
  strcat(css, "margin: var(--v39, 3px) }");
  setup(css, "<p id=p>x");
  NEAR(3, cs("p")->margin[STYLE_TOP].value);
}

/* --- media queries ------------------------------------------------------------ */

/* Does `query` apply in a viewport of w x h? */
static int applies(const char *query, float w, float h) {
  char css[512];
  snprintf(css, sizeof css, "@media %s { #p { width: 1px } }", query);
  setup(css, "<p id=p>x");
  style_set_viewport(eng, w, h);
  compute();
  return cs("p")->width.unit == STYLE_UNIT_PX;
}

UT_TEST(media_sizes) {
  UT_ASSERT(applies("(max-width: 600px)", 600, 600));
  UT_ASSERT(!applies("(max-width: 600px)", 601, 600));
  UT_ASSERT(applies("(min-width: 600px)", 600, 600));
  UT_ASSERT(!applies("(min-width: 600px)", 599, 600));
  UT_ASSERT(applies("(min-width: 40em)", 640, 600));
  UT_ASSERT(!applies("(min-width: 40em)", 639, 600));
  UT_ASSERT(applies("(width: 640px)", 640, 1));
  UT_ASSERT(applies("(width >= 600px)", 600, 1));
  UT_ASSERT(!applies("(width > 600px)", 600, 1));
  UT_ASSERT(applies("(400px <= width < 800px)", 400, 1));
  UT_ASSERT(!applies("(400px <= width < 800px)", 800, 1));
  UT_ASSERT(applies("(800px > width)", 700, 1));
  UT_ASSERT(applies("(max-height: 300px)", 900, 300));
  UT_ASSERT(applies("(orientation: portrait)", 300, 400));
  UT_ASSERT(applies("(orientation: landscape)", 500, 400));
  UT_ASSERT(applies("(min-aspect-ratio: 16/9)", 1600, 900));
  UT_ASSERT(!applies("(min-aspect-ratio: 16 / 9)", 1500, 900));
}

UT_TEST(media_logic) {
  UT_ASSERT(applies("screen", 1, 1));
  UT_ASSERT(applies("all", 1, 1));
  UT_ASSERT(applies("", 1, 1));
  UT_ASSERT(!applies("print", 1, 1));
  UT_ASSERT(applies("not print", 1, 1));
  UT_ASSERT(applies("only screen and (min-width: 5px)", 5, 1));
  UT_ASSERT(!applies("not screen and (min-width: 5px)", 5, 1));
  UT_ASSERT(applies("(min-width: 5px) and (max-width: 9px)", 7, 1));
  UT_ASSERT(!applies("(min-width: 5px) and (max-width: 9px)", 10, 1));
  UT_ASSERT(applies("(max-width: 5px) or (min-width: 9px)", 10, 1));
  UT_ASSERT(applies("print, (min-width: 5px)", 5, 1));
  UT_ASSERT(applies("not (max-width: 5px)", 6, 1));
  UT_ASSERT(applies("((max-width: 5px) or (min-width: 9px)) and "
                    "(not (width: 20px))", 10, 1));
  UT_ASSERT(applies("(hover) and (pointer: fine)", 1, 1));
  UT_ASSERT(applies("(prefers-color-scheme: light)", 1, 1));
  UT_ASSERT(!applies("(prefers-color-scheme: dark)", 1, 1));
  UT_ASSERT(!applies("(prefers-reduced-motion: reduce)", 1, 1));
  /* unknown features apply neither way */
  UT_ASSERT(!applies("(min-moon-phase: 3)", 1, 1));
  UT_ASSERT(!applies("not (min-moon-phase: 3)", 1, 1));
  UT_ASSERT_EQ_STR("", logs);
}

UT_TEST(invalid_media_queries_are_reported) {
  static const char *const bad[] = {
      "(max-width 600px)", "(max-width: red)", "max-width: 600px",
      "screen (min-width: 1px)", "(width: 1px) and (width: 1px) or (width: 1px)",
      "(1px < width > 2px)", "()"};
  for (size_t i = 0; i < UT_COUNT(bad); ++i) {
    UT_ASSERT_MSG(!applies(bad[i], 600, 600), "%s applies", bad[i]);
    UT_ASSERT_MSG(strstr(logs, "t.css:1:1 invalid media query") != NULL,
                  "%s was not reported", bad[i]);
  }
  /* the others of a list still count */
  UT_ASSERT(applies("(oops oops), screen", 1, 1));
}

UT_TEST(media_rules_keep_their_place_in_the_cascade) {
  setup("p { width: 1px; height: 1px }"
        "@media (min-width: 700px) { p { width: 2px; height: 2px } "
        "  @media (max-width: 900px) { p { top: 5px } } "
        "  @media (max-width: 100px) { p { top: 6px } } }"
        "p { height: 3px }",
        "<p id=p>x");
  UT_ASSERT_EQ_STR("", logs);
  NEAR(2, cs("p")->width.value);
  NEAR(3, cs("p")->height.value);
  NEAR(5, cs("p")->inset[STYLE_TOP].value);
  style_set_viewport(eng, 600, 600); /* the block stops applying */
  compute();
  NEAR(1, cs("p")->width.value);
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, cs("p")->inset[STYLE_TOP].unit);
  style_set_viewport(eng, 1000, 600); /* only the outer one */
  compute();
  NEAR(2, cs("p")->width.value);
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, cs("p")->inset[STYLE_TOP].unit);
}

UT_TEST(media_with_variables) {
  setup(":root { --cols: 100px } @media (max-width: 500px) "
        "{ :root { --cols: 50px } } p { width: calc(var(--cols) * 2) }",
        "<p id=p>x");
  NEAR(200, cs("p")->width.value);
  style_set_viewport(eng, 400, 600);
  compute();
  NEAR(100, cs("p")->width.value);
}

/* --- grid values --------------------------------------------------------------- */

static int refused(const char *decl) {
  char css[512];
  snprintf(css, sizeof css, "#p { %s }", decl);
  setup(css, "<p id=p>x");
  return strstr(logs, "invalid value") != NULL;
}

UT_TEST(grid_templates) {
  setup("#p { grid-template-columns: [a] 10px [b c] repeat(2, 1fr [d]) "
        "minmax(1em, calc(50% + 1px)) fit-content(20%); font-size: 10px }",
        "<p id=p>x");
  const style_grid_tracks *t = cs("p")->grid_template_columns;
  UT_ASSERT_EQ_STR("", logs);
  UT_ASSERT_NOT_NULL(t);
  UT_ASSERT_EQ_UINT(5, t->n);
  UT_ASSERT_EQ_INT(STYLE_TRACK_FR, t->tracks[2].max.kind);
  UT_ASSERT_EQ_INT(STYLE_TRACK_AUTO, t->tracks[2].min.kind);
  NEAR(10, t->tracks[3].min.length.value);
  NEAR(101, style_length_px(t->tracks[3].max.length, 200));
  UT_ASSERT(t->tracks[4].fit);
  UT_ASSERT_EQ_UINT(5, t->nnames); /* a, b, c, d, d */
  UT_ASSERT_EQ_STR("d", t->names[4].name);
  UT_ASSERT_EQ_UINT(3, t->names[4].line);
  UT_ASSERT_NULL(cs("p")->grid_template_rows);
}

UT_TEST(grid_shorthands) {
  setup("#p { grid: 'a a' 10px 'b c' / 1fr 2fr; grid-area: b }",
        "<p id=p>x");
  const style_computed *c = cs("p");
  UT_ASSERT_EQ_STR("", logs);
  UT_ASSERT_EQ_UINT(2, c->grid_template_rows->n);
  UT_ASSERT_EQ_UINT(2, c->grid_template_columns->n);
  UT_ASSERT_EQ_UINT(3, c->grid_template_areas->n);
  UT_ASSERT_EQ_UINT(2, c->grid_template_areas->areas[0].col_end);
  for (int i = 0; i < 4; ++i)
    UT_ASSERT_EQ_STR("b", c->grid_line[i].name);
  setup("#p { grid: auto-flow dense 20px / repeat(3, 1fr);"
        "     grid-row: span 2; grid-column: 2 / -1; place-items: center end }",
        "<p id=p>x");
  c = cs("p");
  UT_ASSERT_EQ_STR("", logs);
  UT_ASSERT_EQ_INT(STYLE_GRID_FLOW_DENSE, c->grid_auto_flow);
  UT_ASSERT_EQ_UINT(1, c->grid_auto_rows->n);
  UT_ASSERT_EQ_UINT(3, c->grid_template_columns->n);
  UT_ASSERT(c->grid_line[STYLE_GRID_ROW_START].span);
  UT_ASSERT_EQ_INT(0, c->grid_line[STYLE_GRID_ROW_END].number); /* auto */
  UT_ASSERT_EQ_INT(-1, c->grid_line[STYLE_GRID_COLUMN_END].number);
  UT_ASSERT_EQ_INT(STYLE_ALIGN_CENTER, c->align_items);
  UT_ASSERT_EQ_INT(STYLE_ALIGN_END, c->justify_items);
  setup("#p { grid: 1fr / auto-flow }", "<p id=p>x");
  UT_ASSERT_EQ_INT(STYLE_GRID_FLOW_COLUMN, cs("p")->grid_auto_flow);
}

UT_TEST(grid_values_with_variables_and_media) {
  setup("#p { --cols: 3; grid-template-columns: repeat(var(--cols), 1fr) }"
        "@media (max-width: 500px) { #p { --cols: 1 } }",
        "<p id=p>x");
  UT_ASSERT_EQ_UINT(3, cs("p")->grid_template_columns->n);
  style_set_viewport(eng, 400, 600);
  compute();
  UT_ASSERT_EQ_UINT(1, cs("p")->grid_template_columns->n);
}

UT_TEST(bad_grid_values_are_refused) {
  static const char *const bad[] = {
      "grid-template-columns: 1fr -2fr",
      "grid-template-columns: minmax(1fr, 2px)",
      "grid-template-columns: minmax(1px)",
      "grid-template-columns: repeat(0, 1px)",
      "grid-template-columns: repeat(2)",
      "grid-template-columns: repeat(auto-fill, 1fr)",
      "grid-template-columns: repeat(auto-fill, 1px) auto",
      "grid-template-columns: repeat(auto-fill, 1px) repeat(auto-fit, 1px)",
      "grid-template-columns: [a",
      "grid-template-columns: [span] 1px",
      "grid-template-columns: [a]",
      "grid-template-columns: subgrid",
      "grid-auto-rows: [a] 1px",
      "grid-template-areas: 'a b' 'a'",
      "grid-template-areas: 'a b a'",
      "grid-template-areas: 'a a' 'a b'",
      "grid-template-areas: 'a b' 'b a'",
      "grid-template-areas: 'a a' 'b a'",
      "grid-template-areas: ''",
      "grid-row: 0",
      "grid-row: span",
      "grid-row: span -1",
      "grid-row: 1 / 2 / 3",
      "grid-row: 1.5",
      "grid-area: 1 / 2 / 3 / 4 / 5",
      "grid-auto-flow: dense dense",
      "grid: 1px",
      "justify-items: auto"};
  for (size_t i = 0; i < UT_COUNT(bad); ++i)
    UT_ASSERT_MSG(refused(bad[i]), "'%s' was accepted", bad[i]);
}

/* --- shadows ----------------------------------------------------------------- */

UT_TEST(box_shadows) {
  setup("#p { font-size: 10px; color: rgb(1, 2, 3);"
        "     box-shadow: 1px 2em, red 1px 2px 3px 4px inset,"
        "                 inset -1px calc(1px + 1em) blue }",
        "<p id=p>x");
  const style_shadows *s = cs("p")->box_shadow;
  UT_ASSERT_EQ_STR("", logs);
  UT_ASSERT_NOT_NULL(s);
  UT_ASSERT_EQ_UINT(3, s->n);
  NEAR(20, s->items[0].y);
  UT_ASSERT(rgb(s->items[0].color, 0x010203)); /* currentColor */
  UT_ASSERT(!s->items[0].inset && s->items[1].inset && s->items[2].inset);
  NEAR(3, s->items[1].blur);
  NEAR(4, s->items[1].spread);
  NEAR(-1, s->items[2].x);
  NEAR(11, s->items[2].y);
  static const char *const bad[] = {
      "box-shadow: 1px", "box-shadow: 1px 1px -1px", "box-shadow: red",
      "box-shadow: 1px 1px, none", "box-shadow: 1px 1px 1px 1px 1px",
      "box-shadow: 1px red 1px", "box-shadow: 1px 1% red",
      "box-shadow: 1px 1px red blue", "box-shadow: 1px 1px,"};
  for (size_t i = 0; i < UT_COUNT(bad); ++i)
    UT_ASSERT_MSG(refused(bad[i]), "'%s' was accepted", bad[i]);
}

/* --- ::before and ::after ------------------------------------------------------ */

static const style_computed *pseudo(const char *id, style_pseudo which) {
  return style_get_pseudo(eng, dom_get_by_id(doc, id), which);
}

UT_TEST(generated_content) {
  setup("p { color: red } #a::before { content: 'x' attr(data-n) \"\\201C\";"
        "  font-size: 2em } p:after { content: open-quote; --c: blue;"
        "  color: var(--c) } #b::after { content: none }"
        "#c::before { color: red } ::before { width: 5px }",
        "<div style='font-size:10px'><p id=a data-n=42>.<p id=b>.<p id=c>.");
  UT_ASSERT_EQ_STR("", logs);
  UT_ASSERT_EQ_STR("x42\xE2\x80\x9C", pseudo("a", STYLE_BEFORE)->content);
  NEAR(20, pseudo("a", STYLE_BEFORE)->font_size);
  NEAR(5, pseudo("a", STYLE_BEFORE)->width.value);
  UT_ASSERT(rgb(pseudo("a", STYLE_BEFORE)->color, 0xFF0000)); /* inherited */
  UT_ASSERT(rgb(pseudo("a", STYLE_AFTER)->color, 0x0000FF));
  UT_ASSERT_NULL(pseudo("b", STYLE_AFTER));
  UT_ASSERT_NULL(pseudo("c", STYLE_BEFORE)); /* no content, no box */
  UT_ASSERT_NULL(cs("a")->content);
  /* the element's own style is untouched */
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, cs("a")->width.unit);
  /* attr() follows the attribute, and hover reaches it */
  dom_clear_dirty_subtree(dom_root(doc));
  dom_set_attr(dom_get_by_id(doc, "a"), "data-n", "7");
  compute();
  UT_ASSERT_EQ_STR("x7\xE2\x80\x9C", pseudo("a", STYLE_BEFORE)->content);
  size_t n;
  UT_ASSERT_EQ_INT(STYLE_ERR_INVALID_ARG,
                   style_query(eng, NULL, "p::before", NULL, 0, &n));
}

/* --- transitions ------------------------------------------------------------------ */

static void at(double ms) {
  style_set_time(eng, ms);
  compute();
  dom_clear_dirty_subtree(dom_root(doc)); /* as after layout */
}

static void hover(const char *id, int on) {
  style_set_state(eng, dom_get_by_id(doc, id), on ? STYLE_STATE_HOVER : 0);
}

UT_TEST(a_transition_passes_through_the_values_between) {
  setup("#p { width: 100px; opacity: 1; transition: width 200ms linear }"
        "#p:hover { width: 200px; opacity: 0 }", "<p id=p>x");
  at(1000);
  NEAR(100, cs("p")->width.value); /* the first style is just there */
  UT_ASSERT(!style_animating(eng));
  hover("p", 1);
  compute();
  NEAR(100, cs("p")->width.value);
  NEAR(0, cs("p")->opacity); /* not listed: at once */
  UT_ASSERT(style_animating(eng));
  at(1050);
  NEAR(125, cs("p")->width.value);
  at(1150);
  NEAR(175, cs("p")->width.value);
  at(1200);
  NEAR(200, cs("p")->width.value);
  UT_ASSERT(!style_animating(eng));
}

UT_TEST(without_a_clock_changes_are_immediate) {
  setup("#p { width: 100px; transition: all 1s } #p:hover { width: 200px }",
        "<p id=p>x");
  hover("p", 1);
  compute();
  NEAR(200, cs("p")->width.value);
  UT_ASSERT(!style_animating(eng));
}

UT_TEST(transition_delay_and_timing) {
  setup("#p { width: 0; height: 0px; top: 0; left: 0; position: relative;"
        "     transition: width 100ms steps(4) 50ms, height 100ms ease,"
        "                 top 100ms cubic-bezier(0, 2, 1, 2), left 1s -500ms"
        "                 linear }"
        "#p:hover { width: 100px; height: 100px; top: 100px; left: 100px }",
        "<p id=p>x");
  UT_ASSERT_EQ_STR("", logs);
  at(0);
  hover("p", 1);
  at(0);
  NEAR(50, cs("p")->inset[STYLE_LEFT].value); /* starts halfway */
  at(50);
  NEAR(0, cs("p")->width.value);
  UT_ASSERT(fabsf(cs("p")->height.value - 80.24f) < 0.1f); /* ease(0.5) */
  UT_ASSERT(cs("p")->inset[STYLE_TOP].value > 110); /* overshoots */
  at(80); /* 30% of the width's time: one step of four */
  NEAR(25, cs("p")->width.value);
  at(2000);
  NEAR(100, cs("p")->width.value);
  NEAR(100, cs("p")->inset[STYLE_TOP].value);
  UT_ASSERT(!style_animating(eng));
}

UT_TEST(turning_round_takes_as_long_as_it_got) {
  setup("#p { width: 0px; transition: width 100ms linear }"
        "#p:hover { width: 100px }", "<p id=p>x");
  at(0);
  hover("p", 1);
  at(0);
  at(30);
  NEAR(30, cs("p")->width.value);
  hover("p", 0);
  at(30);
  NEAR(30, cs("p")->width.value); /* no jump */
  at(45);
  NEAR(15, cs("p")->width.value);
  at(60);
  NEAR(0, cs("p")->width.value);
  UT_ASSERT(!style_animating(eng));
}

UT_TEST(colours_and_shadows_mix) {
  setup("#p { background: transparent; transition: all 100ms linear }"
        "#p:hover { background: rgb(200, 0, 0);"
        "           box-shadow: 0 10px 20px rgb(0, 0, 0) }", "<p id=p>x");
  at(0);
  hover("p", 1);
  at(0);
  at(50);
  style_color c = cs("p")->background_color;
  UT_ASSERT_EQ_INT(200, c.r); /* only fainter, not darker */
  UT_ASSERT_EQ_INT(128, c.a);
  UT_ASSERT_EQ_UINT(1, cs("p")->box_shadow->n);
  NEAR(5, cs("p")->box_shadow->items[0].y);
  NEAR(10, cs("p")->box_shadow->items[0].blur);
  hover("p", 0);
  at(50);
  at(500);
  UT_ASSERT_NULL(cs("p")->box_shadow);
}

UT_TEST(transitions_reach_children_and_generated_content) {
  setup("#o { color: rgb(0, 0, 0); transition: color 100ms linear }"
        "#o:hover { color: rgb(100, 0, 0) }"
        "#o::after { content: 'x'; width: 0px; transition: width 100ms linear }"
        "#o:hover::after { width: 50px }",
        "<div id=o><p id=p>x</p></div>");
  at(0);
  hover("o", 1);
  at(0);
  uint32_t laid = style_layout_generation(eng), gen = style_generation(eng);
  at(40);
  UT_ASSERT_EQ_INT(40, cs("p")->color.r);
  UT_ASSERT_EQ_INT(40, pseudo("o", STYLE_AFTER)->color.r);
  NEAR(20, pseudo("o", STYLE_AFTER)->width.value);
  UT_ASSERT(style_generation(eng) != gen);
  UT_ASSERT(style_layout_generation(eng) != laid); /* a width moved */
  at(100);
  UT_ASSERT_EQ_INT(100, cs("p")->color.r);
  UT_ASSERT(!style_animating(eng));
  /* colours alone need no layout */
  setup("#p { transition: color 1s } #p:hover { color: red }", "<p id=p>x");
  at(0);
  hover("p", 1);
  at(0);
  laid = style_layout_generation(eng);
  at(500);
  UT_ASSERT_EQ_UINT(laid, style_layout_generation(eng));
}

UT_TEST(what_cannot_be_mixed_changes_at_once) {
  setup("#p { width: auto; height: 10px; margin-left: 0; display: block;"
        "     transition: all 1s linear }"
        "#p:hover { width: 100px; height: 50%; margin-left: 50% }",
        "<p id=p>x");
  at(0);
  hover("p", 1);
  at(0);
  NEAR(100, cs("p")->width.value);
  UT_ASSERT_EQ_INT(STYLE_UNIT_PERCENT, cs("p")->height.unit);
  at(500);
  UT_ASSERT_EQ_INT(STYLE_UNIT_PERCENT, cs("p")->margin[STYLE_LEFT].unit);
  NEAR(25, cs("p")->margin[STYLE_LEFT].value); /* 0 is 0% */
}

UT_TEST(removed_while_in_transition) {
  setup("p { opacity: 1; transition: opacity 1s } p:hover { opacity: 0 }",
        "<div><p id=a>x</p><p id=b>x</p></div>");
  at(0);
  hover("a", 1);
  style_set_state(eng, dom_get_by_id(doc, "b"), STYLE_STATE_HOVER);
  at(0);
  at(10);
  dom_remove(dom_get_by_id(doc, "a"));
  at(20);
  UT_ASSERT(style_animating(eng));
  dom_set_attr(dom_get_by_id(doc, "b"), "style", "display: none");
  compute();
  UT_ASSERT(!style_animating(eng));
}

UT_TEST(bad_transitions_are_refused) {
  static const char *const bad[] = {
      "transition: 1s 1s 1s", "transition: width -1s", "transition: width 1",
      "transition: none, width 1s", "transition: width height 1s",
      "transition: width 1s,", "transition-duration: 1px",
      "transition-timing-function: cubic-bezier(2, 0, 0, 0)",
      "transition-timing-function: steps(0)",
      "transition-timing-function: bounce", "transition-property: 1px"};
  for (size_t i = 0; i < UT_COUNT(bad); ++i)
    UT_ASSERT_MSG(refused(bad[i]), "'%s' was accepted", bad[i]);
  UT_ASSERT(!refused("transition: width 1s ease-in .5s, --x 1s, zoom 2s"));
}

/* The transform of #p as a matrix, its box being 200 x 100. */
static const float *matrix(const char *css) {
  static float m[6];
  char html[512];
  snprintf(html, sizeof html,
           "<p id=p style='font-size: 10px; transform: %s'>x", css);
  setup("", html);
  style_transform_matrix(cs("p")->transform, 200, 100, m);
  return m;
}
#define MATRIX(m, a, b, c, d, e, f)                                            \
  do {                                                                         \
    const float *m_ = (m);                                                     \
    NEAR(a, m_[0]);                                                            \
    NEAR(b, m_[1]);                                                            \
    NEAR(c, m_[2]);                                                            \
    NEAR(d, m_[3]);                                                            \
    NEAR(e, m_[4]);                                                            \
    NEAR(f, m_[5]);                                                            \
  } while (0)

UT_TEST(transform_functions) {
  MATRIX(matrix("none"), 1, 0, 0, 1, 0, 0);
  MATRIX(matrix("translate(10px)"), 1, 0, 0, 1, 10, 0);
  MATRIX(matrix("translate(-50%, 2em)"), 1, 0, 0, 1, -100, 20);
  MATRIX(matrix("translate(calc(50% - 10px), 0)"), 1, 0, 0, 1, 90, 0);
  MATRIX(matrix("translateX(5px) translateY(10%)"), 1, 0, 0, 1, 5, 10);
  MATRIX(matrix("translate3d(1px, 2px, 3px) translateZ(0)"), 1, 0, 0, 1, 1, 2);
  MATRIX(matrix("scale(2)"), 2, 0, 0, 2, 0, 0);
  MATRIX(matrix("scale(2, 50%)"), 2, 0, 0, 0.5f, 0, 0);
  MATRIX(matrix("scaleY(-1)"), 1, 0, 0, -1, 0, 0);
  MATRIX(matrix("rotate(90deg)"), 0, 1, -1, 0, 0, 0);
  MATRIX(matrix("rotate(0.5turn)"), -1, 0, 0, -1, 0, 0);
  MATRIX(matrix("rotate(100grad)"), 0, 1, -1, 0, 0, 0);
  MATRIX(matrix("skewX(45deg)"), 1, 0, 1, 1, 0, 0);
  MATRIX(matrix("matrix(1, 2, 3, 4, 5, 6)"), 1, 2, 3, 4, 5, 6);
  /* in the order written: moved in the scaled system */
  MATRIX(matrix("scale(2) translate(10px, 0)"), 2, 0, 0, 2, 20, 0);
  MATRIX(matrix("translate(10px, 0) scale(2)"), 2, 0, 0, 2, 10, 0);
  static const char *const bad[] = {
      "translate()", "translate(1px, 2px, 3px)", "scale(1px)", "rotate(10)",
      "matrix(1, 2)", "rotate(1deg) none", "5px", "rotateX(3deg)", "blah(1)"};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
    matrix(bad[i]);
    UT_ASSERT_MSG(logs[0] != '\0' && cs("p")->transform == NULL, "%s", bad[i]);
  }
}

UT_TEST(transform_origins) {
  static const struct {
    const char *css;
    float x, y; /* percent */
  } good[] = {{"left", 0, 50},        {"top", 50, 0},
              {"bottom right", 100, 100}, {"right bottom", 100, 100},
              {"10% 20%", 10, 20},     {"center", 50, 50},
              {"30%", 30, 50},         {"top left 5px", 0, 0},
              {"center top", 50, 0},   {"center left", 0, 50}};
  char html[256];
  for (size_t i = 0; i < sizeof good / sizeof good[0]; ++i) {
    snprintf(html, sizeof html, "<p id=p style='transform-origin: %s'>x",
             good[i].css);
    setup("", html);
    UT_ASSERT_EQ_STR("", logs);
    UT_ASSERT_MSG(cs("p")->transform_origin[0].value == good[i].x &&
                      cs("p")->transform_origin[1].value == good[i].y,
                  "%s", good[i].css);
  }
  static const char *const bad[] = {"left right", "top top", "top 10%",
                                    "1px 2px 3%", "1px 2px 3px 4px"};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
    snprintf(html, sizeof html, "<p id=p style='transform-origin: %s'>x",
             bad[i]);
    setup("", html);
    UT_ASSERT_MSG(logs[0] != '\0', "%s", bad[i]);
  }
}

UT_TEST(radii_along_both_axes) {
  setup("#p { border-radius: 10px 20px / 5px }"
        "#q { border-top-left-radius: 50% 10px }",
        "<p id=p>x<p id=q>y");
  UT_ASSERT_EQ_STR("", logs);
  NEAR(10, cs("p")->border_radius[STYLE_BOTTOM_RIGHT].value);
  NEAR(20, cs("p")->border_radius[STYLE_BOTTOM_LEFT].value);
  NEAR(5, cs("p")->border_radius_y[STYLE_BOTTOM_LEFT].value);
  NEAR(50, cs("q")->border_radius[0].value);
  NEAR(10, cs("q")->border_radius_y[0].value);
}

UT_TEST(transforms_mix) {
  float m[6];
  setup("#p { transition: transform 100ms linear }"
        "#p:hover { transform: translate(50%, 10px) rotate(180deg) }"
        "#q { transition: all 100ms linear; transform: rotate(0deg) }"
        "#q:hover { transform: scale(3) }", "<p id=p>x<p id=q>y");
  at(0);
  hover("p", 1);
  hover("q", 1);
  at(0);
  uint32_t laid = style_layout_generation(eng);
  at(50);
  style_transform_matrix(cs("p")->transform, 200, 100, m);
  MATRIX(m, 0, 1, -1, 0, 50, 5); /* the angle halfway, not the matrix */
  style_transform_matrix(cs("q")->transform, 200, 100, m);
  MATRIX(m, 2, 0, 0, 2, 0, 0);
  UT_ASSERT_EQ_UINT(laid, style_layout_generation(eng)); /* only painted */
  at(100);
  style_transform_matrix(cs("q")->transform, 200, 100, m);
  MATRIX(m, 3, 0, 0, 3, 0, 0);
}

UT_TEST(keyframes_play) {
  setup("@keyframes grow { from { width: 0px } 50% { width: 100px }"
        "                  to { width: 120px } }"
        "#p { width: 7px; animation: grow 200ms linear 100ms }",
        "<p id=p>x");
  UT_ASSERT_EQ_STR("", logs);
  NEAR(7, cs("p")->width.value); /* no clock, no animation */
  dom_mark_dirty(dom_get_by_id(doc, "p"), DOM_DIRTY_STYLE);
  at(1000);
  NEAR(7, cs("p")->width.value); /* the delay */
  UT_ASSERT(style_animating(eng));
  at(1150);
  NEAR(50, cs("p")->width.value);
  at(1200);
  NEAR(100, cs("p")->width.value);
  at(1250);
  NEAR(110, cs("p")->width.value);
  at(1300);
  NEAR(7, cs("p")->width.value); /* and back */
  UT_ASSERT(!style_animating(eng));
}

UT_TEST(animation_options) {
  setup("@keyframes a { to { width: 100px } }"
        "@keyframes b { 0%, 100% { height: 0px } 50% { height: 40px } }"
        "p { width: 0px }"
        "#p { animation: a 100ms linear infinite alternate }"
        "#q { animation: 100ms linear 50ms 2 reverse both a }"
        "#r { animation-name: a, b; animation-duration: 100ms;"
        "     animation-timing-function: linear; animation-fill-mode: none,"
        "     forwards; animation-iteration-count: 1, 1.5 }"
        "#s { animation: a 100ms steps(2) forwards }",
        "<p id=p>x<p id=q>y<p id=r>z<p id=s>s");
  UT_ASSERT_EQ_STR("", logs);
  at(0);
  NEAR(100, cs("q")->width.value); /* backwards, from its first step */
  at(30);
  NEAR(30, cs("p")->width.value);
  NEAR(30, cs("r")->width.value);
  NEAR(24, cs("r")->height.value);
  NEAR(0, cs("s")->width.value);
  at(80);
  NEAR(70, cs("q")->width.value);
  NEAR(50, cs("s")->width.value);
  at(130);
  NEAR(70, cs("p")->width.value); /* on its way back */
  at(230);
  NEAR(30, cs("p")->width.value);
  NEAR(0, cs("r")->width.value);
  NEAR(40, cs("r")->height.value); /* stays where 1.5 times ends */
  at(1000);
  NEAR(0, cs("q")->width.value); /* forwards */
  NEAR(100, cs("s")->width.value);
  UT_ASSERT(style_animating(eng)); /* p, for ever */
}

UT_TEST(animations_pause_and_restart) {
  setup("@keyframes a { from { width: 0px } to { width: 100px } }"
        "#p.on { animation: a 100ms linear }"
        "#p.held { animation-play-state: paused }", "<p id=p class=on>x");
  dom_node *p = dom_get_by_id(doc, "p");
  dom_mark_dirty(p, DOM_DIRTY_STYLE);
  at(0);
  at(40);
  dom_add_class(p, "held");
  at(40);
  at(5000);
  NEAR(40, cs("p")->width.value);
  UT_ASSERT(!style_animating(eng)); /* nothing to wait for */
  dom_remove_class(p, "held");
  at(5000);
  at(5020);
  NEAR(60, cs("p")->width.value); /* on from there */
  dom_remove_class(p, "on");
  at(5030);
  UT_ASSERT_EQ_INT(STYLE_UNIT_AUTO, cs("p")->width.unit);
  dom_add_class(p, "on");
  at(5040);
  NEAR(0, cs("p")->width.value); /* from the start */
}

UT_TEST(animations_in_the_cascade) {
  setup("@keyframes a { from { color: rgb(0,0,0); width: 1em; display: block }"
        "  to { color: rgb(200,0,0); width: 3em; font-size: 20px;"
        "       animation-timing-function: linear } }"
        "@keyframes a2 { from { width: var(--w) } to { width: 0px } }"
        "@keyframes a2 { from { width: var(--w); opacity: 0.5 !important }"
        "                to { width: 30px } }"
        "#o { font-size: 10px; animation: a 100ms linear }"
        "#o::before { content: 'x'; width: 0px; --w: 10px;"
        "             animation: a2 100ms linear }"
        "#q { width: 5px !important; animation: a 100ms linear;"
        "     transition: width 1s }",
        "<div id=o><p id=p>x</p></div><p id=q>y");
  UT_ASSERT_EQ_STR("", logs);
  dom_mark_dirty(dom_body(doc), DOM_DIRTY_STYLE);
  at(0);
  uint32_t laid = style_layout_generation(eng);
  at(50);
  NEAR(15, cs("o")->font_size);
  NEAR((10 + 60) / 2.0f, cs("o")->width.value); /* em of each step's own */
  UT_ASSERT_EQ_INT(100, cs("p")->color.r); /* passed on */
  NEAR(15, cs("p")->font_size);
  UT_ASSERT(style_layout_generation(eng) != laid);
  NEAR(20, pseudo("o", STYLE_BEFORE)->width.value);
  NEAR(1, pseudo("o", STYLE_BEFORE)->opacity);
  NEAR(5, cs("q")->width.value); /* !important wins */
  at(100);
  UT_ASSERT(!style_animating(eng));
  NEAR(10, cs("p")->font_size);
}

UT_TEST(keyframes_change_with_the_sheet_and_media) {
  setup("@media (min-width: 700px) { @keyframes a { to { width: 100px } } }"
        "p { width: 0px; animation: a 100ms linear 1 forwards }",
        "<p id=p>x");
  dom_mark_dirty(dom_get_by_id(doc, "p"), DOM_DIRTY_STYLE);
  at(0);
  at(100);
  NEAR(100, cs("p")->width.value);
  style_set_viewport(eng, 600, 600);
  at(100);
  NEAR(0, cs("p")->width.value);
}

UT_TEST(bad_animations_are_refused) {
  static const char *const bad[] = {
      "animation: a 1s 2s 3s", "animation: a b 1s", "animation-duration: -1s",
      "animation-iteration-count: -1", "animation-direction: sideways",
      "animation-name: 5px", "animation-fill-mode: both, "};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
    char css[128];
    snprintf(css, sizeof css, "p { %s }", bad[i]);
    setup(css, "<p id=p>x");
    UT_ASSERT_MSG(logs[0] != '\0', "%s", bad[i]);
  }
  setup("@keyframes { to { width: 1px } } @keyframes a { 120% { width: 1px }"
        " 50%, { width: 2px } to { width: 3px } }", "<p id=p>x");
  UT_ASSERT(strstr(logs, "@keyframes needs one name") != NULL);
  UT_ASSERT(strstr(logs, "invalid keyframe selector") != NULL);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(calc_adds_and_scales),
      UT_CASE(percentages_wait_for_layout),
      UT_CASE(min_max_clamp),
      UT_CASE(math_errors_are_refused),
      UT_CASE(math_in_other_properties),
      UT_CASE(math_follows_the_viewport),
      UT_CASE(variables_are_inherited_and_overridden),
      UT_CASE(variables_cascade_like_other_properties),
      UT_CASE(fallbacks_and_missing_variables),
      UT_CASE(variables_use_variables),
      UT_CASE(circular_variables_have_no_value),
      UT_CASE(global_keywords_on_variables),
      UT_CASE(variable_names_are_case_sensitive),
      UT_CASE(malformed_var_is_refused),
      UT_CASE(changing_a_variable_restyles_what_uses_it),
      UT_CASE(explosive_variables_are_cut_off),
      UT_CASE(media_sizes),
      UT_CASE(media_logic),
      UT_CASE(invalid_media_queries_are_reported),
      UT_CASE(media_rules_keep_their_place_in_the_cascade),
      UT_CASE(media_with_variables),
      UT_CASE(grid_templates),
      UT_CASE(grid_shorthands),
      UT_CASE(grid_values_with_variables_and_media),
      UT_CASE(bad_grid_values_are_refused),
      UT_CASE(box_shadows),
      UT_CASE(generated_content),
      UT_CASE(a_transition_passes_through_the_values_between),
      UT_CASE(without_a_clock_changes_are_immediate),
      UT_CASE(transition_delay_and_timing),
      UT_CASE(turning_round_takes_as_long_as_it_got),
      UT_CASE(colours_and_shadows_mix),
      UT_CASE(transitions_reach_children_and_generated_content),
      UT_CASE(what_cannot_be_mixed_changes_at_once),
      UT_CASE(removed_while_in_transition),
      UT_CASE(bad_transitions_are_refused),
      UT_CASE(transform_functions),
      UT_CASE(transform_origins),
      UT_CASE(radii_along_both_axes),
      UT_CASE(transforms_mix),
      UT_CASE(keyframes_play),
      UT_CASE(animation_options),
      UT_CASE(animations_pause_and_restart),
      UT_CASE(animations_in_the_cascade),
      UT_CASE(keyframes_change_with_the_sheet_and_media),
      UT_CASE(bad_animations_are_refused),
  };
  ut_set_teardown(teardown);
  return ut_run("css_values", cases, UT_COUNT(cases));
}
