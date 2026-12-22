/*
 * ui_app_test.c - a ui rendered offscreen: input changes what is on the
 * screen; saved files reload; invalidation from another thread.
 */
#include "text.h"
#include "ui_app.h"
#include "ui_os.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 200, H = 300 };

static char dir[OS_PATH_MAX];
static ui_app *app;
static uint8_t px[W * H * 4];

static void teardown(void) {
  if (app != NULL) {
    ui_app_stats s;
    ui_app_get_stats(app, &s);
    UT_ASSERT_EQ_UINT(0, s.validation_errors);
  }
  ui_app_destroy(app);
  app = NULL;
  if (dir[0])
    os_remove_tree(dir);
  dir[0] = '\0';
}

static void write_file(const char *name, const char *text) {
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  fputs(text, f);
  fclose(f);
}

static const char k_css[] =
    "body { margin: 0 }\n"
    "#box { height: 100px; background: rgb(255, 0, 0) }\n"
    "#box:hover { background: rgb(0, 0, 255) }\n"
    "#s { height: 100px; overflow: auto }\n"
    "#g { height: 100px; background: rgb(0, 255, 0) }\n"
    "#k { height: 200px; background: rgb(0, 0, 0) }\n";

static const char k_html[] =
    "<!doctype html><link rel=stylesheet href=app.css>"
    "<div id=box></div><div id=s><div id=g></div><div id=k></div></div>";

/* A 24-bit BMP of w x h whose left half is `left` and right half `right`
 * (0xRRGGBB). */
static void write_bmp(const char *name, int w, int h, uint32_t left,
                      uint32_t right) {
  int stride = (w * 3 + 3) & ~3;
  size_t size = 54 + (size_t)stride * (size_t)h;
  uint8_t *b = calloc(1, size);
  UT_ASSERT_NOT_NULL(b);
  uint32_t fields[] = {(uint32_t)size, 0, 54, 40, (uint32_t)w, (uint32_t)h};
  b[0] = 'B';
  b[1] = 'M';
  memcpy(b + 2, fields, sizeof fields);
  b[26] = 1;  /* planes */
  b[28] = 24; /* bits per pixel */
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint32_t c = x < w / 2 ? left : right;
      uint8_t *p = b + 54 + (size_t)y * (size_t)stride + (size_t)x * 3;
      p[0] = (uint8_t)c;
      p[1] = (uint8_t)(c >> 8);
      p[2] = (uint8_t)(c >> 16);
    }
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  fwrite(b, 1, size, f);
  fclose(f);
  free(b);
}

static int atlas_size; /* for the next setup; 0: the default */

static void setup_page(int hot_reload, const char *html,
                       void (*files)(void)) {
  teardown();
  UT_ASSERT(os_make_temp_dir("ui_app", dir, sizeof dir));
  write_file("app.css", k_css);
  write_file("index.html", html);
  if (files != NULL)
    files();
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/index.html", dir);
  ui_app_options o = {0};
  o.html_path = path;
  o.headless = 1;
  o.width = W;
  o.height = H;
  o.hot_reload = hot_reload;
  o.image_atlas_size = atlas_size;
  atlas_size = 0;
  UT_ASSERT_EQ_INT(UI_OK, ui_app_create(&o, &app));
}

static void setup(int hot_reload) { setup_page(hot_reload, k_html, NULL); }

/* Draws if needed and reads the frame. */
static void frame(void) {
  UT_ASSERT(ui_app_step(app, 0));
  UT_ASSERT_EQ_INT(UI_OK, ui_app_read_pixels(app, px, sizeof px));
}

static uint32_t rgb(int x, int y) {
  const uint8_t *p = &px[((size_t)y * W + (size_t)x) * 4];
  return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}

static void inject(plat_event_type type, int x, int y, float wheel_y) {
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = type;
  e.x = x;
  e.y = y;
  e.wheel_y = wheel_y;
  ui_app_inject(app, &e);
}

UT_TEST(input_changes_what_is_drawn) {
  setup(0);
  frame();
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(10, 10));
  UT_ASSERT_EQ_UINT(0x00FF00, rgb(10, 160));
  ui_app_stats s;
  ui_app_get_stats(app, &s);
  UT_ASSERT_EQ_UINT(1, s.frames);
  /* nothing happened: no new frame */
  frame();
  ui_app_get_stats(app, &s);
  UT_ASSERT_EQ_UINT(1, s.frames);
  /* hover */
  inject(PLAT_EV_MOUSE_MOVE, 10, 10, 0);
  frame();
  UT_ASSERT_EQ_UINT(0x0000FF, rgb(10, 10));
  /* the wheel scrolls #s by 48: y 160 now shows content at 108 */
  inject(PLAT_EV_WHEEL, 10, 150, -1);
  frame();
  UT_ASSERT_EQ_UINT(0x000000, rgb(10, 160));
  UT_ASSERT_EQ_UINT(0x00FF00, rgb(10, 110)); /* content 58: still green */
  /* the pointer is over #s now: #box is no longer hovered */
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(10, 10));
  /* the content does not draw outside the scroller */
  UT_ASSERT_EQ_UINT(0xFFFFFF, rgb(10, 250));
  teardown();
}

