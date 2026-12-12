#include "css_props.h"
#include "style.h"
#include "ut.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* --- helpers ------------------------------------------------------------ */

static css_decl_list decls;
static css_arena *arena;

static css_parse_result decl(const char *name, const char *value,
                             int important) {
  css_tokens toks;
  UT_ASSERT(css_tokenize(value, strlen(value), &toks));
  css_decl_list_free(&decls);
  css_parse_result r =
      css_parse_declaration(name, strlen(name), toks.items,
                            toks.items + toks.count - 1, important, &decls,
                            &arena);
  css_tokens_free(&toks);
  return r;
}

static void ok(const char *name, const char *value) {
  css_parse_result r = decl(name, value, 0);
  if (r != CSS_DECL_OK)
    fprintf(stderr, "    %s: %s -> %d\n", name, value, (int)r);
  UT_ASSERT_EQ_INT(CSS_DECL_OK, r);
}

static void bad(const char *name, const char *value) {
  css_parse_result r = decl(name, value, 0);
  if (r != CSS_DECL_INVALID_VALUE)
    fprintf(stderr, "    %s: %s should be invalid, got %d\n", name, value,
            (int)r);
  UT_ASSERT_EQ_INT(CSS_DECL_INVALID_VALUE, r);
  UT_ASSERT_EQ_UINT(0, decls.count);
}

static const css_decl *find(css_prop prop) {
  for (size_t i = 0; i < decls.count; ++i)
    if (decls.items[i].prop == prop)
      return &decls.items[i];
  UT_ASSERT_MSG(0, "property not in output");
  return NULL;
}

static void expect_len(css_prop prop, float v, css_unit unit) {
  const css_decl *d = find(prop);
  UT_ASSERT_EQ_INT(CSS_V_LENGTH, d->value.kind);
  UT_ASSERT_EQ_INT(unit, d->value.unit);
  UT_ASSERT(fabsf(d->value.number - v) < 1e-4f);
}

static void expect_kind(css_prop prop, css_value_kind kind) {
  UT_ASSERT_EQ_INT(kind, find(prop)->value.kind);
}

static void expect_kw(css_prop prop, unsigned ident) {
  const css_decl *d = find(prop);
  UT_ASSERT_EQ_INT(CSS_V_KEYWORD, d->value.kind);
  UT_ASSERT_EQ_UINT(ident, d->value.ident);
}

static void expect_pct(css_prop prop, float v) {
  const css_decl *d = find(prop);
  UT_ASSERT_EQ_INT(CSS_V_PERCENT, d->value.kind);
  UT_ASSERT(fabsf(d->value.number - v) < 1e-4f);
}

static void expect_num(css_prop prop, float v) {
  const css_decl *d = find(prop);
  UT_ASSERT_EQ_INT(CSS_V_NUMBER, d->value.kind);
  UT_ASSERT(fabsf(d->value.number - v) < 1e-4f);
}

static void expect_color(css_prop prop, uint32_t rgba) {
  const css_decl *d = find(prop);
  UT_ASSERT_EQ_INT(CSS_V_COLOR, d->value.kind);
  if (d->value.rgba != rgba)
    fprintf(stderr, "    color %08X != %08X\n", (unsigned)d->value.rgba,
            (unsigned)rgba);
  UT_ASSERT_EQ_UINT(rgba, d->value.rgba);
}

static uint32_t color_of(const char *text) {
  css_tokens toks;
  uint32_t rgba = 0xDEADBEEF;
  UT_ASSERT(css_tokenize(text, strlen(text), &toks));
  int r = css_parse_color(toks.items, toks.items + toks.count - 1, &rgba);
  css_tokens_free(&toks);
  return r ? rgba : 0xDEADBEEF;
}

static void cleanup(void) {
  css_decl_list_free(&decls);
  css_arena_free(&arena);
}

/* --- colors ------------------------------------------------------------- */

