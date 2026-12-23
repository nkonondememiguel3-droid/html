/*
 * text.c - shaping, caches, glyph rasterization and drawing.
 *
 * Shaping a run: decode UTF-8, pick a face per code point (marks and
 * joiners stay with their base, punctuation stays with the font around
 * it), split into segments of one face and one script, shape each with
 * HarfBuzz in font units, and emit the segments in visual order.
 *
 * Results are cached per (font chain, size, letter-spacing, direction,
 * text); layout measures the same words over and over.
 *
 * Glyph bitmaps are cached per (face, glyph, size, quarter-pixel phase)
 * in the atlas. text_prepare rasterizes a frame's missing glyphs in
 * parallel: every worker owns a FreeType library and its own faces over
 * the shared, read-only font bytes, since FreeType objects are not
 * thread-safe. Bitmaps are packed in a fixed order afterwards, so the
 * atlas is the same with or without a pool.
 */
#include "ui_mem.h"
#include "text_internal.h"
#include "ui_os.h"

#include FT_OUTLINE_H
#include <linebreak.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SHAPE_CACHE_MAX_GLYPHS (1u << 20)
#define SHAPE_CACHE_MAX_TEXT (8u << 20)

typedef struct raster_ctx {
  FT_Library lib;
  FT_Face *faces;
  uint32_t nfaces;
  int owns; /* 0 for the main context, which borrows the db's faces */
} raster_ctx;

typedef struct gentry {
  uint64_t key; /* 0 = empty slot */
  uint16_t x, y, w, h;
  int16_t left, top;
} gentry;

typedef struct sentry {
  uint64_t hash;
  uint32_t chain, size_bits, ls_bits, rtl;
  uint32_t text_off, text_len, glyph_off, glyph_count;
  float width;
} sentry;

struct text_system {
  FT_Library lib;
  font_db db;
  atlas at;
  conc_pool *pool;
  raster_ctx *ctx;
  uint32_t nctx;
  hb_buffer_t *buf;

  gentry *gmap;
  uint32_t gcap, gcount;

  sentry *sent;
  uint32_t nsent;
  size_t capsent;
  uint32_t *smap; /* entry index + 1 */
  uint32_t scap;
  char *stext;
  size_t ntext, captext;
  text_glyph *sglyphs;
  size_t nglyphs, capglyphs;

  /* scratch for one run */
  uint32_t *cp, *cpoff, *cpface;
  hb_script_t *cpscript;
  size_t capcp;
  text_glyph *tmp;
  size_t ntmp, captmp;

  /* fast path for repeated font lookups */
  char last_families[256];
  uint16_t last_weight;
  uint8_t last_italic;
  uint32_t last_chain;
  int has_last;

  text_stats stats;
  int start_over; /* empty the atlas before the next frame */
};

/* --- process-wide setup ------------------------------------------------- */

static void global_init(void) {
  init_linebreak();
  /* HarfBuzz builds these tables on first use and frees them at exit. */
  hb_language_get_default();
  hb_unicode_funcs_get_default();
  hb_font_t *font = hb_font_create(hb_face_get_empty());
  hb_buffer_t *buf = hb_buffer_create();
  hb_buffer_add_utf8(buf, "a", 1, 0, 1);
  hb_buffer_guess_segment_properties(buf);
  hb_shape(font, buf, NULL, 0);
  hb_buffer_destroy(buf);
  hb_font_destroy(font);
}

void text_global_init(void) {
  static os_lock lock; /* zeroed: ready */
  static int done;
  os_lock_acquire(&lock);
  if (!done)
    global_init();
  done = 1;
  os_lock_release(&lock);
}

/* --- small helpers ------------------------------------------------------ */

static int grow_bytes(void **p, size_t *cap, size_t need, size_t elem) {
  if (need <= *cap)
    return 1;
  size_t c = *cap ? *cap * 2 : 64;
  while (c < need)
    c *= 2;
  void *q = ui_mem_realloc(*p, c * elem);
  if (q == NULL)
    return 0;
  *p = q;
  *cap = c;
  return 1;
}

static uint32_t float_bits(float f) {
  uint32_t u;
  memcpy(&u, &f, sizeof u);
  return u;
}

static uint64_t fnv(uint64_t h, const void *data, size_t n) {
  const unsigned char *p = data;
  for (size_t i = 0; i < n; ++i)
    h = (h ^ p[i]) * 1099511628211ull;
  return h;
}

/* --- create / destroy --------------------------------------------------- */

static void ctx_free(raster_ctx *c) {
  if (c->owns) {
    for (uint32_t i = 0; i < c->nfaces; ++i)
      if (c->faces[i])
        FT_Done_Face(c->faces[i]);
    if (c->lib)
      FT_Done_FreeType(c->lib);
  }
  ui_mem_free(c->faces);
  memset(c, 0, sizeof *c);
}

