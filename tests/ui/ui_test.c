/*
 * ui_test.c - events, states, focus and scrolling on a headless ui.
 *
 * Pages use layout's built-in text metrics, and body { margin: 0 } so
 * positions are easy to read: 800 x 600 viewport, scale 1 unless set.
 */
#include "ui.h"
#include "style.h"
#include "ui_os.h"
#include "ut.h"

#include <stdio.h>
#include <string.h>

static char dir[OS_PATH_MAX];
static ui *u;
static char trace[1024]; /* what handlers saw, as "name:target>current " */

static void teardown(void) {
  ui_destroy(u);
  u = NULL;
  if (dir[0])
    os_remove_tree(dir);
  dir[0] = '\0';
}

static void write_page(const char *body) {
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/index.html", dir);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  fprintf(f,
          "<!doctype html><style>body{margin:0} div{margin:0;padding:0}"
          "p,button,a,input{display:block;height:20px;margin:0;padding:0;"
          "border:0}</style>"
          "<body>%s",
          body);
  fclose(f);
}

static void setup(const char *body) {
  teardown();
  UT_ASSERT(os_make_temp_dir("ui_ui", dir, sizeof dir));
  write_page(body);
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/index.html", dir);
  UT_ASSERT_EQ_INT(UI_OK, ui_create(path, NULL, &u));
  UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 800, 600, NULL));
  trace[0] = '\0';
}

static dom_node *el(const char *id) {
  dom_node *n = dom_get_by_id(ui_document(u), id);
  UT_ASSERT_NOT_NULL(n);
  return n;
}

static unsigned state(const char *id) {
  return style_state(page_styles(ui_page(u)), el(id));
}

/* --- input ---------------------------------------------------------------- */

static int send(plat_event_type type, int x, int y, int button) {
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = type;
  e.x = x;
  e.y = y;
  e.button = button;
  int r = ui_handle(u, &e);
  UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 800, 600, NULL));
  return r;
}

static void move(int x, int y) { send(PLAT_EV_MOUSE_MOVE, x, y, 0); }

static void click(int x, int y) {
  move(x, y);
  send(PLAT_EV_MOUSE_DOWN, x, y, PLAT_BUTTON_LEFT);
  send(PLAT_EV_MOUSE_UP, x, y, PLAT_BUTTON_LEFT);
}

static void key(int k, unsigned mods) {
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = PLAT_EV_KEY_DOWN;
  e.key = k;
  e.mods = mods;
  ui_handle(u, &e);
  e.type = PLAT_EV_KEY_UP;
  ui_handle(u, &e);
  UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 800, 600, NULL));
}

static void wheel(int x, int y, float notches) {
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = PLAT_EV_WHEEL;
  e.x = x;
  e.y = y;
  e.wheel_y = notches;
  ui_handle(u, &e);
  UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 800, 600, NULL));
}

/* --- handlers ------------------------------------------------------------- */

static const char *id_of(const dom_node *n) {
  static char buf[4][32];
  static int k;
  char *b = buf[k++ & 3];
  size_t len = 0;
  const char *id = n ? dom_attr(n, "id", &len) : NULL;
  if (n == NULL)
    snprintf(b, 32, "null");
  else if (id != NULL)
    snprintf(b, 32, "%.*s", (int)len, id);
  else {
    size_t tl = 0;
    const char *t = dom_tag(n, &tl);
    snprintf(b, 32, "%.*s", (int)tl, t);
  }
  return b;
}

static void log_ev(ui *ui_, ui_event *ev, void *ud) {
  (void)ui_;
  size_t used = strlen(trace);
  snprintf(trace + used, sizeof trace - used, "%s:%s>%s ", (const char *)ud,
           id_of(ev->target), id_of(ev->current));
}

static void stop(ui *ui_, ui_event *ev, void *ud) {
  log_ev(ui_, ev, ud);
  ui_stop_propagation(ev);
}

