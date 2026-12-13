/*
 * image.h - decoding images (PNG, JPEG, WebP, GIF first frame, BMP, TGA)
 * and packing them into an RGBA atlas for the renderer.
 *
 *   image img;
 *   if (image_load_file("logo.png", &img) == IMAGE_OK) {
 *     ... img.width, img.height, img.rgba (straight alpha, sRGB) ...
 *     image_free(&img);
 *   }
 *
 * The atlas works like the glyph atlas: images are copied into one big
 * RGBA texture, CPU side, and the renderer uploads the rows that changed
 * (render_update_image_atlas). Each image gets a 1 px border copied from
 * its edges, so bilinear sampling never bleeds a neighbour in.
 */
#ifndef UI_IMAGE_H
#define UI_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum image_status {
  IMAGE_OK = 0,
  IMAGE_ERR_INVALID_ARG,
  IMAGE_ERR_NOMEM,
  IMAGE_ERR_IO,     /* the file could not be read */
  IMAGE_ERR_FORMAT, /* not an image, or a damaged one */
  IMAGE_ERR_FULL    /* the atlas has no room left */
} image_status;

typedef struct image {
  uint32_t width, height;
  uint8_t *rgba; /* width * height * 4 bytes, rows top to bottom */
} image;

/* Images larger than this (either side) are refused as IMAGE_ERR_FORMAT
 * before decoding, to bound memory. */
#define IMAGE_MAX_SIDE 16384

/* The format comes from the data's signature. Damaged or cut-off files,
 * animated WebP and CMYK or 12-bit JPEG are IMAGE_ERR_FORMAT; a library
 * running out of memory (or refusing an absurd size) is IMAGE_ERR_NOMEM. */
image_status image_decode(const void *data, size_t size, image *out);
/* UTF-8 path. */
image_status image_load_file(const char *path, image *out);
void image_free(image *img); /* accepts NULL and freed images */

/* Shrinks the image (box filter) so neither side exceeds max_side,
 * keeping the aspect ratio. Does nothing if it already fits. */
image_status image_fit(image *img, uint32_t max_side);

/* --- the atlas ----------------------------------------------------------- */

typedef struct image_rect {
  uint32_t x, y, w, h; /* in atlas texels, excluding the border */
} image_rect;

typedef struct image_atlas image_atlas;

image_status image_atlas_create(uint32_t size, image_atlas **out);
void image_atlas_destroy(image_atlas *atlas); /* accepts NULL */

/* The rect of `key` if it is in the atlas. */
int image_atlas_find(const image_atlas *atlas, uint64_t key,
                     image_rect *out);
/* Copies the image in under `key` (or finds it there already).
 * IMAGE_ERR_FULL when it does not fit: clear the atlas and place what the
 * frame needs again. Images larger than the atlas never fit. */
image_status image_atlas_place(image_atlas *atlas, uint64_t key,
                               const image *img, image_rect *out);
/* Forgets every image (pixels stay until overwritten). */
void image_atlas_clear(image_atlas *atlas);

/* Rows changed since image_atlas_mark_clean, for the renderer. */
int image_atlas_dirty(const image_atlas *atlas, const uint8_t **rgba,
                      uint32_t *width, uint32_t *height, uint32_t *y0,
                      uint32_t *y1);
void image_atlas_mark_clean(image_atlas *atlas);

const char *image_status_str(image_status status);

#ifdef __cplusplus
}
#endif

#endif /* UI_IMAGE_H */
