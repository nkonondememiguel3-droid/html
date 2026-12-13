/*
 * text_layout_test.c - layout with real fonts, bidi and line breaking.
 * Uses the DejaVu fonts (UI_TEST_FONT_DIR), which cover Latin, Hebrew and
 * Arabic, so results do not depend on what is installed.
 */
#include "text_layout.h"
#include "ut.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define FONT(name) UI_TEST_FONT_DIR "/" name

static dom_document *doc;
static style_engine *styles;
static layout_engine *lay;
static text_system *ts;
static text_layout tl;

static const char k_base[] =
    "html, body { margin: 0 } html { font: 16px 'DejaVu Sans' }";

static void teardown(void) {
  layout_destroy(lay);
  style_engine_destroy(styles);
  dom_destroy(doc);
  text_destroy(ts);
  lay = NULL;
  styles = NULL;
  doc = NULL;
  ts = NULL;
}

static void setup(const char *html, const char *css) {
  teardown();
  UT_ASSERT_EQ_INT(TEXT_OK, text_create(NULL, &ts));
  UT_ASSERT_EQ_INT(TEXT_OK, text_add_font_file(ts, FONT("DejaVuSans.ttf")));
  UT_ASSERT_EQ_INT(TEXT_OK,
                   text_add_font_file(ts, FONT("DejaVuSans-Bold.ttf")));
  text_layout_init(&tl, ts);
  UT_ASSERT_EQ_INT(DOM_OK, dom_parse(html, strlen(html), &doc));
  UT_ASSERT_EQ_INT(STYLE_OK, style_engine_create(doc, &styles));
  UT_ASSERT_EQ_INT(STYLE_OK, style_add_sheet(styles, "base", k_base,
                                             strlen(k_base), NULL));
  if (css != NULL)
    UT_ASSERT_EQ_INT(STYLE_OK,
                     style_add_sheet(styles, "test", css, strlen(css), NULL));
  style_set_viewport(styles, 800, 600);
  UT_ASSERT_EQ_INT(STYLE_OK, style_compute(styles, NULL));
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_create(doc, styles, &lay));
  layout_text_measurer m;
  text_layout_measurer(&tl, &m);
  layout_set_measurer(lay, &m);
  UT_ASSERT_EQ_INT(LAYOUT_OK, layout_run(lay, 800, 600, 1, NULL));
}

static size_t runs(const layout_text_run **out) {
  return layout_text_runs(lay, out);
}

static int near(float a, float b) { return fabsf(a - b) < 0.01f; }

static int run_is(const layout_text_run *r, const char *text) {
  return r->len == strlen(text) && memcmp(r->text, text, r->len) == 0;
}

static float measure(const char *s, int rtl) {
  text_font f = {"DejaVu Sans", 16, 400, 0, 0};
  return text_measure(ts, s, strlen(s), &f, rtl);
}

/* --- tests -------------------------------------------------------------- */

UT_TEST(font_follows_the_computed_style) {
  setup("<p id=p style='font: italic bold 20px/1 Serif, \"DejaVu Sans\";"
        "letter-spacing: 2px'>x</p>",
        NULL);
  const style_computed *cs =
      style_get(styles, dom_get_by_id(doc, "p"));
  text_font f = text_layout_font(cs, 1.5f);
  UT_ASSERT_EQ_STR("Serif, DejaVu Sans", f.families);
  UT_ASSERT(near(30, f.size));
  UT_ASSERT_EQ_UINT(700, f.weight);
  UT_ASSERT_EQ_UINT(1, f.italic);
  UT_ASSERT(near(3, f.letter_spacing));
  teardown();
}

UT_TEST(runs_are_measured_with_the_font) {
  setup("<div>Hello world</div>", NULL);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(1, runs(&r));
  UT_ASSERT(run_is(&r[0], "Hello world"));
  float hello = measure("Hello", 0), space = measure(" ", 0),
        world = measure("world", 0);
  UT_ASSERT(near(hello + space + world, r[0].width));
  text_metrics m;
  text_font f = {"DejaVu Sans", 16, 400, 0, 0};
  UT_ASSERT_EQ_INT(TEXT_OK, text_get_metrics(ts, &f, &m));
  UT_ASSERT(near(m.ascent, r[0].ascent));
  UT_ASSERT(near(m.descent, r[0].descent));
  teardown();
}

UT_TEST(arabic_page_is_right_aligned_and_rtl) {
  /* "مرحبا بالعالم" (hello world) */
  const char *ar = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 "
                   "\xD8\xA8\xD8\xA7\xD9\x84\xD8\xB9\xD8\xA7\xD9\x84\xD9\x85";
  char html[128];
  snprintf(html, sizeof html, "<div dir=rtl>%s</div>", ar);
  setup(html, NULL);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(1, runs(&r));
  UT_ASSERT_EQ_UINT(1, r[0].level);
  UT_ASSERT(near(800, r[0].x + r[0].width));
  /* measured right-to-left: the joined forms */
  UT_ASSERT(near(measure(ar, 1), r[0].width));
  teardown();
}

UT_TEST(numbers_in_hebrew_keep_their_order) {
  /* "שלום 123 עולם": the number is an LTR run inside the RTL line */
  setup("<div dir=rtl>\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D 123 "
        "\xD7\xA2\xD7\x95\xD7\x9C\xD7\x9D</div>",
        NULL);
  const layout_text_run *r;
  size_t n = runs(&r);
  UT_ASSERT_EQ_UINT(3, n);
  UT_ASSERT_EQ_UINT(1, r[0].level);
  UT_ASSERT(run_is(&r[1], "123"));
  UT_ASSERT_EQ_UINT(2, r[1].level);
  UT_ASSERT_EQ_UINT(1, r[2].level);
  /* visual order, right to left: first word, number, last word */
  UT_ASSERT(r[0].x > r[1].x);
  UT_ASSERT(r[1].x > r[2].x);
  UT_ASSERT(near(800, r[0].x + r[0].width));
  teardown();
}