text_status text_create(const text_options *options, text_system **out) {
  if (out == NULL)
    return TEXT_ERR_INVALID_ARG;
  *out = NULL;
  text_options o;
  memset(&o, 0, sizeof o);
  if (options != NULL)
    o = *options;
  if (o.atlas_size == 0)
    o.atlas_size = 2048;
  if (o.atlas_size < 64 || o.atlas_size > 8192)
    return TEXT_ERR_INVALID_ARG;
  text_global_init();

  text_system *ts = ui_mem_calloc(1, sizeof *ts);
  if (ts == NULL)
    return TEXT_ERR_NOMEM;
  text_status st = TEXT_ERR_NOMEM;
  ts->pool = o.pool;
  if (FT_Init_FreeType(&ts->lib) != 0)
    goto fail;
  if ((st = fonts_init(&ts->db, ts->lib, o.use_system_fonts)) != TEXT_OK ||
      (st = atlas_init(&ts->at, o.atlas_size)) != TEXT_OK)
    goto fail;
  st = TEXT_ERR_NOMEM;
  ts->buf = hb_buffer_create();
  if (!hb_buffer_allocation_successful(ts->buf))
    goto fail;
  ts->nctx = 1 + (o.pool ? conc_pool_threads(o.pool) : 0);
  ts->ctx = ui_mem_calloc(ts->nctx, sizeof *ts->ctx);
  if (ts->ctx == NULL)
    goto fail;
  ts->ctx[0].lib = ts->lib;
  for (uint32_t i = 1; i < ts->nctx; ++i) {
    ts->ctx[i].owns = 1;
    if (FT_Init_FreeType(&ts->ctx[i].lib) != 0)
      goto fail;
  }
  *out = ts;
  return TEXT_OK;
fail:
  text_destroy(ts);
  return st;
}

void text_destroy(text_system *ts) {
  if (ts == NULL)
    return;
  for (uint32_t i = 0; ts->ctx && i < ts->nctx; ++i)
    ctx_free(&ts->ctx[i]);
  ui_mem_free(ts->ctx);
  fonts_free(&ts->db);
  atlas_free(&ts->at);
  hb_buffer_destroy(ts->buf);
  if (ts->lib)
    FT_Done_FreeType(ts->lib);
  ui_mem_free(ts->gmap);
  ui_mem_free(ts->sent);
  ui_mem_free(ts->smap);
  ui_mem_free(ts->stext);
  ui_mem_free(ts->sglyphs);
  ui_mem_free(ts->cp);
  ui_mem_free(ts->cpoff);
  ui_mem_free(ts->cpface);
  ui_mem_free(ts->cpscript);
  ui_mem_free(ts->tmp);
  ui_mem_free(ts);
}

static void shape_cache_clear(text_system *ts);

text_status text_add_font_file(text_system *ts, const char *path) {
  if (ts == NULL || path == NULL)
    return TEXT_ERR_INVALID_ARG;
  text_status st = fonts_add_file(&ts->db, ts->lib, path, 1);
  /* names looked up before may now lead elsewhere */
  ts->has_last = 0;
  shape_cache_clear(ts);
  fonts_forget_chains(&ts->db);
  return st;
}

const char *text_face_info(const text_system *ts, uint32_t face,
                           uint16_t *weight, int *italic) {
  if (ts == NULL || face >= ts->db.nfaces)
    return NULL;
  const face_rec *f = &ts->db.faces[face];
  if (weight)
    *weight = f->weight;
  if (italic)
    *italic = f->italic;
  return f->family;
}

/* --- font lookup -------------------------------------------------------- */

static int valid_font(const text_font *f) {
  return f != NULL && isfinite(f->size) && f->size > 0 && f->size < 16384 &&
         isfinite(f->letter_spacing);
}

/* Chain index for a font, or UINT32_MAX when no font exists. */
static uint32_t chain_for(text_system *ts, const text_font *f) {
  uint16_t w = f->weight ? f->weight : 400;
  uint8_t it = f->italic != 0;
  /* (by content: another list may come to be at the same address) */
  const char *families = f->families ? f->families : "";
  if (ts->has_last && ts->last_weight == w && ts->last_italic == it &&
      strcmp(ts->last_families, families) == 0)
    return ts->last_chain;
  const chain *c = fonts_chain(&ts->db, ts->lib, families, w, it);
  uint32_t idx = c ? (uint32_t)(c - ts->db.chains) : UINT32_MAX;
  size_t len = strlen(families);
  ts->has_last = len < sizeof ts->last_families;
  if (ts->has_last)
    memcpy(ts->last_families, families, len + 1);
  ts->last_weight = w;
  ts->last_italic = it;
  ts->last_chain = idx;
  return idx;
}

