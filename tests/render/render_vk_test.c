/*
 * Integration tests: the renderer on a real window and GPU, with the
 * Khronos validation layer on. Every test asserts that validation reported
 * no errors and no warnings. Tests skip (not fail) on machines without a
 * Vulkan 1.3 device.
 */
#include "plat.h"
#include "render.h"
#include "ui_os.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  int errors, warnings;
  char first[1024];
} log_sink;

static void on_log(void *ud, render_log_level level, const char *msg) {
  log_sink *s = ud;
  if (level == RENDER_LOG_INFO)
    return;
  if (level == RENDER_LOG_ERROR)
    ++s->errors;
  else
    ++s->warnings;
  if (s->first[0] == '\0')
    snprintf(s->first, sizeof s->first, "%s", msg);
  fprintf(stderr, "    [vk %s] %s\n",
          level == RENDER_LOG_ERROR ? "error" : "warning", msg);
}

static int surface_cb(void *ud, void *instance, void *surface) {
  return plat_vk_create_surface(ud, instance, surface);
}

static void size_cb(void *ud, uint32_t *w, uint32_t *h) {
  int32_t sw, sh;
  plat_window_size(ud, &sw, &sh);
  *w = (uint32_t)sw;
  *h = (uint32_t)sh;
}

typedef struct {
  plat_window *window;
  render *r;
  log_sink log;
} fixture;

static void pump(plat_window *w) {
  plat_event ev;
  plat_poll_events(w);
  while (plat_next_event(w, &ev)) {
  }
}

/* X11 changes a window when the window manager gets to it: pumps until the
 * window has `width` (0 while minimized), or for 2 s. */
static void pump_until_width(plat_window *w, int32_t width) {
  for (int i = 0; i < 200; ++i) {
    int32_t now, h;
    pump(w);
    plat_window_size(w, &now, &h);
    if (now == width)
      return;
    os_sleep_ms(10);
  }
}

/* Creates a window and renderer; skips the test if no usable GPU. */
static void setup(fixture *f, int32_t w, int32_t h, int visible) {
  memset(f, 0, sizeof *f);
#ifndef _WIN32
  if (getenv("DISPLAY") == NULL)
    UT_SKIP("no display");
#endif
  plat_window_desc wd = {0};
  wd.title = "render test";
  wd.width = w;
  wd.height = h;
  wd.visible = visible;
  wd.resizable = 1;
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_create(&wd, &f->window));

  render_desc rd = {0};
  rd.instance_extensions =
      plat_vk_instance_extensions(&rd.instance_extension_count);
  rd.create_surface = surface_cb;
  rd.get_size = size_cb;
  rd.window_userdata = f->window;
  rd.enable_validation = 1;
  rd.vsync = 1;
  rd.log = on_log;
  rd.log_userdata = &f->log;
  render_status st = render_create(&rd, &f->r);
  if (st == RENDER_ERR_NO_VULKAN || st == RENDER_ERR_NO_DEVICE) {
    plat_window_destroy(f->window);
    UT_SKIP("no Vulkan 1.3 device");
  }
  UT_ASSERT_MSG(st == RENDER_OK, "render_create: %s", render_status_str(st));
}

static void teardown(fixture *f) {
  render_destroy(f->r);
  plat_window_destroy(f->window);
}

static void assert_validation_clean(fixture *f) {
  render_stats s;
  render_get_stats(f->r, &s);
  UT_ASSERT_MSG(f->log.errors == 0 && f->log.warnings == 0,
                "validation: %d errors, %d warnings; first: %s", f->log.errors,
                f->log.warnings, f->log.first);
  UT_ASSERT_MSG(s.validation_enabled, "the validation layer is not installed");
  UT_ASSERT_EQ_UINT(0, s.validation_errors);
}

static const render_color teal = {0.0f, 0.5f, 0.5f, 1.0f};

static int frame(fixture *f) {
  pump(f->window);
  render_status st = render_begin_frame(f->r, teal);
  if (st == RENDER_SKIP)
    return 0;
  UT_ASSERT_MSG(st == RENDER_OK, "begin: %s", render_status_str(st));
  st = render_end_frame(f->r);
  UT_ASSERT_MSG(st == RENDER_OK, "end: %s", render_status_str(st));
  return 1;
}

