/*
 * ui_forms_test.c - form controls on a headless ui: text fields,
 * textareas, checkboxes, radio buttons, submit; their values, events
 * and how they are painted.
 *
 * Layout's built-in metrics at font-size 10px: every character is 5px
 * wide, a line is 12px tall. Controls have no padding or border here, so
 * a field's content box is its box.
 */
#include "style.h"
#include "ui.h"
#include "ui_os.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char dir[OS_PATH_MAX];
static ui *u;
static char trace[2048];

static void teardown(void) {
  ui_destroy(u);
  u = NULL;
  if (dir[0])
    os_remove_tree(dir);
  dir[0] = '\0';
}

static const char k_style[] =
    "<style>body{margin:0;font-size:10px} label{display:block}"
    "input,textarea,button{display:block;margin:0;padding:0;border:0;"
    "font-size:10px}"
    "#cb:checked{background-color:rgb(0,128,0)}</style>";

static void setup(const char *body) {
  teardown();
  UT_ASSERT(os_make_temp_dir("ui_forms", dir, sizeof dir));
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/index.html", dir);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  fprintf(f, "<!doctype html>%s<body>%s", k_style, body);
  fclose(f);
  UT_ASSERT_EQ_INT(UI_OK, ui_create(path, NULL, &u));
  UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 800, 600, NULL));
  trace[0] = '\0';
}

static dom_node *el(const char *id) {
  dom_node *n = dom_get_by_id(ui_document(u), id);
  UT_ASSERT_NOT_NULL(n);
  return n;
}

static layout_box_info box(const char *id) {
  layout_box_info b;
  memset(&b, 0, sizeof b);
  UT_ASSERT(layout_box(page_layout(ui_page(u)), el(id), &b));
  return b;
}

static const char *value(const char *id) {
  const char *v = ui_value(u, el(id));
  return v ? v : "(null)";
}

/* --- input ---------------------------------------------------------------- */

static void send(plat_event_type type, float x, float y, int key,
                 unsigned mods, uint32_t cp) {
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = type;
  e.x = (int32_t)x;
  e.y = (int32_t)y;
  e.button = PLAT_BUTTON_LEFT;
  e.key = key;
  e.mods = mods;
  e.codepoint = cp;
  ui_handle(u, &e);
  UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 800, 600, NULL));
}

/* A click at x px into the element's box, halfway down its first line. */
static void click_at(const char *id, float x) {
  layout_box_info b = box(id);
  float y = b.border_box.y + 4;
  send(PLAT_EV_MOUSE_MOVE, b.border_box.x + x, y, 0, 0, 0);
  send(PLAT_EV_MOUSE_DOWN, b.border_box.x + x, y, 0, 0, 0);
  send(PLAT_EV_MOUSE_UP, b.border_box.x + x, y, 0, 0, 0);
}

static void click(const char *id) {
  layout_box_info b = box(id);
  click_at(id, b.border_box.w / 2);
}

static void key(int k, unsigned mods) {
  send(PLAT_EV_KEY_DOWN, 0, 0, k, mods, 0);
  send(PLAT_EV_KEY_UP, 0, 0, k, mods, 0);
}

static void type(const char *s) {
  for (; *s; ++s)
    send(PLAT_EV_TEXT, 0, 0, 0, 0, (unsigned char)*s);
}

static void on_any(ui *ui_, ui_event *ev, void *ud) {
  (void)ui_;
  size_t len = 0;
  const char *id = ev->current ? dom_attr(ev->current, "id", &len) : NULL;
  size_t used = strlen(trace);
  snprintf(trace + used, sizeof trace - used, "%s:%.*s ", (const char *)ud,
           (int)len, id ? id : "?");
}

static void listen(void) {
  UT_ASSERT_EQ_INT(UI_OK, ui_on(u, "[id]", UI_EV_INPUT, on_any, "input"));
  UT_ASSERT_EQ_INT(UI_OK, ui_on(u, "[id]", UI_EV_CHANGE, on_any, "change"));
  UT_ASSERT_EQ_INT(UI_OK, ui_on(u, "[id]", UI_EV_SUBMIT, on_any, "submit"));
}

