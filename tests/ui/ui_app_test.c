/*
 * ui_app_test.c - a ui rendered offscreen: input changes what is on the
 * screen; saved files reload; invalidation from another thread.
 */
#include "media.h"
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

static void object_fit_files(void) { write_bmp("w.bmp", 40, 20, 0xFF0000, 0x0000FF); }

UT_TEST(object_fit_places_pictures) {
  setup_page(0,
             "<!doctype html><style>body{margin:0}img{display:block;width:80px;"
             "height:80px;background:rgb(0,255,0)}</style>"
             "<img src=w.bmp style='object-fit:contain'>"
             "<img src=w.bmp style='object-fit:cover'>"
             "<img src=w.bmp style='object-fit:none'>",
             object_fit_files);
  frame();
  UT_ASSERT_EQ_UINT(0x00FF00, rgb(10, 10)); /* bars above and below */
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(10, 40));
  UT_ASSERT_EQ_UINT(0x0000FF, rgb(70, 40));
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(2, 82)); /* all covered, cut at the sides */
  UT_ASSERT_EQ_UINT(0x0000FF, rgb(78, 158));
  UT_ASSERT_EQ_UINT(0xFFFFFF, rgb(85, 120));
  UT_ASSERT_EQ_UINT(0x00FF00, rgb(10, 200)); /* at its own size */
  UT_ASSERT_EQ_UINT(0xFF0000, rgb(25, 200));
  teardown();
}

static char media_log[256];

static void on_media_event(ui *u, ui_event *ev, void *ud) {
  (void)u;
  (void)ev;
  strncat(media_log, ud, sizeof media_log - strlen(media_log) - 1);
}

static void log_media(void) {
  static const struct {
    ui_event_type type;
    char name[2];
  } types[] = {{UI_EV_MEDIA_LOADED, "L"}, {UI_EV_MEDIA_ERROR, "X"},
               {UI_EV_MEDIA_PLAY, "P"},   {UI_EV_MEDIA_PAUSE, "p"},
               {UI_EV_MEDIA_ENDED, "E"},  {UI_EV_MEDIA_TIME, "t"}};
  media_log[0] = '\0';
  for (size_t i = 0; i < sizeof types / sizeof types[0]; ++i)
    UT_ASSERT_EQ_INT(UI_OK, ui_on(ui_app_ui(app), "video, audio",
                                  types[i].type, on_media_event,
                                  (void *)types[i].name));
}

static dom_node *by_id(const char *id) {
  return dom_get_by_id(ui_document(ui_app_ui(app)), id);
}

static ui_media_state media_state_of(const char *id) {
  ui_media_state s;
  UT_ASSERT_EQ_INT(UI_OK, ui_media_get(ui_app_ui(app), by_id(id), &s));
  return s;
}

static void at(double ms) {
  ui_app_set_time(app, ms);
  frame();
}

/* Close to 0xRRGGBB: decoded pictures are not exact. */
static int like(uint32_t a, uint32_t b) {
  for (int i = 0; i < 24; i += 8)
    if (abs((int)(a >> i & 255) - (int)(b >> i & 255)) > 24)
      return 0;
  return 1;
}

UT_TEST(video_plays_in_the_page) {
  if (media_ffmpeg_version() == 0)
    UT_SKIP("FFmpeg's libraries are not installed");
  setup_page(0,
             "<!doctype html><style>body{margin:0}video{display:block}</style>"
             "<video id=v><source src=missing.mp4>"
             "<source src='" UI_TEST_MEDIA_DIR "/clip.mp4'></video>"
             "<div id=box style='height:20px;background:lime'></div>",
             NULL);
  log_media();
  at(0);
  at(0); /* the missing one failed: the next */
  at(0);
  UT_ASSERT_EQ_STR("L", media_log);
  ui_media_state s = media_state_of("v");
  UT_ASSERT(s.ready && s.has_video && !s.playing && s.error == NULL);
  UT_ASSERT_EQ_STR("Two colours", s.title);
  UT_ASSERT(like(0xFF0000, rgb(5, 5))); /* its first picture, at its size */
  UT_ASSERT(like(0xFF0000, rgb(63, 47)));
  UT_ASSERT_EQ_UINT(0x00FF00, rgb(5, 50));
  UT_ASSERT_EQ_INT(UI_OK, ui_media_play(ui_app_ui(app), by_id("v")));
  at(500);
  UT_ASSERT(like(0xFF0000, rgb(5, 5)));
  at(1200);
  UT_ASSERT(like(0x0000FF, rgb(5, 5)));
  UT_ASSERT(strncmp(media_log, "LPtt", 4) == 0);
  at(2500);
  at(2500);
  UT_ASSERT_EQ_STR("LPttptE", media_log);
  UT_ASSERT(media_state_of("v").ended);
  UT_ASSERT_EQ_INT(UI_OK, ui_media_seek(ui_app_ui(app), by_id("v"), 0.2));
  at(2500);
  UT_ASSERT(like(0xFF0000, rgb(5, 5)));
  /* another file */
  dom_set_attr(by_id("v"), "src", UI_TEST_MEDIA_DIR "/turned.mp4");
  at(2600);
  at(2600);
  s = media_state_of("v");
  UT_ASSERT_EQ_INT(48, s.width);
  UT_ASSERT_EQ_INT(64, s.height);
  UT_ASSERT(like(0x00FF00, rgb(5, 60)));
  dom_remove(by_id("v"));
  at(2700);
  UT_ASSERT_EQ_UINT(0x00FF00, rgb(100, 10)); /* the box moved up */
  teardown();
}

