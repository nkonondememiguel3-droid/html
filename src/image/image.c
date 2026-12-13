/*
 * image.c - decoding through stb_image; box-filter fitting; a shelf
 * packer for the RGBA image atlas.
 */
#include "image.h"

#include "stb_image.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

/* --- decoding --------------------------------------------------------------- */

image_status image_decode(const void *data, size_t size, image *out) {
  if (out != NULL)
    memset(out, 0, sizeof *out);
  if (data == NULL || size == 0 || out == NULL || size > INT_MAX)
    return IMAGE_ERR_INVALID_ARG;
  int w, h, comp;
  if (!stbi_info_from_memory(data, (int)size, &w, &h, &comp) || w <= 0 ||
      h <= 0 || w > IMAGE_MAX_SIDE || h > IMAGE_MAX_SIDE)
    return IMAGE_ERR_FORMAT;
  unsigned char *px = stbi_load_from_memory(data, (int)size, &w, &h, &comp, 4);
  if (px == NULL)
    return IMAGE_ERR_FORMAT;
  /* hand back memory the caller frees with free() */
  size_t bytes = (size_t)w * (size_t)h * 4;
  uint8_t *copy = malloc(bytes);
  if (copy == NULL) {
    stbi_image_free(px);
    return IMAGE_ERR_NOMEM;
  }
  memcpy(copy, px, bytes);
  stbi_image_free(px);
  out->width = (uint32_t)w;
  out->height = (uint32_t)h;
  out->rgba = copy;
  return IMAGE_OK;
}

static wchar_t *widen(const char *utf8) {
  int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL,
                              0);
  if (n <= 0)
    return NULL;
  wchar_t *w = malloc((size_t)n * sizeof *w);
  if (w != NULL)
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, n);
  return w;
}

