/*
 * text_atlas.c - one square 8-bit coverage texture, filled by a shelf
 * packer: glyphs of similar height share a row ("shelf"), left to right.
 * Glyph sizes repeat a lot (one font size gives one height range), so
 * shelves waste little and allocation is O(shelves).
 */
#include "ui_mem.h"
#include "text_internal.h"

#include <stdlib.h>
#include <string.h>

#define PAD 1 /* empty texels between glyphs */

text_status atlas_init(atlas *a, uint32_t size) {
  memset(a, 0, sizeof *a);
  a->size = size;
  a->px = ui_mem_calloc((size_t)size * size, 1);
  return a->px ? TEXT_OK : TEXT_ERR_NOMEM;
}

void atlas_free(atlas *a) {
  ui_mem_free(a->px);
  ui_mem_free(a->shelves);
  memset(a, 0, sizeof *a);
}

static void mark(atlas *a, uint32_t y0, uint32_t y1) {
  if (!a->dirty) {
    a->dirty_y0 = y0;
    a->dirty_y1 = y1;
    a->dirty = 1;
    return;
  }
  if (y0 < a->dirty_y0)
    a->dirty_y0 = y0;
  if (y1 > a->dirty_y1)
    a->dirty_y1 = y1;
}

int atlas_alloc(atlas *a, uint32_t w, uint32_t h, uint32_t *x, uint32_t *y) {
  uint32_t pw = w + PAD, ph = h + PAD;
  if (pw > a->size || ph > a->size)
    return 0;
  /* Best fit: the lowest shelf that is tall enough without wasting more
   * than a third of its height. */
  shelf *best = NULL;
  for (uint32_t i = 0; i < a->nshelves; ++i) {
    shelf *s = &a->shelves[i];
    if (s->h >= ph && s->h * 2 <= ph * 3 && s->x + pw <= a->size &&
        (best == NULL || s->h < best->h))
      best = s;
  }
  if (best == NULL) {
    uint32_t sh = (ph + 3) & ~3u; /* round up so near sizes share */
    if (sh > a->size - a->bottom) {
      sh = ph;
      if (sh > a->size - a->bottom)
        return 0;
    }
    if (a->nshelves == a->capshelves) {
      uint32_t cap = a->capshelves ? a->capshelves * 2 : 32;
      shelf *p = ui_mem_realloc(a->shelves, cap * sizeof *p);
      if (p == NULL)
        return 0;
      a->shelves = p;
      a->capshelves = cap;
    }
    best = &a->shelves[a->nshelves++];
    best->y = a->bottom;
    best->h = sh;
    best->x = 0;
    a->bottom += sh;
  }
  *x = best->x;
  *y = best->y;
  best->x += pw;
  return 1;
}

void atlas_write(atlas *a, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                 const uint8_t *src, int pitch) {
  for (uint32_t r = 0; r < h; ++r) {
    const uint8_t *row = pitch >= 0 ? src + (size_t)r * (size_t)pitch
                                    : src + (size_t)(h - 1 - r) * (size_t)-pitch;
    memcpy(a->px + (size_t)(y + r) * a->size + x, row, w);
  }
  mark(a, y, y + h);
}

void atlas_reset(atlas *a) {
  if (a->bottom > 0) {
    memset(a->px, 0, (size_t)a->bottom * a->size);
    mark(a, 0, a->bottom);
  }
  a->nshelves = 0;
  a->bottom = 0;
  ++a->resets;
}