static void tone_file(void) { /* a second of silence, 8-bit mono */
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/a.wav", dir);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  static uint8_t b[44 + 8000] = "RIFF\x64\x1F\0\0WAVEfmt \x10\0\0\0\1\0\1\0"
                                "\x40\x1F\0\0\x40\x1F\0\0\1\0\x8\0data\x40\x1F";
  memset(b + 44, 128, 8000);
  fwrite(b, 1, sizeof b, f);
  fclose(f);
}

static void click_at(int x, int y) {
  inject(PLAT_EV_MOUSE_MOVE, x, y, 0);
  inject(PLAT_EV_MOUSE_DOWN, x, y, 0);
  inject(PLAT_EV_MOUSE_UP, x, y, 0);
}

static void press(int key) {
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = PLAT_EV_KEY_DOWN;
  e.key = key;
  ui_app_inject(app, &e);
}

UT_TEST(audio_controls_work) {
  setup_page(0,
             "<!doctype html><style>body{margin:0}audio{display:block;"
             "width:200px}</style><audio id=a controls src=a.wav></audio>"
             "<audio id=h src=a.wav loop></audio>"
             "<audio id=bad src=nothing.wav></audio>",
             tone_file);
  log_media();
  at(0);
  at(0);
  UT_ASSERT_EQ_UINT(0xF0F0F0, rgb(100, 5)); /* the bar */
  UT_ASSERT(strchr(media_log, 'X') != NULL);
  UT_ASSERT_NOT_NULL(media_state_of("bad").error);
  UT_ASSERT(media_state_of("a").duration == 1);
  UT_ASSERT(!media_state_of("a").playing);
  click_at(20, 20); /* the button */
  UT_ASSERT(media_state_of("a").playing);
  at(300);
  UT_ASSERT(media_state_of("a").time > 0.29);
  click_at(20, 20);
  UT_ASSERT(!media_state_of("a").playing);
  /* the slider, left of the time and mute: to its end */
  inject(PLAT_EV_MOUSE_DOWN, 130, 20, 0);
  double t = media_state_of("a").time;
  UT_ASSERT_MSG(t > 0.3, "%g", t);
  inject(PLAT_EV_MOUSE_MOVE, 0, 20, 0);
  UT_ASSERT(media_state_of("a").time == 0);
  inject(PLAT_EV_MOUSE_MOVE, 199, 100, 0); /* it holds on */
  UT_ASSERT(media_state_of("a").time == 1);
  inject(PLAT_EV_MOUSE_UP, 199, 100, 0);
  UT_ASSERT(!media_state_of("a").playing);
  /* it has the focus */
  UT_ASSERT(ui_focused(ui_app_ui(app)) == by_id("a"));
  press('M');
  UT_ASSERT(media_state_of("a").muted);
  press(PLAT_KEY_DOWN);
  UT_ASSERT(media_state_of("a").volume < 0.95f);
  UT_ASSERT(!media_state_of("a").muted);
  press(PLAT_KEY_LEFT);
  UT_ASSERT(media_state_of("a").time == 0);
  press(PLAT_KEY_SPACE);
  UT_ASSERT(media_state_of("a").playing);
  /* without controls nothing shows, and it plays all the same */
  UT_ASSERT_EQ_UINT(0xFFFFFF, rgb(100, 60));
  UT_ASSERT_EQ_INT(UI_OK, ui_media_play(ui_app_ui(app), by_id("h")));
  at(1900);
  UT_ASSERT(media_state_of("h").playing); /* looping */
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG,
                   ui_media_play(ui_app_ui(app), dom_body(ui_document(
                                                     ui_app_ui(app)))));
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
      UT_CASE(object_fit_places_pictures),
      UT_CASE(video_plays_in_the_page),
      UT_CASE(audio_controls_work),
  };
  text_global_init(); /* HarfBuzz's process-wide tables, freed at exit */
  ut_set_teardown(teardown);
  return ut_run("ui_app", cases, UT_COUNT(cases));
}