UT_TEST(hex_colors) {
  UT_ASSERT_EQ_UINT(0xFF0000FF, color_of("#f00"));
  UT_ASSERT_EQ_UINT(0x11223344, color_of("#1234"));
  UT_ASSERT_EQ_UINT(0x1A2B3CFF, color_of("#1a2b3c"));
  UT_ASSERT_EQ_UINT(0x1A2B3C80, color_of("#1A2B3C80"));
  UT_ASSERT_EQ_UINT(0xDEADBEEF, color_of("#12"));
  UT_ASSERT_EQ_UINT(0xDEADBEEF, color_of("#ggg"));
  UT_ASSERT_EQ_UINT(0xDEADBEEF, color_of("#1234567"));
}

UT_TEST(named_colors) {
  UT_ASSERT_EQ_UINT(0xFF0000FF, color_of("red"));
  UT_ASSERT_EQ_UINT(0xFF0000FF, color_of("RED"));
  UT_ASSERT_EQ_UINT(0x663399FF, color_of("rebeccapurple"));
  UT_ASSERT_EQ_UINT(0xF0F8FFFF, color_of("aliceblue"));
  UT_ASSERT_EQ_UINT(0x9ACD32FF, color_of("yellowgreen"));
  UT_ASSERT_EQ_UINT(0x00000000, color_of("transparent"));
  UT_ASSERT_EQ_UINT(0xDEADBEEF, color_of("notacolor"));
}

UT_TEST(functional_colors) {
  UT_ASSERT_EQ_UINT(0x0A141EFF, color_of("rgb(10, 20, 30)"));
  UT_ASSERT_EQ_UINT(0x0A141E80, color_of("rgba(10,20,30,0.5)"));
  UT_ASSERT_EQ_UINT(0x0A141E80, color_of("rgb(10 20 30 / 50%)"));
  UT_ASSERT_EQ_UINT(0xFF8000FF, color_of("rgb(100%, 50%, 0%)"));
  UT_ASSERT_EQ_UINT(0xFF00FFFF, color_of("rgb(300, -5, 255)")); /* clamped */
  UT_ASSERT_EQ_UINT(0xFF0000FF, color_of("hsl(0, 100%, 50%)"));
  UT_ASSERT_EQ_UINT(0x00FF00FF, color_of("hsl(120deg 100% 50%)"));
  UT_ASSERT_EQ_UINT(0x0000FF40, color_of("hsla(240, 100%, 50%, .25)"));
  UT_ASSERT_EQ_UINT(0x808080FF, color_of("hsl(0, 0%, 50%)"));
  UT_ASSERT_EQ_UINT(0xDEADBEEF, color_of("rgb(1, 2)"));
  UT_ASSERT_EQ_UINT(0xDEADBEEF, color_of("rgb(1, 2, 3, 4, 5)"));
  UT_ASSERT_EQ_UINT(0xDEADBEEF, color_of("rgb(1 2, 3)")); /* mixed */
}

UT_TEST(color_property_and_current_color) {
  ok("color", "#00ff00");
  expect_color(CSS_PROP_COLOR, 0x00FF00FF);
  ok("background-color", "currentColor");
  expect_kind(CSS_PROP_BACKGROUND_COLOR, CSS_V_CURRENT_COLOR);
  bad("color", "12px");
  bad("color", "red blue");
  cleanup();
}

/* --- lengths and keywords ----------------------------------------------- */

