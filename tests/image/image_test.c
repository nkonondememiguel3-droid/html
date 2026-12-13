/*
 * image_test.c - decoding, fitting, and the atlas packer.
 */
#include "image.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image_data.h"

static image img;
static image_atlas *atlas;

static void teardown(void) {
  image_free(&img);
  image_atlas_destroy(atlas);
  atlas = NULL;
}

static uint32_t px(const image *m, uint32_t x, uint32_t y) {
  const uint8_t *p = &m->rgba[((size_t)y * m->width + x) * 4];
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
         p[3];
}

UT_TEST(decodes_rgba_png) {
  UT_ASSERT_EQ_INT(IMAGE_OK,
                   image_decode(k_png_rgba, sizeof k_png_rgba, &img));
  UT_ASSERT_EQ_UINT(3, img.width);
  UT_ASSERT_EQ_UINT(2, img.height);
  UT_ASSERT_EQ_UINT(0xFF0000FFu, px(&img, 0, 0));
  UT_ASSERT_EQ_UINT(0x00FF00FFu, px(&img, 1, 0));
  UT_ASSERT_EQ_UINT(0x0000FFFFu, px(&img, 2, 0));
  UT_ASSERT_EQ_UINT(0xFFFFFF80u, px(&img, 0, 1)); /* straight alpha */
  UT_ASSERT_EQ_UINT(0x00000000u, px(&img, 2, 1));
}

UT_TEST(gray_alpha_and_bmp_become_rgba) {
  UT_ASSERT_EQ_INT(IMAGE_OK, image_decode(k_png_gray_alpha,
                                          sizeof k_png_gray_alpha, &img));
  UT_ASSERT_EQ_UINT(0x646464FFu, px(&img, 0, 0));
  UT_ASSERT_EQ_UINT(0xC8C8C832u, px(&img, 1, 0));
  image_free(&img);
  UT_ASSERT_EQ_INT(IMAGE_OK, image_decode(k_bmp, sizeof k_bmp, &img));
  UT_ASSERT_EQ_UINT(2, img.width);
  UT_ASSERT_EQ_UINT(0xFF00FFFFu, px(&img, 0, 0)); /* top row first */
  UT_ASSERT_EQ_UINT(0x808080FFu, px(&img, 1, 0));
  UT_ASSERT_EQ_UINT(0xFFFF00FFu, px(&img, 0, 1));
  UT_ASSERT_EQ_UINT(0x00FFFFFFu, px(&img, 1, 1));
}

UT_TEST(bad_data_is_a_format_error) {
  static const unsigned char junk[] = "not an image at all";
  img.rgba = (uint8_t *)1;
  UT_ASSERT_EQ_INT(IMAGE_ERR_FORMAT, image_decode(junk, sizeof junk, &img));
  UT_ASSERT(img.rgba == NULL && img.width == 0);
  /* a PNG cut short */
  UT_ASSERT_EQ_INT(IMAGE_ERR_FORMAT, image_decode(k_png_rgba, 40, &img));
  UT_ASSERT_EQ_INT(IMAGE_ERR_INVALID_ARG, image_decode(NULL, 4, &img));
  UT_ASSERT_EQ_INT(IMAGE_ERR_INVALID_ARG, image_decode(junk, 0, &img));
  UT_ASSERT_EQ_INT(IMAGE_ERR_INVALID_ARG, image_decode(junk, 4, NULL));
  /* a header claiming an enormous image is refused before decoding */
  unsigned char big[sizeof k_png_rgba];
  memcpy(big, k_png_rgba, sizeof big);
  big[16] = 0x7f; /* width: 2 billion */
  UT_ASSERT_EQ_INT(IMAGE_ERR_FORMAT, image_decode(big, sizeof big, &img));
}

UT_TEST(loads_files_by_utf8_path) {
  char path[512];
  const char *tmp = getenv("TEMP");
  snprintf(path, sizeof path, "%s\\image_test_\xC3\xA9t\xC3\xA9.png",
           tmp ? tmp : ".");
  /* write with the wide API so the accented name is real */
  FILE *f = NULL;
  wchar_t wpath[512];
  size_t n = 0;
  for (const unsigned char *s = (const unsigned char *)path; *s; ++n) {
    uint32_t c = *s++;
    if (c >= 0xC0) {
      c = (c & 0x1F) << 6 | (*s++ & 0x3F);
    }
    wpath[n] = (wchar_t)c;
  }
  wpath[n] = 0;
  UT_ASSERT_EQ_INT(0, _wfopen_s(&f, wpath, L"wb"));
  fwrite(k_png_rgba, 1, sizeof k_png_rgba, f);
  fclose(f);
  image_status st = image_load_file(path, &img);
  _wremove(wpath);
  UT_ASSERT_EQ_INT(IMAGE_OK, st);
  UT_ASSERT_EQ_UINT(3, img.width);
  image_free(&img);
  UT_ASSERT_EQ_INT(IMAGE_ERR_IO, image_load_file("no/such/file.png", &img));
}

