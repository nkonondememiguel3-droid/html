/*
 * bind_test.c - an application written with html.h and its page, offscreen:
 * the data is shown, what the user does reaches it, and mistakes are told
 * with their place.
 */
#include "bind.h"
#include "ui_app_internal.h"
#include "ui_os.h"
#include "ut.h"

#include <stdio.h>
#include <string.h>

/* --- the application -------------------------------------------------------- */

typedef struct row {
  char name[16];
  int done;
} row;

static struct {
  int clicks;
  double price;
  float part;
  _Bool muted;
  char name[8];
  const char *note;
  int chosen, removed, wheel, size;
  unsigned char tiny;
} app;
HTML_STATE(app, clicks, price, part, muted, name, note, chosen, removed, wheel,
           size, tiny)

static row *rows; /* a pointer, so that it can grow */
static size_t nrows;
static row store[64];
HTML_LIST(rows, nrows, name, done)

static int started;
static char said[64];

HTML_START { ++started; }
HTML_ACTION(add) { app.clicks += (int)html_arg(); }
HTML_ACTION(twice) {
  HTML_CALL(add);
  HTML_CALL(add);
}
HTML_ACTION(say) { html_copy(said, html_arg_text()); }
HTML_ACTION(add_row) {
  html_copy(store[nrows].name, app.name);
  store[nrows].done = 0;
  rows = store;
  ++nrows;
  app.name[0] = '\0';
}
HTML_ACTION(remove_row) {
  app.removed = html_row();
  for (size_t i = (size_t)html_row(); i + 1 < nrows; ++i)
    rows[i] = rows[i + 1];
  --nrows;
}
HTML_ACTION(turn) { app.wheel += (int)html_arg(); }
HTML_ACTION(not_now) {
  ++app.clicks;
  html_pass();
}
HTML_ACTION(flash) { html_flash("osd", "%d%%", 80); }

/* --- the harness --------------------------------------------------------------- */

static char dir[OS_PATH_MAX], log_text[2000];
static ui_app *win;
static binder *b;

static void teardown(void) {
  bind_destroy(b);
  ui_app_destroy(win);
  b = NULL;
  win = NULL;
  if (dir[0])
    os_remove_tree(dir);
  dir[0] = '\0';
}

static void on_log(const char *file, unsigned line, unsigned col,
                   const char *message, void *ud) {
  (void)ud;
  size_t n = strlen(log_text);
  snprintf(log_text + n, sizeof log_text - n, "%s:%u:%u: %s\n", file, line, col,
           message);
}

static void write_page(const char *html) {
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/index.html", dir);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  fputs(html, f);
  fclose(f);
}

static void turn(void *ud) { bind_turn(ud); }

static void open_with(html_module *module, const char *html) {
  char path[OS_PATH_MAX];
  memset(&app, 0, sizeof app);
  app.chosen = -1;
  nrows = 0;
  rows = NULL;
  started = 0;
  said[0] = log_text[0] = '\0';
  UT_ASSERT(os_make_temp_dir("bind", dir, sizeof dir));
  write_page(html);
  snprintf(path, sizeof path, "%s/index.html", dir);
  ui_app_options o = {0};
  o.html_path = path;
  o.headless = 1;
  o.width = 400;
  o.height = 600;
  UT_ASSERT_EQ_INT(UI_OK, ui_app_create(&o, &win));
  html__module.api = bind_api();
  b = bind_create(win, module, on_log, NULL);
  UT_ASSERT_NOT_NULL(b);
  ui_app__set_turn(win, turn, b);
  bind_start(b);
  ui_app_step(win, 0);
}
static void open_page(const char *html) { open_with(&html__module, html); }

static dom_node *by_id(const char *id) {
  dom_node *n = dom_get_by_id(ui_document(ui_app_ui(win)), id);
  UT_ASSERT_MSG(n != NULL, "no #%s", id);
  return n;
}