image_status image_load_file(const char *path, image *out) {
  if (out != NULL)
    memset(out, 0, sizeof *out);
  if (path == NULL || out == NULL)
    return IMAGE_ERR_INVALID_ARG;
  wchar_t *wpath = widen(path);
  if (wpath == NULL)
    return IMAGE_ERR_IO;
  HANDLE f = CreateFileW(wpath, GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  free(wpath);
  if (f == INVALID_HANDLE_VALUE)
    return IMAGE_ERR_IO;
  LARGE_INTEGER size;
  image_status st = IMAGE_ERR_IO;
  if (GetFileSizeEx(f, &size) && size.QuadPart > 0 &&
      size.QuadPart < INT_MAX) {
    DWORD n = (DWORD)size.QuadPart, got = 0;
    void *buf = malloc(n);
    if (buf == NULL)
      st = IMAGE_ERR_NOMEM;
    else if (ReadFile(f, buf, n, &got, NULL) && got == n)
      st = image_decode(buf, n, out);
    free(buf);
  }
  CloseHandle(f);
  return st;
}

void image_free(image *img) {
  if (img == NULL)
    return;
  free(img->rgba);
  memset(img, 0, sizeof *img);
}

/* --- fitting ---------------------------------------------------------------- */

/* Each target pixel averages the source pixels it covers (whole pixels,
 * by index ranges), colour weighted by alpha so transparent pixels do not
 * bleed their colour into the edges. */
image_status image_fit(image *img, uint32_t max_side) {
  if (img == NULL || img->rgba == NULL || max_side == 0)
    return IMAGE_ERR_INVALID_ARG;
  uint32_t w = img->width, h = img->height;
  if (w <= max_side && h <= max_side)
    return IMAGE_OK;
  uint32_t nw, nh;
  if (w >= h) {
    nw = max_side;
    nh = (uint32_t)(((uint64_t)h * max_side + w / 2) / w);
  } else {
    nh = max_side;
    nw = (uint32_t)(((uint64_t)w * max_side + h / 2) / h);
  }
  if (nw == 0)
    nw = 1;
  if (nh == 0)
    nh = 1;
  uint8_t *dst = malloc((size_t)nw * nh * 4);
  if (dst == NULL)
    return IMAGE_ERR_NOMEM;
  for (uint32_t y = 0; y < nh; ++y) {
    uint32_t sy0 = (uint32_t)((uint64_t)y * h / nh);
    uint32_t sy1 = (uint32_t)((uint64_t)(y + 1) * h / nh);
    if (sy1 <= sy0)
      sy1 = sy0 + 1;
    for (uint32_t x = 0; x < nw; ++x) {
      uint32_t sx0 = (uint32_t)((uint64_t)x * w / nw);
      uint32_t sx1 = (uint32_t)((uint64_t)(x + 1) * w / nw);
      if (sx1 <= sx0)
        sx1 = sx0 + 1;
      uint64_t r = 0, g = 0, b = 0, a = 0, n = 0;
      for (uint32_t sy = sy0; sy < sy1; ++sy)
        for (uint32_t sx = sx0; sx < sx1; ++sx) {
          const uint8_t *p = &img->rgba[((size_t)sy * w + sx) * 4];
          r += (uint64_t)p[0] * p[3];
          g += (uint64_t)p[1] * p[3];
          b += (uint64_t)p[2] * p[3];
          a += p[3];
          ++n;
        }
      uint8_t *q = &dst[((size_t)y * nw + x) * 4];
      q[0] = a ? (uint8_t)((r + a / 2) / a) : 0;
      q[1] = a ? (uint8_t)((g + a / 2) / a) : 0;
      q[2] = a ? (uint8_t)((b + a / 2) / a) : 0;
      q[3] = (uint8_t)((a + n / 2) / n);
    }
  }
  free(img->rgba);
  img->rgba = dst;
  img->width = nw;
  img->height = nh;
  return IMAGE_OK;
}

/* --- the atlas ---------------------------------------------------------------- */

typedef struct slot {
  uint64_t key;
  image_rect r;
} slot;

typedef struct shelf {
  uint32_t y, h, x; /* x: first free column */
} shelf;

struct image_atlas {
  uint32_t size;
  uint8_t *px;
  slot *slots;
  size_t nslots, cap_slots;
  shelf *shelves;
  size_t nshelves, cap_shelves;
  uint32_t y0, y1; /* dirty rows */
};

static int grow(void **p, size_t *cap, size_t need, size_t size) {
  if (need <= *cap)
    return 1;
  size_t n = *cap ? *cap * 2 : 16;
  while (n < need)
    n *= 2;
  void *q = realloc(*p, n * size);
  if (q == NULL)
    return 0;
  *p = q;
  *cap = n;
  return 1;
}

image_status image_atlas_create(uint32_t size, image_atlas **out) {
  if (out == NULL)
    return IMAGE_ERR_INVALID_ARG;
  *out = NULL;
  if (size == 0 || size > IMAGE_MAX_SIDE)
    return IMAGE_ERR_INVALID_ARG;
  image_atlas *a = calloc(1, sizeof *a);
  if (a == NULL)
    return IMAGE_ERR_NOMEM;
  a->px = calloc((size_t)size * size, 4);
  if (a->px == NULL) {
    free(a);
    return IMAGE_ERR_NOMEM;
  }
  a->size = size;
  a->y0 = 0;
  a->y1 = size; /* uploaded whole the first time */
  *out = a;
  return IMAGE_OK;
}

void image_atlas_destroy(image_atlas *a) {
  if (a == NULL)
    return;
  free(a->px);
  free(a->slots);
  free(a->shelves);
  free(a);
}

int image_atlas_find(const image_atlas *a, uint64_t key, image_rect *out) {
  if (a == NULL)
    return 0;
  for (size_t i = 0; i < a->nslots; ++i)
    if (a->slots[i].key == key) {
      if (out != NULL)
        *out = a->slots[i].r;
      return 1;
    }
  return 0;
}

void image_atlas_clear(image_atlas *a) {
  if (a == NULL)
    return;
  a->nslots = 0;
  a->nshelves = 0;
}

/* A cell of cw x ch (border included): the first shelf tall enough with
 * room, else a new shelf below the last. */
static int allocate(image_atlas *a, uint32_t cw, uint32_t ch, uint32_t *x,
                    uint32_t *y) {
  if (cw > a->size || ch > a->size)
    return 0;
  for (size_t i = 0; i < a->nshelves; ++i) {
    shelf *s = &a->shelves[i];
    if (ch <= s->h && s->x + cw <= a->size) {
      *x = s->x;
      *y = s->y;
      s->x += cw;
      return 1;
    }
  }
  uint32_t top = 0;
  if (a->nshelves > 0) {
    const shelf *last = &a->shelves[a->nshelves - 1];
    top = last->y + last->h;
  }
  if (top + ch > a->size ||
      !grow((void **)&a->shelves, &a->cap_shelves, a->nshelves + 1,
            sizeof *a->shelves))
    return 0;
  shelf *s = &a->shelves[a->nshelves++];
  s->y = top;
  s->h = ch;
  s->x = cw;
  *x = 0;
  *y = top;
  return 1;
}

/* Copies the image with a 1 px border repeating its edge pixels. */
static void blit(image_atlas *a, const image *img, uint32_t x, uint32_t y) {
  uint32_t w = img->width, h = img->height;
  for (uint32_t row = 0; row < h + 2; ++row) {
    uint32_t sy = row == 0 ? 0 : row > h ? h - 1 : row - 1;
    uint8_t *d = &a->px[((size_t)(y + row) * a->size + x) * 4];
    const uint8_t *s = &img->rgba[(size_t)sy * w * 4];
    memcpy(d, s, 4);
    memcpy(d + 4, s, (size_t)w * 4);
    memcpy(d + 4 + (size_t)w * 4, s + (size_t)(w - 1) * 4, 4);
  }
  if (a->y0 == a->y1) {
    a->y0 = y;
    a->y1 = y + h + 2;
  } else {
    if (y < a->y0)
      a->y0 = y;
    if (y + h + 2 > a->y1)
      a->y1 = y + h + 2;
  }
}

image_status image_atlas_place(image_atlas *a, uint64_t key, const image *img,
                               image_rect *out) {
  if (a == NULL || img == NULL || img->rgba == NULL || img->width == 0 ||
      img->height == 0)
    return IMAGE_ERR_INVALID_ARG;
  if (image_atlas_find(a, key, out))
    return IMAGE_OK;
  if (img->width > a->size - 2 || img->height > a->size - 2 ||
      a->size < 3)
    return IMAGE_ERR_FULL;
  if (!grow((void **)&a->slots, &a->cap_slots, a->nslots + 1,
            sizeof *a->slots))
    return IMAGE_ERR_NOMEM;
  uint32_t x, y;
  if (!allocate(a, img->width + 2, img->height + 2, &x, &y))
    return IMAGE_ERR_FULL;
  blit(a, img, x, y);
  slot *s = &a->slots[a->nslots++];
  s->key = key;
  s->r.x = x + 1;
  s->r.y = y + 1;
  s->r.w = img->width;
  s->r.h = img->height;
  if (out != NULL)
    *out = s->r;
  return IMAGE_OK;
}

int image_atlas_dirty(const image_atlas *a, const uint8_t **rgba,
                      uint32_t *width, uint32_t *height, uint32_t *y0,
                      uint32_t *y1) {
  if (a == NULL)
    return 0;
  if (rgba != NULL)
    *rgba = a->px;
  if (width != NULL)
    *width = a->size;
  if (height != NULL)
    *height = a->size;
  if (y0 != NULL)
    *y0 = a->y0;
  if (y1 != NULL)
    *y1 = a->y1;
  return a->y0 != a->y1;
}

void image_atlas_mark_clean(image_atlas *a) {
  if (a != NULL)
    a->y0 = a->y1 = 0;
}

const char *image_status_str(image_status s) {
  switch (s) {
  case IMAGE_OK:
    return "ok";
  case IMAGE_ERR_INVALID_ARG:
    return "invalid argument";
  case IMAGE_ERR_NOMEM:
    return "out of memory";
  case IMAGE_ERR_IO:
    return "I/O error";
  case IMAGE_ERR_FORMAT:
    return "not a supported image";
  case IMAGE_ERR_FULL:
    return "atlas full";
  }
  return "unknown status";
}
