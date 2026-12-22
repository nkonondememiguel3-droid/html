/*
 * Pixel tests for display-list drawing, using the headless renderer: draw a
 * list, read the image back, and probe pixels. All tests also require a
 * clean validation log. They skip on machines without a Vulkan 1.3 GPU.
 */
#include "display_list.h"
#include "render.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 128
#define H 96

typedef struct {
  render *r;
  dl_list *list;
  int errors, warnings;
  char first[1024];
  uint8_t px[W * H * 4];
} fixture;

static void on_log(void *ud, render_log_level level, const char *msg) {
  fixture *f = ud;
  if (level == RENDER_LOG_INFO)
    return;
  if (level == RENDER_LOG_ERROR)
    ++f->errors;
  else
    ++f->warnings;
  if (f->first[0] == '\0')
    snprintf(f->first, sizeof f->first, "%s", msg);
}

static fixture *setup(void) {
  fixture *f = calloc(1, sizeof *f);
  UT_ASSERT_NOT_NULL(f);
  render_desc d = {0};
  d.headless_width = W;
  d.headless_height = H;
  d.enable_validation = 1;
  d.log = on_log;
  d.log_userdata = f;
  render_status st = render_create(&d, &f->r);
  if (st == RENDER_ERR_NO_VULKAN || st == RENDER_ERR_NO_DEVICE) {
    free(f);
    UT_SKIP("no Vulkan 1.3 device");
  }
  UT_ASSERT_MSG(st == RENDER_OK, "render_create: %s", render_status_str(st));
  render_stats s;
  render_get_stats(f->r, &s);
  UT_ASSERT_MSG(s.validation_enabled, "the validation layer is not installed");
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&f->list));
  return f;
}

static void teardown(fixture *f) {
  UT_ASSERT_MSG(f->errors == 0 && f->warnings == 0,
                "validation: %d errors, %d warnings; first: %s", f->errors,
                f->warnings, f->first);
  dl_destroy(f->list);
  render_destroy(f->r);
  free(f);
}

static const render_color white = {1, 1, 1, 1};

/* Draws f->list over `clear` and reads the pixels back. */
static void draw(fixture *f, render_color clear) {
  UT_ASSERT_EQ_INT(RENDER_OK, render_begin_frame(f->r, clear));
  render_status st = render_submit(f->r, f->list);
  UT_ASSERT_MSG(st == RENDER_OK, "submit: %s", render_status_str(st));
  UT_ASSERT_EQ_INT(RENDER_OK, render_end_frame(f->r));
  UT_ASSERT_EQ_INT(RENDER_OK, render_read_pixels(f->r, f->px, sizeof f->px));
}

static const uint8_t *at(const fixture *f, int x, int y) {
  return &f->px[(y * W + x) * 4];
}

#define ASSERT_PIXEL(f, x, y, R, G, B, A)                                      \
  do {                                                                         \
    const uint8_t *p_ = at((f), (x), (y));                                     \
    int ok_ = abs(p_[0] - (R)) <= 1 && abs(p_[1] - (G)) <= 1 &&                \
              abs(p_[2] - (B)) <= 1 && abs(p_[3] - (A)) <= 1;                  \
    UT_ASSERT_MSG(ok_, "pixel (%d,%d): expected %d,%d,%d,%d got %d,%d,%d,%d",  \
                  (x), (y), (R), (G), (B), (A), p_[0], p_[1], p_[2], p_[3]);   \
  } while (0)

#define ASSERT_WHITE(f, x, y) ASSERT_PIXEL(f, x, y, 255, 255, 255, 255)
#define ASSERT_RED(f, x, y) ASSERT_PIXEL(f, x, y, 255, 0, 0, 255)

static const dl_color red = {255, 0, 0, 255};
static const dl_radii square = {0, 0, 0, 0};

UT_TEST(headless_requires_size) {
  render_desc d = {0};
  render *r = NULL;
  d.headless_width = 10; /* height missing */
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG, render_create(&d, &r));
  UT_ASSERT_NULL(r);
}

