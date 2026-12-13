/*
 * encoders.h - test images made in memory with each format's own encoder
 * (libpng, libjpeg-turbo, libwebp), so the decoders are checked against
 * the reference implementations instead of hand-made byte arrays.
 *
 * Each returns the encoded size (0 on failure) and a buffer to free with
 * ui_mem_free.
 */
#ifndef TEST_ENCODERS_H
#define TEST_ENCODERS_H

#include <stddef.h>
#include <stdint.h>

/* A gradient with varying alpha: pixel (x, y) is
 * (x * 255 / (w-1), y * 255 / (h-1), 128, 255 - x * 8). */
void test_pattern(uint8_t *rgba, int w, int h);

size_t encode_png(const uint8_t *rgba, int w, int h, uint8_t **out);
/* RGB only (alpha dropped), baseline, 4:4:4 at the given quality. */
size_t encode_jpeg(const uint8_t *rgba, int w, int h, int quality,
                   uint8_t **out);
/* lossless: exact pixels; otherwise quality 90. */
size_t encode_webp(const uint8_t *rgba, int w, int h, int lossless,
                   uint8_t **out);

#endif
