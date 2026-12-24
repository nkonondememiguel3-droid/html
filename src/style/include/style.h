/*
 * style.h - CSS for a dom_document: stylesheets, selector matching, the
 * cascade and computed values.
 *
 * A style_engine is bound to one document. It reads the document's
 * <style> elements and style="" attributes, plus any sheets added with
 * style_add_sheet, and computes a style_computed for every element.
 * style_compute is incremental: it uses the DOM's dirty flags and only
 * redoes subtrees that changed. It does not clear those flags; whoever
 * runs layout and paint afterwards does (dom_clear_dirty_subtree).
 *
 * Computed values follow CSS: lengths in CSS px with em, rem, vw and vh
 * resolved; percentages that depend on layout stay percentages; colors are
 * sRGB with straight alpha.
 *
 * Not supported yet (declarations are ignored and reported): pseudo-
 * elements other than ::before and ::after, at-rules other than @media and
 * @keyframes, 3D transforms, gradients, background images.
 */
#ifndef STYLE_H
#define STYLE_H

#include "dom.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum style_status {
  STYLE_OK = 0,
  STYLE_ERR_INVALID_ARG,
  STYLE_ERR_NOMEM,
  STYLE_ERR_NOT_FOUND
} style_status;

/* --- computed values ---------------------------------------------------- */

typedef struct style_color {
  uint8_t r, g, b, a;
} style_color;

typedef enum style_unit {
  STYLE_UNIT_PX = 0,
  STYLE_UNIT_PERCENT,
  STYLE_UNIT_AUTO,
  STYLE_UNIT_NONE,    /* max-width: none */
  STYLE_UNIT_NORMAL,  /* line-height: normal */
  STYLE_UNIT_NUMBER,  /* line-height: 1.5 */
  STYLE_UNIT_CONTENT, /* flex-basis: content */
  STYLE_UNIT_CALC,    /* math with percentages: calc(100% - 20px) */
  STYLE_UNIT_FIT      /* width: fit-content */
} style_unit;

typedef struct style_calc style_calc;

typedef struct style_length {
  float value;
  uint8_t unit; /* style_unit */
  const style_calc *calc; /* CALC; engine-owned, like the strings below */
} style_length;

/* A PX, PERCENT or CALC length in px, percentages taken of percent_base;
 * 0 for the other units. */
float style_length_px(style_length length, float percent_base);

enum { STYLE_TOP = 0, STYLE_RIGHT, STYLE_BOTTOM, STYLE_LEFT };
/* Corner order for border_radius. */
enum { STYLE_TOP_LEFT = 0, STYLE_TOP_RIGHT, STYLE_BOTTOM_RIGHT,
       STYLE_BOTTOM_LEFT };

typedef enum { STYLE_DISPLAY_INLINE = 0, STYLE_DISPLAY_BLOCK,
               STYLE_DISPLAY_INLINE_BLOCK, STYLE_DISPLAY_FLEX,
               STYLE_DISPLAY_INLINE_FLEX, STYLE_DISPLAY_LIST_ITEM,
               STYLE_DISPLAY_NONE, STYLE_DISPLAY_GRID,
               STYLE_DISPLAY_INLINE_GRID } style_display;
typedef enum { STYLE_POSITION_STATIC = 0, STYLE_POSITION_RELATIVE,
               STYLE_POSITION_ABSOLUTE, STYLE_POSITION_FIXED,
               STYLE_POSITION_STICKY } style_position;
typedef enum { STYLE_BOX_CONTENT = 0, STYLE_BOX_BORDER } style_box_sizing;
typedef enum { STYLE_OVERFLOW_VISIBLE = 0, STYLE_OVERFLOW_HIDDEN,
               STYLE_OVERFLOW_CLIP, STYLE_OVERFLOW_SCROLL,
               STYLE_OVERFLOW_AUTO } style_overflow;
typedef enum { STYLE_VISIBILITY_VISIBLE = 0, STYLE_VISIBILITY_HIDDEN,
               STYLE_VISIBILITY_COLLAPSE } style_visibility;