UT_TEST(clear_colour_is_written) {
  fixture *f = setup();
  render_color c = {0.0f, 0.5f, 1.0f, 1.0f};
  draw(f, c);
  ASSERT_PIXEL(f, 0, 0, 0, 128, 255, 255);
  ASSERT_PIXEL(f, W - 1, H - 1, 0, 128, 255, 255);
  teardown(f);
}

UT_TEST(pixel_aligned_rect_has_crisp_edges) {
  fixture *f = setup();
  dl_fill_rect(f->list, dl_make_rect(10, 20, 30, 40), red);
  draw(f, white);
  ASSERT_RED(f, 10, 20);   /* first pixel inside */
  ASSERT_RED(f, 39, 59);   /* last pixel inside */
  ASSERT_WHITE(f, 9, 20);  /* just left */
  ASSERT_WHITE(f, 40, 20); /* just right */
  ASSERT_WHITE(f, 10, 19); /* just above */
  ASSERT_WHITE(f, 10, 60); /* just below */
  teardown(f);
}

UT_TEST(half_pixel_edge_is_anti_aliased) {
  fixture *f = setup();
  dl_fill_rect(f->list, dl_make_rect(10.5f, 10, 20, 20), red);
  draw(f, white);
  /* Pixel 10 is half covered: halfway between white and red. */
  ASSERT_PIXEL(f, 10, 15, 255, 128, 128, 255);
  ASSERT_RED(f, 11, 15);
  teardown(f);
}

UT_TEST(rounded_corners_are_cut) {
  fixture *f = setup();
  dl_fill_rounded_rect(f->list, dl_make_rect(10, 10, 40, 40),
                       dl_uniform_radii(15), red);
  draw(f, white);
  ASSERT_WHITE(f, 10, 10); /* inside the box, outside the corner arc */
  ASSERT_WHITE(f, 49, 49);
  ASSERT_RED(f, 30, 30);   /* centre */
  ASSERT_RED(f, 30, 10);   /* middle of the top edge is straight */
  teardown(f);
}

UT_TEST(border_leaves_the_inside_empty) {
  fixture *f = setup();
  dl_border(f->list, dl_make_rect(10, 10, 40, 30), dl_edges_init(2, 4, 6, 8),
            square, red);
  draw(f, white);
  ASSERT_RED(f, 30, 10);   /* top border (2px) */
  ASSERT_RED(f, 30, 11);
  ASSERT_WHITE(f, 30, 12);
  ASSERT_RED(f, 10, 20);   /* left border (8px) */
  ASSERT_RED(f, 17, 20);
  ASSERT_WHITE(f, 18, 20);
  ASSERT_RED(f, 49, 20);   /* right border (4px) */
  ASSERT_WHITE(f, 45, 20);
  ASSERT_RED(f, 30, 34);   /* bottom border (6px) */
  ASSERT_WHITE(f, 30, 33);
  teardown(f);
}

UT_TEST(clip_limits_drawing) {
  fixture *f = setup();
  dl_push_clip(f->list, dl_make_rect(20, 20, 20, 20), square);
  dl_fill_rect(f->list, dl_make_rect(0, 0, W, H), red);
  dl_pop_clip(f->list);
  draw(f, white);
  ASSERT_RED(f, 20, 20);
  ASSERT_RED(f, 39, 39);
  ASSERT_WHITE(f, 19, 30);
  ASSERT_WHITE(f, 40, 30);
  ASSERT_WHITE(f, 5, 5);
  teardown(f);
}

UT_TEST(rounded_clip_cuts_corners) {
  fixture *f = setup();
  dl_push_clip(f->list, dl_make_rect(20, 20, 40, 40), dl_uniform_radii(16));
  dl_fill_rect(f->list, dl_make_rect(0, 0, W, H), red);
  dl_pop_clip(f->list);
  draw(f, white);
  ASSERT_WHITE(f, 20, 20);
  ASSERT_RED(f, 40, 40);
  ASSERT_RED(f, 40, 20);
  teardown(f);
}

