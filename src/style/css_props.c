/*
 * css_props.c - property table, value grammar and shorthand expansion.
 */
#include "ui_mem.h"
#include "css_props.h"
#include "css_calc.h"
#include "css_effects.h"
#include "css_grid.h"
#include "css_vars.h"
#include "style.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* --- arena -------------------------------------------------------------- */

struct css_arena {
  css_arena *next;
  size_t used, cap;
  size_t pad; /* keeps data 16-byte aligned (header is 32 bytes) */
  _Alignas(16) char data[];
};

const char *css_arena_strdup(css_arena **arena, const char *s, size_t n) {
  css_arena *a = *arena;
  if (a == NULL || a->cap - a->used < n + 1) {
    size_t cap = n + 1 > 2048 ? n + 1 : 2048;
    a = ui_mem_malloc(sizeof *a + cap);
    if (a == NULL)
      return NULL;
    a->next = *arena;
    a->used = 0;
    a->cap = cap;
    *arena = a;
  }
  char *p = a->data + a->used;
  memcpy(p, s, n);
  p[n] = '\0';
  a->used += n + 1;
  return p;
}

void *css_arena_alloc(css_arena **arena, size_t n) {
  const size_t align = 16;
  css_arena *a = *arena;
  size_t off = a ? (a->used + align - 1) & ~(align - 1) : 0;
  if (a == NULL || off + n > a->cap) {
    size_t cap = n + align > 4096 ? n + align : 4096;
    a = ui_mem_malloc(sizeof *a + cap);
    if (a == NULL)
      return NULL;
    a->next = *arena;
    a->used = 0;
    a->cap = cap;
    *arena = a;
    off = 0;
  }
  void *p = a->data + off;
  a->used = off + n;
  return p;
}

void css_arena_free(css_arena **arena) {
  while (*arena != NULL) {
    css_arena *next = (*arena)->next;
    ui_mem_free(*arena);
    *arena = next;
  }
}

void css_decl_list_free(css_decl_list *list) {
  ui_mem_free(list->items);
  memset(list, 0, sizeof *list);
}

/* --- token ranges and components ---------------------------------------- */

typedef struct {
  const css_token *b, *e; /* [b, e) */
} comp;

#define MAX_COMPS 24

static int is_ws_tok(const css_token *t) {
  return t->type == CSS_TOK_WHITESPACE;
}

/* Index past the block opened at t (a FUNCTION, '(' '[' or '{' token). */
static const css_token *skip_block(const css_token *t, const css_token *e) {
  int depth = 0;
  for (; t < e; ++t) {
    switch (t->type) {
    case CSS_TOK_FUNCTION:
    case CSS_TOK_LPAREN:
    case CSS_TOK_LBRACKET:
    case CSS_TOK_LBRACE:
      ++depth;
      break;
    case CSS_TOK_RPAREN:
    case CSS_TOK_RBRACKET:
    case CSS_TOK_RBRACE:
      if (--depth == 0)
        return t + 1;
      break;
    default:
      break;
    }
  }
  return e; /* unclosed: runs to the end, as the spec allows */
}

/* Splits [b, e) into components: single tokens or whole function/blocks.
 * Whitespace separates; commas and '/' are components of their own.
 * Returns the count, or MAX_COMPS + 1 when there are too many. */
static size_t split(const css_token *b, const css_token *e, comp *out) {
  size_t n = 0;
  while (b < e) {
    if (is_ws_tok(b)) {
      ++b;
      continue;
    }
    const css_token *next = b + 1;
    if (b->type == CSS_TOK_FUNCTION || b->type == CSS_TOK_LPAREN ||
        b->type == CSS_TOK_LBRACKET || b->type == CSS_TOK_LBRACE)
      next = skip_block(b, e);
    if (n == MAX_COMPS)
      return MAX_COMPS + 1;
    out[n].b = b;
    out[n].e = next;
    ++n;
    b = next;
  }
  return n;
}

static int is_single(const comp *c) { return c->e - c->b == 1; }

static int comp_is_ident(const comp *c, const char *lower) {
  return is_single(c) && c->b->type == CSS_TOK_IDENT &&
         css_str_ieq(c->b->str, c->b->len, lower);
}

static int comp_is_delim(const comp *c, uint32_t d) {
  return is_single(c) && c->b->type == CSS_TOK_DELIM && c->b->delim == d;
}

static int comp_is_comma(const comp *c) {
  return is_single(c) && c->b->type == CSS_TOK_COMMA;
}

/* Functions we know about but do not evaluate yet. */
static int has_unsupported_function(const css_token *b, const css_token *e) {
  static const char *const names[] = {"env", "attr", NULL};
  for (; b < e; ++b)
    if (b->type == CSS_TOK_FUNCTION)
      for (int i = 0; names[i]; ++i)
        if (css_str_ieq(b->str, b->len, names[i]))
          return 1;
  return 0;
}

/* --- colors ------------------------------------------------------------- */

typedef struct {
  const char *name;
  uint32_t rgb;
} named_color;

static const named_color k_colors[] = {
    {"aliceblue", 0xf0f8ff}, {"antiquewhite", 0xfaebd7}, {"aqua", 0x00ffff},
    {"aquamarine", 0x7fffd4}, {"azure", 0xf0ffff}, {"beige", 0xf5f5dc},
    {"bisque", 0xffe4c4}, {"black", 0x000000}, {"blanchedalmond", 0xffebcd},
    {"blue", 0x0000ff}, {"blueviolet", 0x8a2be2}, {"brown", 0xa52a2a},
    {"burlywood", 0xdeb887}, {"cadetblue", 0x5f9ea0},
    {"chartreuse", 0x7fff00}, {"chocolate", 0xd2691e}, {"coral", 0xff7f50},
    {"cornflowerblue", 0x6495ed}, {"cornsilk", 0xfff8dc},
    {"crimson", 0xdc143c}, {"cyan", 0x00ffff}, {"darkblue", 0x00008b},
    {"darkcyan", 0x008b8b}, {"darkgoldenrod", 0xb8860b},
    {"darkgray", 0xa9a9a9}, {"darkgreen", 0x006400}, {"darkgrey", 0xa9a9a9},
    {"darkkhaki", 0xbdb76b}, {"darkmagenta", 0x8b008b},
    {"darkolivegreen", 0x556b2f}, {"darkorange", 0xff8c00},
    {"darkorchid", 0x9932cc}, {"darkred", 0x8b0000},
    {"darksalmon", 0xe9967a}, {"darkseagreen", 0x8fbc8f},
    {"darkslateblue", 0x483d8b}, {"darkslategray", 0x2f4f4f},
    {"darkslategrey", 0x2f4f4f}, {"darkturquoise", 0x00ced1},
    {"darkviolet", 0x9400d3}, {"deeppink", 0xff1493},
    {"deepskyblue", 0x00bfff}, {"dimgray", 0x696969}, {"dimgrey", 0x696969},
    {"dodgerblue", 0x1e90ff}, {"firebrick", 0xb22222},
    {"floralwhite", 0xfffaf0}, {"forestgreen", 0x228b22},
    {"fuchsia", 0xff00ff}, {"gainsboro", 0xdcdcdc},
    {"ghostwhite", 0xf8f8ff}, {"gold", 0xffd700}, {"goldenrod", 0xdaa520},
    {"gray", 0x808080}, {"green", 0x008000}, {"greenyellow", 0xadff2f},
    {"grey", 0x808080}, {"honeydew", 0xf0fff0}, {"hotpink", 0xff69b4},
    {"indianred", 0xcd5c5c}, {"indigo", 0x4b0082}, {"ivory", 0xfffff0},
    {"khaki", 0xf0e68c}, {"lavender", 0xe6e6fa},
    {"lavenderblush", 0xfff0f5}, {"lawngreen", 0x7cfc00},
    {"lemonchiffon", 0xfffacd}, {"lightblue", 0xadd8e6},
    {"lightcoral", 0xf08080}, {"lightcyan", 0xe0ffff},
    {"lightgoldenrodyellow", 0xfafad2}, {"lightgray", 0xd3d3d3},
    {"lightgreen", 0x90ee90}, {"lightgrey", 0xd3d3d3},
    {"lightpink", 0xffb6c1}, {"lightsalmon", 0xffa07a},
    {"lightseagreen", 0x20b2aa}, {"lightskyblue", 0x87cefa},
    {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xb0c4de}, {"lightyellow", 0xffffe0},
    {"lime", 0x00ff00}, {"limegreen", 0x32cd32}, {"linen", 0xfaf0e6},
    {"magenta", 0xff00ff}, {"maroon", 0x800000},
    {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd},
    {"mediumorchid", 0xba55d3}, {"mediumpurple", 0x9370db},
    {"mediumseagreen", 0x3cb371}, {"mediumslateblue", 0x7b68ee},
    {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc},
    {"mediumvioletred", 0xc71585}, {"midnightblue", 0x191970},
    {"mintcream", 0xf5fffa}, {"mistyrose", 0xffe4e1},
    {"moccasin", 0xffe4b5}, {"navajowhite", 0xffdead}, {"navy", 0x000080},
    {"oldlace", 0xfdf5e6}, {"olive", 0x808000}, {"olivedrab", 0x6b8e23},
    {"orange", 0xffa500}, {"orangered", 0xff4500}, {"orchid", 0xda70d6},
    {"palegoldenrod", 0xeee8aa}, {"palegreen", 0x98fb98},
    {"paleturquoise", 0xafeeee}, {"palevioletred", 0xdb7093},
    {"papayawhip", 0xffefd5}, {"peachpuff", 0xffdab9}, {"peru", 0xcd853f},
    {"pink", 0xffc0cb}, {"plum", 0xdda0dd}, {"powderblue", 0xb0e0e6},
    {"purple", 0x800080}, {"rebeccapurple", 0x663399}, {"red", 0xff0000},
    {"rosybrown", 0xbc8f8f}, {"royalblue", 0x4169e1},
    {"saddlebrown", 0x8b4513}, {"salmon", 0xfa8072},
    {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57},
    {"seashell", 0xfff5ee}, {"sienna", 0xa0522d}, {"silver", 0xc0c0c0},
    {"skyblue", 0x87ceeb}, {"slateblue", 0x6a5acd},
    {"slategray", 0x708090}, {"slategrey", 0x708090}, {"snow", 0xfffafa},
    {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4}, {"tan", 0xd2b48c},
    {"teal", 0x008080}, {"thistle", 0xd8bfd8}, {"tomato", 0xff6347},
    {"turquoise", 0x40e0d0}, {"violet", 0xee82ee}, {"wheat", 0xf5deb3},
    {"white", 0xffffff}, {"whitesmoke", 0xf5f5f5}, {"yellow", 0xffff00},
    {"yellowgreen", 0x9acd32},
};