typedef enum { STYLE_LIST_DISC = 0, STYLE_LIST_CIRCLE, STYLE_LIST_SQUARE,
               STYLE_LIST_DECIMAL, STYLE_LIST_LOWER_ALPHA,
               STYLE_LIST_UPPER_ALPHA, STYLE_LIST_LOWER_ROMAN,
               STYLE_LIST_UPPER_ROMAN, STYLE_LIST_NONE,
               STYLE_LIST_CLOSED, STYLE_LIST_OPEN } style_list_type;
typedef enum { STYLE_LIST_OUTSIDE = 0, STYLE_LIST_INSIDE } style_list_position;

typedef enum { STYLE_WS_NORMAL = 0, STYLE_WS_NOWRAP, STYLE_WS_PRE,
               STYLE_WS_PRE_WRAP, STYLE_WS_PRE_LINE } style_white_space;
typedef enum { STYLE_TEXT_ALIGN_START = 0, STYLE_TEXT_ALIGN_END,
               STYLE_TEXT_ALIGN_LEFT, STYLE_TEXT_ALIGN_RIGHT,
               STYLE_TEXT_ALIGN_CENTER, STYLE_TEXT_ALIGN_JUSTIFY }
    style_text_align;
typedef enum { STYLE_BORDER_NONE = 0, STYLE_BORDER_HIDDEN, STYLE_BORDER_SOLID,
               STYLE_BORDER_DASHED, STYLE_BORDER_DOTTED, STYLE_BORDER_DOUBLE,
               STYLE_BORDER_GROOVE, STYLE_BORDER_RIDGE, STYLE_BORDER_INSET,
               STYLE_BORDER_OUTSET } style_border_style;
typedef enum { STYLE_DIR_LTR = 0, STYLE_DIR_RTL } style_direction;
typedef enum { STYLE_FONT_NORMAL = 0, STYLE_FONT_ITALIC,
               STYLE_FONT_OBLIQUE } style_font_style;
typedef enum { STYLE_FLEX_ROW = 0, STYLE_FLEX_ROW_REVERSE, STYLE_FLEX_COLUMN,
               STYLE_FLEX_COLUMN_REVERSE } style_flex_direction;
typedef enum { STYLE_FLEX_NOWRAP = 0, STYLE_FLEX_WRAP,
               STYLE_FLEX_WRAP_REVERSE } style_flex_wrap;
/* Shared by justify-content, align-items, align-self and align-content.
 * AUTO only appears in align-self; NORMAL is resolved per property. */
typedef enum { STYLE_ALIGN_AUTO = 0, STYLE_ALIGN_NORMAL, STYLE_ALIGN_STRETCH,
               STYLE_ALIGN_START, STYLE_ALIGN_END, STYLE_ALIGN_CENTER,
               STYLE_ALIGN_BASELINE, STYLE_ALIGN_SPACE_BETWEEN,
               STYLE_ALIGN_SPACE_AROUND, STYLE_ALIGN_SPACE_EVENLY }
    style_align;
/* position-area, in one direction: before is left of or above the anchor;
 * SPAN_AFTER starts where the anchor does and goes right or down. */
typedef enum { STYLE_AREA_CENTER = 0, STYLE_AREA_BEFORE, STYLE_AREA_AFTER,
               STYLE_AREA_SPAN_BEFORE, STYLE_AREA_SPAN_AFTER } style_area;
typedef enum { STYLE_CURSOR_AUTO = 0, STYLE_CURSOR_DEFAULT,
               STYLE_CURSOR_POINTER, STYLE_CURSOR_TEXT, STYLE_CURSOR_MOVE,
               STYLE_CURSOR_NOT_ALLOWED, STYLE_CURSOR_WAIT,
               STYLE_CURSOR_CROSSHAIR, STYLE_CURSOR_GRAB,
               STYLE_CURSOR_EW_RESIZE, STYLE_CURSOR_NS_RESIZE,
               STYLE_CURSOR_NONE }
    style_cursor;