/* --- values and sizes ----------------------------------------------------- */

UT_TEST(values_start_from_the_markup) {
  setup("<input id=name value='Ada'><input id=pw type=password>"
        "<textarea id=ta>Hi\nthere</textarea>"
        "<input id=cb type=checkbox><input id=r1 type=radio checked>"
        "<input id=r2 type=radio value=two><div id=d></div>");
  UT_ASSERT_EQ_STR("Ada", value("name"));
  UT_ASSERT_EQ_STR("", value("pw"));
  UT_ASSERT_EQ_STR("Hi\nthere", value("ta"));
  UT_ASSERT_EQ_STR("on", value("cb"));
  UT_ASSERT_EQ_STR("two", value("r2"));
  UT_ASSERT(!ui_checked(u, el("cb")));
  UT_ASSERT(ui_checked(u, el("r1")));
  UT_ASSERT(ui_value(u, el("d")) == NULL);
  UT_ASSERT(ui_value(u, NULL) == NULL);
  teardown();
}

UT_TEST(controls_have_natural_sizes) {
  setup("<input id=a><input id=b size=4><textarea id=t cols=10 rows=3>"
        "</textarea><input id=cb type=checkbox><input id=s type=submit>"
        "<input id=h type=hidden>");
  layout_box_info b = box("a");
  UT_ASSERT(b.border_box.w == 100 && b.border_box.h == 12); /* 20 chars */
  UT_ASSERT(box("b").border_box.w == 20);
  b = box("t");
  UT_ASSERT(b.border_box.w == 50 && b.border_box.h == 36);
  b = box("cb");
  UT_ASSERT(b.content_box.w == 13 && b.content_box.h == 13);
  /* a submit button fits its label ("Submit") and its UA padding */
  UT_ASSERT(box("s").content_box.w == 30);
  layout_box_info hb;
  UT_ASSERT(!layout_box(page_layout(ui_page(u)), el("h"), &hb));
  teardown();
}

/* --- typing ----------------------------------------------------------------- */

UT_TEST(typing_edits_the_focused_field) {
  setup("<input id=name value='Ada'><div style='height:2000px'></div>");
  listen();
  click_at("name", 1); /* before the A */
  UT_ASSERT(ui_focused(u) == el("name"));
  type("X");
  UT_ASSERT_EQ_STR("XAda", value("name"));
  UT_ASSERT_EQ_STR("input:name ", trace);
  key(PLAT_KEY_END, 0);
  type("!");
  UT_ASSERT_EQ_STR("XAda!", value("name"));
  key(PLAT_KEY_BACKSPACE, 0);
  key(PLAT_KEY_LEFT, 0);
  key(PLAT_KEY_LEFT, 0);
  key(PLAT_KEY_DELETE, 0);
  UT_ASSERT_EQ_STR("XAa", value("name"));
  key(PLAT_KEY_HOME, PLAT_MOD_SHIFT);
  type("z");
  UT_ASSERT_EQ_STR("za", value("name"));
  key('A', PLAT_MOD_CTRL);
  key(PLAT_KEY_DELETE, 0);
  UT_ASSERT_EQ_STR("", value("name"));
  /* a character with Ctrl is a shortcut; with Ctrl+Alt (AltGr) it types */
  send(PLAT_EV_TEXT, 0, 0, 0, PLAT_MOD_CTRL, 'q');
  send(PLAT_EV_TEXT, 0, 0, 0, PLAT_MOD_CTRL | PLAT_MOD_ALT, '@');
  UT_ASSERT_EQ_STR("@", value("name"));
  /* keys in the field do not scroll the page or move focus */
  key(PLAT_KEY_END, 0);
  key(PLAT_KEY_DOWN, 0);
  key(PLAT_KEY_SPACE, 0);
  UT_ASSERT(ui_scroll_y(u) == 0);
  UT_ASSERT(ui_focused(u) == el("name"));
  key(PLAT_KEY_PAGE_DOWN, 0); /* except Page Down */
  UT_ASSERT(ui_scroll_y(u) > 0);
  teardown();
}

