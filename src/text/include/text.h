/*
 * text.h - fonts, shaping, bidi, line breaking and glyph drawing.
 *
 *   text_system *ts;
 *   text_options o = {0};
 *   o.use_system_fonts = 1;          // the installed fonts + fallback
 *   text_create(&o, &ts);
 *
 *   text_font f = {"Segoe UI, sans-serif", 16, 400, 0, 0};
 *   float w = text_measure(ts, "Hello", 5, &f, 0);
 *   text_draw(ts, list, "שלום", 8, &f, 1, x, baseline, color);
 *
 *   // once per frame, after painting:
 *   const uint8_t *px; uint32_t aw, ah, y0, y1;
 *   if (text_atlas_dirty(ts, &px, &aw, &ah, &y0, &y1)) {
 *     render_update_atlas(r, px, aw, ah, y0, y1);
 *     text_atlas_mark_clean(ts);
 *   }
 *
 * Text is UTF-8. Invalid sequences are drawn as U+FFFD. Shaping uses
 * HarfBuzz; each run is split by font (fallback through the family list,
 * then the system fallback fonts) and by script. Glyphs are rasterized
 * with FreeType into one 8-bit coverage atlas, at 1/4-pixel horizontal
 * positions; text_prepare can rasterize a whole frame's glyphs in
 * parallel on a conc pool.
 *
 * Threading: one text_system is used from one thread at a time
 * (text_prepare uses the pool internally).
 */
#ifndef UI_TEXT_H
#define UI_TEXT_H

#include "display_list.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum text_status {
  TEXT_OK = 0,
  TEXT_ERR_INVALID_ARG,
  TEXT_ERR_NOMEM,
  TEXT_ERR_IO,        /* file missing or unreadable */
  TEXT_ERR_FONT,      /* not a font FreeType can read */
  TEXT_ERR_NO_FONT,   /* no font available at all */
  TEXT_ERR_ATLAS_FULL /* a glyph did not fit; call text_prepare first */
} text_status;

struct conc_pool;

typedef struct text_options {
  int use_system_fonts;   /* 1: resolve families from the installed fonts */
  uint32_t atlas_size;    /* square atlas edge in px; 0 = 2048 */
  struct conc_pool *pool; /* optional: parallel shaping and rasterizing */
} text_options;

/* What layout knows about a font: a CSS font-family list and size. */
typedef struct text_font {
  const char *families; /* "Inter, Segoe UI, sans-serif"; NULL = default */
  float size;           /* px, > 0 */
  uint16_t weight;      /* 1..1000; 0 = 400 */
  uint8_t italic;       /* 1 for italic or oblique */
  float letter_spacing; /* px, added after every grapheme */
} text_font;

typedef struct text_metrics {
  float ascent;   /* px above the baseline, positive */
  float descent;  /* px below the baseline, positive */
  float line_gap; /* extra leading for line-height: normal */
} text_metrics;

typedef struct text_system text_system;

/* Builds HarfBuzz's process-wide tables (freed at exit). text_create
 * calls it; call it once at startup to keep those allocations out of
 * per-test leak checks. Thread-safe. */
void text_global_init(void);

/* options may be NULL for the defaults (no system fonts). */
text_status text_create(const text_options *options, text_system **out);
void text_destroy(text_system *ts); /* accepts NULL */

/* Registers every face in a font file (.ttf, .otf, .ttc). Registered
 * fonts are matched by their family name before system fonts and, in the
 * order added, serve as fallback. */
text_status text_add_font_file(text_system *ts, const char *path);

/* Metrics of the first available font of the family list. */
text_status text_get_metrics(text_system *ts, const text_font *font,
                             text_metrics *out);

/* Advance width of a run in px (letter-spacing included). Results are
 * cached per (font, text), so measuring the same words again is cheap. */
float text_measure(text_system *ts, const char *utf8, size_t len,
                   const text_font *font, int rtl);

/* --- shaping ------------------------------------------------------------ */

typedef struct text_glyph {
  uint32_t face;     /* internal face id */
  uint32_t glyph;    /* glyph index in that face */
  uint32_t cluster;  /* byte offset of the source text */
  float x_advance;   /* px */
  float x_offset, y_offset; /* px, y up */
} text_glyph;

/* Glyphs in visual (left to right) order. The array is owned by the
 * system and valid until the next text_* call. */
text_status text_shape(text_system *ts, const char *utf8, size_t len,
                       const text_font *font, int rtl,
                       const text_glyph **glyphs, size_t *count,
                       float *width);

/* Family name of a face (NULL for an unknown id), with its weight and
 * italic flag when the pointers are not NULL. */
const char *text_face_info(const text_system *ts, uint32_t face,
                           uint16_t *weight, int *italic);

/* --- bidi and line breaking (no text_system needed) --------------------- */

/* Embedding level of every byte (UAX #9). base: 0 = LTR, 1 = RTL,
 * -1 = from the first strong character. Writes the paragraph level to
 * *para_level if not NULL. Odd levels are right-to-left. */
text_status text_bidi_levels(const char *utf8, size_t len, int base,
                             uint8_t *levels, uint8_t *para_level);

/* Reorders `count` runs with the given levels into visual order
 * (UAX #9 rule L2): writes the logical index of each visual slot. */
void text_bidi_reorder(const uint8_t *levels, size_t count, uint32_t *order);

/* Line break opportunities (UAX #14): brk[i] = 1 if a line may break
 * before byte i, 2 if it must (after a hard line break). Continuation
 * bytes of a UTF-8 sequence get 0. */
text_status text_line_breaks(const char *utf8, size_t len, uint8_t *brk);

/* --- drawing ------------------------------------------------------------ */

typedef struct text_item {
  const char *utf8;
  size_t len;
  const text_font *font;
  int rtl;
  float x; /* only the fractional part matters (subpixel position) */
} text_item;

/* Shapes the items and rasterizes every glyph they need that is not in
 * the atlas yet, in parallel when a pool is set. If the atlas would
 * overflow it is cleared first and rebuilt with only these glyphs. Call
 * it with a frame's runs before drawing them. */
text_status text_prepare(text_system *ts, const text_item *items,
                         size_t count);

/* Appends glyph commands for the run with its left edge at x and its
 * baseline at `baseline` (physical px). Rasterizes glyphs missing from
 * the atlas; TEXT_ERR_ATLAS_FULL means some were skipped (the next
 * text_prepare then empties the atlas, so draw the frame again). */
text_status text_draw(text_system *ts, dl_list *list, const char *utf8,
                      size_t len, const text_font *font, int rtl, float x,
                      float baseline, dl_color color);

/* Reports whether the atlas changed since the last mark_clean, with the
 * changed rows [y0, y1). The pixels stay owned by the system. */
int text_atlas_dirty(const text_system *ts, const uint8_t **pixels,
                     uint32_t *width, uint32_t *height, uint32_t *y0,
                     uint32_t *y1);
void text_atlas_mark_clean(text_system *ts);

typedef struct text_stats {
  uint32_t faces_loaded;
  uint32_t glyphs_cached;
  uint32_t atlas_resets;
  uint32_t atlas_used_rows; /* how far the shelf packer has filled */
  uint64_t shape_calls, shape_cache_hits;
} text_stats;
void text_get_stats(const text_system *ts, text_stats *out);

const char *text_status_str(text_status status);

#ifdef __cplusplus
}
#endif

#endif /* UI_TEXT_H */