typedef enum { STYLE_FIT_FILL = 0, STYLE_FIT_CONTAIN, STYLE_FIT_COVER,
               STYLE_FIT_NONE, STYLE_FIT_SCALE_DOWN } style_object_fit;
enum { STYLE_DECORATION_UNDERLINE = 1, STYLE_DECORATION_OVERLINE = 2,
       STYLE_DECORATION_LINE_THROUGH = 4 };

/* --- grid --------------------------------------------------------------- */

/* A track is as large as its min and max sizing functions let it be. */
typedef enum { STYLE_TRACK_LENGTH = 0, /* length */
               STYLE_TRACK_AUTO, STYLE_TRACK_MIN_CONTENT,
               STYLE_TRACK_MAX_CONTENT,
               STYLE_TRACK_FR /* fr; only as a maximum */ } style_track_kind;
typedef struct style_track_size {
  uint8_t kind; /* style_track_kind */
  float fr;
  style_length length;
} style_track_size;
typedef struct style_track {
  style_track_size min, max;
  uint8_t fit; /* fit-content(max.length) */
} style_track;

/* "[name]" at a line of a template: line 0 is before the first track. */
typedef struct style_grid_name {
  const char *name;
  uint32_t line;
  uint8_t in_repeat; /* written inside repeat(auto-fill/fit, ...) */
} style_grid_name;

/* A track list. Tracks [rep_begin, rep_end) are to be repeated as often as
 * they fit (none if both are 0); auto-fit drops the copies left empty. */
typedef struct style_grid_tracks {
  const style_track *tracks;
  const style_grid_name *names;
  uint32_t n, nnames;
  uint32_t rep_begin, rep_end;
  uint8_t rep_fit;
} style_grid_tracks;

typedef struct style_grid_area {
  const char *name;
  uint32_t row, row_end, col, col_end; /* lines, from 0 */
} style_grid_area;
typedef struct style_grid_areas {
  const style_grid_area *areas;
  uint32_t n, rows, cols;
} style_grid_areas;

/* An edge of an item: all zero is auto; else line `number` (from 1, or -1
 * at the end) counting only those called `name` if there is one, or, with
 * `span`, that many tracks. */
typedef struct style_grid_line {
  const char *name;
  int number;
  uint8_t span;
} style_grid_line;
enum { STYLE_GRID_ROW_START = 0, STYLE_GRID_COLUMN_START, STYLE_GRID_ROW_END,
       STYLE_GRID_COLUMN_END };
enum { STYLE_GRID_FLOW_COLUMN = 1, STYLE_GRID_FLOW_DENSE = 2 }; /* bits */

/* --- effects -------------------------------------------------------------- */

typedef struct style_shadow {
  float x, y, blur, spread; /* px */
  style_color color;
  uint8_t inset;
} style_shadow;
typedef struct style_shadows {
  const style_shadow *items; /* the first is drawn on top */
  uint32_t n;
} style_shadows;

/* One function of `transform`. */
typedef enum { STYLE_TRANSFORM_TRANSLATE = 0, /* v: x, y in px, then in % */
               STYLE_TRANSFORM_SCALE,         /* v: x, y */
               STYLE_TRANSFORM_ROTATE,        /* v: degrees, clockwise */
               STYLE_TRANSFORM_SKEW,          /* v: x, y in degrees */
               STYLE_TRANSFORM_MATRIX         /* v: a b c d e f */
} style_transform_kind;
typedef struct style_transform_fn {
  uint8_t kind; /* style_transform_kind */
  float v[6];
} style_transform_fn;
typedef struct style_transform {
  const style_transform_fn *items;
  uint32_t n;
} style_transform;

/* All of its functions as one matrix a b c d e f, for a border box of
 * width x height px, about the point (0, 0). NULL: none, the identity. */
void style_transform_matrix(const style_transform *transform, float width,
                            float height, float out[6]);