UT_TEST(a_click_puts_the_caret_and_a_drag_selects) {
  setup("<input id=f value='abcdef'>");
  click_at("f", 11); /* between b and c (x 10) */
  type("_");
  UT_ASSERT_EQ_STR("ab_cdef", value("f"));
  layout_box_info b = box("f");
  float y = b.border_box.y + 4;
  send(PLAT_EV_MOUSE_DOWN, b.border_box.x + 1, y, 0, 0, 0);
  send(PLAT_EV_MOUSE_MOVE, b.border_box.x + 16, y, 0, 0, 0);
  send(PLAT_EV_MOUSE_UP, b.border_box.x + 16, y, 0, 0, 0);
  type("Z"); /* replaces "ab_" */
  UT_ASSERT_EQ_STR("Zcdef", value("f"));
  /* moving without the button does not select */
  send(PLAT_EV_MOUSE_MOVE, b.border_box.x + 30, y, 0, 0, 0);
  type("Y");
  UT_ASSERT_EQ_STR("ZYcdef", value("f"));
  teardown();
}

UT_TEST(enter_commits_and_submits_the_form) {
  setup("<form id=f><input id=name><textarea id=ta></textarea></form>"
        "<input id=lone>");
  listen();
  click("name");
  type("ab");
  trace[0] = '\0';
  key(PLAT_KEY_ENTER, 0);
  UT_ASSERT_EQ_STR("change:name change:f submit:f ", trace);
  /* nothing new: no second change */
  trace[0] = '\0';
  key(PLAT_KEY_ENTER, 0);
  UT_ASSERT_EQ_STR("submit:f ", trace);
  /* Enter in a textarea is a new line */
  click("ta");
  trace[0] = '\0';
  type("x");
  key(PLAT_KEY_ENTER, 0);
  type("y");
  UT_ASSERT_EQ_STR("x\ny", value("ta"));
  UT_ASSERT_EQ_STR("input:ta input:f input:ta input:f input:ta input:f ",
                   trace);
  /* a field outside any form: no submit */
  click("lone");
  trace[0] = '\0';
  key(PLAT_KEY_ENTER, 0);
  UT_ASSERT_EQ_STR("", trace);
  teardown();
}

UT_TEST(change_fires_on_blur_when_the_value_changed) {
  setup("<input id=a><input id=b>");
  listen();
  click("a");
  key(PLAT_KEY_TAB, 0); /* to b: nothing changed */
  UT_ASSERT_EQ_STR("", trace);
  type("q");
  trace[0] = '\0';
  key(PLAT_KEY_TAB, PLAT_MOD_SHIFT);
  UT_ASSERT_EQ_STR("change:b ", trace);
  UT_ASSERT(ui_focused(u) == el("a"));
  teardown();
}

UT_TEST(submit_buttons_submit_their_form) {
  setup("<form id=f><button id=go>Go</button>"
        "<button id=plain type=button>No</button>"
        "<input id=s type=submit value=Send></form><button id=out>Out</button>");
  listen();
  click("go");
  UT_ASSERT_EQ_STR("submit:f ", trace);
  trace[0] = '\0';
  click("plain");
  click("out");
  UT_ASSERT_EQ_STR("", trace);
  click("s");
  UT_ASSERT_EQ_STR("submit:f ", trace);
  /* Space and Enter on a focused submit button */
  trace[0] = '\0';
  key(PLAT_KEY_SPACE, 0);
  UT_ASSERT_EQ_STR("submit:f ", trace);
  teardown();
}

static void cancel(ui *ui_, ui_event *ev, void *ud) {
  (void)ui_;
  (void)ud;
  ui_prevent_default(ev);
}