UT_TEST(later_commands_draw_on_top_with_alpha) {
  fixture *f = setup();
  dl_fill_rect(f->list, dl_make_rect(0, 0, 50, 50), dl_rgba(0, 0, 255, 255));
  dl_fill_rect(f->list, dl_make_rect(25, 0, 50, 50), dl_rgba(255, 0, 0, 128));
  draw(f, white);
  ASSERT_PIXEL(f, 10, 10, 0, 0, 255, 255);   /* blue only */
  ASSERT_PIXEL(f, 30, 10, 128, 0, 127, 255); /* red 50% over blue */
  ASSERT_PIXEL(f, 60, 10, 255, 127, 127, 255); /* red 50% over white */
  teardown(f);
}

UT_TEST(many_instances_grow_the_buffer) {
  fixture *f = setup();
  for (int i = 0; i < 20000; ++i)
    dl_fill_rect(f->list, dl_make_rect((float)(i % W), (float)(i % H), 1, 1),
                 red);
  draw(f, white);
  render_stats s;
  render_get_stats(f->r, &s);
  UT_ASSERT_EQ_UINT(20000, s.instances_drawn);
  ASSERT_RED(f, 5, 5);
  /* Fewer instances next frame reuse the grown buffer. */
  dl_reset(f->list);
  dl_fill_rect(f->list, dl_make_rect(0, 0, 1, 1), red);
  draw(f, white);
  ASSERT_RED(f, 0, 0);
  ASSERT_WHITE(f, 5, 5);
  teardown(f);
}

UT_TEST(several_submits_per_frame_accumulate) {
  fixture *f = setup();
  dl_list *second = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&second));
  dl_fill_rect(f->list, dl_make_rect(0, 0, 10, 10), red);
  dl_fill_rect(second, dl_make_rect(20, 0, 10, 10), red);
  UT_ASSERT_EQ_INT(RENDER_OK, render_begin_frame(f->r, white));
  UT_ASSERT_EQ_INT(RENDER_OK, render_submit(f->r, f->list));
  UT_ASSERT_EQ_INT(RENDER_OK, render_submit(f->r, second));
  UT_ASSERT_EQ_INT(RENDER_OK, render_end_frame(f->r));
  UT_ASSERT_EQ_INT(RENDER_OK, render_read_pixels(f->r, f->px, sizeof f->px));
  dl_destroy(second);
  ASSERT_RED(f, 5, 5);
  ASSERT_RED(f, 25, 5);
  ASSERT_WHITE(f, 15, 5);
  teardown(f);
}

UT_TEST(submit_and_readback_check_state) {
  fixture *f = setup();
  dl_list *bad = NULL;
  UT_ASSERT_EQ_INT(RENDER_ERR_STATE, render_submit(f->r, f->list));
  UT_ASSERT_EQ_INT(RENDER_ERR_STATE,
                   render_read_pixels(f->r, f->px, sizeof f->px)); /* no frame */
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&bad));
  dl_push_clip(bad, dl_make_rect(0, 0, 1, 1), square); /* left open */
  UT_ASSERT_EQ_INT(RENDER_OK, render_begin_frame(f->r, white));
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG, render_submit(f->r, bad));
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG, render_submit(f->r, NULL));
  UT_ASSERT_EQ_INT(RENDER_OK, render_end_frame(f->r));
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG,
                   render_read_pixels(f->r, f->px, 16)); /* too small */
  dl_destroy(bad);
  teardown(f);
}

/* An 8x8 atlas: left half full coverage, right half empty, one
 * half-coverage texel at (2, 6). */
static void fill_atlas(uint8_t *a) {
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      a[y * 8 + x] = x < 4 ? 255 : 0;
  a[6 * 8 + 2] = 128;
}