static const char *text_of(const dom_node *n) {
  static char out[256];
  char *s;
  size_t len;
  dom_text_content(n, &s, &len);
  snprintf(out, sizeof out, "%s", s);
  dom_free(s);
  return out;
}

static int has(const char *id, const char *attr) {
  size_t len;
  return dom_attr(by_id(id), attr, &len) != NULL;
}

static void click_at(float x, float y) {
  plat_event e = {0};
  e.type = PLAT_EV_MOUSE_MOVE;
  e.x = (int32_t)x;
  e.y = (int32_t)y;
  ui_app_inject(win, &e);
  e.type = PLAT_EV_MOUSE_DOWN;
  ui_app_inject(win, &e);
  e.type = PLAT_EV_MOUSE_UP;
  ui_app_inject(win, &e);
  ui_app_step(win, 0);
}

static void click_on(const dom_node *n) {
  layout_rect r;
  ui_app_step(win, 0);
  UT_ASSERT(layout_bounding_box(page_layout(ui_page(ui_app_ui(win))), n, &r));
  click_at(r.x + r.w / 2, r.y + r.h / 2);
}
static void click(const char *id) { click_on(by_id(id)); }

static void key(int k, unsigned mods) {
  plat_event e = {0};
  e.type = PLAT_EV_KEY_DOWN;
  e.key = k;
  e.mods = mods;
  ui_app_inject(win, &e);
  ui_app_step(win, 0);
}

static void type(const char *text) {
  for (; *text; ++text) {
    plat_event e = {0};
    e.type = PLAT_EV_TEXT;
    e.codepoint = (uint32_t)*text;
    ui_app_inject(win, &e);
  }
  ui_app_step(win, 0);
}

static const char *value_of(const char *id) {
  return ui_value(ui_app_ui(win), by_id(id));
}

/* --- the tests --------------------------------------------------------------------- */

UT_TEST(shows_the_data) {
  open_page("<b id=n data-text=clicks>7</b><i id=p data-text=price "
            "data-as=fixed2></i><i id=c data-text=price data-as=clock></i>"
            "<i id=s data-text=part data-as=percent></i>"
            "<p id=note data-text=note data-show=note>sample</p>"
            "<p id=none data-hide=clicks>none</p>"
            "<img id=pic data-bind='alt: name, --x: part' style='color: red'>"
            "<button id=add data-do='add 3' data-class='muted, big: clicks'>"
            "Add</button>");
  UT_ASSERT_EQ_INT(1, started);
  UT_ASSERT_EQ_STR("0", text_of(by_id("n")));
  UT_ASSERT_EQ_STR("0.00", text_of(by_id("p")));
  UT_ASSERT(has("note", "data-off"));
  UT_ASSERT(!has("none", "data-off"));
  UT_ASSERT(!has("pic", "alt"));
  app.price = 83.456;
  app.part = 0.8f;
  app.note = "hello";
  app.muted = 1;
  html_copy(app.name, "A long name");
  bind_turn(b);
  click("add");
  UT_ASSERT_EQ_STR("3", text_of(by_id("n")));
  UT_ASSERT_EQ_STR("83.46", text_of(by_id("p")));
  UT_ASSERT_EQ_STR("1:23", text_of(by_id("c")));
  UT_ASSERT_EQ_STR("80%", text_of(by_id("s")));
  UT_ASSERT_EQ_STR("hello", text_of(by_id("note")));
  UT_ASSERT(!has("note", "data-off"));
  UT_ASSERT(has("none", "data-off"));
  UT_ASSERT(dom_has_class(by_id("add"), "muted"));
  UT_ASSERT(dom_has_class(by_id("add"), "big"));
  size_t len;
  UT_ASSERT_EQ_STR("A long ", dom_attr(by_id("pic"), "alt", &len));
  UT_ASSERT_EQ_STR("color: red;--x:0.8", dom_attr(by_id("pic"), "style", &len));
  UT_ASSERT_EQ_STR("", log_text);
}

