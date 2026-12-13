/*
 * encoders.c - see encoders.h.
 */
#include "encoders.h"
#include "ui_mem.h"

#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "jpeglib.h"
#include "png.h"
#include "webp/encode.h"

void test_pattern(uint8_t *rgba, int w, int h) {
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint8_t *p = &rgba[((size_t)y * (size_t)w + (size_t)x) * 4];
      p[0] = (uint8_t)(w > 1 ? x * 255 / (w - 1) : 0);
      p[1] = (uint8_t)(h > 1 ? y * 255 / (h - 1) : 0);
      p[2] = 128;
      p[3] = (uint8_t)(255 - x * 8);
    }
}

size_t encode_png(const uint8_t *rgba, int w, int h, uint8_t **out) {
  *out = NULL;
  png_image pi;
  memset(&pi, 0, sizeof pi);
  pi.version = PNG_IMAGE_VERSION;
  pi.width = (png_uint_32)w;
  pi.height = (png_uint_32)h;
  pi.format = PNG_FORMAT_RGBA;
  png_alloc_size_t n = 0;
  if (!png_image_write_get_memory_size(pi, n, 0, rgba, 0, NULL))
    return 0;
  uint8_t *buf = ui_mem_malloc(n);
  if (buf == NULL)
    return 0;
  if (!png_image_write_to_memory(&pi, buf, &n, 0, rgba, 0, NULL)) {
    ui_mem_free(buf);
    return 0;
  }
  *out = buf;
  return n;
}

#ifdef _MSC_VER
#pragma warning(disable : 4324) /* jmp_buf's alignment pads the struct */
#endif
typedef struct jerr {
  struct jpeg_error_mgr pub;
  jmp_buf jb;
} jerr;

static void jerr_exit(j_common_ptr c) { longjmp(((jerr *)c->err)->jb, 1); }

size_t encode_jpeg(const uint8_t *rgba, int w, int h, int quality,
                   uint8_t **out) {
  *out = NULL;
  struct jpeg_compress_struct ci;
  jerr je;
  unsigned char *volatile mem = NULL;
  unsigned long volatile n = 0;
  ci.err = jpeg_std_error(&je.pub);
  je.pub.error_exit = jerr_exit;
  if (setjmp(je.jb)) {
    jpeg_destroy_compress(&ci);
    ui_mem_free(mem); /* libjpeg allocates through ui_mem too */
    return 0;
  }
  jpeg_create_compress(&ci);
  unsigned char *m = NULL;
  unsigned long len = 0;
  jpeg_mem_dest(&ci, &m, &len);
  ci.image_width = (JDIMENSION)w;
  ci.image_height = (JDIMENSION)h;
  ci.input_components = 4;
  ci.in_color_space = JCS_EXT_RGBA;
  jpeg_set_defaults(&ci);
  jpeg_set_quality(&ci, quality, TRUE);
  for (int i = 0; i < ci.num_components; ++i) /* 4:4:4 */
    ci.comp_info[i].h_samp_factor = ci.comp_info[i].v_samp_factor = 1;
  jpeg_start_compress(&ci, TRUE);
  while (ci.next_scanline < ci.image_height) {
    JSAMPROW row = (JSAMPROW)&rgba[(size_t)ci.next_scanline * (size_t)w * 4];
    jpeg_write_scanlines(&ci, &row, 1);
  }
  jpeg_finish_compress(&ci);
  mem = m;
  n = len;
  jpeg_destroy_compress(&ci);
  *out = mem;
  return n;
}

size_t encode_webp(const uint8_t *rgba, int w, int h, int lossless,
                   uint8_t **out) {
  *out = NULL;
  uint8_t *enc = NULL;
  size_t n = lossless ? WebPEncodeLosslessRGBA(rgba, w, h, w * 4, &enc)
                      : WebPEncodeRGBA(rgba, w, h, w * 4, 90, &enc);
  if (n == 0)
    return 0;
  uint8_t *copy = ui_mem_malloc(n);
  if (copy != NULL)
    memcpy(copy, enc, n);
  WebPFree(enc);
  *out = copy;
  return copy != NULL ? n : 0;
}
