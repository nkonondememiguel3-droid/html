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
  };
  return ut_run("render_draw", cases, UT_COUNT(cases));
}
