/* Text: fonts, metrics, shaping (Latin, Arabic, Hebrew), fallback, bidi,
 * line breaking, glyph atlas and drawing.
 *
 * Uses the DejaVu fonts (UI_TEST_FONT_DIR) so results do not depend on the
 * machine. Expected numbers come from the font tables: DejaVu Sans has
 * 2048 units per em, hhea ascender 1901, descender -483, line gap 0;
 * advance of 'i' 569, Sans Mono advances 1233. DejaVu Serif has no Hebrew
 * or Arabic; Sans has both; Mono has Arabic but no Hebrew. */
#include "conc.h"
#include "display_list.h"
#include "text.h"
#include "ut.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define FONT(name) UI_TEST_FONT_DIR "/" name
#define NEAR(a, b) (fabsf((float)(a) - (float)(b)) < 0.01f)

static text_system *ts;
static dl_list *list;
static conc_pool *pool;

static void teardown(void) {
  text_destroy(ts);
  ts = NULL;
  dl_destroy(list);
  list = NULL;
  conc_pool_destroy(pool);
  pool = NULL;
}

static void make_system(uint32_t atlas, int with_pool) {
  teardown();
  text_options o;
  memset(&o, 0, sizeof o);
  o.atlas_size = atlas;
  if (with_pool) {
    UT_ASSERT_EQ_INT(CONC_OK, conc_pool_create(4, &pool));
    o.pool = pool;
  }
  UT_ASSERT_EQ_INT(TEXT_OK, text_create(&o, &ts));
  static const char *const files[] = {
      FONT("DejaVuSerif.ttf"), FONT("DejaVuSans.ttf"),
      FONT("DejaVuSans-Bold.ttf"), FONT("DejaVuSans-Oblique.ttf"),
      FONT("DejaVuSansMono.ttf")};
  for (size_t i = 0; i < sizeof files / sizeof files[0]; ++i)
    UT_ASSERT_EQ_INT(TEXT_OK, text_add_font_file(ts, files[i]));
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
}

static text_font font(const char *families, float size) {
  text_font f;
  memset(&f, 0, sizeof f);
  f.families = families;
  f.size = size;
  f.weight = 400;
  return f;
}

static float measure(const char *s, const text_font *f) {
  return text_measure(ts, s, strlen(s), f, 0);
}

/* --- setup and fonts ---------------------------------------------------- */

UT_TEST(rejects_bad_arguments_and_files) {
  UT_ASSERT_EQ_INT(TEXT_ERR_INVALID_ARG, text_create(NULL, NULL));
  text_destroy(NULL);
  make_system(0, 0);
  UT_ASSERT_EQ_INT(TEXT_ERR_IO, text_add_font_file(ts, FONT("missing.ttf")));
  /* A file that exists but is not a font. */
  UT_ASSERT_EQ_INT(TEXT_ERR_FONT,
                   text_add_font_file(ts, UI_TEST_FONT_DIR "/../LICENSE"));
  text_font f = font("DejaVu Sans", 0);
  text_metrics m;
  UT_ASSERT_EQ_INT(TEXT_ERR_INVALID_ARG, text_get_metrics(ts, &f, &m));
  UT_ASSERT_EQ_STR("atlas full", text_status_str(TEXT_ERR_ATLAS_FULL));
  teardown();
}

UT_TEST(no_fonts_reports_no_font) {
  text_options o;
  memset(&o, 0, sizeof o);
  UT_ASSERT_EQ_INT(TEXT_OK, text_create(&o, &ts));
  text_font f = font("anything", 16);
  text_metrics m;
  UT_ASSERT_EQ_INT(TEXT_ERR_NO_FONT, text_get_metrics(ts, &f, &m));
  UT_ASSERT(measure("abc", &f) == 0);
  teardown();
}

