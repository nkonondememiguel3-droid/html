/*
 * css_props.h - the supported CSS properties, specified values and the
 * declaration parser (internal).
 *
 * A declaration's value is parsed into one or more longhand declarations
 * (shorthands expand here), so the cascade only ever sees longhands.
 */
#ifndef CSS_PROPS_H
#define CSS_PROPS_H

#include "css_tokenizer.h"

#include <stddef.h>
#include <stdint.h>

typedef enum css_prop {
  CSS_PROP_DISPLAY = 0,
  CSS_PROP_POSITION,
  CSS_PROP_BOX_SIZING,
  CSS_PROP_VISIBILITY,
  CSS_PROP_OVERFLOW_X,
  CSS_PROP_OVERFLOW_Y,
  CSS_PROP_WIDTH,
  CSS_PROP_HEIGHT,
  CSS_PROP_MIN_WIDTH,
  CSS_PROP_MIN_HEIGHT,
  CSS_PROP_MAX_WIDTH,
  CSS_PROP_MAX_HEIGHT,
  CSS_PROP_MARGIN_TOP,
  CSS_PROP_MARGIN_RIGHT,
  CSS_PROP_MARGIN_BOTTOM,
  CSS_PROP_MARGIN_LEFT,
  CSS_PROP_PADDING_TOP,
  CSS_PROP_PADDING_RIGHT,
  CSS_PROP_PADDING_BOTTOM,
  CSS_PROP_PADDING_LEFT,
  CSS_PROP_TOP,
  CSS_PROP_RIGHT,
  CSS_PROP_BOTTOM,
  CSS_PROP_LEFT,
  CSS_PROP_BORDER_TOP_WIDTH,
  CSS_PROP_BORDER_RIGHT_WIDTH,
  CSS_PROP_BORDER_BOTTOM_WIDTH,
  CSS_PROP_BORDER_LEFT_WIDTH,
  CSS_PROP_BORDER_TOP_STYLE,
  CSS_PROP_BORDER_RIGHT_STYLE,
  CSS_PROP_BORDER_BOTTOM_STYLE,
  CSS_PROP_BORDER_LEFT_STYLE,
  CSS_PROP_BORDER_TOP_COLOR,
  CSS_PROP_BORDER_RIGHT_COLOR,
  CSS_PROP_BORDER_BOTTOM_COLOR,
  CSS_PROP_BORDER_LEFT_COLOR,
  CSS_PROP_BORDER_TOP_LEFT_RADIUS,
  CSS_PROP_BORDER_TOP_RIGHT_RADIUS,
  CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS,
  CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS,
  CSS_PROP_Z_INDEX,
  CSS_PROP_FLEX_DIRECTION,
  CSS_PROP_FLEX_WRAP,
  CSS_PROP_JUSTIFY_CONTENT,
  CSS_PROP_ALIGN_ITEMS,
  CSS_PROP_ALIGN_SELF,
  CSS_PROP_ALIGN_CONTENT,
  CSS_PROP_FLEX_GROW,
  CSS_PROP_FLEX_SHRINK,
  CSS_PROP_FLEX_BASIS,
  CSS_PROP_ROW_GAP,
  CSS_PROP_COLUMN_GAP,
  CSS_PROP_ORDER,
  CSS_PROP_JUSTIFY_ITEMS,
  CSS_PROP_JUSTIFY_SELF,
  /* the grid properties: css_grid_prop needs them in one piece */
  CSS_PROP_GRID_TEMPLATE_ROWS,
  CSS_PROP_GRID_TEMPLATE_COLUMNS,
  CSS_PROP_GRID_TEMPLATE_AREAS,
  CSS_PROP_GRID_AUTO_ROWS,
  CSS_PROP_GRID_AUTO_COLUMNS,
  CSS_PROP_GRID_AUTO_FLOW,
  CSS_PROP_GRID_ROW_START, /* .. in the order of style_computed.grid_line */
  CSS_PROP_GRID_COLUMN_START,
  CSS_PROP_GRID_ROW_END,
  CSS_PROP_GRID_COLUMN_END,
  /* css_effect_prop needs these in one piece */
  CSS_PROP_BOX_SHADOW,
  CSS_PROP_CONTENT,
  CSS_PROP_TRANSITION_PROPERTY,
  CSS_PROP_TRANSITION_DURATION,
  CSS_PROP_TRANSITION_TIMING_FUNCTION,
  CSS_PROP_TRANSITION_DELAY,
  CSS_PROP_ANIMATION_NAME, /* .. in the order of style_computed.animation */
  CSS_PROP_ANIMATION_DURATION,
  CSS_PROP_ANIMATION_TIMING_FUNCTION,
  CSS_PROP_ANIMATION_DELAY,
  CSS_PROP_ANIMATION_ITERATION_COUNT,
  CSS_PROP_ANIMATION_DIRECTION,
  CSS_PROP_ANIMATION_FILL_MODE,
  CSS_PROP_ANIMATION_PLAY_STATE,
  CSS_PROP_TRANSFORM,
  CSS_PROP_TRANSFORM_ORIGIN,
  CSS_PROP_COLOR,
  CSS_PROP_BACKGROUND_COLOR,
  CSS_PROP_OPACITY,
  CSS_PROP_CURSOR,
  CSS_PROP_OBJECT_FIT,
  CSS_PROP_ACCENT_COLOR,
  CSS_PROP_POSITION_AREA,
  CSS_PROP_FONT_FAMILY,
  CSS_PROP_FONT_SIZE,
  CSS_PROP_FONT_WEIGHT,
  CSS_PROP_FONT_STYLE,
  CSS_PROP_TEXT_ALIGN,
  CSS_PROP_WHITE_SPACE,
  CSS_PROP_TEXT_DECORATION_LINE,
  CSS_PROP_LINE_HEIGHT,
  CSS_PROP_LETTER_SPACING,
  CSS_PROP_LIST_STYLE_TYPE,
  CSS_PROP_LIST_STYLE_POSITION,
  CSS_PROP_DIRECTION,
  CSS_PROP_COUNT
} css_prop;

