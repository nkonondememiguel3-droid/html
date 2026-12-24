/*
 * layout_top.h - the top layer: open popovers and modal dialogs, which are
 * placed in the viewport and drawn over everything, whatever they are in.
 * Internal: ui knows which elements those are.
 */
#ifndef UI_LAYOUT_TOP_H
#define UI_LAYOUT_TOP_H

#include "layout.h"

typedef struct layout_top {
  int order;  /* a higher one is above */
  int modal;  /* its ::backdrop is drawn, over everything below */
  /* What position-area is about: the button that opened it. NULL: none */
  const dom_node *anchor;
  float scroll_y; /* of the page, to see where there is room */
} layout_top;

/* 0 if the element (positioned, displayed) is not in the top layer. */
typedef int (*layout_top_fn)(void *userdata, const dom_node *element,
                             layout_top *out);
void layout_set_top(layout_engine *engine, layout_top_fn fn, void *userdata);

/* Does it stay where it is when the page scrolls? */
int layout_is_fixed(const layout_engine *engine, const dom_node *element);

#endif /* UI_LAYOUT_TOP_H */