UT_TEST(metrics_come_from_the_font) {
  make_system(0, 0);
  text_font f = font("DejaVu Sans", 16);
  text_metrics m;
  UT_ASSERT_EQ_INT(TEXT_OK, text_get_metrics(ts, &f, &m));
  UT_ASSERT_MSG(NEAR(m.ascent, 1901 * 16 / 2048.0), "ascent %f", m.ascent);
  UT_ASSERT_MSG(NEAR(m.descent, 483 * 16 / 2048.0), "descent %f", m.descent);
  UT_ASSERT(NEAR(m.line_gap, 0));
  teardown();
}

UT_TEST(family_list_matching) {
  make_system(0, 0);
  const text_glyph *g;
  size_t n;
  float w;
  uint16_t weight;
  int italic;
  struct {
    const char *families;
    uint16_t weight;
    uint8_t italic;
    const char *family;
    uint16_t got_weight;
    int got_italic;
  } cases[] = {
      {"DejaVu Sans", 400, 0, "DejaVu Sans", 400, 0},
      {"\"DejaVu Serif\"", 400, 0, "DejaVu Serif", 400, 0},
      {"Nope, 'dejavu sans mono'", 400, 0, "DejaVu Sans Mono", 400, 0},
      {"DejaVu Sans", 700, 0, "DejaVu Sans", 700, 0},
      {"DejaVu Sans", 600, 0, "DejaVu Sans", 700, 0}, /* heavier first */
      {"DejaVu Sans", 300, 0, "DejaVu Sans", 400, 0},
      {"DejaVu Sans", 400, 1, "DejaVu Sans", 400, 1},
      {"DejaVu Serif", 700, 1, "DejaVu Serif", 400, 0}, /* only regular */
      {"monospace", 400, 0, "DejaVu Sans Mono", 400, 0},
      {"serif", 400, 0, "DejaVu Serif", 400, 0},
      {"sans-serif", 400, 0, "DejaVu Sans", 400, 0},
      {"unknown", 400, 0, "DejaVu Serif", 400, 0}, /* first registered */
      {NULL, 400, 0, "DejaVu Serif", 400, 0},
  };
  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
    text_font f = font(cases[i].families, 16);
    f.weight = cases[i].weight;
    f.italic = cases[i].italic;
    UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, "a", 1, &f, 0, &g, &n, &w));
    UT_ASSERT_EQ_UINT(1, n);
    const char *fam = text_face_info(ts, g[0].face, &weight, &italic);
    UT_ASSERT_MSG(fam && strcmp(fam, cases[i].family) == 0,
                  "case %zu: got %s", i, fam ? fam : "(null)");
    UT_ASSERT_EQ_INT(cases[i].got_weight, weight);
    UT_ASSERT_EQ_INT(cases[i].got_italic, italic);
  }
  UT_ASSERT_NULL(text_face_info(ts, 9999, NULL, NULL));
  teardown();
}

/* --- measuring and shaping ---------------------------------------------- */

UT_TEST(measures_with_font_advances) {
  make_system(0, 0);
  text_font sans = font("DejaVu Sans", 16);
  text_font mono = font("DejaVu Sans Mono", 16);
  UT_ASSERT_MSG(NEAR(measure("iiii", &sans), 4 * 569 * 16 / 2048.0), "%f",
                measure("iiii", &sans));
  UT_ASSERT(NEAR(measure("mmm", &mono), 3 * 1233 * 16 / 2048.0));
  UT_ASSERT(NEAR(measure("WiH", &mono), measure("mmm", &mono)));
  UT_ASSERT(measure("", &sans) == 0);
  /* Scales linearly with size. */
  text_font big = font("DejaVu Sans", 32);
  UT_ASSERT(NEAR(measure("iiii", &big), 2 * measure("iiii", &sans)));
  teardown();
}

UT_TEST(kerning_is_applied) {
  make_system(0, 0);
  text_font f = font("DejaVu Sans", 64);
  float pair = measure("AV", &f);
  float apart = measure("A", &f) + measure("V", &f);
  UT_ASSERT_MSG(pair < apart - 0.5f, "AV %f vs %f", pair, apart);
  teardown();
}

