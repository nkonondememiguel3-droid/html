/*
 * ui_elements_test.c - what HTML's own elements do without any code:
 * <details>, popovers, <dialog>, ranges and <select>.
 */
#include "ui.h"
#include "ui_os.h"
#include "ut.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static char dir[OS_PATH_MAX];
static ui *u;
static char seen[256];

static void teardown(void) {
  ui_destroy(u);
  u = NULL;
  if (dir[0])
    os_remove_tree(dir);
  dir[0] = '\0';
}

static void open_page(const char *html) {
  char path[OS_PATH_MAX];
  UT_ASSERT(os_make_temp_dir("elements", dir, sizeof dir));
  snprintf(path, sizeof path, "%s/index.html", dir);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  fputs(html, f);
  fclose(f);
  UT_ASSERT_EQ_INT(UI_OK, ui_create(path, NULL, &u));
  UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 400, 300, NULL));
  seen[0] = '\0';
}

static dom_node *by_id(const char *id) {
  dom_node *n = dom_get_by_id(ui_document(u), id);
  UT_ASSERT_MSG(n != NULL, "no #%s", id);
  return n;
}

static layout_rect rect(const char *id) {
  layout_rect r = {-1, -1, -1, -1};
  ui_update(u, 400, 300, NULL);
  layout_bounding_box(page_layout(ui_page(u)), by_id(id), &r);
  return r;
}
static int shown(const char *id) { return rect(id).w >= 0; }
static int has(const char *id, const char *attr) {
  size_t len;
  return dom_attr(by_id(id), attr, &len) != NULL;
}

static void mouse(plat_event_type type, float x, float y) {
  plat_event e = {0};
  e.type = type;
  e.x = (int32_t)x;
  e.y = (int32_t)y;
  ui_handle(u, &e);
  ui_update(u, 400, 300, NULL);
}

static void click_at(float x, float y) {
  mouse(PLAT_EV_MOUSE_MOVE, x, y);
  mouse(PLAT_EV_MOUSE_DOWN, x, y);
  mouse(PLAT_EV_MOUSE_UP, x, y);
}

static void click(const char *id) {
  layout_rect r = rect(id);
  UT_ASSERT_MSG(r.w >= 0, "#%s is not shown", id);
  click_at(r.x + r.w / 2, r.y + r.h / 2 - ui_scroll_y(u));
}

static void key(int k) {
  plat_event e = {0};
  e.type = PLAT_EV_KEY_DOWN;
  e.key = k;
  ui_handle(u, &e);
  ui_update(u, 400, 300, NULL);
}

static void note(ui *ui_, ui_event *ev, void *ud) {
  (void)ui_, (void)ev;
  size_t n = strlen(seen);
  snprintf(seen + n, sizeof seen - n, "%s ", (const char *)ud);
}

/* ------------------------------------------------------------------------------ */

UT_TEST(details_open_and_close) {
  open_page("<details id=a name=g><summary id=sa>A</summary><p id=pa>a</p>"
            "</details><details id=b name=g open><summary id=sb>B</summary>"
            "<p id=pb style='display: block'>b</p></details>");
  UT_ASSERT(!shown("pa"));
  UT_ASSERT(shown("pb"));
  click("sa");
  UT_ASSERT(shown("pa"));
  UT_ASSERT(!shown("pb")); /* one of a name */
  UT_ASSERT(!has("b", "open"));
  key(PLAT_KEY_SPACE); /* the summary has the focus */
  UT_ASSERT(!shown("pa"));
  key(PLAT_KEY_ENTER);
  UT_ASSERT(shown("pa"));
}

static const char k_popover[] =
    "<style>body{margin:0} button{position:absolute;top:100px;left:50px;"
    "width:80px;height:20px;padding:0;border:0} #two{left:130px}"
    "[popover]{border:0;padding:0;width:100px;height:60px;position-area:"
    "bottom span-right}#item{position:static;display:block;height:20px}"
    "#low{top:270px;z-index:2}</style>"
    "<div role=menubar style='overflow:hidden;position:relative;z-index:1;"
    "height:300px'><button id=one popovertarget=m1>1</button>"
    "<button id=two popovertarget=m2>2</button>"
    "<div id=m1 popover role=menu><button id=item>x</button></div>"
    "<div id=m2 popover role=menu>y</div></div>"
    "<div id=over style='position:absolute;z-index:9;top:120px;left:0;"
    "width:300px;height:10px'></div>"
    "<button id=low popovertarget=m3>3</button><div id=m3 popover>z</div>";

UT_TEST(popovers) {
  open_page(k_popover);
  UT_ASSERT(!shown("m1"));
  click("one");
  layout_rect r = rect("m1");
  UT_ASSERT_EQ_INT(50, (int)r.x); /* below the button, from its left */
  UT_ASSERT_EQ_INT(120, (int)r.y);
  mouse(PLAT_EV_MOUSE_MOVE, 60, 125); /* over everything */
  UT_ASSERT(ui_hovered(u) == by_id("item"));
  layout_rect two = rect("two");
  mouse(PLAT_EV_MOUSE_MOVE, two.x + 5, two.y + 5); /* the bar follows */
  UT_ASSERT(!shown("m1"));
  UT_ASSERT(shown("m2"));
  click("two");
  UT_ASSERT(!shown("m2"));
  click("one");
  ui_on(u, "#item", UI_EV_CLICK, note, "item");
  click("item"); /* the menu goes once something is chosen */
  UT_ASSERT_EQ_STR("item ", seen);
  UT_ASSERT(!shown("m1"));
  click("one");
  click_at(350, 20); /* somewhere else */
  UT_ASSERT(!shown("m1"));
  click("one");
  key(PLAT_KEY_ESCAPE);
  UT_ASSERT(!shown("m1"));
  click("low"); /* no room below */
  UT_ASSERT_EQ_INT(210, (int)rect("m3").y);
}