UT_TEST(lengths_units_and_conversions) {
  ok("width", "10px");
  expect_len(CSS_PROP_WIDTH, 10, CSS_UNIT_PX);
  ok("width", "1.5em");
  expect_len(CSS_PROP_WIDTH, 1.5f, CSS_UNIT_EM);
  ok("width", "2rem");
  expect_len(CSS_PROP_WIDTH, 2, CSS_UNIT_REM);
  ok("width", "50vw");
  expect_len(CSS_PROP_WIDTH, 50, CSS_UNIT_VW);
  ok("height", "12pt"); /* absolute units become px */
  expect_len(CSS_PROP_HEIGHT, 16, CSS_UNIT_PX);
  ok("height", "1in");
  expect_len(CSS_PROP_HEIGHT, 96, CSS_UNIT_PX);
  ok("height", "2.54cm");
  expect_len(CSS_PROP_HEIGHT, 96, CSS_UNIT_PX);
  ok("height", "10mm");
  expect_len(CSS_PROP_HEIGHT, 37.795277f, CSS_UNIT_PX);
  ok("width", "25%");
  expect_pct(CSS_PROP_WIDTH, 25);
  ok("width", "auto");
  expect_kind(CSS_PROP_WIDTH, CSS_V_KEYWORD);
  ok("width", "0"); /* unitless zero */
  expect_len(CSS_PROP_WIDTH, 0, CSS_UNIT_PX);
  ok("WIDTH", "10PX"); /* names and units are case-insensitive */
  expect_len(CSS_PROP_WIDTH, 10, CSS_UNIT_PX);
  bad("width", "10");
  bad("width", "-5px"); /* negative sizes are invalid */
  bad("width", "10qq");
  bad("width", "none");
  ok("max-width", "none");
  expect_kind(CSS_PROP_MAX_WIDTH, CSS_V_KEYWORD);
  ok("margin-left", "-5px"); /* margins may be negative */
  expect_len(CSS_PROP_MARGIN_LEFT, -5, CSS_UNIT_PX);
  bad("padding-left", "-1px");
  bad("padding-left", "auto");
  cleanup();
}

UT_TEST(global_keywords) {
  ok("color", "inherit");
  expect_kind(CSS_PROP_COLOR, CSS_V_INHERIT);
  ok("width", "initial");
  expect_kind(CSS_PROP_WIDTH, CSS_V_INITIAL);
  ok("display", "UNSET");
  expect_kind(CSS_PROP_DISPLAY, CSS_V_UNSET);
  ok("margin", "inherit"); /* shorthands pass them to every longhand */
  UT_ASSERT_EQ_UINT(4, decls.count);
  expect_kind(CSS_PROP_MARGIN_BOTTOM, CSS_V_INHERIT);
  bad("color", "inherit red");
  cleanup();
}

UT_TEST(keyword_properties) {
  ok("display", "flex");
  expect_kw(CSS_PROP_DISPLAY, STYLE_DISPLAY_FLEX);
  ok("display", "inline-block");
  expect_kw(CSS_PROP_DISPLAY, STYLE_DISPLAY_INLINE_BLOCK);
  ok("position", "absolute");
  expect_kw(CSS_PROP_POSITION, STYLE_POSITION_ABSOLUTE);
  ok("box-sizing", "border-box");
  expect_kw(CSS_PROP_BOX_SIZING, STYLE_BOX_BORDER);
  ok("justify-content", "space-between");
  expect_kw(CSS_PROP_JUSTIFY_CONTENT, STYLE_ALIGN_SPACE_BETWEEN);
  ok("justify-content", "flex-end");
  expect_kw(CSS_PROP_JUSTIFY_CONTENT, STYLE_ALIGN_END);
  ok("align-items", "center");
  expect_kw(CSS_PROP_ALIGN_ITEMS, STYLE_ALIGN_CENTER);
  ok("align-self", "auto");
  expect_kw(CSS_PROP_ALIGN_SELF, STYLE_ALIGN_AUTO);
  ok("cursor", "pointer");
  expect_kw(CSS_PROP_CURSOR, STYLE_CURSOR_POINTER);
  ok("white-space", "pre-wrap");
  expect_kw(CSS_PROP_WHITE_SPACE, STYLE_WS_PRE_WRAP);
  ok("text-align", "center");
  expect_kw(CSS_PROP_TEXT_ALIGN, STYLE_TEXT_ALIGN_CENTER);
  bad("display", "grid-ish");
  bad("align-self", "space-between");
  bad("position", "absolute relative");
  cleanup();
}

