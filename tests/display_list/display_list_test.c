#include "display_list.h"
#include "dl_encode.h"
#include "ut.h"

#include <math.h>
#include <string.h>

static const dl_color red = {255, 0, 0, 255};
static const dl_radii square = {0, 0, 0, 0};

static dl_list *new_list(void) {
  dl_list *l = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&l));
  return l;
}

#define ASSERT_NEAR(e, a)                                                      \
  UT_ASSERT_MSG(fabsf((float)(e) - (float)(a)) < 1e-4f,                        \
                "%s ~= %s: expected %g, got %g", #e, #a, (double)(e),          \
                (double)(a))

/* --- list building ------------------------------------------------------ */

UT_TEST(create_rejects_null) {
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG, dl_create(NULL));
  dl_destroy(NULL);
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG,
                   dl_fill_rect(NULL, dl_make_rect(0, 0, 1, 1), red));
}

UT_TEST(records_commands_in_order) {
  dl_list *l = new_list();
  UT_ASSERT_EQ_INT(DL_OK, dl_fill_rect(l, dl_make_rect(1, 2, 3, 4), red));
  UT_ASSERT_EQ_INT(DL_OK, dl_push_clip(l, dl_make_rect(0, 0, 50, 50),
                                       dl_uniform_radii(5)));
  UT_ASSERT_EQ_INT(DL_OK, dl_border(l, dl_make_rect(5, 5, 10, 10),
                                    dl_uniform_edges(2), square, red));
  UT_ASSERT_EQ_INT(DL_OK, dl_pop_clip(l));
  UT_ASSERT_EQ_UINT(4, dl_count(l));
  const dl_cmd *c = dl_commands(l);
  UT_ASSERT_EQ_INT(DL_CMD_FILL, c[0].type);
  ASSERT_NEAR(3, c[0].rect.w);
  UT_ASSERT_EQ_INT(DL_CMD_PUSH_CLIP, c[1].type);
  ASSERT_NEAR(5, c[1].radii.br);
  UT_ASSERT_EQ_INT(DL_CMD_BORDER, c[2].type);
  ASSERT_NEAR(2, c[2].widths.left);
  UT_ASSERT_EQ_INT(DL_CMD_POP_CLIP, c[3].type);
  UT_ASSERT_EQ_INT(DL_OK, dl_error(l));
  dl_destroy(l);
}

UT_TEST(grows_past_initial_capacity) {
  dl_list *l = new_list();
  for (int i = 0; i < 10000; ++i)
    UT_ASSERT_EQ_INT(DL_OK,
                     dl_fill_rect(l, dl_make_rect((float)i, 0, 1, 1), red));
  UT_ASSERT_EQ_UINT(10000, dl_count(l));
  ASSERT_NEAR(9999, dl_commands(l)[9999].rect.x);
  dl_destroy(l);
}

UT_TEST(reset_empties_and_clears_error) {
  dl_list *l = new_list();
  dl_fill_rect(l, dl_make_rect(0, 0, 1, 1), red);
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_UNDERFLOW, dl_pop_clip(l));
  dl_reset(l);
  UT_ASSERT_EQ_UINT(0, dl_count(l));
  UT_ASSERT_EQ_INT(DL_OK, dl_error(l));
  dl_destroy(l);
}

UT_TEST(rejects_non_finite_and_negative_values) {
  dl_list *l = new_list();
  float nan = nanf("");
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG,
                   dl_fill_rect(l, dl_make_rect(nan, 0, 1, 1), red));
  dl_reset(l);
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG,
                   dl_fill_rect(l, dl_make_rect(0, 0, -1, 1), red));
  dl_reset(l);
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG,
                   dl_fill_rounded_rect(l, dl_make_rect(0, 0, 1, 1),
                                        dl_uniform_radii(-2), red));
  dl_reset(l);
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG,
                   dl_border(l, dl_make_rect(0, 0, 9, 9),
                             dl_uniform_edges(INFINITY), square, red));
  UT_ASSERT_EQ_UINT(0, dl_count(l));
  dl_destroy(l);
}