UT_TEST(fit_shrinks_with_a_box_filter) {
  img.width = 4;
  img.height = 2;
  img.rgba = calloc(4 * 2 * 4, 1);
  UT_ASSERT_NOT_NULL(img.rgba);
  /* left half white, right half black, opaque */
  for (uint32_t y = 0; y < 2; ++y)
    for (uint32_t x = 0; x < 4; ++x) {
      uint8_t *p = &img.rgba[(y * 4 + x) * 4];
      p[0] = p[1] = p[2] = x < 2 ? 255 : 0;
      p[3] = 255;
    }
  UT_ASSERT_EQ_INT(IMAGE_OK, image_fit(&img, 8)); /* fits: unchanged */
  UT_ASSERT_EQ_UINT(4, img.width);
  UT_ASSERT_EQ_INT(IMAGE_OK, image_fit(&img, 2));
  UT_ASSERT_EQ_UINT(2, img.width);
  UT_ASSERT_EQ_UINT(1, img.height);
  UT_ASSERT_EQ_UINT(0xFFFFFFFFu, px(&img, 0, 0));
  UT_ASSERT_EQ_UINT(0x000000FFu, px(&img, 1, 0));
  UT_ASSERT_EQ_INT(IMAGE_OK, image_fit(&img, 1));
  UT_ASSERT_EQ_UINT(1, img.width);
  uint32_t mid = px(&img, 0, 0) >> 24;
  UT_ASSERT(mid >= 126 && mid <= 129); /* the average */
}

UT_TEST(fit_weights_colour_by_alpha) {
  /* a transparent pixel's colour must not darken its opaque neighbour */
  img.width = 2;
  img.height = 1;
  img.rgba = calloc(2 * 4, 1);
  UT_ASSERT_NOT_NULL(img.rgba);
  img.rgba[0] = 255; /* opaque red, then transparent black */
  img.rgba[3] = 255;
  UT_ASSERT_EQ_INT(IMAGE_OK, image_fit(&img, 1));
  const uint8_t *p = img.rgba;
  UT_ASSERT_EQ_UINT(255, p[0]);
  UT_ASSERT(p[3] >= 127 && p[3] <= 128);
}

static image solid(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b) {
  image m = {w, h, malloc((size_t)w * h * 4)};
  for (size_t i = 0; i < (size_t)w * h; ++i) {
    m.rgba[i * 4] = r;
    m.rgba[i * 4 + 1] = g;
    m.rgba[i * 4 + 2] = b;
    m.rgba[i * 4 + 3] = 255;
  }
  return m;
}

static uint32_t at(uint32_t x, uint32_t y) {
  const uint8_t *rgba;
  uint32_t w, h, y0, y1;
  image_atlas_dirty(atlas, &rgba, &w, &h, &y0, &y1);
  const uint8_t *p = &rgba[((size_t)y * w + x) * 4];
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
         p[3];
}