static void prevent(ui *ui_, ui_event *ev, void *ud) {
  log_ev(ui_, ev, ud);
  ui_prevent_default(ev);
}

static void on(const char *sel, ui_event_type t, ui_handler_fn fn,
               const char *name) {
  UT_ASSERT_EQ_INT(UI_OK, ui_on(u, sel, t, fn, (void *)name));
}

/* --- tests ---------------------------------------------------------------- */

static const char k_list[] =
    "<div id=list><button id=a>A</button><button id=b>B</button></div>"
    "<p id=plain>text</p>";

UT_TEST(clicks_bubble_from_the_target_through_matching_ancestors) {
  setup(k_list);
  on("button", UI_EV_CLICK, log_ev, "btn");
  on("#list", UI_EV_CLICK, log_ev, "list");
  on("body, html", UI_EV_CLICK, log_ev, "top");
  on("#a", UI_EV_CLICK, log_ev, "a"); /* same element: in added order */
  click(5, 25); /* b */
  UT_ASSERT_EQ_STR("btn:b>b list:b>list top:b>body top:b>html ", trace);
  trace[0] = '\0';
  click(5, 5);
  UT_ASSERT_EQ_STR("btn:a>a a:a>a list:a>list top:a>body top:a>html ",
                   trace);
  teardown();
}

UT_TEST(stop_propagation_ends_bubbling_after_the_current_element) {
  setup(k_list);
  on("button", UI_EV_CLICK, stop, "stop");
  on("button", UI_EV_CLICK, log_ev, "same"); /* still runs: same element */
  on("#list", UI_EV_CLICK, log_ev, "list");
  click(5, 5);
  UT_ASSERT_EQ_STR("stop:a>a same:a>a ", trace);
  teardown();
}

UT_TEST(selectors_are_matched_when_the_event_happens) {
  setup(k_list);
  on(".chosen", UI_EV_CLICK, log_ev, "chosen");
  click(5, 5);
  UT_ASSERT_EQ_STR("", trace);
  UT_ASSERT_EQ_INT(DOM_OK, dom_add_class(el("a"), "chosen"));
  click(5, 5);
  UT_ASSERT_EQ_STR("chosen:a>a ", trace);
  teardown();
}

UT_TEST(mouse_down_up_and_click_order_and_common_ancestor) {
  setup(k_list);
  on("button, #list", UI_EV_MOUSE_DOWN, log_ev, "down");
  on("button, #list", UI_EV_MOUSE_UP, log_ev, "up");
  on("button, #list", UI_EV_CLICK, log_ev, "click");
  move(5, 5);
  send(PLAT_EV_MOUSE_DOWN, 5, 5, PLAT_BUTTON_LEFT);
  move(5, 25);
  send(PLAT_EV_MOUSE_UP, 5, 25, PLAT_BUTTON_LEFT);
  /* pressed on a, released on b: the click goes to their parent */
  UT_ASSERT_EQ_STR("down:a>a down:a>list up:b>b up:b>list click:list>list ",
                   trace);
  trace[0] = '\0';
  /* the right button does not click */
  send(PLAT_EV_MOUSE_DOWN, 5, 5, PLAT_BUTTON_RIGHT);
  send(PLAT_EV_MOUSE_UP, 5, 5, PLAT_BUTTON_RIGHT);
  UT_ASSERT(strstr(trace, "click") == NULL);
  /* releasing outside every element (no hit) does not click */
  trace[0] = '\0';
  send(PLAT_EV_MOUSE_DOWN, 5, 5, PLAT_BUTTON_LEFT);
  send(PLAT_EV_MOUSE_LEAVE, 0, 0, 0);
  send(PLAT_EV_MOUSE_UP, -50, -50, PLAT_BUTTON_LEFT);
  UT_ASSERT(strstr(trace, "click") == NULL);
  teardown();
}