UT_TEST(numbers_and_integers) {
  ok("opacity", "0.5");
  expect_num(CSS_PROP_OPACITY, 0.5f);
  ok("opacity", "40%");
  expect_num(CSS_PROP_OPACITY, 0.4f);
  ok("opacity", "3");
  expect_num(CSS_PROP_OPACITY, 1); /* clamped */
  ok("flex-grow", "2");
  expect_num(CSS_PROP_FLEX_GROW, 2);
  bad("flex-grow", "-1");
  ok("z-index", "-3");
  expect_num(CSS_PROP_Z_INDEX, -3);
  ok("z-index", "auto");
  expect_kind(CSS_PROP_Z_INDEX, CSS_V_KEYWORD);
  bad("z-index", "1.5");
  ok("order", "2");
  expect_num(CSS_PROP_ORDER, 2);
  cleanup();
}

/* --- shorthands --------------------------------------------------------- */

UT_TEST(box_shorthands_expand_1_to_4_values) {
  ok("margin", "1px");
  UT_ASSERT_EQ_UINT(4, decls.count);
  expect_len(CSS_PROP_MARGIN_LEFT, 1, CSS_UNIT_PX);
  ok("margin", "1px 2px");
  expect_len(CSS_PROP_MARGIN_TOP, 1, CSS_UNIT_PX);
  expect_len(CSS_PROP_MARGIN_RIGHT, 2, CSS_UNIT_PX);
  expect_len(CSS_PROP_MARGIN_BOTTOM, 1, CSS_UNIT_PX);
  expect_len(CSS_PROP_MARGIN_LEFT, 2, CSS_UNIT_PX);
  ok("padding", "1px 2px 3px");
  expect_len(CSS_PROP_PADDING_BOTTOM, 3, CSS_UNIT_PX);
  expect_len(CSS_PROP_PADDING_LEFT, 2, CSS_UNIT_PX);
  ok("margin", "1px auto 3px 4%");
  expect_kind(CSS_PROP_MARGIN_RIGHT, CSS_V_KEYWORD);
  expect_pct(CSS_PROP_MARGIN_LEFT, 4);
  ok("inset", "0");
  expect_len(CSS_PROP_LEFT, 0, CSS_UNIT_PX);
  bad("margin", "1px 2px 3px 4px 5px");
  bad("margin", "");
  cleanup();
}

UT_TEST(border_shorthands) {
  ok("border", "2px solid red");
  UT_ASSERT_EQ_UINT(12, decls.count);
  expect_len(CSS_PROP_BORDER_LEFT_WIDTH, 2, CSS_UNIT_PX);
  expect_kw(CSS_PROP_BORDER_TOP_STYLE, STYLE_BORDER_SOLID);
  expect_color(CSS_PROP_BORDER_BOTTOM_COLOR, 0xFF0000FF);

  ok("border", "dashed"); /* omitted parts reset to initial */
  expect_len(CSS_PROP_BORDER_TOP_WIDTH, 3, CSS_UNIT_PX); /* medium */
  expect_kind(CSS_PROP_BORDER_TOP_COLOR, CSS_V_CURRENT_COLOR);

  ok("border-top", "thin #000 dotted");
  UT_ASSERT_EQ_UINT(3, decls.count);
  expect_len(CSS_PROP_BORDER_TOP_WIDTH, 1, CSS_UNIT_PX);
  expect_kw(CSS_PROP_BORDER_TOP_STYLE, STYLE_BORDER_DOTTED);

  ok("border-width", "1px 2px");
  expect_len(CSS_PROP_BORDER_RIGHT_WIDTH, 2, CSS_UNIT_PX);
  ok("border-color", "red green blue");
  expect_color(CSS_PROP_BORDER_LEFT_COLOR, 0x008000FF);
  ok("border-style", "none solid");
  expect_kw(CSS_PROP_BORDER_LEFT_STYLE, STYLE_BORDER_SOLID);

  bad("border", "solid solid");
  bad("border", "2px 3px");
  bad("border-width", "10%");
  cleanup();
}

