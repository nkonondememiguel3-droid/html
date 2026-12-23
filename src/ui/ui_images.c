/*
 * ui_images.c - see ui_images.h.
 */
#include "ui_mem.h"
#include "ui_images.h"

#include "dom.h"
#include "ui_os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SRC 1024
/* Decoded pictures kept, in bytes; those drawn longest ago go first, and are
 * read again if they are needed. */
#define MAX_PIXELS ((size_t)256 << 20)

typedef struct entry {
  char *key; /* normalized src, for matching saved files */
  char *src; /* as written */
  image img; /* (rgba is NULL while its pixels are not kept) */
  int ok;
  uint64_t used; /* when it was last needed */
  uint32_t id, version;
} entry;

struct ui_images {
  char *folder;
  image_atlas *atlas;
  uint32_t atlas_size;
  entry *e;
  size_t n, cap;
  uint32_t next_id;
  size_t bytes; /* of all pixels kept */
  uint64_t uses;
  int overflowed;
  const ui *ui;
};

static int is_absolute(const char *s) {
  return s[0] == '/' || s[0] == '\\' || (s[0] && s[1] == ':');
}

static int is_url(const char *s) {
  return strstr(s, "://") != NULL || strncmp(s, "data:", 5) == 0;
}

int ui_local_path(const char *folder, const char *src, char *out,
                  size_t cap) {
  if (is_url(src))
    return 0;
  int n = is_absolute(src) ? snprintf(out, cap, "%s", src)
                           : snprintf(out, cap, "%s/%s", folder, src);
  return n > 0 && (size_t)n < cap;
}

static size_t bytes_of(const entry *en) {
  return en->img.rgba != NULL ? (size_t)en->img.width * en->img.height * 4 : 0;
}

static void load(ui_images *m, entry *en) {
  m->bytes -= bytes_of(en);
  image_free(&en->img);
  char path[MAX_SRC * 2];
  en->ok = ui_local_path(m->folder, en->src, path, sizeof path) &&
           image_load_file(path, &en->img) == IMAGE_OK;
  m->bytes += bytes_of(en);
  en->used = ++m->uses;
  while (m->bytes > MAX_PIXELS) {
    entry *old = NULL;
    for (size_t i = 0; i < m->n; ++i)
      if (&m->e[i] != en && m->e[i].img.rgba != NULL &&
          (old == NULL || m->e[i].used < old->used))
        old = &m->e[i];
    if (old == NULL)
      break;
    m->bytes -= bytes_of(old);
    ui_mem_free(old->img.rgba);
    old->img.rgba = NULL; /* its size is still known */
  }
}

static char *dup_str(const char *s) {
  size_t n = strlen(s) + 1;
  char *d = ui_mem_malloc(n);
  if (d != NULL)
    memcpy(d, s, n);
  return d;
}

/* The element's src as a C string; 0 if it has none (or too long). */
static int src_of(const dom_node *el, char *out, size_t size) {
  size_t len = 0;
  const char *v = dom_attr(el, "src", &len);
  if (v == NULL || len == 0 || len >= size)
    return 0;
  memcpy(out, v, len);
  out[len] = '\0';
  return 1;
}

static entry *find(ui_images *m, const char *src, int create) {
  char key[MAX_SRC];
  os_path_key(src, key, sizeof key);
  for (size_t i = 0; i < m->n; ++i)
    if (strcmp(m->e[i].key, key) == 0)
      return &m->e[i];
  if (!create)
    return NULL;
  if (m->n == m->cap) {
    size_t cap = m->cap ? m->cap * 2 : 8;
    entry *e = ui_mem_realloc(m->e, cap * sizeof *e);
    if (e == NULL)
      return NULL;
    m->e = e;
    m->cap = cap;
  }
  entry *en = &m->e[m->n];
  memset(en, 0, sizeof *en);
  en->key = dup_str(key);
  en->src = dup_str(src);
  if (en->key == NULL || en->src == NULL) {
    ui_mem_free(en->key);
    ui_mem_free(en->src);
    return NULL;
  }
  en->id = ++m->next_id;
  ++m->n;
  load(m, en);
  return en;
}

static int is_img(const dom_node *el) {
  size_t len = 0;
  const char *tag = dom_tag(el, &len);
  return tag != NULL && len == 3 && memcmp(tag, "img", 3) == 0;
}

static int size_cb(void *ud, const dom_node *el, float *w, float *h) {
  ui_images *m = ud;
  if (!is_img(el))
    return 0;
  *w = *h = 0; /* no image: only its attributes and CSS size it */
  char src[MAX_SRC];
  if (!src_of(el, src, sizeof src))
    return LAYOUT_REPLACED;
  entry *en = find(m, src, 1);
  if (en != NULL && en->ok) {
    *w = (float)en->img.width;
    *h = (float)en->img.height;
  }
  return LAYOUT_REPLACED;
}

const char *ui_images_folder(const ui_images *m) { return m->folder; }
void ui_images_set_ui(ui_images *m, const ui *u) { m->ui = u; }

int ui_images_size(ui_images *m, const char *src, float *w, float *h) {
  entry *en = find(m, src, 1);
  if (en == NULL || !en->ok)
    return 0;
  *w = (float)en->img.width;
  *h = (float)en->img.height;
  return 1;
}