UT_TEST(hover_and_active_states_follow_the_pointer) {
  setup(k_list);
  on("*", UI_EV_MOUSE_ENTER, log_ev, "in");
  on("*", UI_EV_MOUSE_LEAVE, log_ev, "out");
  move(5, 5);
  UT_ASSERT_EQ_STR("in:html>html in:body>body in:list>list in:a>a ", trace);
  UT_ASSERT(ui_hovered(u) == el("a"));
  UT_ASSERT(state("a") & STYLE_STATE_HOVER);
  UT_ASSERT(state("list") & STYLE_STATE_HOVER);
  trace[0] = '\0';
  move(5, 25);
  UT_ASSERT_EQ_STR("out:a>a in:b>b ", trace);
  UT_ASSERT(!(state("a") & STYLE_STATE_HOVER));
  UT_ASSERT(state("list") & STYLE_STATE_HOVER);
  send(PLAT_EV_MOUSE_DOWN, 5, 25, PLAT_BUTTON_LEFT);
  UT_ASSERT(state("b") & STYLE_STATE_ACTIVE);
  UT_ASSERT(state("list") & STYLE_STATE_ACTIVE);
  /* :active stays with the pressed element while the pointer moves */
  move(5, 45);
  UT_ASSERT(state("b") & STYLE_STATE_ACTIVE);
  UT_ASSERT(!(state("plain") & STYLE_STATE_ACTIVE));
  UT_ASSERT(state("plain") & STYLE_STATE_HOVER);
  send(PLAT_EV_MOUSE_UP, 5, 45, PLAT_BUTTON_LEFT);
  UT_ASSERT(!(state("b") & STYLE_STATE_ACTIVE));
  UT_ASSERT(!(state("list") & STYLE_STATE_ACTIVE));
  trace[0] = '\0';
  send(PLAT_EV_MOUSE_LEAVE, 0, 0, 0);
  UT_ASSERT_EQ_STR("out:plain>plain out:body>body out:html>html ", trace);
  UT_ASSERT(ui_hovered(u) == NULL);
  UT_ASSERT(!(state("plain") & STYLE_STATE_HOVER));
  teardown();
}

UT_TEST(hover_restyles_the_page) {
  setup("<div id=x></div><style>#x{height:20px}#x:hover{height:50px}"
        "</style>"
        "<p id=after>t</p>");
  layout_box_info bi;
  UT_ASSERT(layout_box(page_layout(ui_page(u)), el("after"), &bi));
  UT_ASSERT(bi.border_box.y == 20);
  UT_ASSERT_EQ_INT(1, send(PLAT_EV_MOUSE_MOVE, 5, 5, 0));
  UT_ASSERT(layout_box(page_layout(ui_page(u)), el("after"), &bi));
  UT_ASSERT(bi.border_box.y == 50);
  /* a move within the same element changes nothing */
  UT_ASSERT_EQ_INT(0, send(PLAT_EV_MOUSE_MOVE, 6, 6, 0));
  teardown();
}

static const char k_focus[] =
    "<div id=f tabindex=0><p id=inner>x</p></div><p id=plain>p</p>"
    "<button id=btn>b</button>";

UT_TEST(mouse_down_focuses_the_nearest_focusable_element) {
  setup(k_focus);
  on("*", UI_EV_FOCUS, log_ev, "focus");
  on("*", UI_EV_BLUR, log_ev, "blur");
  click(5, 5); /* on #inner, inside the focusable #f */
  UT_ASSERT(ui_focused(u) == el("f"));
  UT_ASSERT(state("f") & STYLE_STATE_FOCUS);
  UT_ASSERT_EQ_STR("focus:f>f ", trace);
  trace[0] = '\0';
  click(5, 45); /* the button */
  UT_ASSERT_EQ_STR("blur:f>f focus:btn>btn ", trace);
  trace[0] = '\0';
  click(5, 25); /* nothing focusable: blur */
  UT_ASSERT(ui_focused(u) == NULL);
  UT_ASSERT_EQ_STR("blur:btn>btn ", trace);
  /* a handler can keep the focus where it is */
  click(5, 5);
  on("#plain", UI_EV_MOUSE_DOWN, prevent, "keep");
  click(5, 25);
  UT_ASSERT(ui_focused(u) == el("f"));
  teardown();
}