static int hexval(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  c = (char)(c | 32);
  return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static int parse_hex(const char *s, size_t n, uint32_t *rgba) {
  int d[8];
  if (n != 3 && n != 4 && n != 6 && n != 8)
    return 0;
  for (size_t i = 0; i < n; ++i)
    if ((d[i] = hexval(s[i])) < 0)
      return 0;
  uint32_t r, g, b, a = 255;
  if (n <= 4) {
    r = (uint32_t)(d[0] * 17);
    g = (uint32_t)(d[1] * 17);
    b = (uint32_t)(d[2] * 17);
    if (n == 4)
      a = (uint32_t)(d[3] * 17);
  } else {
    r = (uint32_t)(d[0] * 16 + d[1]);
    g = (uint32_t)(d[2] * 16 + d[3]);
    b = (uint32_t)(d[4] * 16 + d[5]);
    if (n == 8)
      a = (uint32_t)(d[6] * 16 + d[7]);
  }
  *rgba = r << 24 | g << 16 | b << 8 | a;
  return 1;
}

static uint32_t to_byte(double v) {
  if (!(v > 0))
    return 0;
  if (v >= 255)
    return 255;
  return (uint32_t)floor(v + 0.5);
}

/* The arguments of rgb()/hsl(): 3 values plus optional alpha, either all
 * comma-separated (legacy) or space-separated with "/ alpha". */
static int color_args(const css_token *b, const css_token *e,
                      const css_token *args[4], size_t *count) {
  comp c[MAX_COMPS];
  size_t n = split(b, e, c);
  if (n > MAX_COMPS)
    return 0;
  int commas = n >= 2 && comp_is_comma(&c[1]);
  size_t k = 0;
  for (size_t i = 0; i < n; ++i) {
    int expect_sep = commas ? (i % 2 == 1) : 0;
    if (expect_sep) {
      if (!comp_is_comma(&c[i]))
        return 0;
      continue;
    }
    if (comp_is_comma(&c[i]))
      return 0;
    if (!commas && comp_is_delim(&c[i], '/')) {
      if (k != 3 || i + 2 != n)
        return 0;
      continue;
    }
    if (!is_single(&c[i]) || k == 4)
      return 0;
    args[k++] = c[i].b;
  }
  if (commas && n % 2 == 0)
    return 0; /* trailing comma */
  if (k < 3)
    return 0;
  /* Space syntax: a 4th value requires the slash. */
  if (!commas && k == 4) {
    int slash = 0;
    for (size_t i = 0; i < n; ++i)
      slash |= comp_is_delim(&c[i], '/');
    if (!slash)
      return 0;
  }
  *count = k;
  return 1;
}

static int alpha_of(const css_token *t, uint32_t *a) {
  if (t->type == CSS_TOK_NUMBER)
    *a = to_byte(t->number * 255.0);
  else if (t->type == CSS_TOK_PERCENTAGE)
    *a = to_byte(t->number / 100.0 * 255.0);
  else
    return 0;
  return 1;
}

static int parse_rgb(const css_token *b, const css_token *e, uint32_t *rgba) {
  const css_token *a[4];
  size_t n;
  if (!color_args(b, e, a, &n))
    return 0;
  uint32_t ch[3], alpha = 255;
  for (int i = 0; i < 3; ++i) {
    if (a[i]->type == CSS_TOK_NUMBER)
      ch[i] = to_byte(a[i]->number);
    else if (a[i]->type == CSS_TOK_PERCENTAGE)
      ch[i] = to_byte(a[i]->number / 100.0 * 255.0);
    else
      return 0;
  }
  if (n == 4 && !alpha_of(a[3], &alpha))
    return 0;
  *rgba = ch[0] << 24 | ch[1] << 16 | ch[2] << 8 | alpha;
  return 1;
}

static double hue_to_rgb(double p, double q, double t) {
  if (t < 0)
    t += 1;
  if (t > 1)
    t -= 1;
  if (t < 1.0 / 6)
    return p + (q - p) * 6 * t;
  if (t < 0.5)
    return q;
  if (t < 2.0 / 3)
    return p + (q - p) * (2.0 / 3 - t) * 6;
  return p;
}

static int parse_hsl(const css_token *b, const css_token *e, uint32_t *rgba) {
  const css_token *a[4];
  size_t n;
  if (!color_args(b, e, a, &n))
    return 0;
  double h;
  if (a[0]->type == CSS_TOK_NUMBER) {
    h = a[0]->number;
  } else if (a[0]->type == CSS_TOK_DIMENSION) {
    const css_token *t = a[0];
    if (css_str_ieq(t->str, t->len, "deg"))
      h = t->number;
    else if (css_str_ieq(t->str, t->len, "rad"))
      h = t->number * 180.0 / 3.14159265358979323846;
    else if (css_str_ieq(t->str, t->len, "grad"))
      h = t->number * 0.9;
    else if (css_str_ieq(t->str, t->len, "turn"))
      h = t->number * 360.0;
    else
      return 0;
  } else {
    return 0;
  }
  double sl[2];
  for (int i = 0; i < 2; ++i) {
    if (a[i + 1]->type == CSS_TOK_PERCENTAGE ||
        a[i + 1]->type == CSS_TOK_NUMBER)
      sl[i] = a[i + 1]->number / 100.0;
    else
      return 0;
    sl[i] = sl[i] < 0 ? 0 : sl[i] > 1 ? 1 : sl[i];
  }
  uint32_t alpha = 255;
  if (n == 4 && !alpha_of(a[3], &alpha))
    return 0;
  h = fmod(h, 360.0);
  if (h < 0)
    h += 360.0;
  h /= 360.0;
  double s = sl[0], l = sl[1], r, g, bl;
  if (s == 0) {
    r = g = bl = l;
  } else {
    double q = l < 0.5 ? l * (1 + s) : l + s - l * s;
    double p = 2 * l - q;
    r = hue_to_rgb(p, q, h + 1.0 / 3);
    g = hue_to_rgb(p, q, h);
    bl = hue_to_rgb(p, q, h - 1.0 / 3);
  }
  *rgba = to_byte(r * 255) << 24 | to_byte(g * 255) << 16 |
          to_byte(bl * 255) << 8 | alpha;
  return 1;
}

int css_parse_color(const css_token *begin, const css_token *end,
                    uint32_t *rgba) {
  while (begin < end && is_ws_tok(begin))
    ++begin;
  while (end > begin && is_ws_tok(end - 1))
    --end;
  if (begin >= end)
    return 0;
  const css_token *t = begin;
  if (t->type == CSS_TOK_HASH)
    return end - begin == 1 && parse_hex(t->str, t->len, rgba);
  if (t->type == CSS_TOK_IDENT) {
    if (end - begin != 1)
      return 0;
    if (css_str_ieq(t->str, t->len, "transparent")) {
      *rgba = 0;
      return 1;
    }
    for (size_t i = 0; i < sizeof k_colors / sizeof k_colors[0]; ++i)
      if (css_str_ieq(t->str, t->len, k_colors[i].name)) {
        *rgba = k_colors[i].rgb << 8 | 0xFF;
        return 1;
      }
    return 0;
  }
  if (t->type == CSS_TOK_FUNCTION) {
    const css_token *close = skip_block(t, end);
    if (close != end || (close - 1)->type != CSS_TOK_RPAREN)
      return 0;
    if (css_str_ieq(t->str, t->len, "rgb") ||
        css_str_ieq(t->str, t->len, "rgba"))
      return parse_rgb(t + 1, close - 1, rgba);
    if (css_str_ieq(t->str, t->len, "hsl") ||
        css_str_ieq(t->str, t->len, "hsla"))
      return parse_hsl(t + 1, close - 1, rgba);
  }
  return 0;
}

/* --- single-value parsers ----------------------------------------------- */

enum {
  LEN_PERCENT = 1, /* percentages allowed */
  LEN_NEGATIVE = 2 /* negative values allowed */
};

static int parse_length(const comp *c, unsigned flags, css_value *v) {
  if (!is_single(c))
    return 0;
  const css_token *t = c->b;
  double n = t->number;
  memset(v, 0, sizeof *v);
  if (t->type == CSS_TOK_CALC) {
    if (!(flags & LEN_PERCENT) && css_calc_has_percent(t->math))
      return 0;
    v->kind = CSS_V_CALC;
    v->unit = !(flags & LEN_NEGATIVE);
    v->calc = t->math;
    return 1;
  }
  if (n < 0 && !(flags & LEN_NEGATIVE)) {
    if (!t->calc)
      return 0;
    n = 0; /* math out of range is brought into it */
  }
  if (t->type == CSS_TOK_PERCENTAGE) {
    if (!(flags & LEN_PERCENT))
      return 0;
    v->kind = CSS_V_PERCENT;
    v->number = (float)n;
    return 1;
  }
  if (t->type == CSS_TOK_NUMBER) {
    if (t->number != 0 || t->calc)
      return 0; /* only a plain zero may omit its unit */
    v->kind = CSS_V_LENGTH;
    v->unit = CSS_UNIT_PX;
    return 1;
  }
  double factor;
  if (t->type != CSS_TOK_DIMENSION ||
      !css_length_unit(t->str, t->len, &v->unit, &factor))
    return 0;
  v->kind = CSS_V_LENGTH;
  v->number = (float)(n * factor);
  return 1;
}

int css_parse_length_percent(const css_token *t, css_value *v) {
  comp c = {t, t + 1};
  return parse_length(&c, LEN_PERCENT, v);
}

int css_parse_length_any(const css_token *t, css_value *v) {
  comp c = {t, t + 1};
  return parse_length(&c, LEN_NEGATIVE, v);
}

int css_parse_length_percent_any(const css_token *t, css_value *v) {
  comp c = {t, t + 1};
  return parse_length(&c, LEN_PERCENT | LEN_NEGATIVE, v);
}

/* A number of at least `min`; math below it is raised to it. */
static int parse_number(const comp *c, double min, float *out) {
  if (!is_single(c) || c->b->type != CSS_TOK_NUMBER)
    return 0;
  double n = c->b->number;
  if (n < min) {
    if (!c->b->calc)
      return 0;
    n = min;
  }
  *out = (float)n;
  return 1;
}

static css_value kw(uint16_t ident) {
  css_value v;
  memset(&v, 0, sizeof v);
  v.kind = CSS_V_KEYWORD;
  v.ident = ident;
  return v;
}

static css_value num(float n) {
  css_value v;
  memset(&v, 0, sizeof v);
  v.kind = CSS_V_NUMBER;
  v.number = n;
  return v;
}

/* A float is exact only up to 2^24: the integer itself is in rgba. */
static css_value integer(double n) {
  n = n > INT32_MAX ? INT32_MAX : n < INT32_MIN ? INT32_MIN : n;
  css_value v = num((float)n);
  v.rgba = (uint32_t)(int32_t)n;
  return v;
}

static css_value px(float n) {
  css_value v;
  memset(&v, 0, sizeof v);
  v.kind = CSS_V_LENGTH;
  v.unit = CSS_UNIT_PX;
  v.number = n;
  return v;
}

static css_value color(uint32_t rgba) {
  css_value v;
  memset(&v, 0, sizeof v);
  v.kind = CSS_V_COLOR;
  v.rgba = rgba;
  return v;
}

static css_value kind_only(css_value_kind k) {
  css_value v;
  memset(&v, 0, sizeof v);
  v.kind = (uint8_t)k;
  return v;
}

typedef struct {
  const char *name;
  uint16_t value;
} kwmap;

static int lookup_kw(const comp *c, const kwmap *map, uint16_t *out) {
  if (!is_single(c) || c->b->type != CSS_TOK_IDENT)
    return 0;
  for (; map->name; ++map)
    if (css_str_ieq(c->b->str, c->b->len, map->name)) {
      *out = map->value;
      return 1;
    }
  return 0;
}

static const kwmap k_display[] = {
    {"inline", STYLE_DISPLAY_INLINE},
    {"block", STYLE_DISPLAY_BLOCK},
    {"inline-block", STYLE_DISPLAY_INLINE_BLOCK},
    {"flex", STYLE_DISPLAY_FLEX},
    {"inline-flex", STYLE_DISPLAY_INLINE_FLEX},
    {"list-item", STYLE_DISPLAY_LIST_ITEM},
    {"grid", STYLE_DISPLAY_GRID},
    {"inline-grid", STYLE_DISPLAY_INLINE_GRID},
    {"none", STYLE_DISPLAY_NONE},
    {"flow-root", STYLE_DISPLAY_BLOCK},
    {NULL, 0}};
static const kwmap k_position[] = {{"static", STYLE_POSITION_STATIC},
                                   {"relative", STYLE_POSITION_RELATIVE},
                                   {"absolute", STYLE_POSITION_ABSOLUTE},
                                   {"fixed", STYLE_POSITION_FIXED},
                                   {"sticky", STYLE_POSITION_STICKY},
                                   {NULL, 0}};
static const kwmap k_box_sizing[] = {{"content-box", STYLE_BOX_CONTENT},
                                     {"border-box", STYLE_BOX_BORDER},
                                     {NULL, 0}};
static const kwmap k_visibility[] = {{"visible", STYLE_VISIBILITY_VISIBLE},
                                     {"hidden", STYLE_VISIBILITY_HIDDEN},
                                     {"collapse", STYLE_VISIBILITY_COLLAPSE},
                                     {NULL, 0}};
static const kwmap k_overflow[] = {{"visible", STYLE_OVERFLOW_VISIBLE},
                                   {"hidden", STYLE_OVERFLOW_HIDDEN},
                                   {"clip", STYLE_OVERFLOW_CLIP},
                                   {"scroll", STYLE_OVERFLOW_SCROLL},
                                   {"auto", STYLE_OVERFLOW_AUTO},
                                   {NULL, 0}};
static const kwmap k_border_style[] = {
    {"none", STYLE_BORDER_NONE},     {"hidden", STYLE_BORDER_HIDDEN},
    {"solid", STYLE_BORDER_SOLID},   {"dashed", STYLE_BORDER_DASHED},
    {"dotted", STYLE_BORDER_DOTTED}, {"double", STYLE_BORDER_DOUBLE},
    {"groove", STYLE_BORDER_GROOVE}, {"ridge", STYLE_BORDER_RIDGE},
    {"inset", STYLE_BORDER_INSET},   {"outset", STYLE_BORDER_OUTSET},
    {NULL, 0}};
static const kwmap k_flex_direction[] = {
    {"row", STYLE_FLEX_ROW},
    {"row-reverse", STYLE_FLEX_ROW_REVERSE},
    {"column", STYLE_FLEX_COLUMN},
    {"column-reverse", STYLE_FLEX_COLUMN_REVERSE},
    {NULL, 0}};
static const kwmap k_flex_wrap[] = {{"nowrap", STYLE_FLEX_NOWRAP},
                                    {"wrap", STYLE_FLEX_WRAP},
                                    {"wrap-reverse", STYLE_FLEX_WRAP_REVERSE},
                                    {NULL, 0}};
static const kwmap k_justify[] = {
    {"normal", STYLE_ALIGN_NORMAL},
    {"flex-start", STYLE_ALIGN_START},
    {"start", STYLE_ALIGN_START},
    {"left", STYLE_ALIGN_START},
    {"flex-end", STYLE_ALIGN_END},
    {"end", STYLE_ALIGN_END},
    {"right", STYLE_ALIGN_END},
    {"center", STYLE_ALIGN_CENTER},
    {"space-between", STYLE_ALIGN_SPACE_BETWEEN},
    {"space-around", STYLE_ALIGN_SPACE_AROUND},
    {"space-evenly", STYLE_ALIGN_SPACE_EVENLY},
    {"stretch", STYLE_ALIGN_STRETCH},
    {NULL, 0}};
static const kwmap k_align_items[] = {
    {"normal", STYLE_ALIGN_NORMAL},     {"stretch", STYLE_ALIGN_STRETCH},
    {"flex-start", STYLE_ALIGN_START},  {"start", STYLE_ALIGN_START},
    {"self-start", STYLE_ALIGN_START},  {"flex-end", STYLE_ALIGN_END},
    {"end", STYLE_ALIGN_END},           {"self-end", STYLE_ALIGN_END},
    {"center", STYLE_ALIGN_CENTER},     {"baseline", STYLE_ALIGN_BASELINE},
    {NULL, 0}};
static const kwmap k_align_self[] = {
    {"auto", STYLE_ALIGN_AUTO},         {"normal", STYLE_ALIGN_NORMAL},
    {"stretch", STYLE_ALIGN_STRETCH},   {"flex-start", STYLE_ALIGN_START},
    {"start", STYLE_ALIGN_START},       {"self-start", STYLE_ALIGN_START},
    {"flex-end", STYLE_ALIGN_END},      {"end", STYLE_ALIGN_END},
    {"self-end", STYLE_ALIGN_END},      {"center", STYLE_ALIGN_CENTER},
    {"baseline", STYLE_ALIGN_BASELINE}, {NULL, 0}};
static const kwmap k_justify_self[] = {
    {"auto", STYLE_ALIGN_AUTO},         {"normal", STYLE_ALIGN_NORMAL},
    {"stretch", STYLE_ALIGN_STRETCH},   {"flex-start", STYLE_ALIGN_START},
    {"start", STYLE_ALIGN_START},       {"self-start", STYLE_ALIGN_START},
    {"left", STYLE_ALIGN_START},        {"flex-end", STYLE_ALIGN_END},
    {"end", STYLE_ALIGN_END},           {"self-end", STYLE_ALIGN_END},
    {"right", STYLE_ALIGN_END},         {"center", STYLE_ALIGN_CENTER},
    {"baseline", STYLE_ALIGN_BASELINE}, {NULL, 0}};
static const kwmap k_align_content[] = {
    {"normal", STYLE_ALIGN_NORMAL},
    {"stretch", STYLE_ALIGN_STRETCH},
    {"flex-start", STYLE_ALIGN_START},
    {"start", STYLE_ALIGN_START},
    {"flex-end", STYLE_ALIGN_END},
    {"end", STYLE_ALIGN_END},
    {"center", STYLE_ALIGN_CENTER},
    {"space-between", STYLE_ALIGN_SPACE_BETWEEN},
    {"space-around", STYLE_ALIGN_SPACE_AROUND},
    {"space-evenly", STYLE_ALIGN_SPACE_EVENLY},
    {NULL, 0}};
static const kwmap k_cursor[] = {
    {"auto", STYLE_CURSOR_AUTO},
    {"none", STYLE_CURSOR_NONE},
    {"default", STYLE_CURSOR_DEFAULT},
    {"pointer", STYLE_CURSOR_POINTER},
    {"text", STYLE_CURSOR_TEXT},
    {"move", STYLE_CURSOR_MOVE},
    {"not-allowed", STYLE_CURSOR_NOT_ALLOWED},
    {"wait", STYLE_CURSOR_WAIT},
    {"progress", STYLE_CURSOR_WAIT},
    {"crosshair", STYLE_CURSOR_CROSSHAIR},
    {"grab", STYLE_CURSOR_GRAB},
    {"grabbing", STYLE_CURSOR_GRAB},
    {"ew-resize", STYLE_CURSOR_EW_RESIZE},
    {"col-resize", STYLE_CURSOR_EW_RESIZE},
    {"ns-resize", STYLE_CURSOR_NS_RESIZE},
    {"row-resize", STYLE_CURSOR_NS_RESIZE},
    {NULL, 0}};
static const kwmap k_object_fit[] = {{"fill", STYLE_FIT_FILL},
                                     {"contain", STYLE_FIT_CONTAIN},
                                     {"cover", STYLE_FIT_COVER},
                                     {"none", STYLE_FIT_NONE},
                                     {"scale-down", STYLE_FIT_SCALE_DOWN},
                                     {NULL, 0}};
static const kwmap k_font_style[] = {{"normal", STYLE_FONT_NORMAL},
                                     {"italic", STYLE_FONT_ITALIC},
                                     {"oblique", STYLE_FONT_OBLIQUE},
                                     {NULL, 0}};
static const kwmap k_text_align[] = {{"start", STYLE_TEXT_ALIGN_START},
                                     {"end", STYLE_TEXT_ALIGN_END},
                                     {"left", STYLE_TEXT_ALIGN_LEFT},
                                     {"right", STYLE_TEXT_ALIGN_RIGHT},
                                     {"center", STYLE_TEXT_ALIGN_CENTER},
                                     {"justify", STYLE_TEXT_ALIGN_JUSTIFY},
                                     {NULL, 0}};
static const kwmap k_list_type[] = {
    {"disc", STYLE_LIST_DISC},
    {"circle", STYLE_LIST_CIRCLE},
    {"square", STYLE_LIST_SQUARE},
    {"decimal", STYLE_LIST_DECIMAL},
    {"lower-alpha", STYLE_LIST_LOWER_ALPHA},
    {"lower-latin", STYLE_LIST_LOWER_ALPHA},
    {"upper-alpha", STYLE_LIST_UPPER_ALPHA},
    {"upper-latin", STYLE_LIST_UPPER_ALPHA},
    {"lower-roman", STYLE_LIST_LOWER_ROMAN},
    {"upper-roman", STYLE_LIST_UPPER_ROMAN},
    {"disclosure-closed", STYLE_LIST_CLOSED},
    {"disclosure-open", STYLE_LIST_OPEN},
    {"none", STYLE_LIST_NONE},
    {NULL, 0}};
static const kwmap k_list_position[] = {{"outside", STYLE_LIST_OUTSIDE},
                                        {"inside", STYLE_LIST_INSIDE},
                                        {NULL, 0}};
static const kwmap k_direction[] = {{"ltr", STYLE_DIR_LTR},
                                    {"rtl", STYLE_DIR_RTL},
                                    {NULL, 0}};
static const kwmap k_white_space[] = {{"normal", STYLE_WS_NORMAL},
                                      {"nowrap", STYLE_WS_NOWRAP},
                                      {"pre", STYLE_WS_PRE},
                                      {"pre-wrap", STYLE_WS_PRE_WRAP},
                                      {"pre-line", STYLE_WS_PRE_LINE},
                                      {NULL, 0}};

/* --- property table ----------------------------------------------------- */

typedef enum {
  K_KEYWORD,
  K_SIZE,        /* length | percent | auto, >= 0 (width, height) */
  K_MIN_SIZE,    /* length | percent | auto, >= 0 */
  K_MAX_SIZE,    /* length | percent | none, >= 0 */
  K_MARGIN,      /* length | percent | auto, any sign */
  K_PADDING,     /* length | percent, >= 0 */
  K_INSET,       /* length | percent | auto, any sign */
  K_BORDER_WIDTH,
  K_RADIUS,
  K_COLOR,
  K_OPACITY,
  K_NONNEG_NUMBER,
  K_INT_AUTO,
  K_INT,
  K_FLEX_BASIS,
  K_GAP,
  K_FONT_FAMILY,
  K_FONT_SIZE,
  K_FONT_WEIGHT,
  K_LINE_HEIGHT,
  K_LETTER_SPACING,
  K_TEXT_DECORATION,
  K_AREA,
  K_GRID,  /* css_grid.c */
  K_EFFECT /* css_effects.c */
} prop_kind;

typedef struct {
  const char *name;
  uint8_t kind;
  uint8_t inherited;
  const kwmap *keywords;
} prop_info;

static const prop_info k_props[CSS_PROP_COUNT] = {
    [CSS_PROP_DISPLAY] = {"display", K_KEYWORD, 0, k_display},
    [CSS_PROP_POSITION] = {"position", K_KEYWORD, 0, k_position},
    [CSS_PROP_BOX_SIZING] = {"box-sizing", K_KEYWORD, 0, k_box_sizing},
    [CSS_PROP_VISIBILITY] = {"visibility", K_KEYWORD, 1, k_visibility},
    [CSS_PROP_OVERFLOW_X] = {"overflow-x", K_KEYWORD, 0, k_overflow},
    [CSS_PROP_OVERFLOW_Y] = {"overflow-y", K_KEYWORD, 0, k_overflow},
    [CSS_PROP_WIDTH] = {"width", K_SIZE, 0, NULL},
    [CSS_PROP_HEIGHT] = {"height", K_SIZE, 0, NULL},
    [CSS_PROP_MIN_WIDTH] = {"min-width", K_MIN_SIZE, 0, NULL},
    [CSS_PROP_MIN_HEIGHT] = {"min-height", K_MIN_SIZE, 0, NULL},
    [CSS_PROP_MAX_WIDTH] = {"max-width", K_MAX_SIZE, 0, NULL},
    [CSS_PROP_MAX_HEIGHT] = {"max-height", K_MAX_SIZE, 0, NULL},
    [CSS_PROP_MARGIN_TOP] = {"margin-top", K_MARGIN, 0, NULL},
    [CSS_PROP_MARGIN_RIGHT] = {"margin-right", K_MARGIN, 0, NULL},
    [CSS_PROP_MARGIN_BOTTOM] = {"margin-bottom", K_MARGIN, 0, NULL},
    [CSS_PROP_MARGIN_LEFT] = {"margin-left", K_MARGIN, 0, NULL},
    [CSS_PROP_PADDING_TOP] = {"padding-top", K_PADDING, 0, NULL},
    [CSS_PROP_PADDING_RIGHT] = {"padding-right", K_PADDING, 0, NULL},
    [CSS_PROP_PADDING_BOTTOM] = {"padding-bottom", K_PADDING, 0, NULL},
    [CSS_PROP_PADDING_LEFT] = {"padding-left", K_PADDING, 0, NULL},
    [CSS_PROP_TOP] = {"top", K_INSET, 0, NULL},
    [CSS_PROP_RIGHT] = {"right", K_INSET, 0, NULL},
    [CSS_PROP_BOTTOM] = {"bottom", K_INSET, 0, NULL},
    [CSS_PROP_LEFT] = {"left", K_INSET, 0, NULL},
    [CSS_PROP_BORDER_TOP_WIDTH] = {"border-top-width", K_BORDER_WIDTH, 0,
                                   NULL},
    [CSS_PROP_BORDER_RIGHT_WIDTH] = {"border-right-width", K_BORDER_WIDTH, 0,
                                     NULL},
    [CSS_PROP_BORDER_BOTTOM_WIDTH] = {"border-bottom-width", K_BORDER_WIDTH,
                                      0, NULL},
    [CSS_PROP_BORDER_LEFT_WIDTH] = {"border-left-width", K_BORDER_WIDTH, 0,
                                    NULL},
    [CSS_PROP_BORDER_TOP_STYLE] = {"border-top-style", K_KEYWORD, 0,
                                   k_border_style},
    [CSS_PROP_BORDER_RIGHT_STYLE] = {"border-right-style", K_KEYWORD, 0,
                                     k_border_style},
    [CSS_PROP_BORDER_BOTTOM_STYLE] = {"border-bottom-style", K_KEYWORD, 0,
                                      k_border_style},
    [CSS_PROP_BORDER_LEFT_STYLE] = {"border-left-style", K_KEYWORD, 0,
                                    k_border_style},
    [CSS_PROP_BORDER_TOP_COLOR] = {"border-top-color", K_COLOR, 0, NULL},
    [CSS_PROP_BORDER_RIGHT_COLOR] = {"border-right-color", K_COLOR, 0, NULL},
    [CSS_PROP_BORDER_BOTTOM_COLOR] = {"border-bottom-color", K_COLOR, 0,
                                      NULL},
    [CSS_PROP_BORDER_LEFT_COLOR] = {"border-left-color", K_COLOR, 0, NULL},
    [CSS_PROP_BORDER_TOP_LEFT_RADIUS] = {"border-top-left-radius", K_RADIUS,
                                         0, NULL},
    [CSS_PROP_BORDER_TOP_RIGHT_RADIUS] = {"border-top-right-radius",
                                          K_RADIUS, 0, NULL},
    [CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS] = {"border-bottom-right-radius",
                                             K_RADIUS, 0, NULL},
    [CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS] = {"border-bottom-left-radius",
                                            K_RADIUS, 0, NULL},
    [CSS_PROP_Z_INDEX] = {"z-index", K_INT_AUTO, 0, NULL},
    [CSS_PROP_FLEX_DIRECTION] = {"flex-direction", K_KEYWORD, 0,
                                 k_flex_direction},
    [CSS_PROP_FLEX_WRAP] = {"flex-wrap", K_KEYWORD, 0, k_flex_wrap},
    [CSS_PROP_JUSTIFY_CONTENT] = {"justify-content", K_KEYWORD, 0, k_justify},
    [CSS_PROP_ALIGN_ITEMS] = {"align-items", K_KEYWORD, 0, k_align_items},
    [CSS_PROP_ALIGN_SELF] = {"align-self", K_KEYWORD, 0, k_align_self},
    [CSS_PROP_ALIGN_CONTENT] = {"align-content", K_KEYWORD, 0,
                                k_align_content},
    [CSS_PROP_FLEX_GROW] = {"flex-grow", K_NONNEG_NUMBER, 0, NULL},
    [CSS_PROP_FLEX_SHRINK] = {"flex-shrink", K_NONNEG_NUMBER, 0, NULL},
    [CSS_PROP_FLEX_BASIS] = {"flex-basis", K_FLEX_BASIS, 0, NULL},
    [CSS_PROP_ROW_GAP] = {"row-gap", K_GAP, 0, NULL},
    [CSS_PROP_COLUMN_GAP] = {"column-gap", K_GAP, 0, NULL},
    [CSS_PROP_ORDER] = {"order", K_INT, 0, NULL},
    [CSS_PROP_JUSTIFY_ITEMS] = {"justify-items", K_KEYWORD, 0,
                                k_justify_self + 1}, /* no auto */
    [CSS_PROP_JUSTIFY_SELF] = {"justify-self", K_KEYWORD, 0, k_justify_self},
    [CSS_PROP_GRID_TEMPLATE_ROWS] = {"grid-template-rows", K_GRID, 0, NULL},
    [CSS_PROP_GRID_TEMPLATE_COLUMNS] = {"grid-template-columns", K_GRID, 0, NULL},
    [CSS_PROP_GRID_TEMPLATE_AREAS] = {"grid-template-areas", K_GRID, 0, NULL},
    [CSS_PROP_GRID_AUTO_ROWS] = {"grid-auto-rows", K_GRID, 0, NULL},
    [CSS_PROP_GRID_AUTO_COLUMNS] = {"grid-auto-columns", K_GRID, 0, NULL},
    [CSS_PROP_GRID_AUTO_FLOW] = {"grid-auto-flow", K_GRID, 0, NULL},
    [CSS_PROP_GRID_ROW_START] = {"grid-row-start", K_GRID, 0, NULL},
    [CSS_PROP_GRID_COLUMN_START] = {"grid-column-start", K_GRID, 0, NULL},
    [CSS_PROP_GRID_ROW_END] = {"grid-row-end", K_GRID, 0, NULL},
    [CSS_PROP_GRID_COLUMN_END] = {"grid-column-end", K_GRID, 0, NULL},
    [CSS_PROP_BOX_SHADOW] = {"box-shadow", K_EFFECT, 0, NULL},
    [CSS_PROP_CONTENT] = {"content", K_EFFECT, 0, NULL},
    [CSS_PROP_TRANSITION_PROPERTY] = {"transition-property", K_EFFECT, 0, NULL},
    [CSS_PROP_TRANSITION_DURATION] = {"transition-duration", K_EFFECT, 0, NULL},
    [CSS_PROP_TRANSITION_TIMING_FUNCTION] = {"transition-timing-function", K_EFFECT, 0, NULL},
    [CSS_PROP_TRANSITION_DELAY] = {"transition-delay", K_EFFECT, 0, NULL},
    [CSS_PROP_ANIMATION_NAME] = {"animation-name", K_EFFECT, 0, NULL},
    [CSS_PROP_ANIMATION_DURATION] = {"animation-duration", K_EFFECT, 0, NULL},
    [CSS_PROP_ANIMATION_TIMING_FUNCTION] = {"animation-timing-function", K_EFFECT, 0, NULL},
    [CSS_PROP_ANIMATION_DELAY] = {"animation-delay", K_EFFECT, 0, NULL},
    [CSS_PROP_ANIMATION_ITERATION_COUNT] = {"animation-iteration-count", K_EFFECT, 0, NULL},
    [CSS_PROP_ANIMATION_DIRECTION] = {"animation-direction", K_EFFECT, 0, NULL},
    [CSS_PROP_ANIMATION_FILL_MODE] = {"animation-fill-mode", K_EFFECT, 0, NULL},
    [CSS_PROP_ANIMATION_PLAY_STATE] = {"animation-play-state", K_EFFECT, 0, NULL},
    [CSS_PROP_TRANSFORM] = {"transform", K_EFFECT, 0, NULL},
    [CSS_PROP_TRANSFORM_ORIGIN] = {"transform-origin", K_EFFECT, 0, NULL},
    [CSS_PROP_COLOR] = {"color", K_COLOR, 1, NULL},
    [CSS_PROP_BACKGROUND_COLOR] = {"background-color", K_COLOR, 0, NULL},
    [CSS_PROP_OPACITY] = {"opacity", K_OPACITY, 0, NULL},
    [CSS_PROP_CURSOR] = {"cursor", K_KEYWORD, 1, k_cursor},
    [CSS_PROP_POSITION_AREA] = {"position-area", K_AREA, 0, NULL},
    [CSS_PROP_ACCENT_COLOR] = {"accent-color", K_COLOR, 1, NULL},
    [CSS_PROP_OBJECT_FIT] = {"object-fit", K_KEYWORD, 0, k_object_fit},
    [CSS_PROP_FONT_FAMILY] = {"font-family", K_FONT_FAMILY, 1, NULL},
    [CSS_PROP_FONT_SIZE] = {"font-size", K_FONT_SIZE, 1, NULL},
    [CSS_PROP_FONT_WEIGHT] = {"font-weight", K_FONT_WEIGHT, 1, NULL},
    [CSS_PROP_FONT_STYLE] = {"font-style", K_KEYWORD, 1, k_font_style},
    [CSS_PROP_TEXT_ALIGN] = {"text-align", K_KEYWORD, 1, k_text_align},
    [CSS_PROP_WHITE_SPACE] = {"white-space", K_KEYWORD, 1, k_white_space},
    [CSS_PROP_TEXT_DECORATION_LINE] = {"text-decoration-line",
                                       K_TEXT_DECORATION, 0, NULL},
    [CSS_PROP_LINE_HEIGHT] = {"line-height", K_LINE_HEIGHT, 1, NULL},
    [CSS_PROP_LETTER_SPACING] = {"letter-spacing", K_LETTER_SPACING, 1,
                                 NULL},
    [CSS_PROP_LIST_STYLE_TYPE] = {"list-style-type", K_KEYWORD, 1,
                                  k_list_type},
    [CSS_PROP_LIST_STYLE_POSITION] = {"list-style-position", K_KEYWORD, 1,
                                      k_list_position},
    [CSS_PROP_DIRECTION] = {"direction", K_KEYWORD, 1, k_direction},
};

int css_prop_inherited(css_prop prop) {
  return prop < CSS_PROP_COUNT && k_props[prop].inherited;
}

const char *css_prop_name(css_prop prop) {
  return prop < CSS_PROP_COUNT ? k_props[prop].name : NULL;
}

css_value css_prop_initial(css_prop prop) {
  switch (prop) {
  case CSS_PROP_DISPLAY:
    return kw(STYLE_DISPLAY_INLINE);
  case CSS_PROP_WIDTH:
  case CSS_PROP_HEIGHT:
  case CSS_PROP_MIN_WIDTH:
  case CSS_PROP_MIN_HEIGHT:
  case CSS_PROP_TOP:
  case CSS_PROP_RIGHT:
  case CSS_PROP_BOTTOM:
  case CSS_PROP_LEFT:
  case CSS_PROP_Z_INDEX:
  case CSS_PROP_FLEX_BASIS:
  case CSS_PROP_GRID_AUTO_ROWS:
  case CSS_PROP_GRID_AUTO_COLUMNS:
  case CSS_PROP_GRID_ROW_START:
  case CSS_PROP_GRID_COLUMN_START:
  case CSS_PROP_GRID_ROW_END:
  case CSS_PROP_GRID_COLUMN_END:
    return kw(CSS_KW_AUTO);
  case CSS_PROP_MAX_WIDTH:
  case CSS_PROP_MAX_HEIGHT:
  case CSS_PROP_GRID_TEMPLATE_ROWS:
  case CSS_PROP_GRID_TEMPLATE_COLUMNS:
  case CSS_PROP_GRID_TEMPLATE_AREAS:
  case CSS_PROP_BOX_SHADOW:
  case CSS_PROP_CONTENT:
  case CSS_PROP_TRANSITION_PROPERTY: /* all, but it lasts 0s */
  case CSS_PROP_TRANSITION_DURATION:
  case CSS_PROP_TRANSITION_TIMING_FUNCTION:
  case CSS_PROP_TRANSITION_DELAY:
  case CSS_PROP_ANIMATION_NAME:
  case CSS_PROP_ANIMATION_DURATION:
  case CSS_PROP_ANIMATION_TIMING_FUNCTION:
  case CSS_PROP_ANIMATION_DELAY:
  case CSS_PROP_ANIMATION_ITERATION_COUNT:
  case CSS_PROP_ANIMATION_DIRECTION:
  case CSS_PROP_ANIMATION_FILL_MODE:
  case CSS_PROP_ANIMATION_PLAY_STATE:
  case CSS_PROP_TRANSFORM:
  case CSS_PROP_TRANSFORM_ORIGIN: /* the middle */
    return kw(CSS_KW_NONE);
  case CSS_PROP_GRID_AUTO_FLOW:
    return kw(0);
  case CSS_PROP_ROW_GAP:
  case CSS_PROP_COLUMN_GAP:
  case CSS_PROP_LINE_HEIGHT:
    return kw(CSS_KW_NORMAL);
  case CSS_PROP_BORDER_TOP_WIDTH:
  case CSS_PROP_BORDER_RIGHT_WIDTH:
  case CSS_PROP_BORDER_BOTTOM_WIDTH:
  case CSS_PROP_BORDER_LEFT_WIDTH:
    return px(3); /* medium */
  case CSS_PROP_BORDER_TOP_COLOR:
  case CSS_PROP_BORDER_RIGHT_COLOR:
  case CSS_PROP_BORDER_BOTTOM_COLOR:
  case CSS_PROP_BORDER_LEFT_COLOR:
    return kind_only(CSS_V_CURRENT_COLOR);
  case CSS_PROP_JUSTIFY_CONTENT:
  case CSS_PROP_ALIGN_ITEMS:
  case CSS_PROP_ALIGN_CONTENT:
  case CSS_PROP_JUSTIFY_ITEMS:
    return kw(STYLE_ALIGN_NORMAL);
  case CSS_PROP_JUSTIFY_SELF:
  case CSS_PROP_ALIGN_SELF:
    return kw(STYLE_ALIGN_AUTO);
  case CSS_PROP_FLEX_GROW:
  case CSS_PROP_ORDER:
    return num(0);
  case CSS_PROP_FLEX_SHRINK:
  case CSS_PROP_OPACITY:
    return num(1);
  case CSS_PROP_COLOR:
    return color(0x000000FF);
  case CSS_PROP_ACCENT_COLOR:
  case CSS_PROP_BACKGROUND_COLOR:
    return color(0);
  case CSS_PROP_FONT_FAMILY: {
    css_value v = kind_only(CSS_V_STRING);
    v.str = "sans-serif";
    return v;
  }
  case CSS_PROP_FONT_SIZE:
    return px(16);
  case CSS_PROP_FONT_WEIGHT:
    return num(400);
  default:
    break;
  }
  /* Everything else starts at keyword 0 (the first enum value) or 0px. */
  switch (k_props[prop].kind) {
  case K_KEYWORD:
  case K_TEXT_DECORATION:
  case K_AREA:
    return kw(0);
  default:
    return px(0);
  }
}

/* --- value grammar per kind --------------------------------------------- */

typedef enum { PV_OK, PV_INVALID } pv;

static pv parse_font_family(const comp *c, size_t n, css_value *v,
                            css_arena **arena, int *nomem) {
  char buf[512];
  size_t len = 0;
  int need_name = 1, in_name = 0;
  for (size_t i = 0; i < n; ++i) {
    const css_token *t = c[i].b;
    if (comp_is_comma(&c[i])) {
      if (need_name)
        return PV_INVALID;
      need_name = 1;
      in_name = 0;
      continue;
    }
    if (!is_single(&c[i]))
      return PV_INVALID;
    if (t->type == CSS_TOK_STRING) {
      if (!need_name)
        return PV_INVALID; /* a string must be the whole family name */
    } else if (t->type == CSS_TOK_IDENT) {
      if (!need_name && !in_name)
        return PV_INVALID;
    } else {
      return PV_INVALID;
    }
    const char *sep = need_name ? (len ? ", " : "") : " ";
    size_t sl = strlen(sep);
    if (len + sl + t->len >= sizeof buf)
      return PV_INVALID;
    memcpy(buf + len, sep, sl);
    len += sl;
    memcpy(buf + len, t->str, t->len);
    len += t->len;
    need_name = 0;
    in_name = t->type == CSS_TOK_IDENT;
  }
  if (need_name)
    return PV_INVALID;
  const char *s = css_arena_strdup(arena, buf, len);
  if (s == NULL) {
    *nomem = 1;
    return PV_INVALID;
  }
  *v = kind_only(CSS_V_STRING);
  v->str = s;
  return PV_OK;
}

static int parse_font_size(const comp *c, css_value *v) {
  static const struct {
    const char *name;
    float px;
  } sizes[] = {{"xx-small", 9},  {"x-small", 10},  {"small", 13},
               {"medium", 16},   {"large", 18},    {"x-large", 24},
               {"xx-large", 32}, {"xxx-large", 48}};
  for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; ++i)
    if (comp_is_ident(c, sizes[i].name)) {
      *v = px(sizes[i].px);
      return 1;
    }
  if (comp_is_ident(c, "larger")) {
    *v = kind_only(CSS_V_LARGER);
    return 1;
  }
  if (comp_is_ident(c, "smaller")) {
    *v = kind_only(CSS_V_SMALLER);
    return 1;
  }
  return parse_length(c, LEN_PERCENT, v);
}