UT_TEST(glyphs_sample_the_atlas) {
  fixture *f = setup();
  uint8_t atlas[64];
  fill_atlas(atlas);
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG,
                   render_update_atlas(f->r, atlas, 8, 8, 4, 2));
  UT_ASSERT_EQ_INT(RENDER_OK, render_update_atlas(f->r, atlas, 8, 8, 0, 8));
  /* a glyph at (10, 10) from the whole atlas, one clipped at x = 44 */
  dl_glyph(f->list, dl_make_rect(10, 10, 8, 8), dl_make_rect(0, 0, 8, 8),
           red);
  dl_push_clip(f->list, dl_make_rect(0, 0, 44, H), dl_uniform_radii(0));
  dl_glyph(f->list, dl_make_rect(40, 10, 8, 8), dl_make_rect(0, 0, 8, 8),
           red);
  dl_pop_clip(f->list);
  draw(f, (render_color){0, 0, 0, 1});
  ASSERT_PIXEL(f, 10, 10, 255, 0, 0, 255); /* covered texel */
  ASSERT_PIXEL(f, 13, 17, 255, 0, 0, 255);
  ASSERT_PIXEL(f, 14, 10, 0, 0, 0, 255);   /* empty texel */
  ASSERT_PIXEL(f, 17, 17, 0, 0, 0, 255);
  ASSERT_PIXEL(f, 9, 12, 0, 0, 0, 255);    /* outside the glyph */
  ASSERT_PIXEL(f, 18, 12, 0, 0, 0, 255);
  const uint8_t *half = at(f, 12, 16);
  UT_ASSERT_MSG(half[0] > 100 && half[0] < 160, "half coverage: %d", half[0]);
  ASSERT_PIXEL(f, 43, 12, 255, 0, 0, 255); /* inside the clip */
  ASSERT_PIXEL(f, 40, 12, 255, 0, 0, 255);
  /* Update only rows 0..2 to full coverage: they change, the rest keep
   * the old contents. */
  memset(atlas, 255, 16);
  UT_ASSERT_EQ_INT(RENDER_OK, render_update_atlas(f->r, atlas, 8, 8, 0, 2));
  draw(f, (render_color){0, 0, 0, 1});
  ASSERT_PIXEL(f, 16, 11, 255, 0, 0, 255); /* row 1, right half: now set */
  ASSERT_PIXEL(f, 16, 14, 0, 0, 0, 255);   /* row 4: unchanged */
  ASSERT_PIXEL(f, 43, 11, 255, 0, 0, 255); /* clipped glyph: inside */
  ASSERT_PIXEL(f, 45, 11, 0, 0, 0, 255);   /* and cut at x = 44 */
  /* A new size replaces the atlas. */
  uint8_t big[16 * 16];
  memset(big, 255, sizeof big);
  UT_ASSERT_EQ_INT(RENDER_OK, render_update_atlas(f->r, big, 16, 16, 0, 16));
  draw(f, (render_color){0, 0, 0, 1});
  ASSERT_PIXEL(f, 17, 17, 255, 0, 0, 255);
  /* Not inside a frame. */
  UT_ASSERT_EQ_INT(RENDER_OK, render_begin_frame(f->r, white));
  UT_ASSERT_EQ_INT(RENDER_ERR_STATE,
                   render_update_atlas(f->r, big, 16, 16, 0, 16));
  UT_ASSERT_EQ_INT(RENDER_OK, render_end_frame(f->r));
  teardown(f);
}

/* An 8x8 RGBA image atlas: a 2x2 image at (1,1) (red, green / blue,
 * white) with its edge border, the rest transparent. */
static void fill_image_atlas(uint8_t *a) {
  static const uint8_t c[4][4] = {
      {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255},
      {255, 255, 255, 255}};
  memset(a, 0, 8 * 8 * 4);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      int sx = x == 0 ? 0 : x > 2 ? 1 : x - 1;
      int sy = y == 0 ? 0 : y > 2 ? 1 : y - 1;
      memcpy(&a[(y * 8 + x) * 4], c[sy * 2 + sx], 4);
    }
}