UT_TEST(atlas_packs_images_with_a_border) {
  UT_ASSERT_EQ_INT(IMAGE_OK, image_atlas_create(64, &atlas));
  image a = solid(10, 6, 255, 0, 0), b = solid(5, 5, 0, 0, 255);
  image_rect ra, rb, f;
  UT_ASSERT_EQ_INT(IMAGE_OK, image_atlas_place(atlas, 1, &a, &ra));
  UT_ASSERT_EQ_INT(IMAGE_OK, image_atlas_place(atlas, 2, &b, &rb));
  UT_ASSERT_EQ_UINT(10, ra.w);
  UT_ASSERT_EQ_UINT(6, ra.h);
  UT_ASSERT_EQ_UINT(1, ra.x); /* after its 1 px border */
  /* no overlap, borders included */
  UT_ASSERT(rb.x >= ra.x + ra.w + 2 || rb.y >= ra.y + ra.h + 2);
  UT_ASSERT_EQ_UINT(0xFF0000FFu, at(ra.x, ra.y));
  UT_ASSERT_EQ_UINT(0xFF0000FFu, at(ra.x - 1, ra.y - 1)); /* border copy */
  UT_ASSERT_EQ_UINT(0xFF0000FFu, at(ra.x + ra.w, ra.y + ra.h));
  UT_ASSERT_EQ_UINT(0x0000FFFFu, at(rb.x + 4, rb.y + 4));
  /* placing it again finds it */
  UT_ASSERT_EQ_INT(IMAGE_OK, image_atlas_place(atlas, 1, &a, &f));
  UT_ASSERT(f.x == ra.x && f.y == ra.y);
  UT_ASSERT(image_atlas_find(atlas, 2, &f) && f.x == rb.x);
  UT_ASSERT(!image_atlas_find(atlas, 3, &f));
  /* dirty rows cover what was written, then clean */
  const uint8_t *rgba;
  uint32_t w, h, y0, y1;
  UT_ASSERT(image_atlas_dirty(atlas, &rgba, &w, &h, &y0, &y1));
  UT_ASSERT_EQ_UINT(64, w);
  UT_ASSERT(y0 == 0 && y1 >= ra.y + ra.h + 1);
  image_atlas_mark_clean(atlas);
  UT_ASSERT(!image_atlas_dirty(atlas, &rgba, &w, &h, &y0, &y1));
  image_free(&a);
  image_free(&b);
}

UT_TEST(atlas_reports_full_and_clears) {
  UT_ASSERT_EQ_INT(IMAGE_OK, image_atlas_create(32, &atlas));
  image big = solid(20, 20, 1, 2, 3), huge = solid(40, 2, 0, 0, 0);
  image_rect r;
  UT_ASSERT_EQ_INT(IMAGE_OK, image_atlas_place(atlas, 1, &big, &r));
  UT_ASSERT_EQ_INT(IMAGE_ERR_FULL, image_atlas_place(atlas, 2, &big, &r));
  UT_ASSERT_EQ_INT(IMAGE_ERR_FULL, image_atlas_place(atlas, 3, &huge, &r));
  image_atlas_clear(atlas);
  UT_ASSERT(!image_atlas_find(atlas, 1, &r));
  UT_ASSERT_EQ_INT(IMAGE_OK, image_atlas_place(atlas, 2, &big, &r));
  UT_ASSERT_EQ_UINT(1, r.x);
  /* many small images fill shelf after shelf */
  image_atlas_clear(atlas);
  image dot = solid(2, 2, 9, 9, 9);
  int placed = 0;
  for (uint64_t k = 10; k < 200; ++k)
    if (image_atlas_place(atlas, k, &dot, &r) == IMAGE_OK)
      ++placed;
  UT_ASSERT_EQ_INT(64, placed); /* 8 x 8 cells of 4 x 4 */
  image_free(&big);
  image_free(&huge);
  image_free(&dot);
}

UT_TEST(bad_arguments) {
  UT_ASSERT_EQ_INT(IMAGE_ERR_INVALID_ARG, image_atlas_create(0, &atlas));
  UT_ASSERT_EQ_INT(IMAGE_ERR_INVALID_ARG, image_atlas_create(8, NULL));
  UT_ASSERT_EQ_INT(IMAGE_OK, image_atlas_create(8, &atlas));
  image_rect r;
  UT_ASSERT_EQ_INT(IMAGE_ERR_INVALID_ARG,
                   image_atlas_place(atlas, 1, NULL, &r));
  image empty = {0, 0, NULL};
  UT_ASSERT_EQ_INT(IMAGE_ERR_INVALID_ARG,
                   image_atlas_place(atlas, 1, &empty, &r));
  UT_ASSERT_EQ_INT(IMAGE_ERR_INVALID_ARG, image_fit(NULL, 4));
  UT_ASSERT_EQ_INT(IMAGE_ERR_INVALID_ARG, image_load_file(NULL, &img));
  image_free(NULL);
  image_atlas_destroy(NULL);
  UT_ASSERT_EQ_STR("ok", image_status_str(IMAGE_OK));
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(decodes_rgba_png),
      UT_CASE(gray_alpha_and_bmp_become_rgba),
      UT_CASE(bad_data_is_a_format_error),
      UT_CASE(loads_files_by_utf8_path),
      UT_CASE(fit_shrinks_with_a_box_filter),
      UT_CASE(fit_weights_colour_by_alpha),
      UT_CASE(atlas_packs_images_with_a_border),
      UT_CASE(atlas_reports_full_and_clears),
      UT_CASE(bad_arguments),
  };
  ut_set_teardown(teardown);
  return ut_run("image", cases, UT_COUNT(cases));
}