static int parse_font_weight(const comp *c, css_value *v) {
  if (comp_is_ident(c, "normal")) {
    *v = num(400);
    return 1;
  }
  if (comp_is_ident(c, "bold")) {
    *v = num(700);
    return 1;
  }
  if (comp_is_ident(c, "bolder")) {
    *v = kind_only(CSS_V_BOLDER);
    return 1;
  }
  if (comp_is_ident(c, "lighter")) {
    *v = kind_only(CSS_V_LIGHTER);
    return 1;
  }
  float n;
  if (!parse_number(c, 1, &n) || (n > 1000 && !c->b->calc))
    return 0;
  *v = num(n > 1000 ? 1000 : n);
  return 1;
}

/* position-area: "bottom", "bottom span-right", "right span-bottom"... */
static int parse_area(const comp *c, size_t n, css_value *v) {
  static const kwmap across[] = {{"left", STYLE_AREA_BEFORE},
                                 {"right", STYLE_AREA_AFTER},
                                 {"span-left", STYLE_AREA_SPAN_BEFORE},
                                 {"span-right", STYLE_AREA_SPAN_AFTER},
                                 {NULL, 0}};
  static const kwmap down[] = {{"top", STYLE_AREA_BEFORE},
                               {"bottom", STYLE_AREA_AFTER},
                               {"span-top", STYLE_AREA_SPAN_BEFORE},
                               {"span-bottom", STYLE_AREA_SPAN_AFTER},
                               {NULL, 0}};
  int x = -1, y = -1;
  uint16_t id;
  if (n == 1 && comp_is_ident(c, "none")) {
    *v = kw(0);
    return 1;
  }
  if (n > 2)
    return 0;
  for (size_t i = 0; i < n; ++i) {
    if (x < 0 && lookup_kw(&c[i], across, &id))
      x = id;
    else if (y < 0 && lookup_kw(&c[i], down, &id))
      y = id;
    else if (!comp_is_ident(&c[i], "center") &&
             !comp_is_ident(&c[i], "span-all"))
      return 0;
  }
  int area = (x < 0 ? STYLE_AREA_CENTER : x) + 1 +
             (((y < 0 ? STYLE_AREA_CENTER : y) + 1) << 3);
  *v = kw((uint16_t)area);
  return 1;
}