UT_TEST(saved_files_reload_and_redraw) {
  setup(1);
  frame();
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(10, 10));
  os_sleep_ms(50); /* let the watcher settle before the save */
  char css[512];
  snprintf(css, sizeof css, "%s#box { background: rgb(255, 255, 0) }\n",
           k_css);
  write_file("app.css", css);
  int seen = 0;
  for (int i = 0; i < 200 && !seen; ++i) {
    os_sleep_ms(10);
    frame();
    seen = rgb(10, 10) == 0xFFFF00;
  }
  UT_ASSERT(seen);
  ui_app_stats s;
  ui_app_get_stats(app, &s);
  UT_ASSERT(s.reloads >= 1);
  teardown();
}

static OS_THREAD_FN(invalidate_later, ud) {
  os_sleep_ms(10);
  ui_app_invalidate(ud);
  return 0;
}

UT_TEST(invalidate_from_another_thread_draws_a_frame) {
  setup(0);
  frame();
  ui *u = ui_app_ui(app);
  dom_set_text(dom_get_by_id(ui_document(u), "g"), "x", 1);
  os_thread t;
  UT_ASSERT(os_thread_start(&t, invalidate_later, app));
  os_thread_join(t);
  frame();
  ui_app_stats s;
  ui_app_get_stats(app, &s);
  UT_ASSERT_EQ_UINT(2, s.frames);
  teardown();
}

UT_TEST(bad_arguments) {
  ui_app *a = (ui_app *)1;
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG, ui_app_create(NULL, &a));
  UT_ASSERT(a == NULL);
  ui_app_options o = {0};
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG, ui_app_create(&o, &a));
  o.html_path = "no/such/page.html";
  o.headless = 1;
  UT_ASSERT_EQ_INT(UI_ERR_IO, ui_app_create(&o, &a));
  UT_ASSERT(a == NULL);
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG, ui_app_run(NULL));
  UT_ASSERT_EQ_INT(0, ui_app_step(NULL, 0));
  ui_app_destroy(NULL);
  setup(0);
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG, ui_app_run(app)); /* headless */
  UT_ASSERT(ui_app_window(app) == NULL);
  int32_t w, h;
  ui_app_size(app, &w, &h);
  UT_ASSERT_EQ_INT(W, w);
  UT_ASSERT_EQ_INT(H, h);
  teardown();
}

static void picture_files(void) {
  write_bmp("pic.bmp", 4, 2, 0xFF0000, 0x0000FF);
  write_file("bad.png", "not a png");
}

static const char k_img_html[] =
    "<!doctype html><link rel=stylesheet href=app.css><div id=box></div>"
    "<img id=a src=pic.bmp style='display:block;width:40px;height:40px'>"
    "<img id=b src=pic.bmp style='display:block'>"
    "<img id=c src=missing.png width=10 height=10 style='display:block'>"
    "<img id=d src=bad.png style='display:block'>"
    "<div id=after style='height:10px;background:rgb(0,255,0)'></div>";

UT_TEST(images_are_drawn_at_their_size) {
  setup_page(0, k_img_html, picture_files);
  frame();
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(5, 120)); /* #a: 4x2 stretched to 40x40 */
  UT_ASSERT_EQ_UINT(0x0000FF, rgb(35, 120));
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(0, 140)); /* #b: natural, 1:1 */
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(1, 141));
  UT_ASSERT_EQ_UINT(0x0000FF, rgb(2, 140));
  UT_ASSERT_EQ_UINT(0x0000FF, rgb(3, 141));
  UT_ASSERT_EQ_UINT(0xFFFFFF, rgb(4, 140));
  /* #c (missing) keeps its 10px, #d (undecodable) has no size */
  UT_ASSERT_EQ_UINT(0xFFFFFF, rgb(5, 147));
  UT_ASSERT_EQ_UINT(0x00FF00, rgb(5, 152));
  teardown();
}

UT_TEST(saved_images_reload) {
  setup_page(1, k_img_html, picture_files);
  frame();
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(5, 120));
  os_sleep_ms(50);
  write_bmp("pic.bmp", 2, 4, 0x00FF00, 0x00FF00); /* a new size too */
  int seen = 0;
  for (int i = 0; i < 200 && !seen; ++i) {
    os_sleep_ms(10);
    frame();
    seen = rgb(5, 120) == 0x00FF00;
  }
  UT_ASSERT(seen);
  UT_ASSERT_EQ_UINT(0x00FF00, rgb(1, 140)); /* #b is 2x4 now */
  UT_ASSERT_EQ_UINT(0x00FF00, rgb(1, 143));
  UT_ASSERT_EQ_UINT(0xFFFFFF, rgb(3, 140));
  teardown();
}

