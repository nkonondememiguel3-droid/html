#include "ui_mem.h"
#include "display_list.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DL_INITIAL_CAPACITY 256

struct dl_list {
  dl_cmd *cmds;
  size_t count, capacity;
  int clip_depth;
  dl_status error;
};

dl_status dl_create(dl_list **out) {
  if (out == NULL)
    return DL_ERR_INVALID_ARG;
  *out = ui_mem_calloc(1, sizeof **out);
  return *out ? DL_OK : DL_ERR_NOMEM;
}

void dl_destroy(dl_list *list) {
  if (list == NULL)
    return;
  ui_mem_free(list->cmds);
  ui_mem_free(list);
}

void dl_reset(dl_list *list) {
  if (list == NULL)
    return;
  list->count = 0;
  list->clip_depth = 0;
  list->error = DL_OK;
}

static dl_status fail(dl_list *list, dl_status st) {
  if (list->error == DL_OK)
    list->error = st;
  return list->error;
}

static int finite_nonneg(float v) { return isfinite(v) && v >= 0.0f; }

static int valid_rect(dl_rect r) {
  return isfinite(r.x) && isfinite(r.y) && finite_nonneg(r.w) &&
         finite_nonneg(r.h);
}

static int valid_radii(dl_radii r) {
  return finite_nonneg(r.tl) && finite_nonneg(r.tr) && finite_nonneg(r.br) &&
         finite_nonneg(r.bl);
}

static int valid_edges(dl_edges e) {
  return finite_nonneg(e.top) && finite_nonneg(e.right) &&
         finite_nonneg(e.bottom) && finite_nonneg(e.left);
}

static dl_status push(dl_list *list, const dl_cmd *cmd) {
  if (list->count == list->capacity) {
    size_t cap = list->capacity ? list->capacity * 2 : DL_INITIAL_CAPACITY;
    if (cap > SIZE_MAX / sizeof *list->cmds)
      return fail(list, DL_ERR_NOMEM);
    dl_cmd *p = ui_mem_realloc(list->cmds, cap * sizeof *p);
    if (p == NULL)
      return fail(list, DL_ERR_NOMEM);
    list->cmds = p;
    list->capacity = cap;
  }
  list->cmds[list->count++] = *cmd;
  return DL_OK;
}

/* Common entry checks: NULL list and sticky error. */
#define DL_ENTER(list)                                                         \
  do {                                                                         \
    if ((list) == NULL)                                                        \
      return DL_ERR_INVALID_ARG;                                               \
    if ((list)->error != DL_OK)                                                \
      return (list)->error;                                                    \
  } while (0)

dl_status dl_fill_rounded_rect(dl_list *list, dl_rect rect, dl_radii radii,
                               dl_color color) {
  DL_ENTER(list);
  if (!valid_rect(rect) || !valid_radii(radii))
    return fail(list, DL_ERR_INVALID_ARG);
  dl_cmd c = {DL_CMD_FILL, rect, radii, {0, 0, 0, 0}, color};
  return push(list, &c);
}

dl_status dl_fill_rect(dl_list *list, dl_rect rect, dl_color color) {
  dl_radii none = {0, 0, 0, 0};
  return dl_fill_rounded_rect(list, rect, none, color);
}

dl_status dl_border(dl_list *list, dl_rect rect, dl_edges widths,
                    dl_radii radii, dl_color color) {
  DL_ENTER(list);
  if (!valid_rect(rect) || !valid_radii(radii) || !valid_edges(widths))
    return fail(list, DL_ERR_INVALID_ARG);
  dl_cmd c = {DL_CMD_BORDER, rect, radii, widths, color};
  return push(list, &c);
}

dl_status dl_push_clip(dl_list *list, dl_rect rect, dl_radii radii) {
  DL_ENTER(list);
  if (!valid_rect(rect) || !valid_radii(radii))
    return fail(list, DL_ERR_INVALID_ARG);
  if (list->clip_depth >= DL_MAX_CLIP_DEPTH)
    return fail(list, DL_ERR_CLIP_DEPTH);
  dl_cmd c = {DL_CMD_PUSH_CLIP, rect, radii, {0, 0, 0, 0}, {0, 0, 0, 0}};
  dl_status st = push(list, &c);
  if (st == DL_OK)
    ++list->clip_depth;
  return st;
}

dl_status dl_pop_clip(dl_list *list) {
  DL_ENTER(list);
  if (list->clip_depth == 0)
    return fail(list, DL_ERR_CLIP_UNDERFLOW);
  dl_cmd c;
  memset(&c, 0, sizeof c);
  c.type = DL_CMD_POP_CLIP;
  dl_status st = push(list, &c);
  if (st == DL_OK)
    --list->clip_depth;
  return st;
}

dl_status dl_glyph(dl_list *list, dl_rect rect, dl_rect uv, dl_color color) {
  DL_ENTER(list);
  if (!valid_rect(rect) || !valid_rect(uv) || uv.x < 0 || uv.y < 0)
    return fail(list, DL_ERR_INVALID_ARG);
  dl_cmd c;
  memset(&c, 0, sizeof c);
  c.type = DL_CMD_GLYPH;
  c.rect = rect;
  c.uv = uv;
  c.color = color;
  return push(list, &c);
}

dl_status dl_image(dl_list *list, dl_rect rect, dl_radii radii, dl_rect uv,
                   dl_color color) {
  DL_ENTER(list);
  if (!valid_rect(rect) || !valid_rect(uv) || uv.x < 0 || uv.y < 0 ||
      !valid_radii(radii))
    return fail(list, DL_ERR_INVALID_ARG);
  dl_cmd c;
  memset(&c, 0, sizeof c);
  c.type = DL_CMD_IMAGE;
  c.rect = rect;
  c.radii = radii;
  c.uv = uv;
  c.color = color;
  return push(list, &c);
}

dl_status dl_shadow(dl_list *list, dl_rect rect, dl_radii radii,
                    dl_shadow_shape shape, dl_color color) {
  DL_ENTER(list);
  if (!valid_rect(rect) || !valid_radii(radii) || !isfinite(shape.dx) ||
      !isfinite(shape.dy) || !isfinite(shape.spread) ||
      !isfinite(shape.blur) || shape.blur < 0)
    return fail(list, DL_ERR_INVALID_ARG);
  dl_cmd c;
  memset(&c, 0, sizeof c);
  c.type = DL_CMD_SHADOW;
  c.rect = rect;
  c.radii = radii;
  c.shadow = shape;
  c.color = color;
  return push(list, &c);
}

dl_status dl_error(const dl_list *list) {
  if (list == NULL)
    return DL_ERR_INVALID_ARG;
  if (list->error != DL_OK)
    return list->error;
  return list->clip_depth == 0 ? DL_OK : DL_ERR_CLIP_UNBALANCED;
}

size_t dl_count(const dl_list *list) { return list ? list->count : 0; }

const dl_cmd *dl_commands(const dl_list *list) {
  return list ? list->cmds : NULL;
}

const char *dl_status_str(dl_status status) {
  switch (status) {
  case DL_OK:
    return "ok";
  case DL_ERR_INVALID_ARG:
    return "invalid argument";
  case DL_ERR_NOMEM:
    return "out of memory";
  case DL_ERR_CLIP_UNDERFLOW:
    return "clip pop without push";
  case DL_ERR_CLIP_DEPTH:
    return "clips nested too deeply";
  case DL_ERR_CLIP_UNBALANCED:
    return "clips left open";
  }
  return "unknown error";
}