static int parse_line_height(const comp *c, css_value *v) {
  if (comp_is_ident(c, "normal")) {
    *v = kw(CSS_KW_NORMAL);
    return 1;
  }
  float n;
  if (parse_number(c, 0, &n)) {
    *v = num(n);
    return 1;
  }
  return parse_length(c, LEN_PERCENT, v);
}

static int parse_border_width(const comp *c, css_value *v) {
  if (comp_is_ident(c, "thin")) {
    *v = px(1);
    return 1;
  }
  if (comp_is_ident(c, "medium")) {
    *v = px(3);
    return 1;
  }
  if (comp_is_ident(c, "thick")) {
    *v = px(5);
    return 1;
  }
  return parse_length(c, 0, v);
}

static int parse_color_value(const comp *c, css_value *v) {
  if (comp_is_ident(c, "currentcolor")) {
    *v = kind_only(CSS_V_CURRENT_COLOR);
    return 1;
  }
  uint32_t rgba;
  if (!css_parse_color(c->b, c->e, &rgba))
    return 0;
  *v = color(rgba);
  return 1;
}

static int parse_text_decoration(const comp *c, size_t n, css_value *v,
                                 int lenient) {
  unsigned bits = 0;
  int none = 0;
  for (size_t i = 0; i < n; ++i) {
    unsigned bit = comp_is_ident(&c[i], "underline")      ? STYLE_DECORATION_UNDERLINE
                   : comp_is_ident(&c[i], "overline")     ? STYLE_DECORATION_OVERLINE
                   : comp_is_ident(&c[i], "line-through") ? STYLE_DECORATION_LINE_THROUGH
                                                          : 0;
    if (bit != 0) {
      if (bits & bit)
        return 0;
      bits |= bit;
    } else if (comp_is_ident(&c[i], "none")) {
      none = 1;
    } else if (!lenient) {
      return 0;
    }
  }
  if (none && bits)
    return 0;
  if (!none && !bits)
    return 0;
  *v = kw((uint16_t)bits);
  return 1;
}