text_status text_get_metrics(text_system *ts, const text_font *font,
                             text_metrics *out) {
  if (ts == NULL || out == NULL || !valid_font(font))
    return TEXT_ERR_INVALID_ARG;
  uint32_t c = chain_for(ts, font);
  if (c == UINT32_MAX)
    return TEXT_ERR_NO_FONT;
  const face_rec *f = &ts->db.faces[ts->db.chains[c].faces[0]];
  float s = font->size / (float)f->upem;
  out->ascent = f->ascent * s;
  out->descent = f->descent * s;
  out->line_gap = f->line_gap * s;
  return TEXT_OK;
}

/* --- shaping ------------------------------------------------------------ */

static int extends_cluster(uint32_t cp) {
  if (cp == 0x200C || cp == 0x200D || (cp >= 0xFE00 && cp <= 0xFE0F) ||
      (cp >= 0xE0100 && cp <= 0xE01EF) || (cp >= 0x1F3FB && cp <= 0x1F3FF))
    return 1;
  hb_unicode_general_category_t gc =
      hb_unicode_general_category(hb_unicode_funcs_get_default(), cp);
  return gc == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK ||
         gc == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK ||
         gc == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK;
}

static int weak_script(hb_script_t s) {
  return s == HB_SCRIPT_COMMON || s == HB_SCRIPT_INHERITED ||
         s == HB_SCRIPT_UNKNOWN;
}

