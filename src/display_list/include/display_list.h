/*
 * display_list.h - a flat list of drawing commands.
 *
 * Layout produces a display list; the renderer draws it. Neither side knows
 * about the other, and the list has no GPU or OS dependency, so it can be
 * built and inspected in tests.
 *
 * Coordinates are physical pixels, origin top-left, y down. Colours are
 * 8-bit sRGB with straight (non-premultiplied) alpha, like CSS.
 *
 * Errors are sticky: after a failed call, dl_error() reports the first
 * failure and later commands are ignored until dl_reset(). Callers can
 * record a whole frame and check once.
 */
#ifndef DISPLAY_LIST_H
#define DISPLAY_LIST_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DL_MAX_CLIP_DEPTH 64

typedef enum dl_status {
  DL_OK = 0,
  DL_ERR_INVALID_ARG, /* NULL list, NaN/infinite or negative value */
  DL_ERR_NOMEM,
  DL_ERR_CLIP_UNDERFLOW, /* pop without a matching push */
  DL_ERR_CLIP_DEPTH,     /* more than DL_MAX_CLIP_DEPTH nested clips, or as
                            many transforms */
  DL_ERR_CLIP_UNBALANCED /* list ended with some still pushed, or the pops
                            are not in the reverse order of the pushes */
} dl_status;

typedef struct dl_rect {
  float x, y, w, h;
} dl_rect;

typedef struct dl_color {
  uint8_t r, g, b, a;
} dl_color;

/* Corner radii: top-left, top-right, bottom-right, bottom-left; how far
 * each corner's quarter ellipse reaches along x, and along y. */
typedef struct dl_radii {
  float tl, tr, br, bl;
  float tl_y, tr_y, br_y, bl_y;
} dl_radii;

/* Takes (x, y) to (a x + c y + e, b x + d y + f), as CSS's matrix(). */
typedef struct dl_matrix {
  float a, b, c, d, e, f;
} dl_matrix;

/* Per-side widths, CSS order. */
typedef struct dl_edges {
  float top, right, bottom, left;
} dl_edges;

typedef enum dl_cmd_type {
  DL_CMD_FILL,      /* rect, radii, color */
  DL_CMD_BORDER,    /* rect (outer edge), widths, radii, color */
  DL_CMD_PUSH_CLIP, /* rect, radii */
  DL_CMD_POP_CLIP,
  DL_CMD_GLYPH, /* rect (destination), uv (atlas texels), color */
  DL_CMD_IMAGE, /* rect, radii, uv (image atlas texels), color (tint) */
  DL_CMD_SHADOW, /* rect, radii (of the box), shadow, color */
  DL_CMD_PUSH_TRANSFORM, /* matrix */
  DL_CMD_POP_TRANSFORM
} dl_cmd_type;

/* A CSS box-shadow: the box moved by dx, dy and grown by `spread` (an inset
 * one: shrunk), its edge blurred over `blur` pixels. */
typedef struct dl_shadow_shape {
  float dx, dy, blur, spread;
  uint8_t inset;
} dl_shadow_shape;

typedef struct dl_cmd {
  dl_cmd_type type;
  dl_rect rect;
  dl_radii radii;
  dl_edges widths;
  dl_color color;
  union {
    struct {
      dl_rect uv; /* glyphs, images: source rect in their atlas, in texels */
      int texture; /* images: DL_IMAGE_ATLAS, or one of the renderer's */
    };
    dl_shadow_shape shadow;
    dl_matrix matrix;
  };
} dl_cmd;

/* dl_texture's textures are 1 .. DL_TEXTURES. */
enum { DL_IMAGE_ATLAS = 0, DL_TEXTURES = 8 };

typedef struct dl_list dl_list;

dl_status dl_create(dl_list **out);
void dl_destroy(dl_list *list); /* accepts NULL */
/* Empties the list and clears the error; keeps the allocated capacity. */
void dl_reset(dl_list *list);

dl_status dl_fill_rect(dl_list *list, dl_rect rect, dl_color color);
dl_status dl_fill_rounded_rect(dl_list *list, dl_rect rect, dl_radii radii,
                               dl_color color);
/* A border drawn inside `rect`. Radii are the outer corner radii. */
dl_status dl_border(dl_list *list, dl_rect rect, dl_edges widths,
                    dl_radii radii, dl_color color);
/* Everything until the matching pop is clipped to `rect` (rounded by
 * `radii`), intersected with any enclosing clip. */
dl_status dl_push_clip(dl_list *list, dl_rect rect, dl_radii radii);
dl_status dl_pop_clip(dl_list *list);
/* Everything until the matching pop goes through `matrix` (and then through
 * the enclosing ones). Clips and transforms nest in each other. */
dl_status dl_push_transform(dl_list *list, dl_matrix matrix);
dl_status dl_pop_transform(dl_list *list);
/* How much the transforms in effect enlarge things, at most: 1 for none. */
float dl_scale(const dl_list *list);
/* A glyph: atlas texels `uv` tinted with `color`, drawn 1:1 at `rect`
 * (same size as uv), so positions should be whole pixels. */
dl_status dl_glyph(dl_list *list, dl_rect rect, dl_rect uv, dl_color color);
/* An image from the RGBA image atlas, its `uv` texels stretched over
 * `rect` (bilinear), rounded by `radii`, multiplied by `color` (white at
 * alpha a: opacity a / 255). */
dl_status dl_image(dl_list *list, dl_rect rect, dl_radii radii, dl_rect uv,
                   dl_color color);
/* The same from a texture of its own (render_update_texture): number 1 to
 * DL_TEXTURES. */
dl_status dl_texture(dl_list *list, dl_rect rect, dl_radii radii, int texture,
                     dl_rect uv, dl_color color);

/* The shadow of the box `rect` with these corner radii. An outer one is
 * drawn outside the box only, an inset one inside it only (then `rect` is
 * the padding box). */
dl_status dl_shadow(dl_list *list, dl_rect rect, dl_radii radii,
                    dl_shadow_shape shape, dl_color color);

/* First error since create/reset, or DL_ERR_CLIP_UNBALANCED if clips or
 * transforms are still open; DL_OK if the list is complete and valid. */
dl_status dl_error(const dl_list *list);

size_t dl_count(const dl_list *list);
const dl_cmd *dl_commands(const dl_list *list);

const char *dl_status_str(dl_status status);

static inline dl_rect dl_make_rect(float x, float y, float w, float h) {
  dl_rect r = {x, y, w, h};
  return r;
}
static inline dl_color dl_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  dl_color c = {r, g, b, a};
  return c;
}
static inline dl_radii dl_uniform_radii(float r) {
  dl_radii v = {r, r, r, r, r, r, r, r};
  return v;
}
/* First `inner`, then `outer`. */
static inline dl_matrix dl_matrix_mul(dl_matrix outer, dl_matrix inner) {
  dl_matrix m = {outer.a * inner.a + outer.c * inner.b,
                 outer.b * inner.a + outer.d * inner.b,
                 outer.a * inner.c + outer.c * inner.d,
                 outer.b * inner.c + outer.d * inner.d,
                 outer.a * inner.e + outer.c * inner.f + outer.e,
                 outer.b * inner.e + outer.d * inner.f + outer.f};
  return m;
}
static inline dl_edges dl_edges_init(float top, float right, float bottom,
                                     float left) {
  dl_edges e = {top, right, bottom, left};
  return e;
}
static inline dl_edges dl_uniform_edges(float w) {
  dl_edges e = {w, w, w, w};
  return e;
}

#ifdef __cplusplus
}
#endif

#endif /* DISPLAY_LIST_H */