/* One value for both directions, or one along x and one along y. */
static pv parse_radius(const comp *x, const comp *y, css_value *v,
                       css_arena **arena, int *nomem) {
  css_value two[2];
  if (!parse_length(x, LEN_PERCENT, &two[0]) ||
      !parse_length(y, LEN_PERCENT, &two[1]))
    return PV_INVALID;
  if (x == y) {
    *v = two[0];
    return PV_OK;
  }
  css_value *kept = css_arena_alloc(arena, sizeof two);
  if (kept == NULL) {
    *nomem = 1;
    return PV_INVALID;
  }
  memcpy(kept, two, sizeof two);
  *v = kind_only(CSS_V_PAIR);
  v->pair = kept;
  return PV_OK;
}

/* Parses one value of a longhand of `kind` from a single component list. */
static pv parse_kind(css_prop prop, const comp *c, size_t n, css_value *v,
                     css_arena **arena, int *nomem) {
  const prop_info *info = &k_props[prop];
  if (info->kind == K_FONT_FAMILY)
    return parse_font_family(c, n, v, arena, nomem);
  if (info->kind == K_TEXT_DECORATION)
    return parse_text_decoration(c, n, v, 0) ? PV_OK : PV_INVALID;
  if (info->kind == K_AREA)
    return parse_area(c, n, v) ? PV_OK : PV_INVALID;
  if (info->kind == K_RADIUS && n == 2)
    return parse_radius(c, c + 1, v, arena, nomem);
  if (n != 1)
    return PV_INVALID;
  uint16_t ident;
  switch ((prop_kind)info->kind) {
  case K_KEYWORD:
    if (!lookup_kw(c, info->keywords, &ident))
      return PV_INVALID;
    *v = kw(ident);
    return PV_OK;
  case K_SIZE:
  case K_MIN_SIZE:
    if (info->kind == K_SIZE && comp_is_ident(c, "fit-content")) {
      *v = kw(CSS_KW_FIT);
      return PV_OK;
    }
    if (comp_is_ident(c, "auto")) {
      *v = kw(CSS_KW_AUTO);
      return PV_OK;
    }
    return parse_length(c, LEN_PERCENT, v) ? PV_OK : PV_INVALID;
  case K_MAX_SIZE:
    if (comp_is_ident(c, "none")) {
      *v = kw(CSS_KW_NONE);
      return PV_OK;
    }
    return parse_length(c, LEN_PERCENT, v) ? PV_OK : PV_INVALID;
  case K_MARGIN:
  case K_INSET:
    if (comp_is_ident(c, "auto")) {
      *v = kw(CSS_KW_AUTO);
      return PV_OK;
    }
    return parse_length(c, LEN_PERCENT | LEN_NEGATIVE, v) ? PV_OK
                                                          : PV_INVALID;
  case K_PADDING:
  case K_RADIUS:
    return parse_length(c, LEN_PERCENT, v) ? PV_OK : PV_INVALID;
  case K_BORDER_WIDTH:
    return parse_border_width(c, v) ? PV_OK : PV_INVALID;
  case K_COLOR:
    return parse_color_value(c, v) ? PV_OK : PV_INVALID;
  case K_OPACITY:
    if (!is_single(c))
      return PV_INVALID;
    if (c->b->type == CSS_TOK_NUMBER)
      *v = num((float)c->b->number);
    else if (c->b->type == CSS_TOK_PERCENTAGE)
      *v = num((float)(c->b->number / 100.0));
    else
      return PV_INVALID;
    v->number = v->number < 0 ? 0 : v->number > 1 ? 1 : v->number;
    return PV_OK;
  case K_NONNEG_NUMBER: {
    float n1;
    if (!parse_number(c, 0, &n1))
      return PV_INVALID;
    *v = num(n1);
    return PV_OK;
  }
  case K_INT_AUTO:
    if (comp_is_ident(c, "auto")) {
      *v = kw(CSS_KW_AUTO);
      return PV_OK;
    }
    /* fall through */
  case K_INT:
    if (!is_single(c) || c->b->type != CSS_TOK_NUMBER ||
        !(c->b->is_integer || c->b->calc))
      return PV_INVALID;
    *v = integer(floor(c->b->number + 0.5)); /* math is rounded */
    return PV_OK;
  case K_FLEX_BASIS:
    if (comp_is_ident(c, "auto")) {
      *v = kw(CSS_KW_AUTO);
      return PV_OK;
    }
    if (comp_is_ident(c, "content")) {
      *v = kw(CSS_KW_CONTENT);
      return PV_OK;
    }
    return parse_length(c, LEN_PERCENT, v) ? PV_OK : PV_INVALID;
  case K_GAP:
    if (comp_is_ident(c, "normal")) {
      *v = kw(CSS_KW_NORMAL);
      return PV_OK;
    }
    return parse_length(c, LEN_PERCENT, v) ? PV_OK : PV_INVALID;
  case K_FONT_SIZE:
    return parse_font_size(c, v) ? PV_OK : PV_INVALID;
  case K_FONT_WEIGHT:
    return parse_font_weight(c, v) ? PV_OK : PV_INVALID;
  case K_LINE_HEIGHT:
    return parse_line_height(c, v) ? PV_OK : PV_INVALID;
  case K_LETTER_SPACING:
    if (comp_is_ident(c, "normal")) {
      *v = px(0);
      return PV_OK;
    }
    return parse_length(c, LEN_NEGATIVE, v) ? PV_OK : PV_INVALID;
  case K_FONT_FAMILY:
  case K_TEXT_DECORATION:
  case K_AREA:
  case K_GRID:
  case K_EFFECT:
    break;
  }
  return PV_INVALID;
}