typedef struct style_transition_list style_transition_list;

typedef struct style_computed {
  /* box */
  uint8_t display, position, box_sizing, visibility;
  uint8_t overflow_x, overflow_y;
  /* min_width/min_height may be AUTO: 0, except for flex items, whose
   * automatic minimum is their content size. */
  style_length width, height, min_width, min_height, max_width, max_height;
  style_length margin[4], padding[4], inset[4]; /* STYLE_TOP.. */
  float border_width[4];                        /* px; 0 if style is none */
  uint8_t border_style[4];
  style_color border_color[4];
  style_length border_radius[4];   /* STYLE_TOP_LEFT..: along x, */
  style_length border_radius_y[4]; /* and along y */
  int z_index;
  uint8_t z_index_auto;

  /* flex */
  uint8_t flex_direction, flex_wrap;
  uint8_t justify_content, align_items, align_self, align_content;
  float flex_grow, flex_shrink;
  style_length flex_basis;
  style_length row_gap, column_gap;
  int order;

  /* grid: engine-owned, NULL for none (templates) or auto (auto tracks) */
  const style_grid_tracks *grid_template_rows, *grid_template_columns;
  const style_grid_areas *grid_template_areas;
  const style_grid_tracks *grid_auto_rows, *grid_auto_columns;
  style_grid_line grid_line[4]; /* STYLE_GRID_ROW_START.. */
  uint8_t grid_auto_flow;       /* STYLE_GRID_FLOW_* */
  uint8_t justify_items, justify_self;

  /* paint */
  style_color color, background_color;
  float opacity;
  uint8_t cursor;
  uint8_t position_area; /* where a popover is beside the button that opened
                            it: 0 none, else (across + 1) | (down + 1) << 3,
                            each a style_area */
  style_color accent_color; /* of checkboxes, radios and ranges; alpha 0:
                               auto */
  uint8_t object_fit; /* pictures and videos in their box */
  const style_shadows *box_shadow; /* NULL: none */
  const style_transform *transform; /* NULL: none */
  style_length transform_origin[2]; /* in the border box: x, y */

  /* the text ::before or ::after shows; NULL on elements */
  const char *content;

  /* how changes of this style take place (see style_set_time) */
  const style_transition_list *transition_property, *transition_duration,
      *transition_timing, *transition_delay;
  /* animation-name, -duration, -timing-function, -delay, -iteration-count,
   * -direction, -fill-mode, -play-state */
  const style_transition_list *animation[8];

  /* text */
  const char *font_family; /* comma-separated, never NULL, engine-owned */
  float font_size;         /* px */
  uint16_t font_weight;    /* 1..1000 */
  uint8_t font_style, text_align, white_space, text_decoration;
  uint8_t direction;          /* inline base direction: STYLE_DIR_* */
  style_length line_height;   /* NORMAL, NUMBER or PX */
  float letter_spacing;       /* px */

  /* lists */
  uint8_t list_style_type, list_style_position;
} style_computed;

/* --- the engine --------------------------------------------------------- */

typedef struct style_engine style_engine;

/* Interaction states that :hover, :active, :focus and :checked match. */
enum { STYLE_STATE_HOVER = 1, STYLE_STATE_ACTIVE = 2, STYLE_STATE_FOCUS = 4,
       STYLE_STATE_CHECKED = 8 };

/* Parse problems, for developers editing CSS. `where` names the sheet
 * ("<style>", "inline", or the name given to style_add_sheet). */
typedef void (*style_log_fn)(const char *where, unsigned line, unsigned col,
                             const char *message, void *userdata);

/* Binds to `doc` (which must outlive the engine) and takes over its
 * release hook to free per-element data. */
style_status style_engine_create(dom_document *doc, style_engine **out);
/* Before dom_destroy. Accepts NULL. */
void style_engine_destroy(style_engine *engine);

void style_set_log(style_engine *engine, style_log_fn fn, void *userdata);