static void two_pictures(void) {
  write_bmp("red.bmp", 40, 40, 0xFF0000, 0xFF0000);
  write_bmp("blue.bmp", 40, 40, 0x0000FF, 0x0000FF);
}

UT_TEST(a_full_image_atlas_is_cleared_for_the_frame) {
  atlas_size = 64; /* room for one 40x40 image */
  setup_page(0,
             "<!doctype html><link rel=stylesheet href=app.css>"
             "<img id=i src=red.bmp style='display:block'>",
             two_pictures);
  frame();
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(20, 20));
  dom_node *i = dom_get_by_id(ui_document(ui_app_ui(app)), "i");
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_attr(i, "src", "blue.bmp"));
  ui_app_invalidate(app);
  frame();
  UT_ASSERT_EQ_UINT(0x0000FF, rgb(20, 20));
  teardown();
}

/* Dark pixels in a rectangle of the frame. */
static int dark_in(int x0, int y0, int x1, int y1) {
  int n = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x)
      n += (rgb(x, y) & 0xFF) < 0x80;
  return n;
}

UT_TEST(typed_text_appears_in_a_field) {
  setup_page(0,
             "<!doctype html><link rel=stylesheet href=app.css>"
             "<input id=f style='display:block;width:150px;height:30px;"
             "font-size:20px;padding:0 4px;border:1px solid rgb(200,200,200);"
             "margin:0'>",
             NULL);
  frame();
  UT_ASSERT_EQ_INT(0, dark_in(6, 3, 150, 28)); /* empty, not focused */
  inject(PLAT_EV_MOUSE_MOVE, 20, 15, 0);
  inject(PLAT_EV_MOUSE_DOWN, 20, 15, 0);
  inject(PLAT_EV_MOUSE_UP, 20, 15, 0);
  frame();
  int caret = dark_in(4, 3, 8, 28); /* the caret, at the start */
  UT_ASSERT(caret > 0);
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = PLAT_EV_TEXT;
  for (const char *s = "MMM"; *s; ++s) {
    e.codepoint = (uint32_t)*s;
    ui_app_inject(app, &e);
  }
  frame();
  UT_ASSERT_EQ_STR("MMM", ui_value(ui_app_ui(app),
                                   dom_get_by_id(ui_document(ui_app_ui(app)),
                                                 "f")));
  UT_ASSERT(dark_in(6, 3, 60, 28) > 60); /* glyphs */
  teardown();
}

UT_TEST(transitions_run_by_the_clock) {
  setup_page(0,
             "<!doctype html><link rel=stylesheet href=app.css>"
             "<style>#box { transition: background-color 100ms linear }"
             "</style><div id=box></div>",
             NULL);
  ui_app_set_time(app, 1000);
  frame();
  inject(PLAT_EV_MOUSE_MOVE, 10, 10, 0); /* red to blue */
  frame();
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(10, 10));
  ui_app_set_time(app, 1050);
  frame();
  UT_ASSERT_EQ_UINT(0x800080, rgb(10, 10));
  ui_app_stats s;
  ui_app_get_stats(app, &s);
  uint64_t frames = s.frames;
  frame(); /* the last one asked for another */
  ui_app_get_stats(app, &s);
  UT_ASSERT_EQ_UINT(frames + 1, s.frames);
  ui_app_set_time(app, 1100);
  frame();
  UT_ASSERT_EQ_UINT(0x0000FF, rgb(10, 10));
  ui_app_get_stats(app, &s);
  frames = s.frames;
  frame(); /* and now there is nothing to do */
  ui_app_get_stats(app, &s);
  UT_ASSERT_EQ_UINT(frames, s.frames);
  teardown();
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(input_changes_what_is_drawn),
      UT_CASE(saved_files_reload_and_redraw),
      UT_CASE(invalidate_from_another_thread_draws_a_frame),
      UT_CASE(bad_arguments),
      UT_CASE(images_are_drawn_at_their_size),
      UT_CASE(saved_images_reload),
      UT_CASE(a_full_image_atlas_is_cleared_for_the_frame),
      UT_CASE(typed_text_appears_in_a_field),
      UT_CASE(transitions_run_by_the_clock),
  };
  text_global_init(); /* HarfBuzz's process-wide tables, freed at exit */
  ut_set_teardown(teardown);
  return ut_run("ui_app", cases, UT_COUNT(cases));
}