/* --- output ------------------------------------------------------------- */

typedef struct {
  css_decl_list *out;
  size_t start; /* count before this declaration, for rollback */
  int important;
  int nomem;
} emitter;

static void emit(emitter *em, css_prop prop, css_value v) {
  css_decl_list *l = em->out;
  if (em->nomem)
    return;
  if (l->count == l->capacity) {
    size_t cap = l->capacity ? l->capacity * 2 : 16;
    css_decl *items = ui_mem_realloc(l->items, cap * sizeof *items);
    if (items == NULL) {
      em->nomem = 1;
      return;
    }
    l->items = items;
    l->capacity = cap;
  }
  css_decl *d = &l->items[l->count++];
  d->prop = (uint16_t)prop;
  d->important = (uint8_t)em->important;
  d->value = v;
}

/* --- shorthands --------------------------------------------------------- */

typedef struct {
  const char *name;
  css_prop longhands[12];
  uint8_t count;
  uint8_t kind; /* how values map onto longhands */
} shorthand;

enum {
  SH_BOX4,   /* 1-4 values: top right bottom left */
  SH_BORDER, /* width || style || color, onto width/style/color groups */
  SH_BORDER_SIDE,
  SH_RADIUS,
  SH_FLEX,
  SH_FLEX_FLOW,
  SH_GAP,
  SH_OVERFLOW,
  SH_BACKGROUND,
  SH_FONT,
  SH_TEXT_DECORATION,
  SH_LIST_STYLE,
  SH_PLACE, /* align-x justify-x? */
  SH_TRANSITION,
  SH_ANIMATION,
  SH_GRID   /* + css_grid_shorthand */
};

#define BOX(p) CSS_PROP_##p##_TOP, CSS_PROP_##p##_RIGHT, \
               CSS_PROP_##p##_BOTTOM, CSS_PROP_##p##_LEFT