UT_TEST(tab_moves_focus_in_tab_order_and_wraps) {
  setup("<button id=a>a</button><div id=neg tabindex=-1>n</div>"
        "<a id=l href=x>l</a><a id=nolink>no</a>"
        "<input id=dis disabled><div id=p tabindex=2>p</div>"
        "<div id=q tabindex=1>q</div><div id=hidden tabindex=0 "
        "style='display:none'></div>");
  const char *order[] = {"q", "p", "a", "l"};
  for (int round = 0; round < 2; ++round)
    for (int i = 0; i < 4; ++i) {
      key(PLAT_KEY_TAB, 0);
      UT_ASSERT_EQ_STR(order[i], id_of(ui_focused(u)));
    }
  key(PLAT_KEY_TAB, PLAT_MOD_SHIFT);
  UT_ASSERT_EQ_STR("a", id_of(ui_focused(u)));
  /* tabindex=-1 is focusable by click and by ui_focus, not by Tab */
  UT_ASSERT(ui_focus(u, el("neg")));
  key(PLAT_KEY_TAB, 0);
  UT_ASSERT_EQ_STR("l", id_of(ui_focused(u)));
  UT_ASSERT(!ui_focus(u, el("nolink")));
  UT_ASSERT(!ui_focus(u, el("dis")));
  UT_ASSERT(ui_focus(u, NULL));
  UT_ASSERT(ui_focused(u) == NULL);
  key(PLAT_KEY_TAB, PLAT_MOD_SHIFT);
  UT_ASSERT_EQ_STR("l", id_of(ui_focused(u)));
  teardown();
}

UT_TEST(keys_and_text_go_to_the_focus_and_enter_clicks) {
  setup(k_focus);
  on("*", UI_EV_KEY_DOWN, log_ev, "key");
  on("*", UI_EV_TEXT, log_ev, "text");
  on("*", UI_EV_CLICK, stop, "click");
  key('A', 0); /* nothing focused: <body> */
  UT_ASSERT_EQ_STR("key:body>body key:body>html ", trace);
  trace[0] = '\0';
  UT_ASSERT(ui_focus(u, el("btn")));
  key(PLAT_KEY_ENTER, 0);
  UT_ASSERT_EQ_STR("key:btn>btn key:btn>body key:btn>html click:btn>btn ",
                   trace);
  trace[0] = '\0';
  key(PLAT_KEY_SPACE, 0); /* buttons click on Space too */
  UT_ASSERT(strstr(trace, "click:btn>btn") != NULL);
  trace[0] = '\0';
  UT_ASSERT(ui_focus(u, el("f")));
  key(PLAT_KEY_SPACE, 0); /* not a button: no click */
  UT_ASSERT(strstr(trace, "click") == NULL);
  trace[0] = '\0';
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = PLAT_EV_TEXT;
  e.codepoint = 0x05D0;
  ui_handle(u, &e);
  UT_ASSERT_EQ_STR("text:f>f text:f>body text:f>html ", trace);
  teardown();
}

static float scroller_y(void) {
  layout_scroll sc;
  UT_ASSERT(layout_scroll_get(page_layout(ui_page(u)), el("s"), &sc));
  return sc.y;
}

static const char k_scroll[] =
    "<div id=top style='height:100px'></div>"
    "<div id=s style='height:100px;overflow:auto'>"
    "<div style='height:300px'></div></div>"
    "<div id=tall style='height:2000px'></div>";

