/*
 * layout.h - box layout: turns a styled document into positioned boxes,
 * text runs and a display list.
 *
 * Supported: block flow with margin collapsing, inline formatting with
 * line breaking and white-space modes, inline-block, flexbox (direction,
 * wrap, grow/shrink, basis, alignment, gaps, order, auto margins), grid,
 * relative/absolute/fixed positioning, overflow clipping, list markers,
 * transforms.
 * Coordinates are CSS pixels from the top-left of the document. As in
 * CSS, boxes are laid out as if there were no transforms; those apply to
 * the painted result, to hit tests and to how far one can scroll.
 *
 * Text is measured through a callback so the text module (or a test) can
 * supply real font metrics; without one, a fixed-advance approximation
 * is used (advance 0.5em per character, ascent 0.8em, descent 0.2em).
 */
#ifndef UI_LAYOUT_H
#define UI_LAYOUT_H

#include "display_list.h"
#include "dom.h"
#include "style.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum layout_status {
  LAYOUT_OK = 0,
  LAYOUT_ERR_INVALID_ARG,
  LAYOUT_ERR_NOMEM
} layout_status;

typedef struct layout_rect {
  float x, y, w, h;
} layout_rect;

typedef struct layout_font_metrics {
  float ascent;   /* above the baseline, px, positive */
  float descent;  /* below the baseline, px, positive */
  float line_gap; /* extra space for line-height: normal */
} layout_font_metrics;

/* The engine caches what advance, metrics and breaks return (by font and
 * bytes, across runs), so their results must depend only on the text and
 * on the style's font-family, font-size, font-weight, font-style and
 * letter-spacing. layout_set_measurer drops the cache: set the measurer
 * again if what it measures with changes. */
typedef struct layout_text_measurer {
  /* Width in px of a UTF-8 run set in `style`, including letter-spacing. */
  float (*advance)(const char *utf8, size_t len, const style_computed *style,
                   void *userdata);
  layout_font_metrics (*metrics)(const style_computed *style, void *userdata);
  void *userdata;
  /* Optional: line break opportunities inside a word (UAX #14). Sets
   * out[i] nonzero where a line may break before byte i. Without it,
   * lines break at spaces only. */
  void (*breaks)(const char *utf8, size_t len, uint8_t *out, void *userdata);
  /* Optional: bidi embedding levels (UAX #9), one per byte, of one or
   * more paragraphs (split at '\n') with base direction `base` (0 ltr,
   * 1 rtl). Without it, all text takes the paragraph's direction. */
  void (*bidi)(const char *utf8, size_t len, int base, uint8_t *levels,
               void *userdata);
} layout_text_measurer;

typedef struct layout_box_info {
  layout_rect border_box, padding_box, content_box;
  float margin[4], border[4], padding[4]; /* STYLE_TOP.. */
} layout_box_info;

/* A line's piece of one text node (or a list marker), ready to draw. */
typedef struct layout_text_run {
  const dom_node *node;        /* the text node; NULL for list markers */
  const style_computed *style; /* of the parent element */
  const char *text;            /* UTF-8, whitespace already processed */
  size_t len;
  float x, baseline, width;
  float ascent, descent;
  float opacity; /* product of ancestors' opacity */
  uint8_t level; /* bidi level: odd = right-to-left; text is logical */
} layout_text_run;

typedef struct layout_engine layout_engine;

/* `doc` and `styles` must outlive the engine. Uses the style engine's
 * layout slot of each element. */
layout_status layout_create(dom_document *doc, style_engine *styles,
                            layout_engine **out);
void layout_destroy(layout_engine *engine); /* accepts NULL */

/* NULL restores the built-in approximation. The struct is copied. */
void layout_set_measurer(layout_engine *engine,
                         const layout_text_measurer *measurer);
/* The measurer in use (the built-in one if none was set). */
void layout_get_measurer(const layout_engine *engine,
                         layout_text_measurer *out);

/* Replaced elements: img, input, textarea, select, button, canvas, video
 * and audio are offered to `size`. Returning 1 makes the element replaced: it
 * gets no child boxes, is sized from its natural size (*w, *h in CSS px;
 * a negative value: none), the width/height attributes and CSS, and its
 * content box is drawn by `paint`. Returning 0 lays it out as usual.
 * Without a handler, img is replaced with a natural size of 0 x 0 (so
 * only its attributes and CSS size it) and the rest lay out as usual. */