UT_TEST(letter_spacing_counts_graphemes) {
  make_system(0, 0);
  text_font f = font("DejaVu Sans", 16);
  text_font s = f;
  s.letter_spacing = 2;
  UT_ASSERT(NEAR(measure("abc", &s), measure("abc", &f) + 6));
  /* e + combining acute is one grapheme. */
  UT_ASSERT(NEAR(measure("e\xCC\x81", &s), measure("e\xCC\x81", &f) + 2));
  teardown();
}

UT_TEST(measure_results_are_cached) {
  make_system(0, 0);
  text_font f = font("DejaVu Sans", 16);
  text_stats a, b;
  measure("cached words", &f);
  text_get_stats(ts, &a);
  for (int i = 0; i < 10; ++i)
    measure("cached words", &f);
  text_get_stats(ts, &b);
  UT_ASSERT_EQ_INT(10, (int)(b.shape_cache_hits - a.shape_cache_hits));
  UT_ASSERT_EQ_INT(0, (int)(b.shape_calls - a.shape_calls));
  /* A different size is a different entry. */
  text_font g = font("DejaVu Sans", 17);
  measure("cached words", &g);
  text_get_stats(ts, &a);
  UT_ASSERT_EQ_INT(1, (int)(a.shape_calls - b.shape_calls));
  teardown();
}

UT_TEST(arabic_is_joined_and_right_to_left) {
  make_system(0, 0);
  text_font f = font("DejaVu Sans", 32);
  const text_glyph *g;
  size_t n;
  float w;
  /* seen alone vs. at the start of a word: different glyph forms */
  UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, "\xD8\xB3", 2, &f, 1, &g, &n, &w));
  UT_ASSERT_EQ_UINT(1, n);
  uint32_t isolated = g[0].glyph;
  /* سلام = seen, lam, alef, meem: lam + alef form one ligature */
  static const char salam[] = "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85";
  UT_ASSERT_EQ_INT(TEXT_OK,
                   text_shape(ts, salam, sizeof salam - 1, &f, 1, &g, &n, &w));
  UT_ASSERT_MSG(n == 3, "glyphs %zu", n);
  /* visual order: the first letter (cluster 0) is drawn rightmost */
  UT_ASSERT_EQ_UINT(0, g[n - 1].cluster);
  UT_ASSERT(g[0].cluster > g[n - 1].cluster);
  UT_ASSERT(g[n - 1].glyph != isolated); /* initial form */
  UT_ASSERT_EQ_STR("DejaVu Sans", text_face_info(ts, g[0].face, NULL, NULL));
  UT_ASSERT(w > 0);
  teardown();
}

UT_TEST(hebrew_is_right_to_left) {
  make_system(0, 0);
  text_font f = font("DejaVu Sans", 20);
  const text_glyph *g;
  size_t n;
  float w;
  static const char shalom[] = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D"; /* שלום */
  UT_ASSERT_EQ_INT(TEXT_OK,
                   text_shape(ts, shalom, sizeof shalom - 1, &f, 1, &g, &n, &w));
  UT_ASSERT_EQ_UINT(4, n);
  for (size_t i = 0; i < n; ++i)
    UT_ASSERT_EQ_UINT((uint32_t)(6 - 2 * i), g[i].cluster);
  teardown();
}