UT_TEST(checkboxes_toggle) {
  setup("<input id=cb type=checkbox><label id=lab for=cb>tick</label>"
        "<label id=wrap><input id=inner type=checkbox> wrapped</label>");
  listen();
  style_engine *s = page_styles(ui_page(u));
  click("cb");
  UT_ASSERT(ui_checked(u, el("cb")));
  UT_ASSERT_EQ_STR("change:cb ", trace);
  UT_ASSERT(style_get(s, el("cb"))->background_color.g == 128); /* :checked */
  click("lab");
  UT_ASSERT(!ui_checked(u, el("cb")));
  UT_ASSERT(ui_focused(u) == el("cb"));
  UT_ASSERT(style_get(s, el("cb"))->background_color.a == 0);
  key(PLAT_KEY_SPACE, 0);
  UT_ASSERT(ui_checked(u, el("cb")));
  click_at("wrap", 40); /* on the label's text */
  UT_ASSERT(ui_checked(u, el("inner")));
  click("inner"); /* on the box itself: toggles once, not twice */
  UT_ASSERT(!ui_checked(u, el("inner")));
  /* a handler can cancel the toggle */
  UT_ASSERT_EQ_INT(UI_OK, ui_on(u, "#cb", UI_EV_CLICK, cancel, NULL));
  trace[0] = '\0';
  click("cb");
  UT_ASSERT(ui_checked(u, el("cb")));
  UT_ASSERT_EQ_STR("", trace);
  teardown();
}

UT_TEST(radios_in_a_group_exclude_each_other) {
  setup("<form id=f><input id=a type=radio name=g checked>"
        "<input id=b type=radio name=g><input id=c type=radio name=h>"
        "</form><input id=d type=radio name=g checked>");
  listen();
  click("b");
  UT_ASSERT(!ui_checked(u, el("a")) && ui_checked(u, el("b")));
  UT_ASSERT(ui_checked(u, el("c")) == 0);
  UT_ASSERT(ui_checked(u, el("d"))); /* another form: another group */
  UT_ASSERT_EQ_STR("change:b change:f ", trace);
  trace[0] = '\0';
  click("b"); /* already on */
  UT_ASSERT(ui_checked(u, el("b")));
  UT_ASSERT_EQ_STR("", trace);
  UT_ASSERT_EQ_INT(UI_OK, ui_set_checked(u, el("a"), 1));
  UT_ASSERT(ui_checked(u, el("a")) && !ui_checked(u, el("b")));
  UT_ASSERT_EQ_STR("", trace); /* set from code: no events */
  teardown();
}

/* --- the clipboard --------------------------------------------------------- */

static char clip[64];
static char *clip_get(void *ud) {
  (void)ud;
  size_t n = strlen(clip) + 1;
  char *s = malloc(n);
  if (s != NULL)
    memcpy(s, clip, n);
  return s;
}
static void clip_set(void *ud, const char *s, size_t len) {
  (void)ud;
  snprintf(clip, sizeof clip, "%.*s", (int)len, s);
}

UT_TEST(copy_cut_and_paste) {
  setup("<input id=a value='hello world'><input id=b>");
  click("a");
  key('A', PLAT_MOD_CTRL);
  key('C', PLAT_MOD_CTRL);
  click("b");
  key('V', PLAT_MOD_CTRL);
  key('V', PLAT_MOD_CTRL);
  UT_ASSERT_EQ_STR("hello worldhello world", value("b"));
  /* with the application's clipboard */
  ui_clipboard cb = {clip_get, clip_set, NULL};
  ui_set_clipboard(u, &cb);
  strcpy(clip, "line1\r\nline2");
  key('A', PLAT_MOD_CTRL);
  key('V', PLAT_MOD_CTRL);
  UT_ASSERT_EQ_STR("line1 line2", value("b")); /* one line */
  key(PLAT_KEY_HOME, 0);
  key(PLAT_KEY_RIGHT, PLAT_MOD_SHIFT | PLAT_MOD_CTRL);
  key('X', PLAT_MOD_CTRL);
  UT_ASSERT_EQ_STR("line1 ", clip);
  UT_ASSERT_EQ_STR("line2", value("b"));
  ui_set_clipboard(u, NULL);
  teardown();
}

/* --- from code ------------------------------------------------------------- */