UT_TEST(nothing_changes_when_the_data_does_not) {
  open_page("<b data-text=clicks></b><button id=x data-do='say hi  there'>x"
            "</button>");
  click("x");
  UT_ASSERT_EQ_STR("hi  there", said);
  dom_clear_dirty_subtree(dom_root(ui_document(ui_app_ui(win))));
  bind_turn(b);
  UT_ASSERT_EQ_UINT(0, dom_dirty(dom_root(ui_document(ui_app_ui(win)))));
}

UT_TEST(controls_change_the_data) {
  open_page("<form data-do=add_row><input id=name data-value=name></form>"
            "<input id=size data-value=size data-do='add 1'>"
            "<input type=checkbox id=mute data-value=muted data-do='add 10'>"
            "<b id=echo data-text=name></b>"
            "<input type=radio name=t id=r1 value=1 data-value=tiny>"
            "<input type=radio name=t id=r2 value=2 data-value=tiny>");
  click("name");
  type("bread");
  UT_ASSERT_EQ_STR("bread", app.name);
  UT_ASSERT_EQ_STR("bread", text_of(by_id("echo")));
  type("crumbs"); /* there is room for 7 letters */
  UT_ASSERT_EQ_STR("breadcr", app.name);
  UT_ASSERT_EQ_STR("breadcr", value_of("name"));
  key(PLAT_KEY_ENTER, 0);
  UT_ASSERT_EQ_UINT(1, nrows);
  UT_ASSERT_EQ_STR("breadcr", store[0].name);
  UT_ASSERT_EQ_STR("", value_of("name")); /* the action emptied it */
  click("size");
  key('A', PLAT_MOD_CTRL);
  type("4.");
  UT_ASSERT_EQ_INT(4, app.size);
  UT_ASSERT_EQ_STR("4.", value_of("size")); /* not under one's fingers */
  UT_ASSERT_EQ_INT(2, app.clicks);
  click("mute");
  UT_ASSERT_EQ_STR("4", value_of("size"));
  UT_ASSERT(app.muted);
  UT_ASSERT_EQ_INT(12, app.clicks);
  click("r2");
  UT_ASSERT_EQ_INT(2, app.tiny);
  click("r1");
  UT_ASSERT_EQ_INT(1, app.tiny);
}

static const char k_list[] =
    "<ul id=list data-each=rows data-select=chosen><li data-class=done>"
    "<i data-text=rows.row></i> <span data-text=name>sample</span>"
    "<button data-toggle=done>v</button><button data-do=remove_row>x</button>"
    "</li><li>another sample</li></ul>"
    "<b id=count data-text=rows.count></b><p id=empty data-hide=rows.count>-";

static dom_node *item(int i) {
  dom_node *n = dom_first_child(by_id("list"));
  while (n != NULL && i-- > 0)
    n = dom_next_sibling(n);
  return n;
}

UT_TEST(lists) {
  open_page(k_list);
  UT_ASSERT(item(0) == NULL);
  UT_ASSERT(!has("empty", "data-off"));
  static const char *const names[] = {"one", "two", "three"};
  rows = store;
  for (int i = 0; i < 3; ++i) {
    html_copy(store[i].name, names[i]);
    store[i].done = 0;
  }
  nrows = 3;
  bind_turn(b);
  ui_app_step(win, 0);
  UT_ASSERT_EQ_STR("1 onevx", text_of(item(0)));
  UT_ASSERT_EQ_STR("3 threevx", text_of(item(2)));
  UT_ASSERT(item(3) == NULL);
  UT_ASSERT_EQ_STR("3", text_of(by_id("count")));
  UT_ASSERT(has("empty", "data-off"));
  dom_node *second = item(1), *last = dom_last_child(second);
  click_on(dom_prev_sibling(last)); /* its toggle */
  UT_ASSERT_EQ_INT(1, rows[1].done);
  UT_ASSERT(dom_has_class(second, "done"));
  UT_ASSERT_EQ_INT(-1, app.chosen); /* the button had the click */
  click_on(dom_first_child(dom_next_sibling(dom_next_sibling(
      dom_first_child(second)))) /* its name */
               ? dom_next_sibling(dom_next_sibling(dom_first_child(second)))
               : second);
  UT_ASSERT_EQ_INT(1, app.chosen);
  UT_ASSERT(dom_has_class(second, "chosen"));
  UT_ASSERT(!dom_has_class(item(0), "chosen"));
  click_on(dom_last_child(item(0)));
  UT_ASSERT_EQ_INT(0, app.removed);
  UT_ASSERT_EQ_STR("1 twovx", text_of(item(0)));
  UT_ASSERT(dom_has_class(item(0), "done"));
  UT_ASSERT(item(2) == NULL);
  /* removed by other code: they come back */
  dom_remove(item(0));
  bind_turn(b);
  UT_ASSERT_EQ_STR("1 twovx", text_of(item(0)));
  UT_ASSERT_EQ_STR("2 threevx", text_of(item(1)));
  UT_ASSERT_EQ_STR("", log_text);
}