UT_TEST(fallback_to_fonts_that_have_the_glyphs) {
  make_system(0, 0);
  const text_glyph *g;
  size_t n;
  float w;
  /* Serif lacks Hebrew: the Hebrew letters come from Sans. */
  text_font serif = font("DejaVu Serif", 16);
  static const char mixed[] = "a\xD7\xA9" "b"; /* a ש b */
  UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, mixed, 4, &serif, 0, &g, &n, &w));
  UT_ASSERT_EQ_UINT(3, n);
  UT_ASSERT_EQ_STR("DejaVu Serif", text_face_info(ts, g[0].face, NULL, NULL));
  UT_ASSERT_EQ_STR("DejaVu Sans", text_face_info(ts, g[1].face, NULL, NULL));
  UT_ASSERT_EQ_STR("DejaVu Serif", text_face_info(ts, g[2].face, NULL, NULL));
  UT_ASSERT(g[1].glyph != 0);
  /* A combining mark stays with its base's font. */
  static const char mark[] = "\xD7\xA9\xD6\xB8"; /* ש + qamats */
  UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, mark, 4, &serif, 1, &g, &n, &w));
  for (size_t i = 0; i < n; ++i)
    UT_ASSERT_EQ_STR("DejaVu Sans", text_face_info(ts, g[i].face, NULL, NULL));
  /* Nothing has CJK: the primary font's missing glyph, no crash. */
  UT_ASSERT_EQ_INT(TEXT_OK,
                   text_shape(ts, "\xE6\x97\xA5", 3, &serif, 0, &g, &n, &w));
  UT_ASSERT_EQ_UINT(1, n);
  UT_ASSERT_EQ_UINT(0, g[0].glyph);
  UT_ASSERT_EQ_STR("DejaVu Serif", text_face_info(ts, g[0].face, NULL, NULL));
  teardown();
}

UT_TEST(spaces_measure_the_same_alone_and_between_words) {
  /* Mono has no Hebrew, so the words come from Sans; layout measures
   * words and spaces one by one and paints the line as one run */
  make_system(256, 0);
  text_font f = font("DejaVu Sans Mono", 32);
  const char *line = "\xD7\xA9\xD7\x9C \xD7\xA2\xD7\x9C";
  float whole = text_measure(ts, line, 9, &f, 1);
  float parts = text_measure(ts, line, 4, &f, 1) +
                text_measure(ts, " ", 1, &f, 1) +
                text_measure(ts, line + 5, 4, &f, 1);
  UT_ASSERT_MSG(NEAR(whole, parts), "%f in one run, %f in parts",
                (double)whole, (double)parts);
  teardown();
}

UT_TEST(invalid_utf8_is_replaced) {
  make_system(0, 0);
  text_font f = font("DejaVu Sans", 16);
  const text_glyph *g;
  size_t n;
  float w;
  UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, "a\xFF" "b\xE2\x82", 5, &f, 0, &g,
                                       &n, &w));
  UT_ASSERT_EQ_UINT(4, n); /* a, U+FFFD, b, U+FFFD */
  UT_ASSERT(g[1].glyph != 0 && g[1].glyph == g[3].glyph);
  teardown();
}

/* --- bidi and line breaks ----------------------------------------------- */

UT_TEST(bidi_levels) {
  uint8_t lv[64], para = 9;
  /* "ab אב cd" in an auto paragraph: LTR, Hebrew at level 1 */
  static const char s1[] = "ab \xD7\x90\xD7\x91 cd";
  UT_ASSERT_EQ_INT(TEXT_OK, text_bidi_levels(s1, sizeof s1 - 1, -1, lv, &para));
  UT_ASSERT_EQ_INT(0, para);
  static const uint8_t e1[] = {0, 0, 0, 1, 1, 1, 1, 0, 0, 0};
  UT_ASSERT(memcmp(lv, e1, sizeof e1) == 0);
  /* "אב ab 12": RTL paragraph. The digits follow L, so rule W7 makes
   * them L: "ab 12" is one level-2 run, space included. */
  static const char s2[] = "\xD7\x90\xD7\x91 ab 12";
  UT_ASSERT_EQ_INT(TEXT_OK, text_bidi_levels(s2, sizeof s2 - 1, -1, lv, &para));
  UT_ASSERT_EQ_INT(1, para);
  static const uint8_t e2[] = {1, 1, 1, 1, 1, 2, 2, 2, 2, 2};
  UT_ASSERT(memcmp(lv, e2, sizeof e2) == 0);
  /* Forced LTR base with Arabic and Arabic-Indic digits */
  static const char s3[] = "\xD8\xB9 \xD9\xA1\xD9\xA2"; /* ع ١٢ */
  UT_ASSERT_EQ_INT(TEXT_OK, text_bidi_levels(s3, sizeof s3 - 1, 0, lv, &para));
  UT_ASSERT_EQ_INT(0, para);
  static const uint8_t e3[] = {1, 1, 1, 2, 2, 2, 2};
  UT_ASSERT(memcmp(lv, e3, sizeof e3) == 0);
  UT_ASSERT_EQ_INT(TEXT_OK, text_bidi_levels("", 0, 1, lv, &para));
  UT_ASSERT_EQ_INT(1, para);
}