/* css_decl.prop of a custom property ("--accent"). */
#define CSS_PROP_CUSTOM CSS_PROP_COUNT

typedef enum css_value_kind {
  CSS_V_KEYWORD = 0, /* ident = the property's enum value */
  CSS_V_LENGTH,      /* number + unit */
  CSS_V_PERCENT,     /* number */
  CSS_V_NUMBER,      /* number */
  CSS_V_COLOR,       /* rgba */
  CSS_V_CURRENT_COLOR,
  CSS_V_STRING, /* font-family list; str owned by the sheet */
  CSS_V_INHERIT,
  CSS_V_INITIAL,
  CSS_V_UNSET,
  /* font-size / font-weight relative keywords */
  CSS_V_LARGER,
  CSS_V_SMALLER,
  CSS_V_BOLDER,
  CSS_V_LIGHTER,
  CSS_V_CALC,  /* calc; unit = 1: negative results count as 0 */
  CSS_V_TOKENS, /* tokens: not parsed yet, for var() */
  CSS_V_TRACKS, /* tracks */
  CSS_V_AREAS,  /* areas */
  CSS_V_LINE,   /* line */
  CSS_V_ITEMS,  /* items: box-shadow, content, transform */
  CSS_V_TRANSITION, /* transition */
  CSS_V_PAIR    /* pair: along x and along y */
} css_value_kind;

/* Keyword idents shared by length-like properties (css_value.ident). */
enum { CSS_KW_AUTO = 1, CSS_KW_NONE, CSS_KW_NORMAL, CSS_KW_CONTENT,
       CSS_KW_FIT };