/* Shapes into ts->tmp (visual order). */
static text_status shape_uncached(text_system *ts, const char *utf8,
                                  size_t len, const text_font *font, int rtl,
                                  uint32_t chain_idx, float *width) {
  ts->ntmp = 0;
  *width = 0;
  if (len > ts->capcp) {
    /* four arrays of one capacity, which counts once all of them have it */
    size_t caps[4] = {ts->capcp, ts->capcp, ts->capcp, ts->capcp};
    if (!grow_bytes((void **)&ts->cp, &caps[0], len, sizeof *ts->cp) ||
        !grow_bytes((void **)&ts->cpoff, &caps[1], len, sizeof *ts->cpoff) ||
        !grow_bytes((void **)&ts->cpface, &caps[2], len, sizeof *ts->cpface) ||
        !grow_bytes((void **)&ts->cpscript, &caps[3], len,
                    sizeof *ts->cpscript))
      return TEXT_ERR_NOMEM;
    ts->capcp = caps[0];
  }

  hb_unicode_funcs_t *uf = hb_unicode_funcs_get_default();
  uint16_t weight = font->weight ? font->weight : 400;
  int italic = font->italic != 0;
  size_t n = 0;
  for (size_t i = 0; i < len;) {
    ts->cpoff[n] = (uint32_t)i;
    ts->cp[n] = utf8_next(utf8, len, &i);
    ++n;
  }
  /* faces; spaces always from the first font, as layout, which measures
   * them apart from the words, expects */
  for (size_t k = 0; k < n; ++k) {
    uint32_t cp = ts->cp[k];
    hb_script_t s = hb_unicode_script(uf, cp);
    ts->cpscript[k] = s;
    if (k > 0 && extends_cluster(cp)) {
      ts->cpface[k] = ts->cpface[k - 1];
    } else if (k > 0 && weak_script(s) && cp != ' ' &&
               fonts_has_glyph(&ts->db.faces[ts->cpface[k - 1]], cp)) {
      ts->cpface[k] = ts->cpface[k - 1];
    } else {
      ts->cpface[k] = fonts_face_for(&ts->db, ts->lib,
                                     &ts->db.chains[chain_idx], cp, weight,
                                     italic);
    }
  }
  /* scripts: weak characters take the script before them, or after */
  hb_script_t cur = HB_SCRIPT_COMMON;
  for (size_t k = 0; k < n; ++k) {
    if (!weak_script(ts->cpscript[k])) {
      cur = ts->cpscript[k];
      break;
    }
  }
  for (size_t k = 0; k < n; ++k) {
    if (weak_script(ts->cpscript[k]))
      ts->cpscript[k] = cur;
    else
      cur = ts->cpscript[k];
  }

  /* segments in logical order; glyphs appended per segment */
  size_t nseg_max = n ? n : 1;
  size_t *seg_from = ui_mem_malloc(nseg_max * 2 * sizeof *seg_from);
  if (seg_from == NULL)
    return TEXT_ERR_NOMEM;
  size_t *seg_glyphs = seg_from + nseg_max;
  size_t nseg = 0;
  text_status st = TEXT_OK;
  for (size_t a = 0; a < n;) {
    size_t b = a + 1;
    while (b < n && ts->cpface[b] == ts->cpface[a] &&
           ts->cpscript[b] == ts->cpscript[a])
      ++b;
    const face_rec *f = &ts->db.faces[ts->cpface[a]];
    hb_buffer_clear_contents(ts->buf);
    hb_buffer_set_content_type(ts->buf, HB_BUFFER_CONTENT_TYPE_UNICODE);
    for (size_t k = a; k < b; ++k)
      hb_buffer_add(ts->buf, ts->cp[k], ts->cpoff[k]);
    hb_buffer_set_direction(ts->buf,
                            rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_set_script(ts->buf, ts->cpscript[a]);
    hb_buffer_set_language(ts->buf, hb_language_get_default());
    hb_shape(f->hb, ts->buf, NULL, 0);
    unsigned gn = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(ts->buf, &gn);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(ts->buf, NULL);
    if (!grow_bytes((void **)&ts->tmp, &ts->captmp, ts->ntmp + gn,
                    sizeof *ts->tmp)) {
      st = TEXT_ERR_NOMEM;
      break;
    }
    float scale = font->size / (float)f->upem;
    seg_from[nseg] = ts->ntmp;
    seg_glyphs[nseg] = gn;
    ++nseg;
    for (unsigned g = 0; g < gn; ++g) {
      text_glyph *o2 = &ts->tmp[ts->ntmp++];
      o2->face = ts->cpface[a];
      o2->glyph = info[g].codepoint;
      o2->cluster = info[g].cluster;
      o2->x_advance = (float)pos[g].x_advance * scale;
      o2->x_offset = (float)pos[g].x_offset * scale;
      o2->y_offset = (float)pos[g].y_offset * scale;
    }
    a = b;
  }
  if (st == TEXT_OK && rtl && nseg > 1) {
    /* Visual order: right-to-left runs put the last segment first. */
    text_glyph *copy = ui_mem_malloc(ts->ntmp * sizeof *copy);
    if (copy == NULL) {
      st = TEXT_ERR_NOMEM;
    } else {
      size_t at = 0;
      for (size_t s = nseg; s-- > 0;) {
        memcpy(copy + at, ts->tmp + seg_from[s],
               seg_glyphs[s] * sizeof *copy);
        at += seg_glyphs[s];
      }
      memcpy(ts->tmp, copy, ts->ntmp * sizeof *copy);
      ui_mem_free(copy);
    }
  }
  ui_mem_free(seg_from);
  if (st != TEXT_OK)
    return st;
  /* letter-spacing after each cluster (grapheme), then the total */
  float total = 0;
  for (size_t g = 0; g < ts->ntmp; ++g) {
    if (font->letter_spacing != 0 &&
        (g + 1 == ts->ntmp || ts->tmp[g + 1].cluster != ts->tmp[g].cluster))
      ts->tmp[g].x_advance += font->letter_spacing;
    total += ts->tmp[g].x_advance;
  }
  *width = total;
  ++ts->stats.shape_calls;
  return TEXT_OK;
}

static void shape_cache_clear(text_system *ts) {
  ts->nsent = 0;
  ts->ntext = 0;
  ts->nglyphs = 0;
  if (ts->smap)
    memset(ts->smap, 0, ts->scap * sizeof *ts->smap);
}

static int smap_insert(text_system *ts, uint64_t hash, uint32_t idx) {
  if ((ts->nsent + 1) * 2 > ts->scap) {
    uint32_t cap = ts->scap ? ts->scap * 2 : 1024;
    uint32_t *m = ui_mem_calloc(cap, sizeof *m);
    if (m == NULL)
      return 0;
    ui_mem_free(ts->smap);
    ts->smap = m;
    ts->scap = cap;
    for (uint32_t e = 0; e < ts->nsent; ++e) {
      if (e == idx)
        continue;
      uint32_t i = (uint32_t)ts->sent[e].hash & (cap - 1);
      while (m[i])
        i = (i + 1) & (cap - 1);
      m[i] = e + 1;
    }
  }
  uint32_t i = (uint32_t)hash & (ts->scap - 1);
  while (ts->smap[i])
    i = (i + 1) & (ts->scap - 1);
  ts->smap[i] = idx + 1;
  return 1;
}

text_status text_shape(text_system *ts, const char *utf8, size_t len,
                       const text_font *font, int rtl,
                       const text_glyph **glyphs, size_t *count,
                       float *width) {
  if (glyphs)
    *glyphs = NULL;
  if (count)
    *count = 0;
  if (width)
    *width = 0;
  if (ts == NULL || (utf8 == NULL && len > 0) || !valid_font(font) ||
      glyphs == NULL || count == NULL || width == NULL ||
      len > UINT32_MAX / 2)
    return TEXT_ERR_INVALID_ARG;
  uint32_t c = chain_for(ts, font);
  if (c == UINT32_MAX)
    return TEXT_ERR_NO_FONT;
  if (len == 0)
    return TEXT_OK;
  uint32_t key[4] = {c, float_bits(font->size),
                     float_bits(font->letter_spacing), rtl != 0};
  uint64_t h = fnv(fnv(1469598103934665603ull, key, sizeof key), utf8, len);
  if (ts->scap) {
    for (uint32_t i = (uint32_t)h & (ts->scap - 1); ts->smap[i];
         i = (i + 1) & (ts->scap - 1)) {
      const sentry *e = &ts->sent[ts->smap[i] - 1];
      if (e->hash == h && e->chain == key[0] && e->size_bits == key[1] &&
          e->ls_bits == key[2] && e->rtl == key[3] && e->text_len == len &&
          memcmp(ts->stext + e->text_off, utf8, len) == 0) {
        ++ts->stats.shape_cache_hits;
        *glyphs = ts->sglyphs + e->glyph_off;
        *count = e->glyph_count;
        *width = e->width;
        return TEXT_OK;
      }
    }
  }
  float w;
  text_status st = shape_uncached(ts, utf8, len, font, rtl, c, &w);
  if (st != TEXT_OK)
    return st;
  if (ts->nglyphs + ts->ntmp > SHAPE_CACHE_MAX_GLYPHS ||
      ts->ntext + len > SHAPE_CACHE_MAX_TEXT)
    shape_cache_clear(ts);
  if (!grow_bytes((void **)&ts->sglyphs, &ts->capglyphs,
                  ts->nglyphs + ts->ntmp, sizeof *ts->sglyphs) ||
      !grow_bytes((void **)&ts->stext, &ts->captext, ts->ntext + len, 1) ||
      !grow_bytes((void **)&ts->sent, &ts->capsent, ts->nsent + 1,
                  sizeof *ts->sent) ||
      !smap_insert(ts, h, ts->nsent)) {
    /* Not cached (out of memory): the scratch result is still valid. */
    *glyphs = ts->tmp;
    *count = ts->ntmp;
    *width = w;
    return TEXT_OK;
  }
  sentry *e = &ts->sent[ts->nsent++];
  e->hash = h;
  e->chain = key[0];
  e->size_bits = key[1];
  e->ls_bits = key[2];
  e->rtl = key[3];
  e->text_off = (uint32_t)ts->ntext;
  e->text_len = (uint32_t)len;
  e->glyph_off = (uint32_t)ts->nglyphs;
  e->glyph_count = (uint32_t)ts->ntmp;
  e->width = w;
  if (len > 0)
    memcpy(ts->stext + ts->ntext, utf8, len);
  ts->ntext += len;
  if (ts->ntmp > 0)
    memcpy(ts->sglyphs + ts->nglyphs, ts->tmp, ts->ntmp * sizeof *ts->tmp);
  ts->nglyphs += ts->ntmp;
  *glyphs = ts->sglyphs + e->glyph_off;
  *count = e->glyph_count;
  *width = w;
  return TEXT_OK;
}

float text_measure(text_system *ts, const char *utf8, size_t len,
                   const text_font *font, int rtl) {
  const text_glyph *g;
  size_t n;
  float w;
  return text_shape(ts, utf8, len, font, rtl, &g, &n, &w) == TEXT_OK ? w : 0;
}

/* --- glyph cache -------------------------------------------------------- */

static uint64_t glyph_key(uint32_t face, uint32_t glyph, float size,
                          int phase) {
  uint64_t s64 = (uint64_t)lroundf(size * 64.0f) & 0x3FFFFFF;
  return (uint64_t)(face & 0xFFFFF) << 44 | (uint64_t)(glyph & 0xFFFF) << 28 |
         s64 << 2 | (uint64_t)phase;
}

static gentry *gmap_find(text_system *ts, uint64_t key) {
  if (ts->gcap == 0)
    return NULL;
  uint32_t mask = ts->gcap - 1;
  for (uint32_t i = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 40) & mask;;
       i = (i + 1) & mask) {
    if (ts->gmap[i].key == key)
      return &ts->gmap[i];
    if (ts->gmap[i].key == 0)
      return NULL;
  }
}