static const shorthand k_shorthands[] = {
    {"margin", {BOX(MARGIN)}, 4, SH_BOX4},
    {"padding", {BOX(PADDING)}, 4, SH_BOX4},
    {"inset", {CSS_PROP_TOP, CSS_PROP_RIGHT, CSS_PROP_BOTTOM, CSS_PROP_LEFT},
     4, SH_BOX4},
    {"border-width",
     {CSS_PROP_BORDER_TOP_WIDTH, CSS_PROP_BORDER_RIGHT_WIDTH,
      CSS_PROP_BORDER_BOTTOM_WIDTH, CSS_PROP_BORDER_LEFT_WIDTH},
     4, SH_BOX4},
    {"border-style",
     {CSS_PROP_BORDER_TOP_STYLE, CSS_PROP_BORDER_RIGHT_STYLE,
      CSS_PROP_BORDER_BOTTOM_STYLE, CSS_PROP_BORDER_LEFT_STYLE},
     4, SH_BOX4},
    {"border-color",
     {CSS_PROP_BORDER_TOP_COLOR, CSS_PROP_BORDER_RIGHT_COLOR,
      CSS_PROP_BORDER_BOTTOM_COLOR, CSS_PROP_BORDER_LEFT_COLOR},
     4, SH_BOX4},
    {"border",
     {CSS_PROP_BORDER_TOP_WIDTH, CSS_PROP_BORDER_RIGHT_WIDTH,
      CSS_PROP_BORDER_BOTTOM_WIDTH, CSS_PROP_BORDER_LEFT_WIDTH,
      CSS_PROP_BORDER_TOP_STYLE, CSS_PROP_BORDER_RIGHT_STYLE,
      CSS_PROP_BORDER_BOTTOM_STYLE, CSS_PROP_BORDER_LEFT_STYLE,
      CSS_PROP_BORDER_TOP_COLOR, CSS_PROP_BORDER_RIGHT_COLOR,
      CSS_PROP_BORDER_BOTTOM_COLOR, CSS_PROP_BORDER_LEFT_COLOR},
     12, SH_BORDER},
    {"border-top",
     {CSS_PROP_BORDER_TOP_WIDTH, CSS_PROP_BORDER_TOP_STYLE,
      CSS_PROP_BORDER_TOP_COLOR},
     3, SH_BORDER_SIDE},
    {"border-right",
     {CSS_PROP_BORDER_RIGHT_WIDTH, CSS_PROP_BORDER_RIGHT_STYLE,
      CSS_PROP_BORDER_RIGHT_COLOR},
     3, SH_BORDER_SIDE},
    {"border-bottom",
     {CSS_PROP_BORDER_BOTTOM_WIDTH, CSS_PROP_BORDER_BOTTOM_STYLE,
      CSS_PROP_BORDER_BOTTOM_COLOR},
     3, SH_BORDER_SIDE},
    {"border-left",
     {CSS_PROP_BORDER_LEFT_WIDTH, CSS_PROP_BORDER_LEFT_STYLE,
      CSS_PROP_BORDER_LEFT_COLOR},
     3, SH_BORDER_SIDE},
    {"border-radius",
     {CSS_PROP_BORDER_TOP_LEFT_RADIUS, CSS_PROP_BORDER_TOP_RIGHT_RADIUS,
      CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS,
      CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS},
     4, SH_RADIUS},
    {"flex", {CSS_PROP_FLEX_GROW, CSS_PROP_FLEX_SHRINK, CSS_PROP_FLEX_BASIS},
     3, SH_FLEX},
    {"flex-flow", {CSS_PROP_FLEX_DIRECTION, CSS_PROP_FLEX_WRAP}, 2,
     SH_FLEX_FLOW},
    {"gap", {CSS_PROP_ROW_GAP, CSS_PROP_COLUMN_GAP}, 2, SH_GAP},
    {"overflow", {CSS_PROP_OVERFLOW_X, CSS_PROP_OVERFLOW_Y}, 2, SH_OVERFLOW},
    {"background", {CSS_PROP_BACKGROUND_COLOR}, 1, SH_BACKGROUND},
    {"font",
     {CSS_PROP_FONT_STYLE, CSS_PROP_FONT_WEIGHT, CSS_PROP_FONT_SIZE,
      CSS_PROP_LINE_HEIGHT, CSS_PROP_FONT_FAMILY},
     5, SH_FONT},
    {"text-decoration", {CSS_PROP_TEXT_DECORATION_LINE}, 1,
     SH_TEXT_DECORATION},
    {"list-style", {CSS_PROP_LIST_STYLE_TYPE, CSS_PROP_LIST_STYLE_POSITION},
     2, SH_LIST_STYLE},
    {"transition",
     {CSS_PROP_TRANSITION_PROPERTY, CSS_PROP_TRANSITION_DURATION,
      CSS_PROP_TRANSITION_TIMING_FUNCTION, CSS_PROP_TRANSITION_DELAY},
     4, SH_TRANSITION},
    {"animation",
     {CSS_PROP_ANIMATION_NAME, CSS_PROP_ANIMATION_DURATION,
      CSS_PROP_ANIMATION_TIMING_FUNCTION, CSS_PROP_ANIMATION_DELAY,
      CSS_PROP_ANIMATION_ITERATION_COUNT, CSS_PROP_ANIMATION_DIRECTION,
      CSS_PROP_ANIMATION_FILL_MODE, CSS_PROP_ANIMATION_PLAY_STATE},
     8, SH_ANIMATION},
    {"grid-gap", {CSS_PROP_ROW_GAP, CSS_PROP_COLUMN_GAP}, 2, SH_GAP},
    {"place-items", {CSS_PROP_ALIGN_ITEMS, CSS_PROP_JUSTIFY_ITEMS}, 2,
     SH_PLACE},
    {"place-self", {CSS_PROP_ALIGN_SELF, CSS_PROP_JUSTIFY_SELF}, 2, SH_PLACE},
    {"place-content", {CSS_PROP_ALIGN_CONTENT, CSS_PROP_JUSTIFY_CONTENT}, 2,
     SH_PLACE},
    {"grid-row", {CSS_PROP_GRID_ROW_START, CSS_PROP_GRID_ROW_END}, 2,
     SH_GRID + CSS_GRID_LINES2},
    {"grid-column", {CSS_PROP_GRID_COLUMN_START, CSS_PROP_GRID_COLUMN_END}, 2,
     SH_GRID + CSS_GRID_LINES2},
    {"grid-area",
     {CSS_PROP_GRID_ROW_START, CSS_PROP_GRID_COLUMN_START,
      CSS_PROP_GRID_ROW_END, CSS_PROP_GRID_COLUMN_END},
     4, SH_GRID + CSS_GRID_AREA},
    {"grid-template",
     {CSS_PROP_GRID_TEMPLATE_ROWS, CSS_PROP_GRID_TEMPLATE_COLUMNS,
      CSS_PROP_GRID_TEMPLATE_AREAS},
     3, SH_GRID + CSS_GRID_TEMPLATE},
    {"grid",
     {CSS_PROP_GRID_TEMPLATE_ROWS, CSS_PROP_GRID_TEMPLATE_COLUMNS,
      CSS_PROP_GRID_TEMPLATE_AREAS, CSS_PROP_GRID_AUTO_ROWS,
      CSS_PROP_GRID_AUTO_COLUMNS, CSS_PROP_GRID_AUTO_FLOW},
     6, SH_GRID + CSS_GRID_ALL},
};