enum {
  LAYOUT_NOT_REPLACED = 0,
  LAYOUT_REPLACED = 1,          /* its natural size has an aspect ratio */
  LAYOUT_REPLACED_NO_RATIO = 2  /* form controls: width and height apart */
};
typedef struct layout_replaced_handler {
  /* Returns one of LAYOUT_NOT_REPLACED / REPLACED / REPLACED_NO_RATIO. */
  int (*size)(void *userdata, const dom_node *element, float *w, float *h);
  /* `rect`: the content box in list coordinates (scrolled and scaled),
   * `radii`: its rounding, `opacity`: the element's. May be NULL. */
  void (*paint)(void *userdata, const dom_node *element, dl_list *list,
                dl_rect rect, dl_radii radii, float opacity);
  void *userdata;
} layout_replaced_handler;

/* NULL removes the handler. The struct is copied. Takes effect at the
 * next full layout (pass force to layout_run). */
void layout_set_replaced(layout_engine *engine,
                         const layout_replaced_handler *handler);

/* Lays the document out in a viewport of the given size. Call after
 * style_compute and before clearing the DOM dirty flags: when nothing is
 * dirty and the viewport is unchanged, no work is done and *changed is
 * 0. Pass force to relayout regardless (for example after changing the
 * measurer). */
layout_status layout_run(layout_engine *engine, float viewport_w,
                         float viewport_h, int force, int *changed);

/* Geometry of an element's box; 0 if it has none (display: none,
 * detached, or not laid out yet). For an inline element spanning several
 * lines this is the union of its fragments. */
int layout_box(const layout_engine *engine, const dom_node *element,
               layout_box_info *out);

/* Where the border box shows in the document, transforms included: the
 * upright rectangle around it. 0 as for layout_box. */
int layout_bounding_box(const layout_engine *engine, const dom_node *element,
                        layout_rect *out);
/* Turns a point of the document as seen (*x, *y) into the coordinates that
 * layout_box gives for `element`: undoes the transforms on it and around
 * it. 0 if it has no box or is scaled down to nothing. */
int layout_to_local(const layout_engine *engine, const dom_node *element,
                    float *x, float *y);

/* The document's scrollable size: the union of the root's box and all
 * boxes that are not clipped. */
float layout_document_width(const layout_engine *engine);
float layout_document_height(const layout_engine *engine);

/* Scrolling. Every element that clips its overflow (overflow other than
 * visible) is a scroll container; its contents move by its scroll offset.
 * Offsets are kept per element across layouts and clamped to the range
 * at each layout_run. Changing one does not reflow: the next layout_run
 * only moves boxes. overflow: auto and scroll also draw a scrollbar
 * thumb. (The viewport's scroll is layout_paint's scroll_y.) */
typedef struct layout_scroll {
  float x, y;           /* current offset */
  float max_x, max_y;   /* range: [0, max] */
  layout_rect viewport; /* the padding box: what shows the contents */
} layout_scroll;

/* 0 if `element` is not a laid-out scroll container. */
int layout_scroll_get(const layout_engine *engine, const dom_node *element,
                      layout_scroll *out);
/* LAYOUT_ERR_INVALID_ARG if `element` is not a scroll container. */
layout_status layout_scroll_set(layout_engine *engine,
                                const dom_node *element, float x, float y);

/* The element drawn at (x, y), honoring paint order and clipping;
 * NULL if none (the root element covers the whole viewport). */
dom_node *layout_hit_test(const layout_engine *engine, float x, float y);
/* The same for a point in the viewport, with the page scrolled down by
 * scroll_y (as painted by layout_paint): fixed boxes do not scroll. */
dom_node *layout_hit_test_viewport(const layout_engine *engine, float x,
                                   float y, float scroll_y);

/* Text runs in paint order. Valid until the next layout_run. */
size_t layout_text_runs(const layout_engine *engine,
                        const layout_text_run **out);

/* Draws a text run; supplied by the text module. */
typedef void (*layout_text_paint_fn)(dl_list *list,
                                     const layout_text_run *run,
                                     dl_color color, void *userdata);

/* Appends the document's drawing commands to `list` in paint order:
 * backgrounds, borders, clips, and text through `paint_text` (may be
 * NULL to skip text). Coordinates are (css_px - scroll) * scale, so
 * `scale` converts CSS pixels to the window's physical pixels; fixed
 * elements ignore `scroll_y`. Runs passed to `paint_text` are already
 * converted. Borders are drawn solid whatever their style. */
layout_status layout_paint(const layout_engine *engine, dl_list *list,
                           float scroll_y, float scale,
                           layout_text_paint_fn paint_text, void *userdata);

const char *layout_status_str(layout_status status);

#ifdef __cplusplus
}
#endif

#endif /* UI_LAYOUT_H */