UT_TEST(border_radius_shorthand) {
  ok("border-radius", "4px");
  expect_len(CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS, 4, CSS_UNIT_PX);
  ok("border-radius", "1px 2px 3px 4px");
  expect_len(CSS_PROP_BORDER_TOP_LEFT_RADIUS, 1, CSS_UNIT_PX);
  expect_len(CSS_PROP_BORDER_TOP_RIGHT_RADIUS, 2, CSS_UNIT_PX);
  expect_len(CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS, 3, CSS_UNIT_PX);
  expect_len(CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS, 4, CSS_UNIT_PX);
  ok("border-radius", "50%");
  expect_pct(CSS_PROP_BORDER_TOP_LEFT_RADIUS, 50);
  ok("border-radius", "10px / 20px"); /* elliptical: horizontal radii used */
  expect_len(CSS_PROP_BORDER_TOP_LEFT_RADIUS, 10, CSS_UNIT_PX);
  bad("border-radius", "-1px");
  cleanup();
}

UT_TEST(flex_shorthands) {
  ok("flex", "1");
  expect_num(CSS_PROP_FLEX_GROW, 1);
  expect_num(CSS_PROP_FLEX_SHRINK, 1);
  expect_len(CSS_PROP_FLEX_BASIS, 0, CSS_UNIT_PX);
  ok("flex", "auto");
  expect_num(CSS_PROP_FLEX_GROW, 1);
  expect_kind(CSS_PROP_FLEX_BASIS, CSS_V_KEYWORD);
  ok("flex", "none");
  expect_num(CSS_PROP_FLEX_GROW, 0);
  expect_num(CSS_PROP_FLEX_SHRINK, 0);
  ok("flex", "2 3 10%");
  expect_num(CSS_PROP_FLEX_SHRINK, 3);
  expect_pct(CSS_PROP_FLEX_BASIS, 10);
  ok("flex", "100px");
  expect_num(CSS_PROP_FLEX_GROW, 1);
  expect_len(CSS_PROP_FLEX_BASIS, 100, CSS_UNIT_PX);
  ok("flex-flow", "column wrap");
  expect_kw(CSS_PROP_FLEX_DIRECTION, STYLE_FLEX_COLUMN);
  expect_kw(CSS_PROP_FLEX_WRAP, STYLE_FLEX_WRAP);
  ok("gap", "4px 8px");
  expect_len(CSS_PROP_ROW_GAP, 4, CSS_UNIT_PX);
  expect_len(CSS_PROP_COLUMN_GAP, 8, CSS_UNIT_PX);
  ok("gap", "1em");
  expect_len(CSS_PROP_COLUMN_GAP, 1, CSS_UNIT_EM);
  bad("flex", "1 2 3 4");
  cleanup();
}

UT_TEST(overflow_background_text_decoration) {
  ok("overflow", "hidden");
  expect_kw(CSS_PROP_OVERFLOW_X, STYLE_OVERFLOW_HIDDEN);
  expect_kw(CSS_PROP_OVERFLOW_Y, STYLE_OVERFLOW_HIDDEN);
  ok("overflow", "hidden auto");
  expect_kw(CSS_PROP_OVERFLOW_Y, STYLE_OVERFLOW_AUTO);
  ok("background", "#123");
  expect_color(CSS_PROP_BACKGROUND_COLOR, 0x112233FF);
  ok("background", "none");
  expect_color(CSS_PROP_BACKGROUND_COLOR, 0x00000000);
  ok("text-decoration", "underline line-through");
  expect_kw(CSS_PROP_TEXT_DECORATION_LINE,
            STYLE_DECORATION_UNDERLINE | STYLE_DECORATION_LINE_THROUGH);
  ok("text-decoration", "none");
  expect_kw(CSS_PROP_TEXT_DECORATION_LINE, 0);
  cleanup();
}