static gentry *gmap_insert(text_system *ts, uint64_t key) {
  if ((ts->gcount + 1) * 2 > ts->gcap) {
    uint32_t cap = ts->gcap ? ts->gcap * 2 : 1024;
    gentry *m = ui_mem_calloc(cap, sizeof *m);
    if (m == NULL)
      return NULL;
    for (uint32_t i = 0; i < ts->gcap; ++i) {
      if (ts->gmap[i].key == 0)
        continue;
      uint32_t j =
          (uint32_t)(ts->gmap[i].key * 0x9E3779B97F4A7C15ull >> 40) & (cap - 1);
      while (m[j].key)
        j = (j + 1) & (cap - 1);
      m[j] = ts->gmap[i];
    }
    ui_mem_free(ts->gmap);
    ts->gmap = m;
    ts->gcap = cap;
  }
  uint32_t mask = ts->gcap - 1;
  uint32_t i = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 40) & mask;
  while (ts->gmap[i].key != 0 && ts->gmap[i].key != key)
    i = (i + 1) & mask;
  if (ts->gmap[i].key == 0) {
    ++ts->gcount;
    memset(&ts->gmap[i], 0, sizeof ts->gmap[i]);
    ts->gmap[i].key = key;
  }
  return &ts->gmap[i];
}

