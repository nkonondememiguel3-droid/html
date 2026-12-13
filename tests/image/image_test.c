/*
 * image_test.c - decoding, fitting, and the atlas packer.
 */
#include "encoders.h"
#include "image.h"
#include "ui_mem.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image_data.h"

static image img;
static image_atlas *atlas;
static uint8_t *enc;

static void teardown(void) {
  ui_mem_free(enc);
  enc = NULL;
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


/* --- PNG, JPEG, WebP: the reference encoders against our decoder -------- */

#define PW 16
#define PH 12

static uint8_t g_src[PW * PH * 4];

static int close_to(const uint8_t *a, const uint8_t *b, int tol, int alpha) {
  for (int i = 0; i < PW * PH * 4; ++i) {
    if (!alpha && i % 4 == 3)
      continue;
    int d = (int)a[i] - (int)b[i];
    if (d < -tol || d > tol)
      return 0;
  }
  return 1;
}

UT_TEST(png_round_trip_is_exact) {
  test_pattern(g_src, PW, PH);
  size_t n = encode_png(g_src, PW, PH, &enc);
  UT_ASSERT(n > 0);
  UT_ASSERT_EQ_INT(IMAGE_OK, image_decode(enc, n, &img));
  UT_ASSERT_EQ_UINT(PW, img.width);
  UT_ASSERT_EQ_UINT(PH, img.height);
  UT_ASSERT(memcmp(img.rgba, g_src, sizeof g_src) == 0);
}

UT_TEST(jpeg_decodes_close_to_the_source) {
  test_pattern(g_src, PW, PH);
  size_t n = encode_jpeg(g_src, PW, PH, 95, &enc);
  UT_ASSERT(n > 0);
  UT_ASSERT_EQ_INT(IMAGE_OK, image_decode(enc, n, &img));
  UT_ASSERT_EQ_UINT(PW, img.width);
  UT_ASSERT_EQ_UINT(PH, img.height);
  UT_ASSERT(close_to(img.rgba, g_src, 12, 0));
  for (int i = 0; i < PW * PH; ++i) /* JPEG has no alpha: opaque */
    UT_ASSERT_EQ_UINT(255, img.rgba[i * 4 + 3]);
}

UT_TEST(webp_lossless_round_trip_is_exact) {
  test_pattern(g_src, PW, PH);
  size_t n = encode_webp(g_src, PW, PH, 1, &enc);
  UT_ASSERT(n > 0);
  UT_ASSERT_EQ_INT(IMAGE_OK, image_decode(enc, n, &img));
  UT_ASSERT_EQ_UINT(PW, img.width);
  UT_ASSERT_EQ_UINT(PH, img.height);
  UT_ASSERT(memcmp(img.rgba, g_src, sizeof g_src) == 0);
}

UT_TEST(webp_lossy_decodes_close_to_the_source) {
  test_pattern(g_src, PW, PH);
  size_t n = encode_webp(g_src, PW, PH, 0, &enc);
  UT_ASSERT(n > 0);
  UT_ASSERT_EQ_INT(IMAGE_OK, image_decode(enc, n, &img));
  UT_ASSERT_EQ_UINT(PW, img.width);
  UT_ASSERT(close_to(img.rgba, g_src, 24, 1));
}

UT_TEST(gif_first_frame_decodes) {
  /* 1x1, a two-colour table (red, black), pixel 0 */
  static const unsigned char gif[] = {
      'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0x80, 0, 0,
      0xFF, 0, 0, 0, 0, 0,                         /* colour table */
      0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0,             /* image descriptor */
      2, 2, 0x44, 0x01, 0, 0x3B};                  /* LZW data, trailer */
  UT_ASSERT_EQ_INT(IMAGE_OK, image_decode(gif, sizeof gif, &img));
  UT_ASSERT_EQ_UINT(1, img.width);
  UT_ASSERT_EQ_UINT(0xFF0000FFu, px(&img, 0, 0));
}

typedef size_t (*encoder)(uint8_t **out);
static size_t enc_png(uint8_t **o) { return encode_png(g_src, PW, PH, o); }
static size_t enc_jpeg(uint8_t **o) {
  return encode_jpeg(g_src, PW, PH, 90, o);
}
static size_t enc_webp_ll(uint8_t **o) {
  return encode_webp(g_src, PW, PH, 1, o);
}
static size_t enc_webp_lossy(uint8_t **o) {
  return encode_webp(g_src, PW, PH, 0, o);
}
static const encoder k_encoders[] = {enc_png, enc_jpeg, enc_webp_ll,
                                     enc_webp_lossy};

/* Every proper prefix of every file is refused, and nothing leaks (the
 * debug heap checks at exit; ASan builds check every access). */
UT_TEST(truncated_files_fail_cleanly) {
  test_pattern(g_src, PW, PH);
  for (size_t e = 0; e < UT_COUNT(k_encoders); ++e) {
    size_t n = k_encoders[e](&enc);
    UT_ASSERT(n > 0);
    for (size_t len = 1; len < n; ++len) {
      image_status st = image_decode(enc, len, &img);
      if (st == IMAGE_OK)
        fprintf(stderr, "    encoder %zu: prefix %zu of %zu decoded\n", e,
                len, n);
      UT_ASSERT_EQ_INT(IMAGE_ERR_FORMAT, st);
      UT_ASSERT(img.rgba == NULL && img.width == 0 && img.height == 0);
    }
    ui_mem_free(enc);
    enc = NULL;
  }
}

/* Any single damaged byte either decodes to an image of a valid size or
 * fails with an error: never a crash, a bad read or a leak. */
UT_TEST(corrupt_files_never_crash) {
  test_pattern(g_src, PW, PH);
  for (size_t e = 0; e < UT_COUNT(k_encoders); ++e) {
    size_t n = k_encoders[e](&enc);
    UT_ASSERT(n > 0);
    for (size_t i = 0; i < n; ++i) {
      for (int flip = 0; flip < 2; ++flip) {
        uint8_t keep = enc[i];
        enc[i] = (uint8_t)(flip ? ~keep : keep ^ 0x10);
        image_status st = image_decode(enc, n, &img);
        enc[i] = keep;
        /* a damaged size field can make a library refuse an absurd
         * allocation, which it reports as running out of memory */
        UT_ASSERT(st == IMAGE_OK || st == IMAGE_ERR_FORMAT ||
                  st == IMAGE_ERR_NOMEM);
        if (st == IMAGE_OK) {
          UT_ASSERT(img.width >= 1 && img.width <= IMAGE_MAX_SIDE);
          UT_ASSERT(img.height >= 1 && img.height <= IMAGE_MAX_SIDE);
          UT_ASSERT(img.rgba != NULL);
          image_free(&img);
        }
      }
    }
    ui_mem_free(enc);
    enc = NULL;
  }
}

/* Headers claiming more than IMAGE_MAX_SIDE are refused before decoding
 * (PNG: bad_data_is_a_format_error; WebP headers cannot exceed it). */
UT_TEST(oversized_jpeg_is_refused) {
  test_pattern(g_src, PW, PH);
  size_t n = encode_jpeg(g_src, PW, PH, 90, &enc);
  UT_ASSERT(n > 0);
  size_t sof = 0;
  for (size_t i = 2; i + 9 < n; ++i)
    if (enc[i] == 0xFF && enc[i + 1] == 0xC0) {
      sof = i;
      break;
    }
  UT_ASSERT(sof != 0);
  enc[sof + 5] = 0xFF; /* height 65280 + ... */
  enc[sof + 6] = 0x00;
  UT_ASSERT_EQ_INT(IMAGE_ERR_FORMAT, image_decode(enc, n, &img));
  UT_ASSERT(img.rgba == NULL);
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
      UT_CASE(png_round_trip_is_exact),
      UT_CASE(jpeg_decodes_close_to_the_source),
      UT_CASE(webp_lossless_round_trip_is_exact),
      UT_CASE(webp_lossy_decodes_close_to_the_source),
      UT_CASE(gif_first_frame_decodes),
      UT_CASE(truncated_files_fail_cleanly),
      UT_CASE(corrupt_files_never_crash),
      UT_CASE(oversized_jpeg_is_refused),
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