UT_TEST(images_sample_the_image_atlas) {
  fixture *f = setup();
  uint8_t atlas[8 * 8 * 4];
  fill_image_atlas(atlas);
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG,
                   render_update_image_atlas(f->r, atlas, 8, 8, 5, 2));
  UT_ASSERT_EQ_INT(RENDER_OK,
                   render_update_image_atlas(f->r, atlas, 8, 8, 0, 8));
  dl_color opaque = {255, 255, 255, 255}, half = {255, 255, 255, 128};
  /* the 2x2 image scaled to 20x20 at (10, 10) */
  dl_image(f->list, dl_make_rect(10, 10, 20, 20), square,
           dl_make_rect(1, 1, 2, 2), opaque);
  /* at half opacity over the clear colour */
  dl_image(f->list, dl_make_rect(40, 10, 20, 20), square,
           dl_make_rect(1, 1, 2, 2), half);
  /* with rounded corners */
  dl_image(f->list, dl_make_rect(70, 10, 20, 20), dl_uniform_radii(10),
           dl_make_rect(1, 1, 2, 2), opaque);
  draw(f, (render_color){0, 0, 0, 1});
  ASSERT_PIXEL(f, 11, 11, 255, 0, 0, 255); /* each quarter: its texel */
  ASSERT_PIXEL(f, 28, 11, 0, 255, 0, 255);
  ASSERT_PIXEL(f, 11, 28, 0, 0, 255, 255);
  ASSERT_PIXEL(f, 28, 28, 255, 255, 255, 255);
  const uint8_t *mid = at(f, 19, 11); /* bilinear between red and green */
  UT_ASSERT_MSG(mid[0] > 60 && mid[1] > 60, "filtered: %d %d", mid[0],
                mid[1]);
  ASSERT_PIXEL(f, 9, 11, 0, 0, 0, 255); /* outside */
  const uint8_t *h = at(f, 41, 11);
  UT_ASSERT_MSG(h[0] > 120 && h[0] < 136 && h[1] == 0, "half: %d", h[0]);
  ASSERT_PIXEL(f, 70, 10, 0, 0, 0, 255); /* cut corner */
  ASSERT_PIXEL(f, 85, 12, 0, 255, 0, 255);
  /* an image atlas update between frames is seen by the next */
  memset(atlas, 255, sizeof atlas);
  UT_ASSERT_EQ_INT(RENDER_OK,
                   render_update_image_atlas(f->r, atlas, 8, 8, 0, 8));
  draw(f, (render_color){0, 0, 0, 1});
  ASSERT_PIXEL(f, 11, 11, 255, 255, 255, 255);
  teardown(f);
}

/* A shadow fades from the box outwards, never shows under it, and its middle
 * edge value is half the colour. */
UT_TEST(shadows_blur_outside_and_inside) {
  fixture *f = setup();
  dl_rect box = dl_make_rect(20, 20, 24, 24);
  dl_shadow_shape s = {0, 0, 8, 0, 0};
  dl_shadow(f->list, box, dl_uniform_radii(0), s, dl_rgba(0, 0, 0, 255));
  draw(f, white);
  int at_edge = f->px[(32 * W + 44) * 4], out = f->px[(32 * W + 48) * 4],
      far_out = f->px[(32 * W + 56) * 4], inside = f->px[(32 * W + 32) * 4];
  UT_ASSERT_MSG(at_edge > 100 && at_edge < 220 && at_edge < out,
                "edge %d, out %d", at_edge, out);
  UT_ASSERT_EQ_INT(255, inside);
  UT_ASSERT_EQ_INT(255, far_out);
  dl_reset(f->list);
  s.inset = 1;
  dl_shadow(f->list, box, dl_uniform_radii(0), s, dl_rgba(0, 0, 0, 255));
  draw(f, white);
  UT_ASSERT(f->px[(32 * W + 20) * 4] < f->px[(32 * W + 24) * 4]);
  UT_ASSERT(f->px[(32 * W + 32) * 4] >= 250); /* three sigmas away */
  UT_ASSERT_EQ_INT(255, f->px[(32 * W + 46) * 4]);
  /* no blur: a hard copy, moved and grown */
  dl_reset(f->list);
  dl_shadow_shape hard = {4, 0, 0, 2, 0};
  dl_shadow(f->list, box, dl_uniform_radii(0), hard, dl_rgba(0, 0, 0, 255));
  draw(f, white);
  UT_ASSERT_EQ_INT(0, f->px[(32 * W + 49) * 4]);
  UT_ASSERT_EQ_INT(255, f->px[(32 * W + 50) * 4]);
  UT_ASSERT_EQ_INT(255, f->px[(32 * W + 43) * 4]);
  teardown(f);
}