static void glyphs_clear(text_system *ts) {
  if (ts->gmap)
    memset(ts->gmap, 0, ts->gcap * sizeof *ts->gmap);
  ts->gcount = 0;
  atlas_reset(&ts->at);
}

/* --- rasterizing -------------------------------------------------------- */

typedef struct bitmap {
  uint64_t key;
  uint8_t *px; /* tight rows, NULL when empty */
  uint16_t w, h;
  int16_t left, top;
  int ok;
} bitmap;

static FT_Face ctx_face(raster_ctx *c, const font_db *db, uint32_t face) {
  if (!c->owns)
    return db->faces[face].ft;
  if (face >= c->nfaces) {
    FT_Face *p = ui_mem_realloc(c->faces, db->nfaces * sizeof *p);
    if (p == NULL)
      return NULL;
    memset(p + c->nfaces, 0, (db->nfaces - c->nfaces) * sizeof *p);
    c->faces = p;
    c->nfaces = db->nfaces;
  }
  if (c->faces[face] == NULL) {
    const face_rec *f = &db->faces[face];
    unsigned size = 0;
    const char *data = hb_blob_get_data(db->files[f->file].blob, &size);
    if (FT_New_Memory_Face(c->lib, (const FT_Byte *)data, (FT_Long)size,
                           f->index, &c->faces[face]) != 0)
      c->faces[face] = NULL;
  }
  return c->faces[face];
}

static void raster(raster_ctx *c, const font_db *db, bitmap *b) {
  uint32_t face = (uint32_t)(b->key >> 44);
  uint32_t glyph = (uint32_t)(b->key >> 28) & 0xFFFF;
  FT_F26Dot6 size64 = (FT_F26Dot6)((b->key >> 2) & 0x3FFFFFF);
  int phase = (int)(b->key & 3);
  b->px = NULL;
  b->w = b->h = 0;
  b->left = b->top = 0;
  b->ok = 1;
  FT_Face ft = ctx_face(c, db, face);
  if (ft == NULL || FT_Set_Char_Size(ft, 0, size64, 72, 72) != 0 ||
      FT_Load_Glyph(ft, glyph, FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP) != 0 ||
      ft->glyph->format != FT_GLYPH_FORMAT_OUTLINE)
    return; /* nothing to draw; cached as empty */
  FT_Outline_Translate(&ft->glyph->outline, phase * 16, 0);
  FT_BBox box; /* too large to be kept: do not make it at all */
  FT_Outline_Get_CBox(&ft->glyph->outline, &box);
  if (box.xMax - box.xMin > 4000 * 64 || box.yMax - box.yMin > 4000 * 64)
    return;
  if (FT_Render_Glyph(ft->glyph, FT_RENDER_MODE_NORMAL) != 0)
    return;
  const FT_Bitmap *bm = &ft->glyph->bitmap;
  if (bm->width == 0 || bm->rows == 0 || bm->width > 4000 || bm->rows > 4000)
    return;
  b->px = ui_mem_malloc((size_t)bm->width * bm->rows);
  if (b->px == NULL) {
    b->ok = 0;
    return;
  }
  for (unsigned r = 0; r < bm->rows; ++r) {
    const uint8_t *row = bm->pitch >= 0
                             ? bm->buffer + (size_t)r * (size_t)bm->pitch
                             : bm->buffer + (size_t)(bm->rows - 1 - r) *
                                                (size_t)-bm->pitch;
    memcpy(b->px + (size_t)r * bm->width, row, bm->width);
  }
  b->w = (uint16_t)bm->width;
  b->h = (uint16_t)bm->rows;
  b->left = (int16_t)ft->glyph->bitmap_left;
  b->top = (int16_t)ft->glyph->bitmap_top;
}