UT_TEST(values_set_from_code_fire_nothing) {
  setup("<input id=a><textarea id=t></textarea><div id=d></div>");
  listen();
  UT_ASSERT_EQ_INT(UI_OK, ui_set_value(u, el("a"), "Bob"));
  UT_ASSERT_EQ_INT(UI_OK, ui_set_value(u, el("t"), "1\r\n2"));
  UT_ASSERT_EQ_STR("Bob", value("a"));
  UT_ASSERT_EQ_STR("1\n2", value("t"));
  UT_ASSERT_EQ_STR("", trace);
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG, ui_set_value(u, el("d"), "x"));
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG, ui_set_value(u, NULL, "x"));
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG, ui_set_checked(u, el("a"), 1));
  /* typing goes on from the end */
  click("a");
  type("!");
  UT_ASSERT_EQ_STR("Bob!", value("a"));
  teardown();
}

UT_TEST(maxlength_readonly_and_disabled) {
  setup("<input id=m maxlength=3><input id=r readonly value=fixed>"
        "<input id=x disabled value=off><input id=c type=checkbox disabled>");
  click("m");
  type("abcde");
  UT_ASSERT_EQ_STR("abc", value("m"));
  click("r");
  UT_ASSERT(ui_focused(u) == el("r")); /* focusable, selectable */
  type("zz");
  key(PLAT_KEY_BACKSPACE, 0);
  UT_ASSERT_EQ_STR("fixed", value("r"));
  click("x");
  UT_ASSERT(ui_focused(u) != el("x"));
  type("q");
  UT_ASSERT_EQ_STR("off", value("x"));
  click("c");
  UT_ASSERT(!ui_checked(u, el("c")));
  teardown();
}

UT_TEST(a_removed_field_takes_its_value_along) {
  setup("<div id=box><input id=a value=secret></div>");
  UT_ASSERT_EQ_STR("secret", value("a"));
  dom_node *box_ = el("box");
  dom_remove(el("a"));
  /* new fields (perhaps where the old one was in memory) start empty */
  for (int i = 0; i < 64; ++i) {
    dom_node *n = NULL;
    UT_ASSERT_EQ_INT(DOM_OK, dom_create_element(ui_document(u), "input", &n));
    UT_ASSERT_EQ_INT(DOM_OK, dom_append(box_, n));
    UT_ASSERT_EQ_STR("", ui_value(u, n));
  }
  teardown();
}

UT_TEST(removing_a_field_while_typing_is_safe) {
  setup("<input id=a>");
  click("a");
  type("x");
  dom_remove(el("a"));
  type("y");
  key(PLAT_KEY_LEFT, 0);
  key('V', PLAT_MOD_CTRL);
  UT_ASSERT(ui_focused(u) == NULL);
  teardown();
}

/* --- textareas -------------------------------------------------------------- */

UT_TEST(textareas_wrap_and_move_by_line) {
  setup("<textarea id=t cols=10 rows=3></textarea>");
  UT_ASSERT_EQ_INT(UI_OK, ui_set_value(u, el("t"), "aaaa bbbb cccc"));
  click_at("t", 1);
  /* lines: "aaaa bbbb " (0..10) and "cccc" (10..14) */
  key(PLAT_KEY_HOME, PLAT_MOD_CTRL);
  key(PLAT_KEY_RIGHT, 0);
  key(PLAT_KEY_RIGHT, 0);
  key(PLAT_KEY_DOWN, 0); /* to x 10 on the next line: after "cc" */
  type("_");
  UT_ASSERT_EQ_STR("aaaa bbbb cc_cc", value("t"));
  key(PLAT_KEY_UP, 0);
  key(PLAT_KEY_END, 0); /* the end of the first line, before its space */
  type("|");
  UT_ASSERT_EQ_STR("aaaa bbbb| cc_cc", value("t"));
  key(PLAT_KEY_END, PLAT_MOD_CTRL);
  type(".");
  UT_ASSERT_EQ_STR("aaaa bbbb| cc_cc.", value("t"));
  teardown();
}

/* --- painting ---------------------------------------------------------------- */

static char painted[512];

static void fake_text(dl_list *list, const layout_text_run *run,
                      dl_color color, void *ud) {
  (void)list;
  (void)ud;
  size_t used = strlen(painted);
  snprintf(painted + used, sizeof painted - used, "%.*s@%g,%g/%02x ",
           (int)run->len, run->text, (double)run->x, (double)run->baseline,
           color.r);
}