typedef enum css_unit {
  CSS_UNIT_PX = 0,
  CSS_UNIT_EM,
  CSS_UNIT_REM,
  CSS_UNIT_EX, /* approximated as 0.5em */
  CSS_UNIT_CH, /* approximated as 0.5em */
  CSS_UNIT_VW,
  CSS_UNIT_VH,
  CSS_UNIT_VMIN,
  CSS_UNIT_VMAX
} css_unit;

/* A value kept as written: a custom property's (name = "--x"), or one that
 * needs var() replaced before it can be parsed (name = the property or
 * shorthand to parse it as). Owned by the sheet. */
typedef struct css_tokens_value {
  const char *name;
  size_t name_len;
  const css_token *t;
  size_t n;
} css_tokens_value;

typedef struct css_value {
  uint8_t kind;  /* css_value_kind */
  uint8_t unit;  /* css_unit, for CSS_V_LENGTH */
  uint16_t ident;
  float number;
  uint32_t rgba; /* 0xRRGGBBAA; z-index and order: the integer */
  union { /* by kind */
    const char *str;
    const struct style_calc *calc;
    const css_tokens_value *tokens; /* any kind, for a custom property */
    const struct css_tracks *tracks; /* css_grid.h */
    const struct style_grid_areas *areas;
    const struct style_grid_line *line;
    const struct css_items *items; /* css_effects.h */
    const struct style_transition_list *transition;
    const struct css_value *pair; /* two */
  };
} css_value;

typedef struct css_decl {
  uint16_t prop;  /* css_prop */
  uint8_t important;
  css_value value;
} css_decl;

/* Output of css_parse_declaration: appended longhands, plus storage for
 * strings (font-family) they reference. */
typedef struct css_decl_list {
  css_decl *items;
  size_t count, capacity;
} css_decl_list;

typedef struct css_arena css_arena;
/* Copies n bytes (NUL-terminated) into arena memory; NULL on failure. */
const char *css_arena_strdup(css_arena **arena, const char *s, size_t n);
void *css_arena_alloc(css_arena **arena, size_t n);
void css_arena_free(css_arena **arena);

typedef enum css_parse_result {
  CSS_DECL_OK = 0,
  CSS_DECL_UNKNOWN_PROPERTY,
  CSS_DECL_UNSUPPORTED, /* known to CSS, not implemented (e.g. env()) */
  CSS_DECL_INVALID_VALUE,
  CSS_DECL_NOMEM
} css_parse_result;

/* Parses `name: value` where `value` is the token range [begin, end)
 * (whitespace allowed at both ends; "!important" already removed).
 * Appends longhands to `out`. */
css_parse_result css_parse_declaration(const char *name, size_t name_len,
                                       const css_token *begin,
                                       const css_token *end, int important,
                                       css_decl_list *out, css_arena **arena);

void css_decl_list_free(css_decl_list *list);

/* A non-negative length or percentage in one token. */
int css_parse_length_percent(const css_token *t, css_value *v);

/* A length of any sign, no percentages. */
int css_parse_length_any(const css_token *t, css_value *v);
/* A length or percentage of any sign. */
int css_parse_length_percent_any(const css_token *t, css_value *v);

/* A bit per css_prop. */
#define CSS_MASK_WORDS 4
/* Sets the bits of the longhands `name` stands for: a property, a shorthand
 * or "all"; none for other names. */
void css_property_mask(const char *name, size_t len,
                       uint32_t mask[CSS_MASK_WORDS]);

/* Whether `name` is a property or shorthand this parser implements. */
int css_property_known(const char *name, size_t len);

int css_prop_inherited(css_prop prop);
const char *css_prop_name(css_prop prop);
/* The initial value of a property, as a specified value. */
css_value css_prop_initial(css_prop prop);

/* Colors: named, #hex, rgb()/rgba()/hsl()/hsla(). Exposed for tests and
 * for presentational attributes. Returns 1 and sets *rgba on success. */
int css_parse_color(const css_token *begin, const css_token *end,
                    uint32_t *rgba);

#endif /* CSS_PROPS_H */