UT_TEST(bidi_reorder_rule_l2) {
  uint32_t order[8];
  static const uint8_t a[] = {0, 1, 1, 0};
  text_bidi_reorder(a, 4, order);
  UT_ASSERT(order[0] == 0 && order[1] == 2 && order[2] == 1 && order[3] == 3);
  static const uint8_t b[] = {1, 2, 2, 1, 1};
  text_bidi_reorder(b, 5, order);
  /* level 2 run [1,2] reversed, then the whole line reversed */
  static const uint32_t eb[] = {4, 3, 1, 2, 0};
  UT_ASSERT(memcmp(order, eb, sizeof eb) == 0);
  /* Two LTR runs at level 2 are reversed at level 2 and back at level 1:
   * they stay in logical order. */
  static const uint8_t c[] = {2, 2, 0};
  text_bidi_reorder(c, 3, order);
  UT_ASSERT(order[0] == 0 && order[1] == 1 && order[2] == 2);
  static const uint8_t d[] = {1, 1, 0, 1};
  text_bidi_reorder(d, 4, order);
  UT_ASSERT(order[0] == 1 && order[1] == 0 && order[2] == 2 && order[3] == 3);
  text_bidi_reorder(c, 0, order);
}

UT_TEST(line_break_opportunities) {
  uint8_t b[32];
  UT_ASSERT_EQ_INT(TEXT_OK, text_line_breaks("hello world", 11, b));
  for (int i = 0; i < 11; ++i)
    UT_ASSERT_EQ_INT(i == 6, b[i]);
  UT_ASSERT_EQ_INT(TEXT_OK, text_line_breaks("foo-bar", 7, b));
  UT_ASSERT_EQ_INT(1, b[4]);
  UT_ASSERT_EQ_INT(0, b[3]);
  /* CJK: between every ideograph, never inside a UTF-8 sequence */
  static const char cjk[] = "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"; /* 日本語 */
  UT_ASSERT_EQ_INT(TEXT_OK, text_line_breaks(cjk, 9, b));
  static const uint8_t ec[] = {0, 0, 0, 1, 0, 0, 1, 0, 0};
  UT_ASSERT(memcmp(b, ec, 9) == 0);
  /* no break before closing punctuation */
  UT_ASSERT_EQ_INT(TEXT_OK, text_line_breaks("(a) b.", 6, b));
  UT_ASSERT_EQ_INT(0, b[2]);
  UT_ASSERT_EQ_INT(1, b[4]);
  UT_ASSERT_EQ_INT(0, b[5]);
  UT_ASSERT_EQ_INT(TEXT_OK, text_line_breaks("a\nb", 3, b));
  UT_ASSERT_EQ_INT(2, b[2]);
}

/* --- drawing and the atlas ---------------------------------------------- */

static size_t glyph_cmds(void) {
  size_t n = 0;
  for (size_t i = 0; i < dl_count(list); ++i)
    n += dl_commands(list)[i].type == DL_CMD_GLYPH;
  return n;
}