static int count_fills(dl_list *list, float w, layout_rect in) {
  int n = 0;
  for (size_t i = 0; i < dl_count(list); ++i) {
    const dl_cmd *c = &dl_commands(list)[i];
    if (c->type == DL_CMD_FILL && c->rect.w == w && c->rect.x >= in.x &&
        c->rect.x <= in.x + in.w && c->rect.y >= in.y &&
        c->rect.y + c->rect.h <= in.y + in.h)
      ++n;
  }
  return n;
}

UT_TEST(fields_paint_their_text_caret_and_selection) {
  setup("<input id=a value=Ada><input id=p type=password value=ab>"
        "<input id=e placeholder=Name>");
  dl_list *list = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
  painted[0] = '\0';
  UT_ASSERT_EQ_INT(UI_OK, ui_paint(u, list, fake_text, NULL));
  /* baselines: lines centred in 12px, ascent 8 + half-leading 1 */
  UT_ASSERT_EQ_STR("Ada@0,9/00 \xE2\x80\xA2\xE2\x80\xA2@0,21/00 "
                   "Name@0,33/75 ",
                   painted);
  layout_rect ra = box("a").content_box;
  UT_ASSERT_EQ_INT(0, count_fills(list, 1, ra)); /* no caret: not focused */
  click_at("a", 11);
  dl_reset(list);
  painted[0] = '\0';
  UT_ASSERT_EQ_INT(UI_OK, ui_paint(u, list, fake_text, NULL));
  UT_ASSERT_EQ_INT(1, count_fills(list, 1, ra)); /* the caret */
  key(PLAT_KEY_HOME, PLAT_MOD_SHIFT);
  dl_reset(list);
  UT_ASSERT_EQ_INT(UI_OK, ui_paint(u, list, fake_text, NULL));
  UT_ASSERT_EQ_INT(0, count_fills(list, 1, ra)); /* a selection instead */
  UT_ASSERT_EQ_INT(1, count_fills(list, 10, ra));
  dl_destroy(list);
  teardown();
}

UT_TEST(long_text_scrolls_to_keep_the_caret_visible) {
  setup("<input id=a size=4>"); /* 20px: four characters */
  click("a");
  type("abcdefgh");
  dl_list *list = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
  painted[0] = '\0';
  UT_ASSERT_EQ_INT(UI_OK, ui_paint(u, list, fake_text, NULL));
  /* 40px of text, the caret at its end: shifted left by 21 */
  UT_ASSERT_EQ_STR("abcdefgh@-21,9/00 ", painted);
  key(PLAT_KEY_HOME, 0);
  dl_reset(list);
  painted[0] = '\0';
  UT_ASSERT_EQ_INT(UI_OK, ui_paint(u, list, fake_text, NULL));
  UT_ASSERT_EQ_STR("abcdefgh@0,9/00 ", painted);
  dl_destroy(list);
  teardown();
}

UT_TEST(checkboxes_paint_their_state) {
  setup("<input id=a type=checkbox><input id=b type=checkbox checked>");
  dl_list *list = NULL;
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
  UT_ASSERT_EQ_INT(UI_OK, ui_paint(u, list, fake_text, NULL));
  /* unchecked: a white box with a grey edge; checked: an accent fill
   * and a white tick */
  int accent_a = 0, accent_b = 0, white_b = 0, edge_a = 0;
  layout_rect a = box("a").content_box, b = box("b").content_box;
  for (size_t i = 0; i < dl_count(list); ++i) {
    const dl_cmd *c = &dl_commands(list)[i];
    int accent = c->color.r == 0 && c->color.g == 0x75 && c->color.b == 0xFF;
    int white = c->color.r == 0xFF && c->color.g == 0xFF;
    if (c->rect.y >= a.y && c->rect.y < a.y + a.h) {
      accent_a += accent;
      edge_a += c->type == DL_CMD_BORDER && c->color.r == 0x76;
    }
    if (c->rect.y >= b.y && c->rect.y < b.y + b.h) {
      accent_b += accent && c->type == DL_CMD_FILL && c->rect.w == b.w;
      white_b += white && c->rect.w < b.w / 4;
    }
  }
  UT_ASSERT(edge_a == 1 && accent_a == 0);
  UT_ASSERT(accent_b == 1 && white_b >= 10);
  dl_destroy(list);
  teardown();
}