static int red_count(const fixture *f) { /* of 255 per pixel, over white */
  long sum = 0;
  for (int i = 0; i < W * H; ++i)
    sum += 255 - f->px[i * 4 + 1];
  return (int)(sum / 255);
}

UT_TEST(elliptical_corners) {
  fixture *f = setup();
  dl_radii r = {40, 40, 40, 40, 20, 20, 20, 20};
  dl_fill_rounded_rect(f->list, dl_make_rect(10, 10, 80, 40), r, red);
  draw(f, white);
  ASSERT_RED(f, 50, 11);
  ASSERT_RED(f, 11, 30);
  ASSERT_WHITE(f, 20, 13); /* a pill would cover this */
  /* pi a b */
  UT_ASSERT_MSG(abs(red_count(f) - 2513) < 15, "%d", red_count(f));
  /* a ring: each edge as wide as its border */
  dl_reset(f->list);
  dl_border(f->list, dl_make_rect(10, 10, 80, 40), dl_edges_init(4, 8, 4, 8),
            r, red);
  draw(f, white);
  ASSERT_RED(f, 14, 30);
  ASSERT_WHITE(f, 19, 30);
  ASSERT_RED(f, 50, 12);
  ASSERT_WHITE(f, 50, 15);
  UT_ASSERT_MSG(abs(red_count(f) - (2513 - 1608)) < 15, "%d", red_count(f));
  teardown(f);
}

UT_TEST(transforms_turn_and_scale) {
  fixture *f = setup();
  dl_matrix quarter = {0, 1, -1, 0, 60, 10}; /* x goes down, y goes left */
  dl_push_transform(f->list, quarter);
  dl_fill_rect(f->list, dl_make_rect(0, 0, 40, 10), red);
  dl_pop_transform(f->list);
  draw(f, white);
  ASSERT_RED(f, 50, 10);
  ASSERT_RED(f, 59, 49);
  ASSERT_WHITE(f, 60, 10);
  ASSERT_WHITE(f, 49, 10);
  ASSERT_WHITE(f, 55, 50);
  UT_ASSERT_EQ_INT(400, red_count(f));
  /* scaled, the edges stay sharp */
  dl_reset(f->list);
  dl_matrix big = {8, 0, 0, 2, 10, 10};
  dl_push_transform(f->list, big);
  dl_fill_rounded_rect(f->list, dl_make_rect(0, 0, 10, 20),
                       dl_uniform_radii(5), red);
  dl_pop_transform(f->list);
  draw(f, white);
  ASSERT_RED(f, 50, 10);
  ASSERT_RED(f, 10, 30);
  UT_ASSERT_MSG(abs(red_count(f) - (3200 - (400 * 16 - 5027) / 4)) < 15, "%d",
                red_count(f));
  /* 45 degrees: a diamond, with its area */
  dl_reset(f->list);
  float k = 0.70710678f;
  dl_matrix turn = {k, k, -k, k, 60, 10};
  dl_push_transform(f->list, turn);
  dl_fill_rect(f->list, dl_make_rect(0, 0, 40, 40), red);
  dl_pop_transform(f->list);
  draw(f, white);
  ASSERT_RED(f, 60, 40);
  ASSERT_WHITE(f, 40, 15);
  UT_ASSERT_MSG(abs(red_count(f) - 1600) < 8, "%d", red_count(f));
  teardown(f);
}