dl_rect ui_object_rect(const ui *u, const dom_node *el, dl_rect r, float w,
                       float h) {
  const style_computed *cs = u ? style_get(page_styles(ui_page(u)), el) : NULL;
  int fit = cs != NULL ? cs->object_fit : STYLE_FIT_FILL;
  if (fit == STYLE_FIT_FILL || !(w > 0) || !(h > 0))
    return r;
  float kx = r.w / w, ky = r.h / h;
  float whole = kx < ky ? kx : ky; /* the scale at which all of it fits */
  float own = ui_scale(u);
  float k = fit == STYLE_FIT_CONTAIN ? whole
            : fit == STYLE_FIT_COVER ? (kx > ky ? kx : ky)
            : fit == STYLE_FIT_NONE  ? own
                                     : (whole < own ? whole : own);
  dl_rect o = {r.x + (r.w - w * k) / 2, r.y + (r.h - h * k) / 2, w * k, h * k};
  return o;
}

static void draw(ui_images *m, entry *en, dl_list *list, dl_rect rect,
                 dl_radii radii, float opacity) {
  /* the atlas copy: the smallest power-of-two side covering the drawn
   * size, or the image itself when that is no smaller */
  uint32_t natural = en->img.width > en->img.height ? en->img.width
                                                    : en->img.height;
  float drawn = ceilf((rect.w > rect.h ? rect.w : rect.h) * dl_scale(list));
  uint32_t side = 1;
  while ((float)side < drawn && side < natural)
    side *= 2;
  uint32_t cap = m->atlas_size - 2;
  int whole = side >= natural;
  if (whole && natural > cap)
    whole = 0;
  if (side > cap)
    side = cap;
  uint64_t key = (uint64_t)en->id << 40 |
                 (uint64_t)(en->version & 0xFF) << 32 | (whole ? 0 : side);
  image_rect r;
  en->used = ++m->uses;
  if (!image_atlas_find(m->atlas, key, &r)) {
    image_status st;
    if (en->img.rgba == NULL) {
      uint32_t w = en->img.width, h = en->img.height;
      load(m, en);
      if (!en->ok || en->img.width != w || en->img.height != h)
        return; /* it is another file now */
    }
    if (whole) {
      st = image_atlas_place(m->atlas, key, &en->img, &r);
    } else {
      image copy = en->img;
      size_t bytes = (size_t)copy.width * copy.height * 4;
      copy.rgba = ui_mem_malloc(bytes);
      if (copy.rgba == NULL)
        return;
      memcpy(copy.rgba, en->img.rgba, bytes);
      st = image_fit(&copy, side);
      if (st == IMAGE_OK)
        st = image_atlas_place(m->atlas, key, &copy, &r);
      image_free(&copy);
    }
    if (st == IMAGE_ERR_FULL)
      m->overflowed = 1;
    if (st != IMAGE_OK)
      return;
  }
  float a = opacity * 255.0f + 0.5f;
  dl_color tint = {255, 255, 255, (uint8_t)(a > 255 ? 255 : a)};
  dl_image(list, rect, radii,
           dl_make_rect((float)r.x, (float)r.y, (float)r.w, (float)r.h),
           tint);
}

int ui_images_draw(ui_images *m, const char *src, const dom_node *el,
                   dl_list *list, dl_rect r, dl_radii radii, float opacity) {
  entry *en = find(m, src, 0);
  if (en == NULL || !en->ok)
    return 0;
  dl_rect o = ui_object_rect(m->ui, el, r, (float)en->img.width,
                             (float)en->img.height);
  if (memcmp(&o, &r, sizeof o) == 0) {
    draw(m, en, list, r, radii, opacity);
  } else {
    dl_push_clip(list, r, radii);
    draw(m, en, list, o, dl_uniform_radii(0), opacity);
    dl_pop_clip(list);
  }
  return 1;
}

static void paint_cb(void *ud, const dom_node *el, dl_list *list,
                     dl_rect rect, dl_radii radii, float opacity) {
  char src[MAX_SRC];
  if (is_img(el) && src_of(el, src, sizeof src))
    ui_images_draw(ud, src, el, list, rect, radii, opacity);
}

ui_images *ui_images_create(const char *folder, uint32_t atlas_size) {
  if (folder == NULL || atlas_size < 16)
    return NULL;
  ui_images *m = ui_mem_calloc(1, sizeof *m);
  if (m == NULL)
    return NULL;
  m->folder = dup_str(folder);
  m->atlas_size = atlas_size;
  if (m->folder == NULL ||
      image_atlas_create(atlas_size, &m->atlas) != IMAGE_OK) {
    ui_images_destroy(m);
    return NULL;
  }
  return m;
}

void ui_images_destroy(ui_images *m) {
  if (m == NULL)
    return;
  for (size_t i = 0; i < m->n; ++i) {
    image_free(&m->e[i].img);
    ui_mem_free(m->e[i].key);
    ui_mem_free(m->e[i].src);
  }
  ui_mem_free(m->e);
  image_atlas_destroy(m->atlas);
  ui_mem_free(m->folder);
  ui_mem_free(m);
}

void ui_images_handler(ui_images *m, layout_replaced_handler *out) {
  out->size = size_cb;
  out->paint = paint_cb;
  out->userdata = m;
}

int ui_images_file_changed(ui_images *m, const char *path) {
  if (m == NULL || path == NULL)
    return 0;
  entry *en = find(m, path, 0);
  if (en == NULL)
    return 0;
  load(m, en);
  ++en->version; /* its atlas copies are stale */
  return 1;
}

void ui_images_begin_paint(ui_images *m) { m->overflowed = 0; }
int ui_images_overflowed(const ui_images *m) { return m->overflowed; }
void ui_images_clear_atlas(ui_images *m) { image_atlas_clear(m->atlas); }
image_atlas *ui_images_atlas(ui_images *m) { return m->atlas; }