/* Puts a rasterized glyph into the atlas and the cache. 0 = no room. */
static int store(text_system *ts, const bitmap *b) {
  uint32_t x = 0, y = 0;
  if (b->w > 0 && !atlas_alloc(&ts->at, b->w, b->h, &x, &y))
    return 0;
  gentry *e = gmap_insert(ts, b->key);
  if (e == NULL)
    return 0;
  if (b->w > 0)
    atlas_write(&ts->at, x, y, b->w, b->h, b->px, b->w);
  e->x = (uint16_t)x;
  e->y = (uint16_t)y;
  e->w = b->w;
  e->h = b->h;
  e->left = b->left;
  e->top = b->top;
  return 1;
}

/* --- drawing ------------------------------------------------------------ */

/* Pixel column and quarter-pixel phase of a pen position. */
static void snap(float gx, float *px, int *phase) {
  float f = floorf(gx);
  int p = (int)lroundf((gx - f) * 4.0f);
  if (p == 4) {
    f += 1;
    p = 0;
  }
  *px = f;
  *phase = p;
}

text_status text_draw(text_system *ts, dl_list *list, const char *utf8,
                      size_t len, const text_font *font, int rtl, float x,
                      float baseline, dl_color color) {
  if (list == NULL || !isfinite(x) || !isfinite(baseline))
    return TEXT_ERR_INVALID_ARG;
  const text_glyph *g;
  size_t n;
  float w;
  text_status st = text_shape(ts, utf8, len, font, rtl, &g, &n, &w);
  if (st != TEXT_OK)
    return st;
  float by = roundf(baseline), pen = x;
  for (size_t i = 0; i < n; ++i) {
    float px;
    int phase;
    snap(pen + g[i].x_offset, &px, &phase);
    uint64_t key = glyph_key(g[i].face, g[i].glyph, font->size, phase);
    gentry *e = gmap_find(ts, key);
    if (e == NULL) {
      bitmap b = {key, NULL, 0, 0, 0, 0, 0};
      raster(&ts->ctx[0], &ts->db, &b);
      int ok = b.ok && store(ts, &b);
      ui_mem_free(b.px);
      if (!ok) {
        st = b.ok ? TEXT_ERR_ATLAS_FULL : TEXT_ERR_NOMEM;
        ts->start_over |= b.ok;
        pen += g[i].x_advance;
        continue;
      }
      e = gmap_find(ts, key);
    }
    if (e != NULL && e->w > 0)
      dl_glyph(list,
               dl_make_rect(px + e->left, by - roundf(g[i].y_offset) - e->top,
                            e->w, e->h),
               dl_make_rect(e->x, e->y, e->w, e->h), color);
    pen += g[i].x_advance;
  }
  if (st == TEXT_OK && dl_error(list) == DL_ERR_NOMEM)
    st = TEXT_ERR_NOMEM;
  return st;
}

/* --- prepare ------------------------------------------------------------ */

typedef struct raster_job {
  text_system *ts;
  bitmap *bm;
  size_t grain;
} raster_job;

static void raster_range(size_t begin, size_t end, void *arg) {
  raster_job *j = arg;
  raster_ctx *c = &j->ts->ctx[begin / j->grain];
  for (size_t i = begin; i < end; ++i)
    raster(c, &j->ts->db, &j->bm[i]);
}

static int cmp_key(const void *a, const void *b) {
  uint64_t x = ((const bitmap *)a)->key, y = ((const bitmap *)b)->key;
  return x < y ? -1 : x > y;
}

static void raster_all(text_system *ts, bitmap *bm, size_t n) {
  if (ts->pool != NULL && ts->nctx > 1 && n >= 16) {
    raster_job j = {ts, bm, (n + ts->nctx - 1) / ts->nctx};
    conc_parallel_for(ts->pool, n, j.grain, raster_range, &j);
  } else {
    for (size_t i = 0; i < n; ++i)
      raster(&ts->ctx[0], &ts->db, &bm[i]);
  }
}

/* Adds key to a sorted-later list unless already listed (linear probe set
 * over the list). */
typedef struct keyset {
  uint64_t *slots;
  uint32_t cap;
} keyset;

static int keyset_add(keyset *s, uint64_t key) {
  uint32_t mask = s->cap - 1;
  uint32_t i = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 40) & mask;
  while (s->slots[i] != 0) {
    if (s->slots[i] == key)
      return 0;
    i = (i + 1) & mask;
  }
  s->slots[i] = key;
  return 1;
}