UT_TEST(wheel_scrolls_the_container_under_the_pointer_then_the_page) {
  setup(k_scroll);
  on("*", UI_EV_SCROLL, log_ev, "scroll");
  wheel(5, 150, -1); /* one notch down, over the scroller */
  UT_ASSERT(scroller_y() == 48);
  UT_ASSERT(ui_scroll_y(u) == 0);
  UT_ASSERT_EQ_STR("scroll:s>s ", trace);
  wheel(5, 150, -10); /* to its end (200)... */
  UT_ASSERT(scroller_y() == 200);
  UT_ASSERT(ui_scroll_y(u) == 0);
  wheel(5, 150, -1); /* ...then the page takes over */
  UT_ASSERT(ui_scroll_y(u) == 48);
  wheel(5, 50, 2); /* up, outside the scroller */
  UT_ASSERT(ui_scroll_y(u) == 0);
  /* the page cannot scroll past its ends: 2200 tall in 600 */
  wheel(5, 50, -100);
  UT_ASSERT(ui_scroll_y(u) == 1600);
  /* a handler can take the wheel */
  on("#tall", UI_EV_WHEEL, prevent, "mine");
  wheel(5, 50, 1);
  UT_ASSERT(ui_scroll_y(u) == 1600);
  teardown();
}

static float seen_scroll = -1;
static void read_scroll(ui *ui_, ui_event *ev, void *ud) {
  (void)ud;
  layout_scroll sc;
  UT_ASSERT(layout_scroll_get(page_layout(ui_page(ui_)), ev->target, &sc));
  seen_scroll = sc.y;
}

UT_TEST(scroll_handlers_see_the_new_offset) {
  setup(k_scroll);
  on("#s", UI_EV_SCROLL, read_scroll, NULL);
  wheel(5, 150, -1);
  UT_ASSERT(seen_scroll == 48);
  teardown();
}

UT_TEST(keys_scroll_the_focused_container_or_the_page) {
  setup(k_scroll);
  key(PLAT_KEY_PAGE_DOWN, 0);
  UT_ASSERT(ui_scroll_y(u) == 525); /* 7/8 of the viewport */
  key(PLAT_KEY_DOWN, 0);
  UT_ASSERT(ui_scroll_y(u) == 565);
  key(PLAT_KEY_END, 0);
  UT_ASSERT(ui_scroll_y(u) == 1600);
  key(PLAT_KEY_HOME, 0);
  UT_ASSERT(ui_scroll_y(u) == 0);
  key(PLAT_KEY_SPACE, 0);
  UT_ASSERT(ui_scroll_y(u) == 525);
  key(PLAT_KEY_SPACE, PLAT_MOD_SHIFT);
  UT_ASSERT(ui_scroll_y(u) == 0);
  /* clicking in the scroller makes the keys scroll it */
  click(5, 150);
  key(PLAT_KEY_DOWN, 0);
  UT_ASSERT(scroller_y() == 40);
  UT_ASSERT(ui_scroll_y(u) == 0);
  key(PLAT_KEY_END, 0);
  UT_ASSERT(scroller_y() == 200);
  teardown();
}

UT_TEST(hover_follows_content_that_scrolls_under_the_pointer) {
  setup("<div id=a style='height:100px'></div>"
        "<div id=b style='height:2000px'></div>");
  move(5, 50);
  UT_ASSERT(ui_hovered(u) == el("a"));
  ui_scroll_to(u, 80);
  UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 800, 600, NULL));
  UT_ASSERT(ui_hovered(u) == el("b"));
  UT_ASSERT(state("b") & STYLE_STATE_HOVER);
  UT_ASSERT(!(state("a") & STYLE_STATE_HOVER));
  ui_scroll_to(u, -5);
  UT_ASSERT(ui_scroll_y(u) == 0);
  teardown();
}

