/*
 * dl_encode.h - turns a display list into flat, GPU-ready instances.
 *
 * Each instance is one quad that a single shader draws as a rounded box
 * (filled or bordered). What surrounds it, a transform and a rounded clip
 * rect, is a dl_state that neighbours share; so the whole list draws with
 * one instanced draw call and no scissor or pipeline changes.
 *
 * What the encoder does:
 * - intersects nested clips; a clip corner stays rounded when it is also a
 *   corner of the clip that rounded it, otherwise it becomes square
 * - brings clips into the space of transforms that only move and scale;
 *   where one turns or skews, the clips outside it become a state of their
 *   own, linked by dl_state.outer
 * - scales radii down when adjacent radii overlap (CSS Backgrounds 3 5.5)
 * - drops instances that are invisible: empty, transparent, fully clipped or
 *   outside the viewport
 * - turns a border wider than half its box into a filled box
 */
#ifndef DL_ENCODE_H
#define DL_ENCODE_H

#include "display_list.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A space to draw in: from its coordinates to the target's pixels and back
 * (a b c d of a dl_matrix, then e f), and a clip in it. Laid out as the
 * shaders' storage buffer has it. */
typedef struct dl_state {
  float m[4], inv[4];
  float move[2], inv_move[2];
  float clip[4];         /* x, y, w, h */
  float clip_radii[4];   /* tl, tr, br, bl along x */
  float clip_radii_y[4]; /* and along y */
  uint32_t outer; /* one more to clip by, or DL_NO_STATE */
  uint32_t pad[3];
} dl_state;
#define DL_NO_STATE UINT32_MAX

/* Vertex-input layout used by the renderer (88 bytes, tightly packed).
 * Glyph instances have uv[2] > 0 and sample the glyph atlas. Shadows have
 * uv[2] == 0 and uv[3] < 0 (-1 outer, -2 inset); `widths` then holds the
 * offset x, y, the spread and the blur's standard deviation. */
typedef struct dl_instance {
  float rect[4];       /* x, y, w, h */
  float radii[4];      /* tl, tr, br, bl along x (normalized) */
  float radii_y[4];    /* and along y */
  float widths[4];     /* top, right, bottom, left; all 0 = filled;
                          images: the first is the texture */
  uint32_t color;      /* R | G << 8 | B << 16 | A << 24 (sRGB, straight) */
  float uv[4];         /* glyphs: atlas x, y, w, h in texels; images: the
                          same in their texture with w negated; else 0 */
  uint32_t state;      /* index in dl_instances.states */
} dl_instance;

typedef struct dl_instances {
  dl_instance *data;
  size_t count, capacity;
  dl_state *states;
  size_t state_count, state_capacity;
} dl_instances;

/* Appends the instances for `list` (viewport w x h) to `out`. On error `out`
 * keeps what it had before the call. */
dl_status dl_encode(const dl_list *list, float viewport_w, float viewport_h,
                    dl_instances *out);

void dl_instances_clear(dl_instances *v); /* keeps capacity */
void dl_instances_free(dl_instances *v);

/* Exposed for tests: CSS radius normalization for a w x h box. */
dl_radii dl_normalize_radii(dl_radii r, float w, float h);

#ifdef __cplusplus
}
#endif

#endif /* DL_ENCODE_H */