/* top, right = top, bottom = top, left = right */
static const uint8_t k_box4[4][4] = {
    {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};

static pv expand_box4(const shorthand *sh, const comp *c, size_t n,
                      emitter *em, css_arena **arena) {
  if (n < 1 || n > 4)
    return PV_INVALID;
  css_value v[4];
  for (size_t i = 0; i < n; ++i)
    if (parse_kind(sh->longhands[0], &c[i], 1, &v[i], arena, &em->nomem) !=
        PV_OK)
      return PV_INVALID;
  for (int side = 0; side < 4; ++side)
    emit(em, sh->longhands[side], v[k_box4[n - 1][side]]);
  return PV_OK;
}

/* width || style || color; any omitted part takes its initial value. */
static pv parse_border_parts(const comp *c, size_t n, css_value parts[3]) {
  int seen[3] = {0, 0, 0};
  if (n < 1 || n > 3)
    return PV_INVALID;
  parts[0] = css_prop_initial(CSS_PROP_BORDER_TOP_WIDTH);
  parts[1] = css_prop_initial(CSS_PROP_BORDER_TOP_STYLE);
  parts[2] = css_prop_initial(CSS_PROP_BORDER_TOP_COLOR);
  for (size_t i = 0; i < n; ++i) {
    css_value v;
    uint16_t ident;
    if (!seen[0] && parse_border_width(&c[i], &v)) {
      parts[0] = v;
      seen[0] = 1;
    } else if (!seen[1] && lookup_kw(&c[i], k_border_style, &ident)) {
      parts[1] = kw(ident);
      seen[1] = 1;
    } else if (!seen[2] && parse_color_value(&c[i], &v)) {
      parts[2] = v;
      seen[2] = 1;
    } else {
      return PV_INVALID;
    }
  }
  return PV_OK;
}

static pv expand_flex(const shorthand *sh, const comp *c, size_t n,
                      emitter *em) {
  css_value grow = num(1), shrink = num(1), basis = px(0);
  if (n == 1 && comp_is_ident(&c[0], "none")) {
    grow = num(0);
    shrink = num(0);
    basis = kw(CSS_KW_AUTO);
  } else if (n == 1 && comp_is_ident(&c[0], "auto")) {
    basis = kw(CSS_KW_AUTO);
  } else {
    /* [ <grow> <shrink>? ] || <basis>: the two numbers must be adjacent,
     * and a bare 0 is a number while numbers are still expected. */
    int nums = 0, have_basis = 0, numbers_closed = 0;
    if (n < 1 || n > 3)
      return PV_INVALID;
    for (size_t i = 0; i < n; ++i) {
      const comp *x = &c[i];
      if (is_single(x) && x->b->type == CSS_TOK_NUMBER && !numbers_closed &&
          nums < 2) {
        if (!parse_number(x, 0, &(nums == 0 ? &grow : &shrink)->number))
          return PV_INVALID;
        ++nums;
        continue;
      }
      int nomem = 0;
      css_value v;
      if (have_basis ||
          parse_kind(CSS_PROP_FLEX_BASIS, x, 1, &v, NULL, &nomem) != PV_OK)
        return PV_INVALID;
      basis = v;
      have_basis = 1;
      if (nums > 0)
        numbers_closed = 1;
    }
  }
  emit(em, sh->longhands[0], grow);
  emit(em, sh->longhands[1], shrink);
  emit(em, sh->longhands[2], basis);
  return PV_OK;
}

static pv expand_font(const comp *c, size_t n, emitter *em,
                      css_arena **arena) {
  css_value style = kw(STYLE_FONT_NORMAL), weight = num(400), size,
            line = kw(CSS_KW_NORMAL), family;
  int seen_style = 0, seen_weight = 0;
  size_t i = 0;
  /* Up to two of style/weight (and 'normal' for either) before the size. */
  for (; i < n; ++i) {
    uint16_t ident;
    css_value v;
    if (comp_is_ident(&c[i], "normal"))
      continue;
    if (!seen_style && lookup_kw(&c[i], k_font_style, &ident)) {
      style = kw(ident);
      seen_style = 1;
    } else if (!seen_weight && parse_font_weight(&c[i], &v) &&
               !(is_single(&c[i]) && c[i].b->type == CSS_TOK_NUMBER &&
                 i + 1 < n && comp_is_delim(&c[i + 1], '/'))) {
      weight = v;
      seen_weight = 1;
    } else {
      break;
    }
  }
  if (i >= n || !parse_font_size(&c[i], &size))
    return PV_INVALID;
  ++i;
  if (i < n && comp_is_delim(&c[i], '/')) {
    if (i + 1 >= n || !parse_line_height(&c[i + 1], &line))
      return PV_INVALID;
    i += 2;
  }
  if (i >= n || parse_font_family(c + i, n - i, &family, arena,
                                  &em->nomem) != PV_OK)
    return PV_INVALID;
  emit(em, CSS_PROP_FONT_STYLE, style);
  emit(em, CSS_PROP_FONT_WEIGHT, weight);
  emit(em, CSS_PROP_FONT_SIZE, size);
  emit(em, CSS_PROP_LINE_HEIGHT, line);
  emit(em, CSS_PROP_FONT_FAMILY, family);
  return PV_OK;
}

static pv expand(const shorthand *sh, const comp *c, size_t n, emitter *em,
                 css_arena **arena) {
  css_value v[3];
  switch (sh->kind) {
  case SH_BOX4:
    return expand_box4(sh, c, n, em, arena);
  case SH_RADIUS: {
    /* after a '/': those along y */
    size_t slash = n;
    for (size_t i = 0; i < n; ++i)
      if (comp_is_delim(&c[i], '/')) {
        slash = i;
        break;
      }
    if (slash == n)
      return expand_box4(sh, c, n, em, arena);
    size_t ny = n - slash - 1;
    if (slash < 1 || slash > 4 || ny < 1 || ny > 4)
      return PV_INVALID;
    for (int i = 0; i < 4; ++i) {
      if (parse_radius(&c[k_box4[slash - 1][i]],
                       &c[slash + 1 + k_box4[ny - 1][i]], &v[0], arena,
                       &em->nomem) != PV_OK)
        return PV_INVALID;
      emit(em, sh->longhands[i], v[0]);
    }
    return PV_OK;
  }
  case SH_BORDER:
    if (parse_border_parts(c, n, v) != PV_OK)
      return PV_INVALID;
    for (int i = 0; i < 12; ++i)
      emit(em, sh->longhands[i], v[i / 4]);
    return PV_OK;
  case SH_BORDER_SIDE:
    if (parse_border_parts(c, n, v) != PV_OK)
      return PV_INVALID;
    for (int i = 0; i < 3; ++i)
      emit(em, sh->longhands[i], v[i]);
    return PV_OK;
  case SH_FLEX:
    return expand_flex(sh, c, n, em);
  case SH_FLEX_FLOW: {
    css_value dir = kw(STYLE_FLEX_ROW), wrap = kw(STYLE_FLEX_NOWRAP);
    int sd = 0, sw = 0;
    if (n < 1 || n > 2)
      return PV_INVALID;
    for (size_t i = 0; i < n; ++i) {
      uint16_t ident;
      if (!sd && lookup_kw(&c[i], k_flex_direction, &ident)) {
        dir = kw(ident);
        sd = 1;
      } else if (!sw && lookup_kw(&c[i], k_flex_wrap, &ident)) {
        wrap = kw(ident);
        sw = 1;
      } else {
        return PV_INVALID;
      }
    }
    emit(em, sh->longhands[0], dir);
    emit(em, sh->longhands[1], wrap);
    return PV_OK;
  }
  case SH_GAP:
  case SH_OVERFLOW:
  case SH_PLACE:
    if (n < 1 || n > 2)
      return PV_INVALID;
    for (size_t i = 0; i < n; ++i)
      if (parse_kind(sh->longhands[i], &c[i], 1, &v[i], arena, &em->nomem) !=
          PV_OK)
        return PV_INVALID;
    emit(em, sh->longhands[0], v[0]);
    emit(em, sh->longhands[1], v[n - 1]);
    return PV_OK;
  case SH_BACKGROUND:
    if (n == 1 && comp_is_ident(&c[0], "none")) {
      emit(em, sh->longhands[0], color(0));
      return PV_OK;
    }
    if (n == 1 && parse_color_value(&c[0], &v[0])) {
      emit(em, sh->longhands[0], v[0]);
      return PV_OK;
    }
    return PV_INVALID;
  case SH_FONT:
    return expand_font(c, n, em, arena);
  case SH_TEXT_DECORATION:
    if (!parse_text_decoration(c, n, &v[0], 1))
      return PV_INVALID;
    emit(em, sh->longhands[0], v[0]);
    return PV_OK;
  case SH_LIST_STYLE: {
    /* [type || position]; images are not supported. Omitted parts reset
     * to their initial values. */
    uint16_t type = STYLE_LIST_DISC, pos = STYLE_LIST_OUTSIDE, k;
    int have_type = 0, have_pos = 0;
    if (n < 1 || n > 2)
      return PV_INVALID;
    for (size_t i = 0; i < n; ++i) {
      if (!have_type && lookup_kw(&c[i], k_list_type, &k)) {
        type = k;
        have_type = 1;
      } else if (!have_pos && lookup_kw(&c[i], k_list_position, &k)) {
        pos = k;
        have_pos = 1;
      } else {
        return PV_INVALID;
      }
    }
    emit(em, sh->longhands[0], kw(type));
    emit(em, sh->longhands[1], kw(pos));
    return PV_OK;
  }
  default:
    return PV_INVALID;
  }
}

/* --- entry point -------------------------------------------------------- */

int css_property_known(const char *name, size_t len) {
  for (size_t i = 0; i < sizeof k_shorthands / sizeof k_shorthands[0]; ++i)
    if (css_str_ieq(name, len, k_shorthands[i].name))
      return 1;
  for (int p = 0; p < CSS_PROP_COUNT; ++p)
    if (css_str_ieq(name, len, k_props[p].name))
      return 1;
  return 0;
}

void css_property_mask(const char *name, size_t len,
                       uint32_t mask[CSS_MASK_WORDS]) {
  int all = css_str_ieq(name, len, "all");
  for (int p = 0; p < CSS_PROP_COUNT; ++p)
    if (all || css_str_ieq(name, len, k_props[p].name))
      mask[p / 32] |= 1u << (p % 32);
  for (size_t i = 0; i < sizeof k_shorthands / sizeof k_shorthands[0]; ++i)
    if (css_str_ieq(name, len, k_shorthands[i].name))
      for (int k = 0; k < k_shorthands[i].count; ++k) {
        css_prop p = k_shorthands[i].longhands[k];
        mask[p / 32] |= 1u << (p % 32);
      }
}

static int global_keyword(const comp *c, size_t n, css_value *v) {
  if (n != 1)
    return 0;
  if (comp_is_ident(c, "inherit"))
    *v = kind_only(CSS_V_INHERIT);
  else if (comp_is_ident(c, "initial"))
    *v = kind_only(CSS_V_INITIAL);
  else if (comp_is_ident(c, "unset") || comp_is_ident(c, "revert") ||
           comp_is_ident(c, "revert-layer"))
    *v = kind_only(CSS_V_UNSET);
  else
    return 0;
  return 1;
}

/* Properties we recognize but do not implement: reported, not errors. */
static int is_known_unsupported(const char *name, size_t len) {
  static const char *const names[] = {
      "text-shadow",     "perspective",      "transform-style",
      "backface-visibility", "translate",    "rotate", "scale",
      "background-image",
      "background-size", "background-position", "background-repeat",
      "outline",         "filter",           "user-select",
      "pointer-events",  "text-overflow",    "word-break",
      "overflow-wrap",   "list-style-image",
      "vertical-align",   "text-transform",
      "font-variant",    "will-change",      "appearance",
      "outline-offset",  "resize",           "object-position",
      NULL};
  if (len >= 1 && name[0] == '-')
    return 1; /* vendor prefix */
  for (int i = 0; names[i]; ++i)
    if (css_str_ieq(name, len, names[i]))
      return 1;
  return 0;
}

/* Keeps the tokens for later; they are owned by the sheet's arena. */
static const css_tokens_value *keep_tokens(const char *name, size_t name_len,
                                           const css_token *b,
                                           const css_token *e,
                                           css_arena **arena) {
  css_tokens_value *t = css_arena_alloc(arena, sizeof *t);
  if (t == NULL)
    return NULL;
  t->name = css_arena_strdup(arena, name, name_len);
  t->name_len = name_len;
  t->t = css_tokens_copy(arena, b, (size_t)(e - b));
  t->n = (size_t)(e - b);
  return t->name != NULL && t->t != NULL ? t : NULL;
}

/* "--name: anything": the value is only looked at where var() uses it. */
static css_parse_result parse_custom(const char *name, size_t name_len,
                                     const css_token *b, const css_token *e,
                                     emitter *em, css_arena **arena) {
  comp c = {b, e};
  css_value v;
  if (!css_vars_valid(b, e))
    return CSS_DECL_INVALID_VALUE;
  if (!global_keyword(&c, e - b == 1, &v))
    v = kind_only(CSS_V_TOKENS);
  v.tokens = keep_tokens(name, name_len, b, e, arena);
  if (v.tokens == NULL)
    return CSS_DECL_NOMEM;
  emit(em, CSS_PROP_CUSTOM, v);
  return em->nomem ? CSS_DECL_NOMEM : CSS_DECL_OK;
}

css_parse_result css_parse_declaration(const char *name, size_t name_len,
                                       const css_token *begin,
                                       const css_token *end, int important,
                                       css_decl_list *out,
                                       css_arena **arena) {
  emitter em = {out, out->count, important, 0};
  while (begin < end && is_ws_tok(begin))
    ++begin;
  while (end > begin && is_ws_tok(end - 1))
    --end;
  if (name_len > 2 && name[0] == '-' && name[1] == '-')
    return parse_custom(name, name_len, begin, end, &em, arena);

  const shorthand *sh = NULL;
  int prop = -1;
  for (size_t i = 0; i < sizeof k_shorthands / sizeof k_shorthands[0]; ++i)
    if (css_str_ieq(name, name_len, k_shorthands[i].name)) {
      sh = &k_shorthands[i];
      break;
    }
  if (sh == NULL) {
    for (int p = 0; p < CSS_PROP_COUNT; ++p)
      if (css_str_ieq(name, name_len, k_props[p].name)) {
        prop = p;
        break;
      }
    if (prop < 0)
      return is_known_unsupported(name, name_len) ? CSS_DECL_UNSUPPORTED
                                                  : CSS_DECL_UNKNOWN_PROPERTY;
  }
  const css_prop one = (css_prop)prop;
  const css_prop *longhands = sh != NULL ? sh->longhands : &one;
  int nlong = sh != NULL ? sh->count : 1;

  if (css_has_var(begin, end)) { /* parsed again for each element */
    if (!css_vars_valid(begin, end))
      return CSS_DECL_INVALID_VALUE;
    css_value v = kind_only(CSS_V_TOKENS);
    v.tokens = keep_tokens(name, name_len, begin, end, arena);
    for (int i = 0; i < nlong && v.tokens != NULL; ++i)
      emit(&em, longhands[i], v);
    if (v.tokens != NULL && !em.nomem)
      return CSS_DECL_OK;
    out->count = em.start;
    return CSS_DECL_NOMEM;
  }
  if (one != CSS_PROP_CONTENT && has_unsupported_function(begin, end))
    return CSS_DECL_UNSUPPORTED;

  css_token small[32], *folded = NULL;
  if (css_has_math(begin, end)) {
    size_t count = (size_t)(end - begin);
    folded = small;
    if (count > sizeof small / sizeof small[0] &&
        (folded = ui_mem_malloc(count * sizeof *folded)) == NULL)
      return CSS_DECL_NOMEM;
    css_fold f = css_fold_math(begin, end, folded, &count, arena);
    if (f != CSS_FOLD_OK) {
      if (folded != small)
        ui_mem_free(folded);
      return f == CSS_FOLD_NOMEM ? CSS_DECL_NOMEM : CSS_DECL_INVALID_VALUE;
    }
    begin = folded;
    end = folded + count;
  }

  comp c[MAX_COMPS];
  size_t n = split(begin, end, c);
  css_value v, many[8];
  pv r = PV_INVALID;
  int grid = sh != NULL ? sh->kind >= SH_GRID : css_grid_prop(one);
  if (n == 0) {
  } else if (grid && !global_keyword(c, n, &v)) {
    css_grid_result g =
        sh != NULL ? css_grid_expand((css_grid_shorthand)(sh->kind - SH_GRID),
                                     begin, end, many, arena)
                   : css_grid_parse(one, begin, end, many, arena);
    for (int i = 0; i < nlong && g == CSS_GRID_OK; ++i)
      emit(&em, longhands[i], many[i]);
    em.nomem |= g == CSS_GRID_NOMEM;
    r = g == CSS_GRID_OK ? PV_OK : PV_INVALID;
  } else if (sh != NULL ? sh->kind == SH_TRANSITION || sh->kind == SH_ANIMATION
                        : css_effect_prop(one)) {
    if (global_keyword(c, n, &v)) {
      for (int i = 0; i < nlong; ++i)
        emit(&em, longhands[i], v);
      r = PV_OK;
    } else {
      css_effect_result x =
          sh == NULL ? css_effect_parse(one, begin, end, many, arena)
          : sh->kind == SH_ANIMATION
              ? css_animation_expand(begin, end, many, arena)
              : css_transition_expand(begin, end, many, arena);
      for (int i = 0; i < nlong && x == CSS_EFFECT_OK; ++i)
        emit(&em, longhands[i], many[i]);
      em.nomem |= x == CSS_EFFECT_NOMEM;
      r = x == CSS_EFFECT_OK ? PV_OK : PV_INVALID;
    }
  } else if (n > MAX_COMPS) {
  } else if (global_keyword(c, n, &v)) {
    for (int i = 0; i < nlong; ++i)
      emit(&em, longhands[i], v);
    r = PV_OK;
  } else if (sh != NULL) {
    r = expand(sh, c, n, &em, arena);
  } else {
    r = parse_kind(one, c, n, &v, arena, &em.nomem);
    if (r == PV_OK)
      emit(&em, one, v);
  }
  if (folded != NULL && folded != small)
    ui_mem_free(folded);

  if (em.nomem) {
    out->count = em.start;
    return CSS_DECL_NOMEM;
  }
  if (r != PV_OK) {
    out->count = em.start; /* all or nothing */
    return CSS_DECL_INVALID_VALUE;
  }
  return CSS_DECL_OK;
}
