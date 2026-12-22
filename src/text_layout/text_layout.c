/*
 * text_layout.c - measurer, prepare and paint glue between text and layout.
 */
#include "ui_mem.h"
#include "text_layout.h"

#include <math.h>
#include <stdlib.h>

void text_layout_init(text_layout *tl, text_system *ts) {
  tl->ts = ts;
  tl->scale = 1;
  tl->status = TEXT_OK;
}

text_font text_layout_font(const style_computed *cs, float scale) {
  text_font f;
  f.families = cs->font_family;
  f.size = cs->font_size * scale;
  f.weight = cs->font_weight;
  f.italic = cs->font_style != STYLE_FONT_NORMAL;
  f.letter_spacing = cs->letter_spacing * scale;
  return f;
}

/* Could the text hold a right-to-left character (or an RTL control)? A
 * cheap byte scan that lets pure LTR text skip the bidi algorithm; false
 * positives only cost time. */
static int may_be_rtl(const char *s, size_t n) {
  const unsigned char *p = (const unsigned char *)s;
  for (size_t i = 0; i < n; ++i) {
    unsigned c = p[i];
    if (c < 0xC0)
      continue;
    unsigned c1 = i + 1 < n ? p[i + 1] : 0, c2 = i + 2 < n ? p[i + 2] : 0;
    if (c >= 0xD6 && c <= 0xDF) /* U+0580..U+07FF: Hebrew .. NKo */
      return 1;
    if (c == 0xE0 && c1 >= 0xA0 && c1 <= 0xA3) /* U+0800..U+08FF */
      return 1;
    if (c == 0xE2 && c1 == 0x80 && (c2 == 0x8F || c2 == 0xAB || c2 == 0xAE))
      return 1; /* RLM, RLE, RLO */
    if (c == 0xE2 && c1 == 0x81 && c2 == 0xA7) /* RLI */
      return 1;
    if (c == 0xEF && c1 >= 0xAC && c1 <= 0xBB) /* U+FB00..U+FEFF forms */
      return 1;
    if (c == 0xF0 && (c1 == 0x90 || c1 == 0x9E)) /* U+10xxx, U+1Exxx */
      return 1;
  }
  return 0;
}

/* Direction of a single-level piece of text: that of its first strong
 * character. */
static int piece_is_rtl(const char *s, size_t len) {
  if (!may_be_rtl(s, len))
    return 0;
  uint8_t small[256], para = 0;
  uint8_t *levels = len <= sizeof small ? small : ui_mem_malloc(len);
  if (levels == NULL)
    return 0;
  if (text_bidi_levels(s, len, -1, levels, &para) != TEXT_OK)
    para = 0;
  if (levels != small)
    ui_mem_free(levels);
  return para & 1;
}

static float m_advance(const char *s, size_t len, const style_computed *cs,
                       void *ud) {
  text_layout *tl = ud;
  text_font f = text_layout_font(cs, 1);
  return text_measure(tl->ts, s, len, &f, piece_is_rtl(s, len));
}

static layout_font_metrics m_metrics(const style_computed *cs, void *ud) {
  text_layout *tl = ud;
  text_font f = text_layout_font(cs, 1);
  text_metrics tm;
  layout_font_metrics m = {0.8f * f.size, 0.2f * f.size, 0};
  if (text_get_metrics(tl->ts, &f, &tm) == TEXT_OK) {
    m.ascent = tm.ascent;
    m.descent = tm.descent;
    m.line_gap = tm.line_gap;
  }
  return m;
}

static void m_breaks(const char *s, size_t len, uint8_t *out, void *ud) {
  (void)ud;
  if (text_line_breaks(s, len, out) != TEXT_OK)
    for (size_t i = 0; i < len; ++i)
      out[i] = 0;
}

static void m_bidi(const char *s, size_t len, int base, uint8_t *levels,
                   void *ud) {
  (void)ud;
  if (base == 0 && !may_be_rtl(s, len))
    return; /* layout filled in the base level */
  if (text_bidi_levels(s, len, base, levels, NULL) != TEXT_OK)
    for (size_t i = 0; i < len; ++i)
      levels[i] = (uint8_t)base;
}

void text_layout_measurer(text_layout *tl, layout_text_measurer *out) {
  out->advance = m_advance;
  out->metrics = m_metrics;
  out->userdata = tl;
  out->breaks = m_breaks;
  out->bidi = m_bidi;
}

text_status text_layout_prepare(text_layout *tl, const layout_engine *lay) {
  tl->status = TEXT_OK;
  const layout_text_run *runs;
  size_t n = layout_text_runs(lay, &runs);
  if (n == 0)
    return TEXT_OK;
  text_item *items = ui_mem_malloc(n * sizeof *items);
  text_font *fonts = ui_mem_malloc(n * sizeof *fonts);
  text_status st = TEXT_ERR_NOMEM;
  if (items != NULL && fonts != NULL) {
    for (size_t i = 0; i < n; ++i) {
      fonts[i] = text_layout_font(runs[i].style, tl->scale);
      items[i].utf8 = runs[i].text;
      items[i].len = runs[i].len;
      items[i].font = &fonts[i];
      items[i].rtl = runs[i].level & 1;
      items[i].x = runs[i].x * tl->scale; /* layout_paint's conversion */
    }
    st = text_prepare(tl->ts, items, n);
  }
  ui_mem_free(items);
  ui_mem_free(fonts);
  return st;
}

static void decoration(dl_list *list, const layout_text_run *run, float size,
                       float y, dl_color color) {
  float t = fmaxf(1.0f, roundf(size / 16.0f));
  dl_fill_rect(list, dl_make_rect(run->x, roundf(y), run->width, t), color);
}

/* The size to draw glyphs at for a transform that enlarges by s: one of a
 * few, so that a growing text does not need new ones for every frame. */
static float glyph_scale(float s) {
  static const float sizes[] = {1, 1.25f, 1.5f, 2, 3, 4, 6, 8};
  size_t i = 0;
  while (i + 1 < sizeof sizes / sizeof sizes[0] && sizes[i] < s * 0.999f)
    ++i;
  return sizes[i];
}

void text_layout_paint(dl_list *list, const layout_text_run *run,
                       dl_color color, void *ud) {
  text_layout *tl = ud;
  const style_computed *cs = run->style;
  text_font f = text_layout_font(cs, tl->scale);
  if (run->len > 0) {
    /* enlarged by a transform: larger glyphs, scaled back down to fit */
    float k = glyph_scale(dl_scale(list));
    dl_matrix down = {1 / k, 0, 0, 1 / k, 0, 0};
    text_font g = text_layout_font(cs, tl->scale * k);
    if (k > 1)
      dl_push_transform(list, down);
    text_status st = text_draw(tl->ts, list, run->text, run->len, &g,
                               run->level & 1, run->x * k, run->baseline * k,
                               color);
    if (k > 1)
      dl_pop_transform(list);
    if (st != TEXT_OK && tl->status == TEXT_OK)
      tl->status = st;
  }
  uint8_t d = cs->text_decoration;
  if (d == 0 || run->width <= 0)
    return;
  /* positions from the run's own (already scaled) metrics */
  if (d & STYLE_DECORATION_UNDERLINE)
    decoration(list, run, f.size, run->baseline + run->descent * 0.4f,
               color);
  if (d & STYLE_DECORATION_OVERLINE)
    decoration(list, run, f.size, run->baseline - run->ascent, color);
  if (d & STYLE_DECORATION_LINE_THROUGH)
    decoration(list, run, f.size, run->baseline - run->ascent * 0.3f,
               color);
}