UT_TEST(modal_dialogs) {
  open_page("<button id=open commandfor=d command=show-modal>o</button>"
            "<div style='height:1000px'></div>"
            "<dialog id=d style='padding:0;border:0;width:200px;height:100px'>"
            "<form method=dialog><input id=name><button id=ok>OK</button></form>"
            "<button id=no commandfor=d command=close>no</button></dialog>");
  UT_ASSERT(!shown("d"));
  click("open");
  layout_rect r = rect("d");
  UT_ASSERT_EQ_INT(100, (int)r.x); /* in the middle */
  UT_ASSERT_EQ_INT(100, (int)r.y);
  UT_ASSERT(ui_focused(u) == by_id("name"));
  key(PLAT_KEY_TAB);
  key(PLAT_KEY_TAB);
  UT_ASSERT(ui_focused(u) == by_id("no"));
  key(PLAT_KEY_TAB); /* and round */
  UT_ASSERT(ui_focused(u) == by_id("name"));
  click_at(20, 15); /* the backdrop covers the button */
  UT_ASSERT(ui_hovered(u) == by_id("d"));
  UT_ASSERT(shown("d"));
  ui_on(u, "form", UI_EV_SUBMIT, note, "submit");
  click("ok");
  UT_ASSERT_EQ_STR("submit ", seen);
  UT_ASSERT(!shown("d"));
  UT_ASSERT(ui_focused(u) == by_id("open"));
  click("open");
  click("no");
  UT_ASSERT(!shown("d"));
  click("open");
  key(PLAT_KEY_ESCAPE);
  UT_ASSERT(!shown("d"));
}

UT_TEST(ranges) {
  open_page("<style>body{margin:0}input{margin:0;width:116px;height:16px;"
            "display:block}</style><input type=range id=a min=0 max=10 value=5>"
            "<input type=range id=b max=1 step=any>");
  UT_ASSERT_EQ_STR("5", ui_value(u, by_id("a")));
  UT_ASSERT_EQ_STR("0.5", ui_value(u, by_id("b")));
  ui_on(u, "input", UI_EV_INPUT, note, "input");
  ui_on(u, "input", UI_EV_CHANGE, note, "change");
  mouse(PLAT_EV_MOUSE_MOVE, 78, 8);
  mouse(PLAT_EV_MOUSE_DOWN, 78, 8);
  UT_ASSERT_EQ_STR("7", ui_value(u, by_id("a")));
  mouse(PLAT_EV_MOUSE_MOVE, 500, 200);
  UT_ASSERT_EQ_STR("10", ui_value(u, by_id("a")));
  mouse(PLAT_EV_MOUSE_UP, 500, 200);
  UT_ASSERT_EQ_STR("input input change ", seen);
  key(PLAT_KEY_LEFT);
  UT_ASSERT_EQ_STR("9", ui_value(u, by_id("a")));
  key(PLAT_KEY_HOME);
  UT_ASSERT_EQ_STR("0", ui_value(u, by_id("a")));
  ui_set_value(u, by_id("b"), "0.25");
  UT_ASSERT_EQ_STR("0.25", ui_value(u, by_id("b")));
}

UT_TEST(selects) {
  open_page("<style>body{margin:0}select{font-size:16px;line-height:20px;"
            "padding:0;border:0;display:block}</style>"
            "<select id=s><option>One<option value=2 selected>Two"
            "<option disabled>No<option>Three</select>");
  UT_ASSERT_EQ_STR("2", ui_value(u, by_id("s")));
  ui_on(u, "select", UI_EV_CHANGE, note, "change");
  click_at(5, 10); /* opens, and stays */
  click_at(5, 20 + 1 + 28 * 2 + 5); /* not a disabled one */
  UT_ASSERT_EQ_STR("", seen);
  click_at(5, 20 + 1 + 28 * 3 + 5);
  UT_ASSERT_EQ_STR("Three", ui_value(u, by_id("s")));
  UT_ASSERT_EQ_STR("change ", seen);
  key(PLAT_KEY_UP); /* closed, the arrows choose too */
  UT_ASSERT_EQ_STR("2", ui_value(u, by_id("s")));
  key(PLAT_KEY_SPACE);
  key(PLAT_KEY_HOME);
  key(PLAT_KEY_ESCAPE);
  UT_ASSERT_EQ_STR("2", ui_value(u, by_id("s")));
  key(PLAT_KEY_SPACE);
  key(PLAT_KEY_HOME);
  key(PLAT_KEY_ENTER);
  UT_ASSERT_EQ_STR("One", ui_value(u, by_id("s")));
  UT_ASSERT_EQ_INT(UI_OK, ui_set_value(u, by_id("s"), "Three"));
  UT_ASSERT_EQ_STR("Three", ui_value(u, by_id("s")));
  UT_ASSERT(ui_set_value(u, by_id("s"), "Four") != UI_OK);
}

int main(void) {
  ut_set_teardown(teardown);
  static const ut_case cases[] = {
      UT_CASE(details_open_and_close), UT_CASE(popovers),
      UT_CASE(modal_dialogs), UT_CASE(ranges), UT_CASE(selects)};
  return ut_run("ui_elements", cases, UT_COUNT(cases));
}