UT_TEST(errors_are_sticky) {
  dl_list *l = new_list();
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_UNDERFLOW, dl_pop_clip(l));
  /* Later calls report the first error and record nothing. */
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_UNDERFLOW,
                   dl_fill_rect(l, dl_make_rect(0, 0, 1, 1), red));
  UT_ASSERT_EQ_UINT(0, dl_count(l));
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_UNDERFLOW, dl_error(l));
  dl_destroy(l);
}

UT_TEST(unbalanced_clips_are_reported) {
  dl_list *l = new_list();
  dl_push_clip(l, dl_make_rect(0, 0, 10, 10), square);
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_UNBALANCED, dl_error(l));
  dl_pop_clip(l);
  UT_ASSERT_EQ_INT(DL_OK, dl_error(l));
  dl_destroy(l);
}

UT_TEST(clip_depth_is_limited) {
  dl_list *l = new_list();
  for (int i = 0; i < DL_MAX_CLIP_DEPTH; ++i)
    UT_ASSERT_EQ_INT(DL_OK,
                     dl_push_clip(l, dl_make_rect(0, 0, 10, 10), square));
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_DEPTH,
                   dl_push_clip(l, dl_make_rect(0, 0, 10, 10), square));
  dl_destroy(l);
}

UT_TEST(status_strings_are_defined) {
  for (int s = DL_OK; s <= DL_ERR_CLIP_UNBALANCED; ++s)
    UT_ASSERT(dl_status_str((dl_status)s)[0] != '\0');
}

/* --- radius normalization ---------------------------------------------- */

UT_TEST(radii_unchanged_when_they_fit) {
  dl_radii r = dl_normalize_radii(dl_uniform_radii(10), 100, 50);
  ASSERT_NEAR(10, r.tl);
  ASSERT_NEAR(10, r.bl);
}

UT_TEST(radii_scale_down_uniformly_when_overlapping) {
  /* 100x40 box, all radii 50: the tightest side is the 40px height
   * (50 + 50 > 40), so f = 40 / 100 = 0.4 and every radius becomes 20. */
  dl_radii r = dl_normalize_radii(dl_uniform_radii(50), 100, 40);
  ASSERT_NEAR(20, r.tl);
  ASSERT_NEAR(20, r.tr);
  ASSERT_NEAR(20, r.br);
  ASSERT_NEAR(20, r.bl);
}

UT_TEST(radii_on_empty_box_are_zero) {
  dl_radii r = dl_normalize_radii(dl_uniform_radii(8), 0, 10);
  ASSERT_NEAR(0, r.tl);
}

/* --- encoding ----------------------------------------------------------- */

static dl_instances encode(dl_list *l, float vw, float vh) {
  dl_instances v = {0};
  UT_ASSERT_EQ_INT(DL_OK, dl_encode(l, vw, vh, &v));
  return v;
}