text_status text_prepare(text_system *ts, const text_item *items,
                         size_t count) {
  if (ts == NULL || (items == NULL && count > 0))
    return TEXT_ERR_INVALID_ARG;
  if (ts->start_over) { /* text_draw found no room for what it needed */
    glyphs_clear(ts);
    ts->start_over = 0;
  }
  /* 1. every glyph instance the items need, deduplicated */
  size_t total = 0;
  for (size_t i = 0; i < count; ++i)
    total += items[i].len * 2 + 8; /* generous: a shaper may split */
  keyset set = {NULL, 64};
  while (set.cap < total * 2 + 2)
    set.cap *= 2;
  set.slots = ui_mem_calloc(set.cap, sizeof *set.slots);
  bitmap *all = ui_mem_calloc(total ? total : 1, sizeof *all);
  if (set.slots == NULL || all == NULL) {
    ui_mem_free(set.slots);
    ui_mem_free(all);
    return TEXT_ERR_NOMEM;
  }
  size_t nall = 0, nmiss = 0;
  text_status st = TEXT_OK;
  for (size_t i = 0; i < count && st == TEXT_OK; ++i) {
    const text_glyph *g;
    size_t n;
    float w;
    st = text_shape(ts, items[i].utf8, items[i].len, items[i].font,
                    items[i].rtl, &g, &n, &w);
    if (st != TEXT_OK || !isfinite(items[i].x))
      break;
    float pen = items[i].x;
    for (size_t k = 0; k < n && nall < total; ++k) {
      float px;
      int phase;
      snap(pen + g[k].x_offset, &px, &phase);
      uint64_t key =
          glyph_key(g[k].face, g[k].glyph, items[i].font->size, phase);
      if (keyset_add(&set, key))
        all[nall++].key = key;
      pen += g[k].x_advance;
    }
  }
  ui_mem_free(set.slots);
  if (st != TEXT_OK) {
    ui_mem_free(all);
    return st;
  }
  /* 2. the missing ones first, at the front, sorted */
  for (size_t i = 0; i < nall; ++i)
    if (gmap_find(ts, all[i].key) == NULL) {
      bitmap t = all[nmiss];
      all[nmiss++] = all[i];
      all[i] = t;
    }
  if (nmiss == 0) {
    ui_mem_free(all);
    return TEXT_OK;
  }
  qsort(all, nmiss, sizeof *all, cmp_key);
  raster_all(ts, all, nmiss);
  size_t stored = 0;
  int full = 0;
  for (; stored < nmiss; ++stored) {
    if (!all[stored].ok)
      st = TEXT_ERR_NOMEM;
    else if (!store(ts, &all[stored])) {
      full = 1;
      break;
    }
  }
  if (full) {
    /* 3. no room: start over with exactly this frame's glyphs */
    glyphs_clear(ts);
    qsort(all + nmiss, nall - nmiss, sizeof *all, cmp_key);
    raster_all(ts, all + nmiss, nall - nmiss);
    qsort(all, nall, sizeof *all, cmp_key);
    for (size_t i = 0; i < nall; ++i)
      if (!all[i].ok)
        st = TEXT_ERR_NOMEM;
      else if (!store(ts, &all[i]))
        st = TEXT_ERR_ATLAS_FULL;
  }
  for (size_t i = 0; i < nall; ++i)
    ui_mem_free(all[i].px);
  ui_mem_free(all);
  return st;
}

/* --- atlas access, stats ------------------------------------------------ */

int text_atlas_dirty(const text_system *ts, const uint8_t **pixels,
                     uint32_t *width, uint32_t *height, uint32_t *y0,
                     uint32_t *y1) {
  if (ts == NULL)
    return 0;
  if (pixels)
    *pixels = ts->at.px;
  if (width)
    *width = ts->at.size;
  if (height)
    *height = ts->at.size;
  if (y0)
    *y0 = ts->at.dirty ? ts->at.dirty_y0 : 0;
  if (y1)
    *y1 = ts->at.dirty ? ts->at.dirty_y1 : 0;
  return ts->at.dirty;
}

void text_atlas_mark_clean(text_system *ts) {
  if (ts != NULL)
    ts->at.dirty = 0;
}

void text_get_stats(const text_system *ts, text_stats *out) {
  if (out == NULL)
    return;
  memset(out, 0, sizeof *out);
  if (ts == NULL)
    return;
  *out = ts->stats;
  out->faces_loaded = ts->db.nfaces;
  out->glyphs_cached = ts->gcount;
  out->atlas_resets = ts->at.resets;
  out->atlas_used_rows = ts->at.bottom;
}

const char *text_status_str(text_status status) {
  switch (status) {
  case TEXT_OK:
    return "ok";
  case TEXT_ERR_INVALID_ARG:
    return "invalid argument";
  case TEXT_ERR_NOMEM:
    return "out of memory";
  case TEXT_ERR_IO:
    return "cannot read file";
  case TEXT_ERR_FONT:
    return "not a usable font";
  case TEXT_ERR_NO_FONT:
    return "no font available";
  case TEXT_ERR_ATLAS_FULL:
    return "atlas full";
  }
  return "unknown error";
}