/* A frame that must come: a window manager may call a window that has just
 * opened minimized for a moment (GNOME's does, rarely). */
static int shown_frame(fixture *f) {
  for (int i = 0; i < 200; ++i) {
    if (frame(f))
      return 1;
    os_sleep_ms(10);
  }
  return 0;
}

UT_TEST(create_rejects_bad_arguments) {
  render_desc d = {0};
  render *r = (render *)(uintptr_t)1;
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG, render_create(NULL, &r));
  UT_ASSERT_NULL(r);
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG, render_create(&d, NULL));
  /* missing callbacks */
  UT_ASSERT_EQ_INT(RENDER_ERR_INVALID_ARG, render_create(&d, &r));
  render_destroy(NULL);
}

UT_TEST(create_and_destroy_cleanly) {
  fixture f;
  setup(&f, 320, 240, 0);
  render_stats s;
  render_get_stats(f.r, &s);
  UT_ASSERT(s.validation_enabled);
  UT_ASSERT(s.device_name[0] != '\0');
  UT_ASSERT_EQ_UINT(320, s.width);
  UT_ASSERT_EQ_UINT(240, s.height);
  assert_validation_clean(&f);
  teardown(&f);
}

UT_TEST(frames_present) {
  fixture f;
  setup(&f, 320, 240, 1);
  for (int i = 0; i < 30; ++i)
    UT_ASSERT(shown_frame(&f));
  render_stats s;
  render_get_stats(f.r, &s);
  UT_ASSERT_EQ_UINT(30, s.frames_presented);
  assert_validation_clean(&f);
  teardown(&f);
}

UT_TEST(begin_end_must_pair) {
  fixture f;
  setup(&f, 200, 200, 1);
  pump(f.window);
  UT_ASSERT_EQ_INT(RENDER_ERR_STATE, render_end_frame(f.r));
  UT_ASSERT_EQ_INT(RENDER_OK, render_begin_frame(f.r, teal));
  UT_ASSERT_EQ_INT(RENDER_ERR_STATE, render_begin_frame(f.r, teal));
  UT_ASSERT_EQ_INT(RENDER_OK, render_end_frame(f.r));
  assert_validation_clean(&f);
  teardown(&f);
}

UT_TEST(resize_recreates_swapchain) {
  fixture f;
  setup(&f, 300, 200, 1);
  /* Not below ~150 px wide: Windows enforces a minimum frame width. */
  static const int32_t sizes[][2] = {{500, 400}, {240, 180}, {640, 360}};
  UT_ASSERT(shown_frame(&f));
  for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; ++i) {
    UT_ASSERT_EQ_INT(PLAT_OK,
                     plat_window_set_size(f.window, sizes[i][0], sizes[i][1]));
    pump_until_width(f.window, sizes[i][0]);
    render_notify_resize(f.r);
    for (int k = 0; k < 3; ++k)
      UT_ASSERT(shown_frame(&f));
    render_stats s;
    render_get_stats(f.r, &s);
    UT_ASSERT_EQ_UINT((uint32_t)sizes[i][0], s.width);
    UT_ASSERT_EQ_UINT((uint32_t)sizes[i][1], s.height);
  }
  render_stats s;
  render_get_stats(f.r, &s);
  UT_ASSERT(s.swapchain_recreations >= 3);
  assert_validation_clean(&f);
  teardown(&f);
}

UT_TEST(resize_without_notification_is_detected) {
  fixture f;
  setup(&f, 300, 200, 1);
  UT_ASSERT(shown_frame(&f));
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_size(f.window, 410, 310));
  pump_until_width(f.window, 410);
  for (int k = 0; k < 3; ++k)
    frame(&f);
  render_stats s;
  render_get_stats(f.r, &s);
  UT_ASSERT_EQ_UINT(410, s.width);
  UT_ASSERT_EQ_UINT(310, s.height);
  assert_validation_clean(&f);
  teardown(&f);
}