/* --- fonts -------------------------------------------------------------- */

UT_TEST(font_family_lists) {
  ok("font-family", "\"Segoe UI\", Roboto ,  sans-serif");
  const css_decl *d = find(CSS_PROP_FONT_FAMILY);
  UT_ASSERT_EQ_INT(CSS_V_STRING, d->value.kind);
  UT_ASSERT_EQ_STR("Segoe UI, Roboto, sans-serif", d->value.str);
  ok("font-family", "Open   Sans");
  UT_ASSERT_EQ_STR("Open Sans", find(CSS_PROP_FONT_FAMILY)->value.str);
  bad("font-family", "Arial,");
  bad("font-family", "12px");
  cleanup();
}

UT_TEST(font_size_weight_style_line_height) {
  ok("font-size", "medium");
  expect_len(CSS_PROP_FONT_SIZE, 16, CSS_UNIT_PX);
  ok("font-size", "x-large");
  expect_len(CSS_PROP_FONT_SIZE, 24, CSS_UNIT_PX);
  ok("font-size", "larger");
  expect_kind(CSS_PROP_FONT_SIZE, CSS_V_LARGER);
  ok("font-size", "120%");
  expect_pct(CSS_PROP_FONT_SIZE, 120);
  bad("font-size", "-1px");
  ok("font-weight", "bold");
  expect_num(CSS_PROP_FONT_WEIGHT, 700);
  ok("font-weight", "350");
  expect_num(CSS_PROP_FONT_WEIGHT, 350);
  ok("font-weight", "bolder");
  expect_kind(CSS_PROP_FONT_WEIGHT, CSS_V_BOLDER);
  bad("font-weight", "1001");
  ok("font-style", "italic");
  expect_kw(CSS_PROP_FONT_STYLE, STYLE_FONT_ITALIC);
  ok("line-height", "1.4");
  expect_num(CSS_PROP_LINE_HEIGHT, 1.4f);
  ok("line-height", "20px");
  expect_len(CSS_PROP_LINE_HEIGHT, 20, CSS_UNIT_PX);
  ok("line-height", "normal");
  expect_kind(CSS_PROP_LINE_HEIGHT, CSS_V_KEYWORD);
  ok("letter-spacing", "normal");
  expect_len(CSS_PROP_LETTER_SPACING, 0, CSS_UNIT_PX);
  ok("letter-spacing", "-0.5px");
  expect_len(CSS_PROP_LETTER_SPACING, -0.5f, CSS_UNIT_PX);
  cleanup();
}

UT_TEST(font_shorthand) {
  ok("font", "italic bold 12px/1.5 \"Fira Sans\", serif");
  expect_kw(CSS_PROP_FONT_STYLE, STYLE_FONT_ITALIC);
  expect_num(CSS_PROP_FONT_WEIGHT, 700);
  expect_len(CSS_PROP_FONT_SIZE, 12, CSS_UNIT_PX);
  expect_num(CSS_PROP_LINE_HEIGHT, 1.5f);
  UT_ASSERT_EQ_STR("Fira Sans, serif", find(CSS_PROP_FONT_FAMILY)->value.str);
  ok("font", "16px Arial");
  expect_kw(CSS_PROP_FONT_STYLE, STYLE_FONT_NORMAL); /* reset */
  expect_num(CSS_PROP_FONT_WEIGHT, 400);
  expect_kind(CSS_PROP_LINE_HEIGHT, CSS_V_KEYWORD);
  bad("font", "bold");      /* size and family are required */
  bad("font", "12px");
  cleanup();
}

/* --- unsupported and unknown -------------------------------------------- */