UT_TEST(draw_emits_glyphs_from_the_atlas) {
  make_system(256, 0);
  text_font f = font("DejaVu Sans", 20);
  dl_color black = dl_rgba(0, 0, 0, 255);
  UT_ASSERT_EQ_INT(TEXT_OK,
                   text_draw(ts, list, "H i", 3, &f, 0, 10, 30, black));
  UT_ASSERT_EQ_UINT(2, glyph_cmds()); /* the space draws nothing */
  const uint8_t *px;
  uint32_t w, h, y0, y1;
  UT_ASSERT(text_atlas_dirty(ts, &px, &w, &h, &y0, &y1));
  UT_ASSERT(w == 256 && h == 256 && y0 < y1 && y1 <= 256);
  const dl_cmd *c = &dl_commands(list)[0];
  /* 'H' sits on the baseline: its bitmap ends at y = 30 */
  UT_ASSERT_MSG(NEAR(c->rect.y + c->rect.h, 30), "H bottom %f",
                c->rect.y + c->rect.h);
  UT_ASSERT(c->rect.x >= 10 && c->rect.x < 13);
  UT_ASSERT(c->rect.w == c->uv.w && c->rect.h == c->uv.h); /* 1:1 texels */
  unsigned sum = 0;
  for (uint32_t y = (uint32_t)c->uv.y; y < (uint32_t)(c->uv.y + c->uv.h); ++y)
    for (uint32_t x = (uint32_t)c->uv.x; x < (uint32_t)(c->uv.x + c->uv.w);
         ++x)
      sum += px[y * w + x];
  UT_ASSERT(sum > 255 * 10); /* real coverage */
  text_atlas_mark_clean(ts);
  UT_ASSERT(!text_atlas_dirty(ts, &px, &w, &h, &y0, &y1));
  /* Drawing again, a whole number of pixels away (same subpixel phases),
   * reuses the cached glyphs. */
  UT_ASSERT_EQ_INT(TEXT_OK,
                   text_draw(ts, list, "H i", 3, &f, 0, 110, 70, black));
  UT_ASSERT(!text_atlas_dirty(ts, &px, &w, &h, &y0, &y1));
  teardown();
}

UT_TEST(subpixel_positions_are_separate_glyphs) {
  make_system(256, 0);
  text_font f = font("DejaVu Sans", 20);
  dl_color c = dl_rgba(0, 0, 0, 255);
  text_stats s0, s1, s2;
  text_draw(ts, list, "o", 1, &f, 0, 10.0f, 30, c);
  text_get_stats(ts, &s0);
  text_draw(ts, list, "o", 1, &f, 0, 10.25f, 30, c);
  text_get_stats(ts, &s1);
  text_draw(ts, list, "o", 1, &f, 0, 40.0f, 30, c); /* same phase as 10.0 */
  text_get_stats(ts, &s2);
  UT_ASSERT_EQ_UINT(s0.glyphs_cached + 1, s1.glyphs_cached);
  UT_ASSERT_EQ_UINT(s1.glyphs_cached, s2.glyphs_cached);
  teardown();
}

static void fill_items(text_item *items, text_font *f, size_t n) {
  static const char *const words[] = {
      "The quick brown fox", "jumps over the lazy dog",
      "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xD7\xA2\xD7\x95\xD7\x9C\xD7\x9D",
      ("\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 \xD8\xA8\xD8\xA7\xD9\x84\xD8"
       "\xB9\xD8\xA7\xD9\x84\xD9\x85"),
      "0123456789 !?#%&"};
  for (size_t i = 0; i < n; ++i) {
    items[i].utf8 = words[i % 5];
    items[i].len = strlen(words[i % 5]);
    items[i].font = &f[i % 3];
    items[i].rtl = (i % 5) == 2 || (i % 5) == 3;
    items[i].x = (float)i * 0.25f;
  }
}