static void remove_outer(ui *ui_, ui_event *ev, void *ud) {
  log_ev(ui_, ev, ud);
  UT_ASSERT_EQ_INT(DOM_OK,
                   dom_remove(dom_get_by_id(ui_document(ui_), "outer")));
  UT_ASSERT(ev->target == NULL); /* the target went with it */
}

UT_TEST(handlers_may_remove_elements_during_dispatch) {
  setup("<div id=outer tabindex=0><div id=inner>x</div></div>"
        "<p id=after>a</p>");
  on("#inner", UI_EV_CLICK, remove_outer, "rm");
  on("#outer", UI_EV_CLICK, log_ev, "outer"); /* gone: never called */
  on("body", UI_EV_CLICK, log_ev, "body");     /* still there */
  click(5, 5);
  UT_ASSERT_EQ_STR("rm:inner>inner body:null>body ", trace);
  UT_ASSERT(ui_focused(u) == NULL); /* #outer had the focus */
  UT_ASSERT(ui_hovered(u) == el("after")); /* moved up under the pointer */
  /* events keep working on what is left */
  trace[0] = '\0';
  click(5, 5);
  UT_ASSERT_EQ_STR("body:after>body ", trace);
  teardown();
}

static void rewrite(void) {
  write_page("<p id=x>new</p><button id=btn>b</button><p id=y>y</p>");
  UT_ASSERT_EQ_UINT(PAGE_RELOAD_HTML, ui_file_changed(u, "index.html"));
  UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 800, 600, NULL));
}

UT_TEST(html_reload_keeps_focus_and_handlers) {
  setup(k_focus);
  on("button", UI_EV_CLICK, log_ev, "btn");
  UT_ASSERT(ui_focus(u, el("btn")));
  move(5, 45);
  UT_ASSERT(ui_hovered(u) == el("btn"));
  rewrite();
  UT_ASSERT(ui_focused(u) == el("btn"));
  UT_ASSERT(state("btn") & STYLE_STATE_FOCUS);
  /* hover is found again where the pointer is */
  UT_ASSERT(ui_hovered(u) == el("y"));
  UT_ASSERT(!(state("btn") & STYLE_STATE_HOVER));
  click(5, 25);
  UT_ASSERT_EQ_STR("btn:btn>btn ", trace);
  teardown();
}

UT_TEST(cursor_comes_from_the_hovered_element_style) {
  setup("<div id=h style='cursor:pointer'><p id=in>x</p></div>"
        "<p id=t style='cursor:text'>t</p><a id=l href=x>link</a>"
        "<p id=n>n</p>");
  UT_ASSERT_EQ_INT(PLAT_CURSOR_ARROW, ui_cursor(u));
  move(5, 5);
  UT_ASSERT_EQ_INT(PLAT_CURSOR_HAND, ui_cursor(u)); /* inherited */
  move(5, 25);
  UT_ASSERT_EQ_INT(PLAT_CURSOR_TEXT, ui_cursor(u));
  move(5, 45);
  UT_ASSERT_EQ_INT(PLAT_CURSOR_HAND, ui_cursor(u)); /* UA: a:link */
  move(5, 65);
  UT_ASSERT_EQ_INT(PLAT_CURSOR_ARROW, ui_cursor(u));
  teardown();
}

UT_TEST(physical_pixels_are_scaled_to_css_px) {
  setup(k_list);
  ui_set_scale(u, 2);
  on("button", UI_EV_MOUSE_DOWN, log_ev, "down");
  send(PLAT_EV_MOUSE_DOWN, 10, 50, PLAT_BUTTON_LEFT); /* CSS (5, 25): b */
  UT_ASSERT_EQ_STR("down:b>b ", trace);
  teardown();
}