UT_TEST(values_of_the_page_alone) {
  open_with(NULL,
            "<body id=body data-class='menu, tab' data-bind='data-tab: tab'>"
            "<button id=m data-toggle=menu>Menu</button>"
            "<button id=home class=on data-set='tab: home'>Home</button>"
            "<button id=work data-set='tab: work'>Work</button>"
            "<p id=ph data-show='tab: home'>home</p>"
            "<p id=pw data-show='tab: work'>work</p>"
            "<input id=q data-value=query value=abc><b id=e data-text=query></b>"
            "<b id=x data-text=unknown_yet>sample</b>");
  UT_ASSERT_EQ_STR("abc", text_of(by_id("e")));
  UT_ASSERT_EQ_STR("sample", text_of(by_id("x")));
  UT_ASSERT(!has("ph", "data-off"));
  UT_ASSERT(has("pw", "data-off"));
  click("work");
  UT_ASSERT(has("ph", "data-off"));
  UT_ASSERT(!has("pw", "data-off"));
  UT_ASSERT(dom_has_class(by_id("work"), "on"));
  UT_ASSERT(!dom_has_class(by_id("home"), "on"));
  size_t len;
  UT_ASSERT_EQ_STR("work", dom_attr(by_id("body"), "data-tab", &len));
  click("m");
  UT_ASSERT(dom_has_class(by_id("body"), "menu"));
  UT_ASSERT(dom_has_class(by_id("m"), "on"));
  click("m");
  UT_ASSERT(!dom_has_class(by_id("body"), "menu"));
  UT_ASSERT_EQ_STR("", log_text);
}

UT_TEST(keys_and_other_events) {
  open_page("<button hidden data-key='Ctrl+K, F2' data-do='add 1'></button>"
            "<button hidden data-key='+' data-do='add 5'></button>"
            "<button hidden data-key=Down data-do=not_now></button>"
            "<input id=q data-key='Ctrl+F'><input id=r type=range>"
            "<div id=w style='height: 50px' data-on='wheel: turn 5, dblclick: "
            "say twice'>w</div><div style='height: 2000px'></div>");
  key('K', PLAT_MOD_CTRL);
  key('K', 0);
  key(PLAT_KEY_F1 + 1, 0);
  UT_ASSERT_EQ_INT(2, app.clicks);
  type("+");
  UT_ASSERT_EQ_INT(7, app.clicks);
  key(PLAT_KEY_DOWN, 0); /* runs, and passes the key on */
  UT_ASSERT_EQ_INT(8, app.clicks);
  UT_ASSERT(ui_scroll_y(ui_app_ui(win)) > 0);
  ui_scroll_to(ui_app_ui(win), 0);
  key('F', PLAT_MOD_CTRL);
  UT_ASSERT(ui_focused(ui_app_ui(win)) == by_id("q"));
  type("+"); /* now it is written */
  key(PLAT_KEY_DOWN, 0);
  UT_ASSERT_EQ_STR("+", value_of("q"));
  UT_ASSERT_EQ_INT(8, app.clicks);
  ui_focus(ui_app_ui(win), by_id("r")); /* a slider wants the arrows only */
  type("+");
  UT_ASSERT_EQ_INT(13, app.clicks);
  key(PLAT_KEY_DOWN, 0);
  UT_ASSERT_EQ_INT(13, app.clicks);
  UT_ASSERT_EQ_STR("49", value_of("r"));
  click("w");
  plat_event e = {0};
  e.type = PLAT_EV_WHEEL;
  layout_rect r;
  layout_bounding_box(page_layout(ui_page(ui_app_ui(win))), by_id("w"), &r);
  e.x = (int32_t)r.x + 5;
  e.y = (int32_t)r.y + 5;
  e.wheel_y = -1;
  ui_app_inject(win, &e);
  UT_ASSERT_EQ_INT(-5, app.wheel);
  UT_ASSERT(ui_scroll_y(ui_app_ui(win)) == 0);
  UT_ASSERT_EQ_STR("", said);
  click("w");
  UT_ASSERT_EQ_STR("twice", said);
}

