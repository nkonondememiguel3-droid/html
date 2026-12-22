/*
 * css_grid.h - the values of the grid properties (internal).
 */
#ifndef CSS_GRID_H
#define CSS_GRID_H

#include "css_props.h"
#include "style.h"

/* A track sizing function: `kind` is a style_track_kind, `size` the
 * length or percentage of LENGTH, the factor of FR. */
typedef struct css_track_size {
  uint8_t kind;
  css_value size;
} css_track_size;

typedef struct css_track {
  css_track_size min, max;
  uint8_t fit; /* fit-content(max) */
} css_track;

/* grid-template-* and grid-auto-*, repeat(<number>) already written out;
 * laid out like style_grid_tracks. */
typedef struct css_tracks {
  css_track *t;
  uint32_t n;
  style_grid_name *names;
  uint32_t nnames;
  uint32_t rep_begin, rep_end;
  uint8_t rep_fit;
} css_tracks;

typedef enum css_grid_result {
  CSS_GRID_OK,
  CSS_GRID_INVALID,
  CSS_GRID_NOMEM
} css_grid_result;

/* Whether `prop` is parsed here. */
int css_grid_prop(css_prop prop);

/* One longhand's value from [b, e) (trimmed, not empty). */
css_grid_result css_grid_parse(css_prop prop, const css_token *b,
                               const css_token *e, css_value *v,
                               css_arena **arena);

/* The shorthands grid-row, grid-column, grid-area, grid-template and grid.
 * Writes one value per longhand, in this order:
 *   grid-row, grid-column   start, end
 *   grid-area               row-start, column-start, row-end, column-end
 *   grid-template           rows, columns, areas
 *   grid                    rows, columns, areas, auto-rows, auto-columns,
 *                           auto-flow */
typedef enum css_grid_shorthand {
  CSS_GRID_LINES2,
  CSS_GRID_AREA,
  CSS_GRID_TEMPLATE,
  CSS_GRID_ALL
} css_grid_shorthand;
css_grid_result css_grid_expand(css_grid_shorthand sh, const css_token *b,
                                const css_token *e, css_value v[6],
                                css_arena **arena);

#endif /* CSS_GRID_H */