UT_TEST(prepare_rebuilds_a_full_atlas) {
  make_system(128, 0); /* small: cannot hold everything */
  text_font f[3] = {font("DejaVu Sans", 14), font("DejaVu Serif", 22),
                    font("DejaVu Sans Mono", 30)};
  text_item items[15];
  fill_items(items, f, 15);
  dl_color c = dl_rgba(0, 0, 0, 255);
  /* Without prepare the atlas eventually overflows. */
  text_status worst = TEXT_OK;
  for (size_t i = 0; i < 15; ++i) {
    text_status st = text_draw(ts, list, items[i].utf8, items[i].len,
                               items[i].font, items[i].rtl, items[i].x, 40, c);
    if (st != TEXT_OK)
      worst = st;
  }
  UT_ASSERT_EQ_INT(TEXT_ERR_ATLAS_FULL, worst);
  /* A frame's worth of text that fits: prepare makes room, then every
   * draw is a cache hit. */
  text_item few[2];
  fill_items(few, f, 2);
  for (int i = 0; i < 2; ++i)
    few[i].x += 0.5f; /* new subpixel phases: none of these are cached */
  text_stats a, b;
  text_get_stats(ts, &a);
  UT_ASSERT_EQ_INT(TEXT_OK, text_prepare(ts, few, 2));
  text_get_stats(ts, &b);
  UT_ASSERT_EQ_UINT(a.atlas_resets + 1, b.atlas_resets);
  dl_reset(list);
  for (size_t i = 0; i < 2; ++i)
    UT_ASSERT_EQ_INT(TEXT_OK, text_draw(ts, list, few[i].utf8, few[i].len,
                                        few[i].font, few[i].rtl, few[i].x, 40,
                                        c));
  text_get_stats(ts, &a);
  UT_ASSERT_EQ_UINT(b.glyphs_cached, a.glyphs_cached);
  teardown();
}

static uint64_t atlas_hash(void) {
  const uint8_t *px;
  uint32_t w, h, y0, y1;
  text_atlas_dirty(ts, &px, &w, &h, &y0, &y1);
  uint64_t hsh = 1469598103934665603ull;
  for (size_t i = 0; i < (size_t)w * h; ++i)
    hsh = (hsh ^ px[i]) * 1099511628211ull;
  return hsh;
}

UT_TEST(parallel_prepare_matches_serial) {
  text_font f[3] = {font("DejaVu Sans", 14), font("DejaVu Serif", 22),
                    font("DejaVu Sans Mono", 30)};
  text_item items[40];
  fill_items(items, f, 40);
  make_system(1024, 0);
  UT_ASSERT_EQ_INT(TEXT_OK, text_prepare(ts, items, 40));
  text_stats serial;
  text_get_stats(ts, &serial);
  uint64_t h1 = atlas_hash();
  make_system(1024, 1);
  UT_ASSERT_EQ_INT(TEXT_OK, text_prepare(ts, items, 40));
  text_stats parallel;
  text_get_stats(ts, &parallel);
  UT_ASSERT_EQ_UINT(serial.glyphs_cached, parallel.glyphs_cached);
  UT_ASSERT(serial.glyphs_cached > 60);
  UT_ASSERT(h1 == atlas_hash());
  teardown();
}

/* --- system fonts (skipped where they are missing) ---------------------- */

UT_TEST(system_fonts_and_fallback) {
  text_options o;
  memset(&o, 0, sizeof o);
  o.use_system_fonts = 1;
  const text_glyph *g;
  size_t n;
  float w;
#ifdef _WIN32
  FILE *probe = fopen("C:/Windows/Fonts/segoeui.ttf", "rb");
  if (probe == NULL)
    UT_SKIP("Segoe UI is not installed");
  fclose(probe);
  UT_ASSERT_EQ_INT(TEXT_OK, text_create(&o, &ts));
  text_font f = font("Segoe UI", 16);
  UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, "a", 1, &f, 0, &g, &n, &w));
  UT_ASSERT_EQ_STR("Segoe UI", text_face_info(ts, g[0].face, NULL, NULL));
#else
  UT_ASSERT_EQ_INT(TEXT_OK, text_create(&o, &ts));
  text_font f = font("sans-serif", 16);
  if (text_shape(ts, "a", 1, &f, 0, &g, &n, &w) != TEXT_OK)
    UT_SKIP("no fonts are installed");