UT_TEST(words_too_long_for_a_line_are_cut) {
  setup("<textarea id=ta cols=10 rows=3>abcdefghijklmnopqrstuvwxy</textarea>");
  click_at("ta", 1);
  key(PLAT_KEY_DOWN, 0);
  type("!"); /* at the start of the second line of ten */
  UT_ASSERT_EQ_STR("abcdefghij!klmnopqrstuvwxy", value("ta"));
}

/* --- handlers that remove what the event is about --------------------------- */

static void remove_it(ui *ui_, ui_event *ev, void *ud) {
  (void)ev;
  dom_node *n = dom_get_by_id(ui_document(ui_), ud);
  if (n != NULL)
    dom_remove(n);
}

static void bind_remove(const char *sel, ui_event_type t, const char *id) {
  UT_ASSERT_EQ_INT(UI_OK, ui_on(u, sel, t, remove_it, (void *)(uintptr_t)id));
}

UT_TEST(leaving_a_field_may_remove_what_was_clicked) {
  static const ui_event_type on[] = {UI_EV_CHANGE, UI_EV_BLUR};
  for (int i = 0; i < 2; ++i) {
    setup("<input id=a><div><input id=b></div>");
    bind_remove("#a", on[i], "b");
    click("a");
    type("x");
    layout_box_info b = box("b");
    send(PLAT_EV_MOUSE_DOWN, 5, b.border_box.y + 4, 0, 0, 0);
    send(PLAT_EV_MOUSE_UP, 5, b.border_box.y + 4, 0, 0, 0);
    UT_ASSERT_NULL(dom_get_by_id(ui_document(u), "b"));
    UT_ASSERT_NULL(ui_focused(u));
  }
}

UT_TEST(taking_the_focus_may_remove_what_was_clicked) {
  setup("<input id=a><input id=b>");
  bind_remove("#b", UI_EV_FOCUS, "b");
  layout_box_info b = box("b");
  send(PLAT_EV_MOUSE_DOWN, 5, b.border_box.y + 4, 0, 0, 0);
  UT_ASSERT_NULL(dom_get_by_id(ui_document(u), "b"));
}

UT_TEST(a_label_may_lose_its_control) {
  setup("<input id=a><label id=l for=cb>text</label>"
        "<input id=cb type=checkbox>");
  bind_remove("#a", UI_EV_CHANGE, "cb");
  click("a");
  type("x");
  click("l");
  UT_ASSERT_NULL(dom_get_by_id(ui_document(u), "cb"));
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(values_start_from_the_markup),
      UT_CASE(controls_have_natural_sizes),
      UT_CASE(typing_edits_the_focused_field),
      UT_CASE(a_click_puts_the_caret_and_a_drag_selects),
      UT_CASE(enter_commits_and_submits_the_form),
      UT_CASE(change_fires_on_blur_when_the_value_changed),
      UT_CASE(submit_buttons_submit_their_form),
      UT_CASE(checkboxes_toggle),
      UT_CASE(radios_in_a_group_exclude_each_other),
      UT_CASE(copy_cut_and_paste),
      UT_CASE(values_set_from_code_fire_nothing),
      UT_CASE(maxlength_readonly_and_disabled),
      UT_CASE(a_removed_field_takes_its_value_along),
      UT_CASE(removing_a_field_while_typing_is_safe),
      UT_CASE(textareas_wrap_and_move_by_line),
      UT_CASE(fields_paint_their_text_caret_and_selection),
      UT_CASE(long_text_scrolls_to_keep_the_caret_visible),
      UT_CASE(checkboxes_paint_their_state),
      UT_CASE(words_too_long_for_a_line_are_cut),
      UT_CASE(leaving_a_field_may_remove_what_was_clicked),
      UT_CASE(taking_the_focus_may_remove_what_was_clicked),
      UT_CASE(a_label_may_lose_its_control),
  };
  ut_set_teardown(teardown);
  return ut_run("ui_forms", cases, UT_COUNT(cases));
}