/* Adds an author sheet that applies after the document's own <style>
 * elements (so it wins ties). `name` is used in log messages. *id_out
 * identifies it for replace/remove. */
style_status style_add_sheet(style_engine *engine, const char *name,
                             const char *css, size_t len, int *id_out);
style_status style_replace_sheet(style_engine *engine, int id,
                                 const char *css, size_t len);
style_status style_remove_sheet(style_engine *engine, int id);

/* Viewport size in CSS px, for vw/vh and the root element. */
void style_set_viewport(style_engine *engine, float width, float height);

/* Sets the interaction state of an element (STYLE_STATE_* bits). The
 * events layer is responsible for hover/active propagation to ancestors. */
void style_set_state(style_engine *engine, dom_node *element, unsigned state);
unsigned style_state(const style_engine *engine, const dom_node *element);
/* The element with STYLE_STATE_FOCUS, or NULL. */
dom_node *style_focused(const style_engine *engine);

/* Called for every element that has a computed style (or a state) when
 * the document frees it, so holders of element pointers can drop them.
 * The element may only be compared, not used. NULL fn removes it. */
typedef void (*style_release_fn)(dom_node *element, void *userdata);
void style_set_release_listener(style_engine *engine, style_release_fn fn,
                                void *userdata);

/* Brings computed styles up to date. *restyled (may be NULL) receives the
 * number of elements whose style was recomputed. */
style_status style_compute(style_engine *engine, size_t *restyled);

/* The computed style of an element, or NULL for other nodes and before
 * the first style_compute. Valid until the next style_compute. */
const style_computed *style_get(const style_engine *engine,
                                const dom_node *element);

/* ::before and ::after: their style, or NULL if the element has none (no
 * rule gives it `content`). */
typedef enum { STYLE_BEFORE = 0, STYLE_AFTER, STYLE_BACKDROP,
               STYLE_PSEUDO_COUNT }
    style_pseudo;
const style_computed *style_get_pseudo(const style_engine *engine,
                                       const dom_node *element,
                                       style_pseudo which);

/* Transitions and animations need to know the time: until this is called,
 * every change takes effect at once and no animation runs. `ms` counts from
 * any fixed point. While
 * style_animating says that some are running, call this and style_compute
 * for each frame; styles then hold the values in between. */
void style_set_time(style_engine *engine, double ms);
int style_animating(const style_engine *engine);

/* A pointer-sized slot per element for the layout engine. NULL for nodes
 * that have no computed style yet. */
void **style_layout_slot(const style_engine *engine, const dom_node *element);

/* Increases every time style_compute changes at least one element, so
 * later stages (layout) can tell whether styles moved since they last
 * looked, including after sheet or viewport changes. */
uint32_t style_generation(const style_engine *engine);
/* The same, except that it stays when all that changed is how things are
 * painted (a colour or shadow in transition), not where they are. */
uint32_t style_layout_generation(const style_engine *engine);

/* Elements matching a CSS selector list, in document order, within
 * `root` (its descendants and itself; NULL = the whole document).
 * Interaction states set with style_set_state are matched. Writes up to
 * `cap` elements to `out` (may be NULL when cap is 0) and the total to
 * *count. STYLE_ERR_INVALID_ARG for a selector that does not parse. */
style_status style_query(const style_engine *engine, const dom_node *root,
                         const char *selector, dom_node **out, size_t cap,
                         size_t *count);

/* A selector list parsed once, to test elements one at a time (event
 * handlers bound by selector). Matching sees interaction states. */
typedef struct style_selector style_selector;
/* STYLE_ERR_INVALID_ARG (and *out = NULL) if it does not parse. */
style_status style_selector_parse(const char *selector, style_selector **out);
void style_selector_free(style_selector *selector); /* accepts NULL */
int style_selector_matches(const style_engine *engine,
                           const style_selector *selector,
                           const dom_node *element);

const char *style_status_str(style_status status);

#ifdef __cplusplus
}
#endif

#endif /* STYLE_H */