UT_TEST(later_and_flash) {
  open_page("<b id=n data-text=clicks></b><p id=osd class=osd></p>");
  html_after(20, "add 4");
  html_after(0, "flash");
  for (int i = 0; i < 200 && app.clicks == 0; ++i) {
    os_sleep_ms(5);
    ui_app_step(win, 0);
  }
  UT_ASSERT_EQ_INT(4, app.clicks);
  UT_ASSERT_EQ_STR("4", text_of(by_id("n")));
  UT_ASSERT_EQ_STR("80%", text_of(by_id("osd")));
  UT_ASSERT(dom_has_class(by_id("osd"), "osd"));
}

UT_TEST(mistakes_are_told) {
  open_page("<b data-text=clicks></b>\n  <b data-text=\"clikcs\">s</b>\n"
            "<button data-do=\"ad 3\">x</button>\n"
            "<ul data-each=row><li></li></ul>\n"
            "<b data-key='Ctrl+Foo'></b>");
  UT_ASSERT(strstr(log_text, "index.html:2:6: data-text: there is no \"clikcs\""
                             "; did you mean \"clicks\"?") != NULL);
  UT_ASSERT(strstr(log_text, "index.html:3:9: data-do: there is no action "
                             "\"ad\"; did you mean \"add\"?") != NULL);
  UT_ASSERT(strstr(log_text, ":4:5: data-each: there is no HTML_LIST(row, ...)"
                             "; did you mean \"rows\"?") != NULL);
  UT_ASSERT(strstr(log_text, ":5:4: data-key:") != NULL);
  UT_ASSERT_EQ_INT(4, bind_problems(b));
}

UT_TEST(another_page_and_other_code) {
  static html_module empty;
  open_page(k_list);
  rows = store;
  nrows = 2;
  bind_turn(b);
  UT_ASSERT(item(1) != NULL);
  bind_set_module(b, &empty); /* the page as written, but one item */
  UT_ASSERT(strstr(text_of(item(0)), "sample") != NULL);
  UT_ASSERT(item(1) == NULL);
  bind_set_module(b, &html__module);
  UT_ASSERT(item(1) != NULL);
  write_page("<b id=c data-text=rows.count></b><b data-toggle=fresh>");
  ui_file_changed(ui_app_ui(win), "index.html");
  UT_ASSERT_EQ_STR("2", text_of(by_id("c")));
}

int main(void) {
  ut_set_teardown(teardown);
  static const ut_case cases[] = {
      UT_CASE(shows_the_data),
      UT_CASE(nothing_changes_when_the_data_does_not),
      UT_CASE(controls_change_the_data),
      UT_CASE(lists),
      UT_CASE(values_of_the_page_alone),
      UT_CASE(keys_and_other_events),
      UT_CASE(later_and_flash),
      UT_CASE(mistakes_are_told),
      UT_CASE(another_page_and_other_code)};
  return ut_run("bind", cases, UT_COUNT(cases));
}