UT_TEST(minimized_window_skips_frames) {
  fixture f;
  setup(&f, 300, 200, 1);
  UT_ASSERT(shown_frame(&f));
  UT_ASSERT_EQ_INT(PLAT_OK,
                   plat_window_set_state(f.window, PLAT_WINDOW_MINIMIZED));
  pump_until_width(f.window, 0);
  if (plat_window_get_state(f.window) != PLAT_WINDOW_MINIMIZED) {
    teardown(&f);
    UT_SKIP("nothing here minimizes windows");
  }
  render_stats s;
  render_get_stats(f.r, &s);
  uint64_t skipped = s.frames_skipped;
  UT_ASSERT_EQ_INT(0, frame(&f));
  UT_ASSERT_EQ_INT(0, frame(&f));
  render_get_stats(f.r, &s);
  UT_ASSERT_EQ_UINT(skipped + 2, s.frames_skipped);
  UT_ASSERT_EQ_INT(PLAT_OK,
                   plat_window_set_state(f.window, PLAT_WINDOW_NORMAL));
  pump_until_width(f.window, 300);
  UT_ASSERT(shown_frame(&f));
  render_get_stats(f.r, &s);
  UT_ASSERT_EQ_UINT(300, s.width);
  assert_validation_clean(&f);
  teardown(&f);
}

UT_TEST(two_renderers_coexist) {
  fixture a, b;
  setup(&a, 200, 150, 1);
  setup(&b, 220, 160, 1);
  for (int i = 0; i < 5; ++i) {
    UT_ASSERT(shown_frame(&a));
    UT_ASSERT(shown_frame(&b));
  }
  assert_validation_clean(&a);
  assert_validation_clean(&b);
  teardown(&a);
  teardown(&b);
}

UT_TEST(window_frames_draw_display_lists) {
  fixture f;
  dl_list *list = NULL;
  uint8_t px[16];
  setup(&f, 320, 240, 1);
  UT_ASSERT_EQ_INT(DL_OK, dl_create(&list));
  dl_push_clip(list, dl_make_rect(10, 10, 200, 100), dl_uniform_radii(8));
  dl_fill_rounded_rect(list, dl_make_rect(0, 0, 300, 50), dl_uniform_radii(6),
                       dl_rgba(30, 30, 30, 255));
  dl_border(list, dl_make_rect(20, 20, 80, 40), dl_uniform_edges(2),
            dl_uniform_radii(4), dl_rgba(200, 50, 50, 255));
  dl_pop_clip(list);
  for (int i = 0; i < 10; ++i) {
    pump(f.window);
    UT_ASSERT_EQ_INT(RENDER_OK, render_begin_frame(f.r, teal));
    UT_ASSERT_EQ_INT(RENDER_OK, render_submit(f.r, list));
    UT_ASSERT_EQ_INT(RENDER_OK, render_end_frame(f.r));
  }
  render_stats s;
  render_get_stats(f.r, &s);
  UT_ASSERT_EQ_UINT(2, s.instances_drawn);
  /* Readback is a headless feature. */
  UT_ASSERT_EQ_INT(RENDER_ERR_STATE, render_read_pixels(f.r, px, sizeof px));
  dl_destroy(list);
  assert_validation_clean(&f);
  teardown(&f);
}

UT_TEST(status_strings_are_defined) {
  for (int st = RENDER_OK; st <= RENDER_ERR_VULKAN; ++st)
    UT_ASSERT(render_status_str((render_status)st)[0] != '\0');
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(create_rejects_bad_arguments),
      UT_CASE(create_and_destroy_cleanly),
      UT_CASE(frames_present),
      UT_CASE(begin_end_must_pair),
      UT_CASE(resize_recreates_swapchain),
      UT_CASE(resize_without_notification_is_detected),
      UT_CASE(minimized_window_skips_frames),
      UT_CASE(two_renderers_coexist),
      UT_CASE(window_frames_draw_display_lists),
      UT_CASE(status_strings_are_defined),
  };
  plat_enable_dpi_awareness();
  return ut_run("render_vk", cases, UT_COUNT(cases));
}