#endif
  f.weight = 700;
  uint16_t weight = 0;
  UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, "a", 1, &f, 0, &g, &n, &w));
  text_face_info(ts, g[0].face, &weight, NULL);
  UT_ASSERT_MSG(weight >= 600, "bold weight %u", weight);
#ifdef _WIN32
  text_font sans = font("sans-serif", 16);
  UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, "a", 1, &sans, 0, &g, &n, &w));
  UT_ASSERT_EQ_STR("Arial", text_face_info(ts, g[0].face, NULL, NULL));
#else
  /* monospace is: an i as wide as an m */
  text_font mono = font("monospace", 16);
  float wi, wm;
  UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, "i", 1, &mono, 0, &g, &n, &wi));
  UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, "m", 1, &mono, 0, &g, &n, &wm));
  UT_ASSERT(NEAR(wi, wm));
#endif
  /* Arabic, Hebrew and CJK all find a font with real glyphs, italic too
   * (few fonts have those). */
  static const char *const scripts[] = {"\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85",
                                        "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D",
                                        "\xE6\x97\xA5\xE6\x9C\xAC"};
  for (int s = 0; s < 6; ++s) {
    f.weight = 400;
    f.italic = s >= 3;
    UT_ASSERT_EQ_INT(TEXT_OK, text_shape(ts, scripts[s % 3],
                                         strlen(scripts[s % 3]), &f, s % 3 < 2, &g, &n, &w));
    for (size_t i = 0; i < n; ++i)
      UT_ASSERT_MSG(g[i].glyph != 0, "script %d glyph %zu missing", s, i);
  }
  teardown();
}

UT_TEST(families_are_told_apart_by_content) {
  make_system(0, 0);
  char name[32] = "DejaVu Sans";
  text_font f = font(name, 100);
  float sans = measure("iiii", &f);
  strcpy(name, "DejaVu Sans Mono"); /* another list at the same address */
  UT_ASSERT(measure("iiii", &f) > sans * 1.5f);
}

UT_TEST(fonts_added_later_are_found) {
  teardown();
  UT_ASSERT_EQ_INT(TEXT_OK, text_create(NULL, &ts));
  UT_ASSERT_EQ_INT(TEXT_OK, text_add_font_file(ts, FONT("DejaVuSans.ttf")));
  text_font f = font("DejaVu Sans Mono", 100);
  float stand_in = measure("iiii", &f);
  UT_ASSERT_EQ_INT(TEXT_OK, text_add_font_file(ts, FONT("DejaVuSansMono.ttf")));
  UT_ASSERT(measure("iiii", &f) > stand_in * 1.5f);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(rejects_bad_arguments_and_files),
      UT_CASE(no_fonts_reports_no_font),
      UT_CASE(metrics_come_from_the_font),
      UT_CASE(family_list_matching),
      UT_CASE(measures_with_font_advances),
      UT_CASE(kerning_is_applied),
      UT_CASE(letter_spacing_counts_graphemes),
      UT_CASE(measure_results_are_cached),
      UT_CASE(arabic_is_joined_and_right_to_left),
      UT_CASE(hebrew_is_right_to_left),
      UT_CASE(fallback_to_fonts_that_have_the_glyphs),
      UT_CASE(spaces_measure_the_same_alone_and_between_words),
      UT_CASE(invalid_utf8_is_replaced),
      UT_CASE(bidi_levels),
      UT_CASE(bidi_reorder_rule_l2),
      UT_CASE(line_break_opportunities),
      UT_CASE(draw_emits_glyphs_from_the_atlas),
      UT_CASE(subpixel_positions_are_separate_glyphs),
      UT_CASE(prepare_rebuilds_a_full_atlas),
      UT_CASE(parallel_prepare_matches_serial),
      UT_CASE(system_fonts_and_fallback),
      UT_CASE(families_are_told_apart_by_content),
      UT_CASE(fonts_added_later_are_found),
  };
  text_global_init(); /* HarfBuzz's process-wide tables, freed at exit */
  ut_set_teardown(teardown);
  return ut_run("text", cases, UT_COUNT(cases));
}