UT_TEST(encode_fill_packs_color_and_full_clip) {
  dl_list *l = new_list();
  dl_fill_rect(l, dl_make_rect(10, 20, 30, 40), dl_rgba(1, 2, 3, 4));
  dl_instances v = encode(l, 800, 600);
  UT_ASSERT_EQ_UINT(1, v.count);
  const dl_instance *i = &v.data[0];
  ASSERT_NEAR(10, i->rect[0]);
  ASSERT_NEAR(40, i->rect[3]);
  UT_ASSERT_EQ_UINT(0x04030201u, i->color);
  /* No clip pushed: the viewport is the clip. */
  ASSERT_NEAR(0, v.states[i->state].clip[0]);
  ASSERT_NEAR(800, v.states[i->state].clip[2]);
  ASSERT_NEAR(600, v.states[i->state].clip[3]);
  ASSERT_NEAR(0, i->widths[0]);
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(encode_drops_invisible_instances) {
  dl_list *l = new_list();
  dl_fill_rect(l, dl_make_rect(0, 0, 0, 10), red);            /* empty */
  dl_fill_rect(l, dl_make_rect(0, 0, 10, 10), dl_rgba(9, 9, 9, 0)); /* clear */
  dl_fill_rect(l, dl_make_rect(900, 0, 10, 10), red);         /* off-screen */
  dl_push_clip(l, dl_make_rect(0, 0, 50, 50), square);
  dl_fill_rect(l, dl_make_rect(60, 60, 10, 10), red);         /* clipped */
  dl_pop_clip(l);
  dl_border(l, dl_make_rect(0, 0, 10, 10), dl_uniform_edges(0), square, red);
  dl_fill_rect(l, dl_make_rect(1, 1, 2, 2), red);             /* visible */
  dl_instances v = encode(l, 800, 600);
  UT_ASSERT_EQ_UINT(1, v.count);
  ASSERT_NEAR(1, v.data[0].rect[0]);
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(encode_intersects_nested_clips) {
  dl_list *l = new_list();
  dl_push_clip(l, dl_make_rect(0, 0, 100, 100), square);
  dl_push_clip(l, dl_make_rect(50, 20, 100, 30), square);
  dl_fill_rect(l, dl_make_rect(0, 0, 500, 500), red);
  dl_pop_clip(l);
  dl_fill_rect(l, dl_make_rect(0, 0, 500, 500), red);
  dl_pop_clip(l);
  dl_instances v = encode(l, 800, 600);
  UT_ASSERT_EQ_UINT(2, v.count);
  const float *c = v.states[v.data[0].state].clip;
  ASSERT_NEAR(50, c[0]);
  ASSERT_NEAR(20, c[1]);
  ASSERT_NEAR(50, c[2]);
  ASSERT_NEAR(30, c[3]);
  c = v.states[v.data[1].state].clip; /* back to the outer clip after the pop */
  ASSERT_NEAR(0, c[0]);
  ASSERT_NEAR(100, c[2]);
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(encode_keeps_rounded_clip_corners_that_survive) {
  dl_list *l = new_list();
  /* Rounded 100x100 clip, then a square clip cutting off its right half:
   * the left corners stay rounded, the right ones are new and square. */
  dl_push_clip(l, dl_make_rect(0, 0, 100, 100), dl_uniform_radii(10));
  dl_push_clip(l, dl_make_rect(0, 0, 50, 100), square);
  dl_fill_rect(l, dl_make_rect(0, 0, 100, 100), red);
  dl_pop_clip(l);
  dl_pop_clip(l);
  dl_instances v = encode(l, 800, 600);
  UT_ASSERT_EQ_UINT(1, v.count);
  const float *r = v.states[v.data[0].state].clip_radii;
  ASSERT_NEAR(10, r[0]); /* tl */
  ASSERT_NEAR(0, r[1]);  /* tr */
  ASSERT_NEAR(0, r[2]);  /* br */
  ASSERT_NEAR(10, r[3]); /* bl */
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(encode_normalizes_radii) {
  dl_list *l = new_list();
  dl_fill_rounded_rect(l, dl_make_rect(0, 0, 100, 40), dl_uniform_radii(50),
                       red);
  dl_instances v = encode(l, 800, 600);
  ASSERT_NEAR(20, v.data[0].radii[0]);
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(encode_turns_thick_border_into_fill) {
  dl_list *l = new_list();
  dl_border(l, dl_make_rect(0, 0, 10, 10), dl_edges_init(6, 6, 6, 6), square,
            red);
  dl_border(l, dl_make_rect(0, 0, 10, 10), dl_edges_init(1, 2, 3, 4), square,
            red);
  dl_instances v = encode(l, 800, 600);
  UT_ASSERT_EQ_UINT(2, v.count);
  ASSERT_NEAR(0, v.data[0].widths[0]); /* became a fill */
  ASSERT_NEAR(1, v.data[1].widths[0]);
  ASSERT_NEAR(4, v.data[1].widths[3]);
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(encode_rejects_invalid_list_and_keeps_output) {
  dl_list *l = new_list();
  dl_instances v = {0};
  dl_fill_rect(l, dl_make_rect(0, 0, 1, 1), red);
  UT_ASSERT_EQ_INT(DL_OK, dl_encode(l, 10, 10, &v));
  dl_push_clip(l, dl_make_rect(0, 0, 1, 1), square); /* unbalanced */
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_UNBALANCED, dl_encode(l, 10, 10, &v));
  UT_ASSERT_EQ_UINT(1, v.count);
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG, dl_encode(NULL, 10, 10, &v));
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG, dl_encode(l, 10, 10, NULL));
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(encode_appends_and_clear_keeps_capacity) {
  dl_list *l = new_list();
  dl_instances v = {0};
  for (int i = 0; i < 100; ++i)
    dl_fill_rect(l, dl_make_rect((float)i, 0, 1, 1), red);
  UT_ASSERT_EQ_INT(DL_OK, dl_encode(l, 800, 600, &v));
  UT_ASSERT_EQ_INT(DL_OK, dl_encode(l, 800, 600, &v));
  UT_ASSERT_EQ_UINT(200, v.count);
  size_t cap = v.capacity;
  dl_instances_clear(&v);
  UT_ASSERT_EQ_UINT(0, v.count);
  UT_ASSERT_EQ_UINT(cap, v.capacity);
  dl_instances_free(&v);
  UT_ASSERT_NULL(v.data);
  dl_instances_free(&v); /* idempotent */
  dl_destroy(l);
}

UT_TEST(glyphs_are_recorded_and_encoded_with_uv) {
  dl_list *l = new_list();
  dl_instances v = {0};
  UT_ASSERT_EQ_INT(DL_OK, dl_glyph(l, dl_make_rect(10, 20, 7, 9),
                                   dl_make_rect(32, 64, 7, 9), red));
  /* zero-size uv: nothing to sample, dropped; negative uv: invalid */
  UT_ASSERT_EQ_INT(DL_OK, dl_glyph(l, dl_make_rect(0, 0, 4, 4),
                                   dl_make_rect(0, 0, 0, 0), red));
  UT_ASSERT_EQ_INT(DL_OK, dl_push_clip(l, dl_make_rect(0, 0, 12, 100),
                                       dl_uniform_radii(0)));
  UT_ASSERT_EQ_INT(DL_OK, dl_glyph(l, dl_make_rect(10, 20, 7, 9),
                                   dl_make_rect(1, 2, 7, 9), red));
  UT_ASSERT_EQ_INT(DL_OK, dl_glyph(l, dl_make_rect(50, 20, 7, 9),
                                   dl_make_rect(1, 2, 7, 9), red)); /* clipped */
  UT_ASSERT_EQ_INT(DL_OK, dl_pop_clip(l));
  UT_ASSERT_EQ_INT(DL_CMD_GLYPH, dl_commands(l)[0].type);
  UT_ASSERT(dl_commands(l)[0].uv.x == 32 && dl_commands(l)[0].uv.h == 9);
  UT_ASSERT_EQ_INT(DL_OK, dl_encode(l, 800, 600, &v));
  UT_ASSERT_EQ_UINT(2, v.count);
  UT_ASSERT(v.data[0].uv[0] == 32 && v.data[0].uv[1] == 64 &&
            v.data[0].uv[2] == 7 && v.data[0].uv[3] == 9);
  UT_ASSERT(v.states[v.data[1].state].clip[2] == 12); /* partially clipped glyph keeps clip */
  /* boxes carry no uv */
  dl_reset(l);
  dl_instances_clear(&v);
  dl_fill_rect(l, dl_make_rect(0, 0, 5, 5), red);
  UT_ASSERT_EQ_INT(DL_OK, dl_encode(l, 800, 600, &v));
  UT_ASSERT(v.data[0].uv[2] == 0);
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG,
                   dl_glyph(l, dl_make_rect(0, 0, 1, 1),
                            dl_make_rect(-1, 0, 1, 1), red));
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(images_are_encoded_with_a_negative_uv_width) {
  dl_list *l = new_list();
  dl_instances v = {0};
  dl_color tint = {255, 255, 255, 128};
  UT_ASSERT_EQ_INT(DL_OK, dl_image(l, dl_make_rect(10, 20, 40, 30),
                                   dl_uniform_radii(4),
                                   dl_make_rect(5, 6, 8, 7), tint));
  UT_ASSERT_EQ_INT(DL_OK, dl_image(l, dl_make_rect(0, 0, 4, 4),
                                   dl_uniform_radii(0),
                                   dl_make_rect(0, 0, 0, 2), tint));
  UT_ASSERT_EQ_INT(DL_CMD_IMAGE, dl_commands(l)[0].type);
  UT_ASSERT_EQ_INT(DL_OK, dl_encode(l, 800, 600, &v));
  UT_ASSERT_EQ_UINT(1, v.count); /* the empty uv is dropped */
  UT_ASSERT(v.data[0].uv[0] == 5 && v.data[0].uv[1] == 6 &&
            v.data[0].uv[2] == -8 && v.data[0].uv[3] == 7);
  UT_ASSERT(v.data[0].radii[0] == 4);
  UT_ASSERT_EQ_UINT(0x80FFFFFFu, v.data[0].color);
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG,
                   dl_image(l, dl_make_rect(0, 0, 1, 1), dl_uniform_radii(0),
                            dl_make_rect(-1, 0, 1, 1), tint));
  dl_instances_free(&v);
  dl_destroy(l);
}

static dl_matrix mat(float a, float b, float c, float d, float e, float f) {
  dl_matrix m = {a, b, c, d, e, f};
  return m;
}

UT_TEST(moves_are_folded_into_the_rects) {
  dl_list *l = new_list();
  dl_push_clip(l, dl_make_rect(0, 0, 50, 50), square);
  dl_push_transform(l, mat(1, 0, 0, 1, 10, 20));
  dl_fill_rect(l, dl_make_rect(1, 2, 3, 4), red);
  dl_push_clip(l, dl_make_rect(0, 0, 5, 5), square);
  dl_fill_rect(l, dl_make_rect(1, 2, 3, 4), red);
  dl_pop_clip(l);
  dl_pop_transform(l);
  dl_pop_clip(l);
  dl_instances v = encode(l, 800, 600);
  UT_ASSERT_EQ_UINT(2, v.count);
  ASSERT_NEAR(11, v.data[0].rect[0]);
  ASSERT_NEAR(22, v.data[0].rect[1]);
  const dl_state *s = &v.states[v.data[0].state];
  ASSERT_NEAR(1, s->m[0]);
  ASSERT_NEAR(0, s->move[0]);
  ASSERT_NEAR(50, s->clip[2]);
  s = &v.states[v.data[1].state];
  ASSERT_NEAR(10, s->clip[0]);
  ASSERT_NEAR(5, s->clip[2]);
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(scaling_brings_the_clip_along) {
  dl_list *l = new_list();
  dl_push_clip(l, dl_make_rect(10, 10, 100, 40), dl_uniform_radii(8));
  dl_push_transform(l, mat(2, 0, 0, 4, 10, 10));
  ASSERT_NEAR(4, dl_scale(l));
  dl_fill_rect(l, dl_make_rect(0, 0, 500, 500), red);
  dl_pop_transform(l);
  dl_pop_clip(l);
  ASSERT_NEAR(1, dl_scale(l));
  dl_instances v = encode(l, 800, 600);
  UT_ASSERT_EQ_UINT(1, v.count);
  const dl_state *s = &v.states[v.data[0].state];
  UT_ASSERT_EQ_UINT(DL_NO_STATE, s->outer);
  ASSERT_NEAR(0, s->clip[0]);
  ASSERT_NEAR(50, s->clip[2]);
  ASSERT_NEAR(10, s->clip[3]);
  ASSERT_NEAR(4, s->clip_radii[0]); /* an ellipse in there */
  ASSERT_NEAR(2, s->clip_radii_y[0]);
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(turning_links_to_the_clip_outside) {
  dl_list *l = new_list();
  dl_push_transform(l, mat(0, 1, -1, 0, 100, 0)); /* only the window clips */
  dl_fill_rect(l, dl_make_rect(0, 0, 5, 5), red);
  dl_pop_transform(l);
  dl_push_clip(l, dl_make_rect(0, 0, 50, 50), square);
  dl_push_transform(l, mat(0, 1, -1, 0, 100, 0));
  dl_push_clip(l, dl_make_rect(0, 0, 20, 30), square);
  dl_fill_rect(l, dl_make_rect(0, 0, 5, 5), red);
  dl_pop_clip(l);
  dl_pop_transform(l);
  dl_pop_clip(l);
  dl_instances v = encode(l, 800, 600);
  UT_ASSERT_EQ_UINT(2, v.count);
  UT_ASSERT_EQ_UINT(DL_NO_STATE, v.states[v.data[0].state].outer);
  const dl_state *s = &v.states[v.data[1].state];
  ASSERT_NEAR(20, s->clip[2]);
  UT_ASSERT(s->outer < v.state_count);
  ASSERT_NEAR(50, v.states[s->outer].clip[2]);
  /* (100, 5) comes from (5, 0) */
  ASSERT_NEAR(5, s->inv[0] * 100 + s->inv[2] * 5 + s->inv_move[0]);
  ASSERT_NEAR(0, s->inv[1] * 100 + s->inv[3] * 5 + s->inv_move[1]);
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(flat_transforms_draw_nothing) {
  dl_list *l = new_list();
  dl_push_transform(l, mat(0, 0, 0, 1, 0, 0));
  dl_push_transform(l, mat(2, 0, 0, 2, 0, 0));
  dl_fill_rect(l, dl_make_rect(0, 0, 5, 5), red);
  dl_pop_transform(l);
  dl_pop_transform(l);
  dl_instances v = encode(l, 800, 600);
  UT_ASSERT_EQ_UINT(0, v.count);
  dl_instances_free(&v);
  dl_destroy(l);
}

UT_TEST(pops_must_match_pushes) {
  dl_list *l = new_list();
  dl_push_clip(l, dl_make_rect(0, 0, 5, 5), square);
  dl_push_transform(l, mat(1, 0, 0, 1, 0, 0));
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_UNBALANCED, dl_error(l));
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_UNBALANCED, dl_pop_clip(l));
  dl_reset(l);
  UT_ASSERT_EQ_INT(DL_ERR_CLIP_UNDERFLOW, dl_pop_transform(l));
  dl_reset(l);
  UT_ASSERT_EQ_INT(DL_ERR_INVALID_ARG,
                   dl_push_transform(l, mat(NAN, 0, 0, 1, 0, 0)));
  dl_destroy(l);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(create_rejects_null),
      UT_CASE(records_commands_in_order),
      UT_CASE(grows_past_initial_capacity),
      UT_CASE(reset_empties_and_clears_error),
      UT_CASE(rejects_non_finite_and_negative_values),
      UT_CASE(errors_are_sticky),
      UT_CASE(unbalanced_clips_are_reported),
      UT_CASE(clip_depth_is_limited),
      UT_CASE(status_strings_are_defined),
      UT_CASE(radii_unchanged_when_they_fit),
      UT_CASE(radii_scale_down_uniformly_when_overlapping),
      UT_CASE(radii_on_empty_box_are_zero),
      UT_CASE(encode_fill_packs_color_and_full_clip),
      UT_CASE(encode_drops_invisible_instances),
      UT_CASE(encode_intersects_nested_clips),
      UT_CASE(encode_keeps_rounded_clip_corners_that_survive),
      UT_CASE(encode_normalizes_radii),
      UT_CASE(encode_turns_thick_border_into_fill),
      UT_CASE(encode_rejects_invalid_list_and_keeps_output),
      UT_CASE(encode_appends_and_clear_keeps_capacity),
      UT_CASE(glyphs_are_recorded_and_encoded_with_uv),
      UT_CASE(images_are_encoded_with_a_negative_uv_width),
      UT_CASE(moves_are_folded_into_the_rects),
      UT_CASE(scaling_brings_the_clip_along),
      UT_CASE(turning_links_to_the_clip_outside),
      UT_CASE(flat_transforms_draw_nothing),
      UT_CASE(pops_must_match_pushes),
  };
  return ut_run("display_list", cases, UT_COUNT(cases));
}