UT_TEST(unknown_and_unsupported_are_reported) {
  UT_ASSERT_EQ_INT(CSS_DECL_UNKNOWN_PROPERTY, decl("colour", "red", 0));
  UT_ASSERT_EQ_INT(CSS_DECL_UNSUPPORTED, decl("width", "calc(1px + 2px)", 0));
  UT_ASSERT_EQ_INT(CSS_DECL_UNSUPPORTED, decl("color", "var(--x)", 0));
  UT_ASSERT_EQ_INT(CSS_DECL_UNSUPPORTED, decl("--brand", "red", 0));
  UT_ASSERT_EQ_INT(CSS_DECL_UNSUPPORTED, decl("box-shadow", "none", 0));
  UT_ASSERT_EQ_UINT(0, decls.count);
  cleanup();
}

UT_TEST(important_flag_is_carried) {
  UT_ASSERT_EQ_INT(CSS_DECL_OK, decl("padding", "1px", 1));
  for (size_t i = 0; i < decls.count; ++i)
    UT_ASSERT(decls.items[i].important);
  cleanup();
}

UT_TEST(property_table) {
  UT_ASSERT(css_prop_inherited(CSS_PROP_COLOR));
  UT_ASSERT(css_prop_inherited(CSS_PROP_FONT_SIZE));
  UT_ASSERT(!css_prop_inherited(CSS_PROP_WIDTH));
  UT_ASSERT_EQ_STR("background-color", css_prop_name(CSS_PROP_BACKGROUND_COLOR));
  css_value v = css_prop_initial(CSS_PROP_OPACITY);
  UT_ASSERT_EQ_INT(CSS_V_NUMBER, v.kind);
  UT_ASSERT(v.number == 1.0f);
  for (int p = 0; p < CSS_PROP_COUNT; ++p)
    UT_ASSERT_NOT_NULL(css_prop_name((css_prop)p));
}

UT_TEST(list_style_shorthand_and_longhands) {
  ok("list-style", "none");
  UT_ASSERT_EQ_UINT(2, decls.count);
  UT_ASSERT_EQ_UINT(STYLE_LIST_NONE, find(CSS_PROP_LIST_STYLE_TYPE)->value.ident);
  UT_ASSERT_EQ_UINT(STYLE_LIST_OUTSIDE,
                    find(CSS_PROP_LIST_STYLE_POSITION)->value.ident);
  ok("list-style", "inside upper-roman");
  UT_ASSERT_EQ_UINT(STYLE_LIST_UPPER_ROMAN,
                    find(CSS_PROP_LIST_STYLE_TYPE)->value.ident);
  UT_ASSERT_EQ_UINT(STYLE_LIST_INSIDE,
                    find(CSS_PROP_LIST_STYLE_POSITION)->value.ident);
  bad("list-style", "disc square");
  ok("list-style-type", "decimal");
  UT_ASSERT_EQ_INT(CSS_DECL_UNSUPPORTED, decl("list-style-image", "none", 0));
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(list_style_shorthand_and_longhands),
      UT_CASE(hex_colors),
      UT_CASE(named_colors),
      UT_CASE(functional_colors),
      UT_CASE(color_property_and_current_color),
      UT_CASE(lengths_units_and_conversions),
      UT_CASE(global_keywords),
      UT_CASE(keyword_properties),
      UT_CASE(numbers_and_integers),
      UT_CASE(box_shorthands_expand_1_to_4_values),
      UT_CASE(border_shorthands),
      UT_CASE(border_radius_shorthand),
      UT_CASE(flex_shorthands),
      UT_CASE(overflow_background_text_decoration),
      UT_CASE(font_family_lists),
      UT_CASE(font_size_weight_style_line_height),
      UT_CASE(font_shorthand),
      UT_CASE(unknown_and_unsupported_are_reported),
      UT_CASE(important_flag_is_carried),
      UT_CASE(property_table),
  };
  ut_set_teardown(cleanup);
  return ut_run("css_props", cases, UT_COUNT(cases));
}
