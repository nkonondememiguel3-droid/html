/*
 * text_layout.h - connects the text system to layout and painting.
 *
 *   text_layout tl;
 *   text_layout_init(&tl, ts);
 *   layout_text_measurer m;
 *   text_layout_measurer(&tl, &m);
 *   layout_set_measurer(engine, &m);   // real advances, bidi, UAX #14
 *   ...
 *   tl.scale = window_scale;           // physical px per CSS px
 *   text_layout_prepare(&tl, engine);  // rasterize the frame's glyphs
 *   layout_paint(engine, list, scroll, tl.scale, text_layout_paint, &tl);
 *
 * Layout works in CSS px (fonts at their computed size); painting sets the
 * fonts at size * scale, so text stays sharp on high-DPI screens.
 */
#ifndef UI_TEXT_LAYOUT_H
#define UI_TEXT_LAYOUT_H

#include "layout.h"
#include "text.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct text_layout {
  text_system *ts;
  float scale;        /* painting: physical px per CSS px (default 1) */
  text_status status; /* first painting error since text_layout_prepare */
} text_layout;

void text_layout_init(text_layout *tl, text_system *ts);

/* Measurer callbacks for layout_set_measurer; userdata is `tl`, which
 * must outlive their use. */
void text_layout_measurer(text_layout *tl, layout_text_measurer *out);

/* The font of a computed style, at size * scale. `families` points into
 * the style. */
text_font text_layout_font(const style_computed *style, float scale);

/* Shapes and rasterizes every glyph of the engine's text runs at
 * tl->scale (in parallel when the text system has a pool), so painting
 * finds them all in the atlas. Resets tl->status. */
text_status text_layout_prepare(text_layout *tl, const layout_engine *engine);

/* A layout_text_paint_fn: pass the text_layout as userdata. Draws the
 * run's glyphs and its text decorations. */
void text_layout_paint(dl_list *list, const layout_text_run *run,
                       dl_color color, void *tl);

#ifdef __cplusplus
}
#endif

#endif /* UI_TEXT_LAYOUT_H */