UT_TEST(bad_arguments) {
  ui *x = (ui *)1;
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG, ui_create(NULL, NULL, &x));
  UT_ASSERT(x == NULL);
  UT_ASSERT_EQ_INT(UI_ERR_IO, ui_create("no/such/page.html", NULL, &x));
  setup(k_list);
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG,
                   ui_on(u, "button >", UI_EV_CLICK, log_ev, NULL));
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG,
                   ui_on(u, "button", UI_EV_COUNT, log_ev, NULL));
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG,
                   ui_on(u, "button", UI_EV_CLICK, NULL, NULL));
  UT_ASSERT_EQ_INT(0, ui_handle(u, NULL));
  UT_ASSERT_EQ_INT(0, ui_handle(NULL, NULL));
  ui_destroy(NULL);
  UT_ASSERT_EQ_STR("ok", ui_status_str(UI_OK));
  teardown();
}

static void remove_target(ui *ui_, ui_event *ev, void *ud) {
  (void)ui_, (void)ud;
  dom_remove(ev->target);
}

UT_TEST(entering_an_element_may_remove_it) {
  setup("<div id=a class=box style='width:100px;height:50px'>text</div>"
        "<div id=b class=box style='width:100px;height:50px'>text</div>"
        "<div id=c class=box style='width:100px;height:50px'>text</div>"
        "<div id=d class=box style='width:100px;height:50px'>text</div>"
        "<div id=e class=box style='width:100px;height:50px'>text</div>");
  UT_ASSERT_EQ_INT(UI_OK,
                   ui_on(u, ".box", UI_EV_MOUSE_ENTER, remove_target, NULL));
  plat_event e;
  memset(&e, 0, sizeof e);
  e.x = e.y = 20;
  for (int i = 0; i < 2; ++i) { /* the next one comes to be there, and so on */
    e.type = i == 0 ? PLAT_EV_MOUSE_MOVE : PLAT_EV_MOUSE_DOWN;
    ui_handle(u, &e);
    UT_ASSERT_EQ_INT(UI_OK, ui_update(u, 800, 600, NULL));
    dl_list *list = NULL;
    UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
    ui_status st = ui_paint(u, list, NULL, NULL);
    dl_destroy(list);
    UT_ASSERT_EQ_INT(UI_OK, st);
  }
}

UT_TEST(hidden_elements_do_not_take_the_focus) {
  setup("<button id=a>a</button><button id=b style='visibility:hidden'>b"
        "</button>");
  UT_ASSERT(ui_focus(u, dom_get_by_id(ui_document(u), "a")));
  UT_ASSERT(!ui_focus(u, dom_get_by_id(ui_document(u), "b")));
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(clicks_bubble_from_the_target_through_matching_ancestors),
      UT_CASE(stop_propagation_ends_bubbling_after_the_current_element),
      UT_CASE(selectors_are_matched_when_the_event_happens),
      UT_CASE(mouse_down_up_and_click_order_and_common_ancestor),
      UT_CASE(hover_and_active_states_follow_the_pointer),
      UT_CASE(hover_restyles_the_page),
      UT_CASE(mouse_down_focuses_the_nearest_focusable_element),
      UT_CASE(tab_moves_focus_in_tab_order_and_wraps),
      UT_CASE(keys_and_text_go_to_the_focus_and_enter_clicks),
      UT_CASE(wheel_scrolls_the_container_under_the_pointer_then_the_page),
      UT_CASE(scroll_handlers_see_the_new_offset),
      UT_CASE(keys_scroll_the_focused_container_or_the_page),
      UT_CASE(hover_follows_content_that_scrolls_under_the_pointer),
      UT_CASE(handlers_may_remove_elements_during_dispatch),
      UT_CASE(html_reload_keeps_focus_and_handlers),
      UT_CASE(cursor_comes_from_the_hovered_element_style),
      UT_CASE(physical_pixels_are_scaled_to_css_px),
      UT_CASE(bad_arguments),
      UT_CASE(entering_an_element_may_remove_it),
      UT_CASE(hidden_elements_do_not_take_the_focus),
  };
  ut_set_teardown(teardown);
  return ut_run("ui", cases, UT_COUNT(cases));
}