UT_TEST(english_inside_arabic) {
  /* "النص English words النص" */
  setup("<div dir=rtl>\xD8\xA7\xD9\x84\xD9\x86\xD8\xB5 English words "
        "\xD8\xA7\xD9\x84\xD9\x86\xD8\xB5</div>",
        NULL);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(3, runs(&r));
  UT_ASSERT(run_is(&r[1], "English words"));
  UT_ASSERT_EQ_UINT(2, r[1].level);
  UT_ASSERT(r[0].x > r[1].x && r[1].x > r[2].x);
  teardown();
}

UT_TEST(hebrew_inside_english) {
  setup("<div>see \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xD7\xA2\xD7\x95\xD7\x9C"
        "\xD7\x9D here</div>",
        NULL);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(3, runs(&r));
  UT_ASSERT_EQ_UINT(0, r[0].level);
  UT_ASSERT_EQ_UINT(1, r[1].level); /* both Hebrew words, one block */
  UT_ASSERT_EQ_UINT(0, r[2].level);
  UT_ASSERT(near(0, r[0].x));
  teardown();
}

UT_TEST(uax14_breaks_inside_words) {
  /* a hyphenated word wraps after the hyphen in a narrow box */
  setup("<div style='width:60px'>well-known</div>", NULL);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(2, runs(&r));
  UT_ASSERT(run_is(&r[0], "well-"));
  UT_ASSERT(run_is(&r[1], "known"));
  UT_ASSERT(r[1].baseline > r[0].baseline);
  teardown();
}

UT_TEST(cjk_text_wraps_between_ideographs) {
  /* No CJK font here: .notdef boxes still have widths and break points. */
  setup("<div style='width:40px'>\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"
        "\xE6\x96\x87\xE5\xAD\x97</div>",
        NULL);
  const layout_text_run *r;
  UT_ASSERT(runs(&r) >= 2);
  teardown();
}

UT_TEST(rtl_lists_put_markers_on_the_right) {
  setup("<ul dir=rtl><li id=li>\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D</li></ul>",
        NULL);
  const layout_text_run *r;
  UT_ASSERT_EQ_UINT(2, runs(&r));
  /* the item's text ends at the content's right edge (40px padding) */
  const layout_text_run *text = r[0].node != NULL ? &r[0] : &r[1];
  const layout_text_run *marker = r[0].node != NULL ? &r[1] : &r[0];
  UT_ASSERT(near(760, text->x + text->width));
  UT_ASSERT(marker->x > 760);
  teardown();
}

static size_t count_glyphs(const dl_list *list) {
  size_t n = 0, count = dl_count(list);
  const dl_cmd *cmds = dl_commands(list);
  for (size_t i = 0; i < count; ++i)
    n += cmds[i].type == DL_CMD_GLYPH;
  return n;
}

UT_TEST(paint_draws_glyphs_at_the_scale) {
  setup("<div>Hi <u>there</u></div>", NULL);
  dl_list *list = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
  for (int pass = 0; pass < 2; ++pass) {
    tl.scale = pass ? 2.0f : 1.0f;
    UT_ASSERT_EQ_INT(TEXT_OK, text_layout_prepare(&tl, lay));
    dl_reset(list);
    UT_ASSERT_EQ_INT(LAYOUT_OK,
                     layout_paint(lay, list, 0, tl.scale, text_layout_paint,
                                  &tl));
    UT_ASSERT_EQ_INT(TEXT_OK, tl.status);
    UT_ASSERT_EQ_UINT(7, count_glyphs(list)); /* "Hi" + "there" */
    /* the underline: one rect under "there" */
    size_t rects = 0;
    float bottom = 0, top = 1e9f;
    for (size_t i = 0; i < dl_count(list); ++i) {
      const dl_cmd *c = &dl_commands(list)[i];
      if (c->type == DL_CMD_GLYPH) {
        top = fminf(top, c->rect.y);
        bottom = fmaxf(bottom, c->rect.y + c->rect.h);
      } else if (c->type == DL_CMD_FILL) {
        ++rects;
      }
    }
    UT_ASSERT_EQ_UINT(1, rects);
    /* glyphs scale with the page: cap height ~ 11.7px at 16px */
    UT_ASSERT(bottom - top > 10 * tl.scale);
    UT_ASSERT(bottom - top < 20 * tl.scale);
  }
  const uint8_t *px;
  uint32_t w, h, y0, y1;
  UT_ASSERT(text_atlas_dirty(ts, &px, &w, &h, &y0, &y1));
  dl_destroy(list);
  teardown();
}

int main(void) {
  text_global_init();
  static const ut_case cases[] = {
      UT_CASE(font_follows_the_computed_style),
      UT_CASE(runs_are_measured_with_the_font),
      UT_CASE(arabic_page_is_right_aligned_and_rtl),
      UT_CASE(numbers_in_hebrew_keep_their_order),
      UT_CASE(english_inside_arabic),
      UT_CASE(hebrew_inside_english),
      UT_CASE(uax14_breaks_inside_words),
      UT_CASE(cjk_text_wraps_between_ideographs),
      UT_CASE(rtl_lists_put_markers_on_the_right),
      UT_CASE(paint_draws_glyphs_at_the_scale),
  };
  ut_set_teardown(teardown);
  return ut_run("text_layout", cases, UT_COUNT(cases));
}