UT_TEST(clips_hold_through_transforms) {
  fixture *f = setup();
  float k = 0.70710678f;
  dl_matrix turn = {k, k, -k, k, 60, 10};
  dl_push_clip(f->list, dl_make_rect(60, 0, 60, 90), square);
  dl_push_transform(f->list, turn);
  dl_push_clip(f->list, dl_make_rect(0, 0, 40, 20), square);
  dl_fill_rect(f->list, dl_make_rect(-50, -50, 200, 200), red);
  dl_pop_clip(f->list);
  dl_pop_transform(f->list);
  dl_pop_clip(f->list);
  draw(f, white);
  ASSERT_RED(f, 70, 25);
  ASSERT_WHITE(f, 58, 25); /* the upright clip */
  ASSERT_WHITE(f, 62, 60); /* the turned one */
  UT_ASSERT_MSG(abs(red_count(f) - 600) < 8, "%d", red_count(f));
  teardown(f);
}

UT_TEST(images_from_their_own_textures) {
  fixture *f = setup();
  uint8_t one[4 * 4 * 4], two[4] = {0, 0, 255, 255};
  for (int i = 0; i < 16; ++i) {
    one[i * 4] = 0, one[i * 4 + 1] = i % 4 < 2 ? 255 : 0;
    one[i * 4 + 2] = 0, one[i * 4 + 3] = 255;
  }
  UT_ASSERT_EQ_INT(RENDER_OK, render_update_texture(f->r, 1, one, 4, 4));
  UT_ASSERT_EQ_INT(RENDER_OK,
                   render_update_texture(f->r, DL_TEXTURES, two, 1, 1));
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG,
                   render_update_texture(f->r, 0, one, 4, 4));
  dl_color full = {255, 255, 255, 255};
  dl_texture(f->list, dl_make_rect(0, 0, 40, 40), square, 1,
             dl_make_rect(0, 0, 4, 4), full);
  dl_texture(f->list, dl_make_rect(50, 0, 20, 20), square, DL_TEXTURES,
             dl_make_rect(0, 0, 1, 1), full);
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG,
                   dl_texture(NULL, dl_make_rect(0, 0, 1, 1), square, 1,
                              dl_make_rect(0, 0, 1, 1), full));
  draw(f, white);
  ASSERT_PIXEL(f, 5, 5, 0, 255, 0, 255);
  ASSERT_PIXEL(f, 35, 35, 0, 0, 0, 255);
  ASSERT_PIXEL(f, 60, 10, 0, 0, 255, 255);
  UT_ASSERT_EQ_INT(RENDER_OK, render_update_texture(f->r, 1, two, 1, 1));
  dl_reset(f->list);
  dl_texture(f->list, dl_make_rect(0, 0, 40, 40), square, 1,
             dl_make_rect(0, 0, 1, 1), full);
  draw(f, white);
  ASSERT_PIXEL(f, 5, 5, 0, 0, 255, 255);
  teardown(f);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(headless_requires_size),
      UT_CASE(clear_colour_is_written),
      UT_CASE(pixel_aligned_rect_has_crisp_edges),
      UT_CASE(half_pixel_edge_is_anti_aliased),
      UT_CASE(rounded_corners_are_cut),
      UT_CASE(border_leaves_the_inside_empty),
      UT_CASE(clip_limits_drawing),
      UT_CASE(rounded_clip_cuts_corners),
      UT_CASE(later_commands_draw_on_top_with_alpha),
      UT_CASE(many_instances_grow_the_buffer),
      UT_CASE(several_submits_per_frame_accumulate),
      UT_CASE(submit_and_readback_check_state),
      UT_CASE(glyphs_sample_the_atlas),
      UT_CASE(images_sample_the_image_atlas),
      UT_CASE(shadows_blur_outside_and_inside),
      UT_CASE(elliptical_corners),
      UT_CASE(transforms_turn_and_scale),
      UT_CASE(clips_hold_through_transforms),
      UT_CASE(images_from_their_own_textures),
  };
  return ut_run("render_draw", cases, UT_COUNT(cases));
}
