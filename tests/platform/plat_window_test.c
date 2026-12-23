/* Integration tests for the window backends: what every one of them does.
 * plat_native_*.c adds the tests that drive a backend through the system's
 * own calls. Windows are created hidden unless a test needs a visible state
 * change. */
#include "plat_native.h"

#include <string.h>

UT_TEST(create_rejects_bad_arguments) {
  plat_window_desc d = {0};
  plat_window *w = (plat_window *)(uintptr_t)1;
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_window_create(NULL, &w));
  UT_ASSERT_NULL(w);
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_window_create(&d, NULL));
}

UT_TEST(destroy_accepts_null) { plat_window_destroy(NULL); }

UT_TEST(client_size_matches_request) {
  plat_window *w = make_window(320, 200);
  int32_t cw = 0, ch = 0;
  plat_window_size(w, &cw, &ch);
  UT_ASSERT_EQ_INT(320, cw);
  UT_ASSERT_EQ_INT(200, ch);
  UT_ASSERT_EQ_INT(PLAT_WINDOW_HIDDEN, plat_window_get_state(w));
  plat_window_destroy(w);
}

UT_TEST(default_size_when_unspecified) {
  plat_window *w = make_window(0, 0);
  int32_t cw = 0, ch = 0;
  plat_window_size(w, &cw, &ch);
  UT_ASSERT(cw > 0 && ch > 0);
  plat_window_destroy(w);
}

UT_TEST(title_round_trips_utf8) {
  static const char title[] = "H\xC3\xA9llo \xE2\x9C\x93 \xF0\x9F\x98\x80";
  plat_window *w = make_window(100, 100);
  char buf[64];
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_title(w, title));
  UT_ASSERT_EQ_UINT(strlen(title), plat_window_title(w, buf, sizeof buf));
  UT_ASSERT_EQ_STR(title, buf);
  /* Truncated copy stays NUL-terminated and reports the full length. */
  UT_ASSERT_EQ_UINT(strlen(title), plat_window_title(w, buf, 4));
  UT_ASSERT_EQ_STR("H\xC3\xA9", buf);
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_window_set_title(w, "\xC3"));
  plat_window_destroy(w);
}

UT_TEST(set_size_queues_resize_event) {
  plat_window *w = make_window(200, 150);
  plat_event ev;
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_size(w, 333, 222));
  UT_ASSERT(wait_for(w, PLAT_EV_RESIZE, &ev));
  UT_ASSERT_EQ_INT(333, ev.width);
  UT_ASSERT_EQ_INT(222, ev.height);
  int32_t cw, ch;
  plat_window_size(w, &cw, &ch);
  UT_ASSERT_EQ_INT(333, cw);
  UT_ASSERT_EQ_INT(222, ch);
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_window_set_size(w, 0, 10));
  plat_window_destroy(w);
}

UT_TEST(request_close_sets_flag_and_event) {
  plat_window *w = make_window(100, 100);
  UT_ASSERT_EQ_INT(0, plat_should_close(w));
  plat_request_close(w);
  UT_ASSERT_EQ_INT(1, plat_should_close(w));
  UT_ASSERT(wait_for(w, PLAT_EV_CLOSE, NULL));
  plat_window_destroy(w);
}

UT_TEST(minimize_and_restore) {
  if (!native_has_window_manager())
    UT_SKIP("nothing here minimizes windows");
  plat_window *w = make_window(240, 160);
  plat_event ev;
  int32_t cw, ch;
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_state(w, PLAT_WINDOW_NORMAL));
  plat_poll_events(w);
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_state(w, PLAT_WINDOW_MINIMIZED));
  UT_ASSERT(wait_for(w, PLAT_EV_MINIMIZE, NULL));
  UT_ASSERT_EQ_INT(PLAT_WINDOW_MINIMIZED, plat_window_get_state(w));
  plat_window_size(w, &cw, &ch);
  UT_ASSERT_EQ_INT(0, cw);
  UT_ASSERT_EQ_INT(0, ch);
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_state(w, PLAT_WINDOW_NORMAL));
  UT_ASSERT(wait_for(w, PLAT_EV_RESTORE, &ev));
  plat_window_size(w, &cw, &ch);
  UT_ASSERT_EQ_INT(240, cw);
  UT_ASSERT_EQ_INT(160, ch);
  plat_window_destroy(w);
}

UT_TEST(windows_are_independent) {
  plat_window *a = make_window(100, 100);
  plat_window *b = make_window(120, 90);
  plat_request_close(a);
  UT_ASSERT_EQ_INT(1, plat_should_close(a));
  UT_ASSERT_EQ_INT(0, plat_should_close(b));
  plat_window_destroy(a);
  /* b keeps working after a (and possibly the window class) is gone. */
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_size(b, 150, 100));
  UT_ASSERT(wait_for(b, PLAT_EV_RESIZE, NULL));
  plat_window_destroy(b);
  plat_window *c = make_window(50, 50); /* class re-registers cleanly */
  plat_window_destroy(c);
}

static OS_THREAD_FN(wake_later, arg) {
  os_sleep_ms(50);
  plat_wake(arg);
  return 0;
}

UT_TEST(wake_from_another_thread_ends_a_wait) {
  plat_window *w = make_window(100, 100);
  plat_event ev;
  plat_poll_events(w);
  while (plat_next_event(w, &ev)) {
  }
  os_thread t;
  UT_ASSERT(os_thread_start(&t, wake_later, w));
  uint64_t t0 = os_ticks_ms();
  int woke = 0;
  /* plat_wait_events blocks until a message arrives: the wake */
  while (!woke && os_ticks_ms() - t0 < 2000) {
    plat_wait_events(w);
    while (plat_next_event(w, &ev))
      woke |= ev.type == PLAT_EV_WAKE;
  }
  os_thread_join(t);
  UT_ASSERT(woke);
  plat_wake(NULL); /* accepted */
  plat_window_destroy(w);
}

UT_TEST(cursor_shape_is_settable) {
  plat_window *w = make_window(100, 100);
  UT_ASSERT_EQ_INT(PLAT_OK, plat_set_cursor(w, PLAT_CURSOR_HAND));
  UT_ASSERT_EQ_INT(PLAT_OK, plat_set_cursor(w, PLAT_CURSOR_TEXT));
  UT_ASSERT_EQ_INT(PLAT_OK, plat_set_cursor(w, PLAT_CURSOR_ARROW));
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_set_cursor(NULL, 0));
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_set_cursor(w, 99));
  plat_window_destroy(w);
}

UT_TEST(dpi_is_reported) {
  plat_window *w = make_window(100, 100);
  UT_ASSERT(plat_window_dpi(w) >= 96);
  plat_window_destroy(w);
}

UT_TEST(full_screen_and_back) {
  plat_window *w = make_window(300, 200);
  plat_event ev;
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_state(w, PLAT_WINDOW_NORMAL));
  uint8_t icon[4 * 4 * 4];
  memset(icon, 200, sizeof icon);
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_icon(w, icon, 4, 4));
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_window_set_icon(w, icon, 0, 4));
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_window_set_fullscreen(NULL, 1));
  UT_ASSERT(!plat_window_fullscreen(w));
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_fullscreen(w, 1));
  if (!wait_for(w, PLAT_EV_RESIZE, &ev)) {
    plat_window_destroy(w);
    UT_SKIP("nothing here makes windows full screen");
  }
  UT_ASSERT(plat_window_fullscreen(w));
  UT_ASSERT(ev.width > 600 && ev.height > 400);
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_set_fullscreen(w, 0));
  UT_ASSERT(wait_for(w, PLAT_EV_RESIZE, &ev));
  if (ev.height != 200) /* GNOME puts the title bar back in a second step */
    UT_ASSERT(wait_for(w, PLAT_EV_RESIZE, &ev));
  UT_ASSERT(!plat_window_fullscreen(w));
  UT_ASSERT_EQ_INT(300, ev.width);
  UT_ASSERT_EQ_INT(200, ev.height);
  UT_ASSERT_EQ_INT(PLAT_OK, plat_set_cursor(w, PLAT_CURSOR_NONE));
  UT_ASSERT_EQ_INT(PLAT_OK, plat_set_cursor(w, PLAT_CURSOR_ARROW));
  plat_window_destroy(w);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(create_rejects_bad_arguments),
      UT_CASE(destroy_accepts_null),
      UT_CASE(client_size_matches_request),
      UT_CASE(default_size_when_unspecified),
      UT_CASE(title_round_trips_utf8),
      UT_CASE(set_size_queues_resize_event),
      UT_CASE(request_close_sets_flag_and_event),
      UT_CASE(minimize_and_restore),
      UT_CASE(full_screen_and_back),
      UT_CASE(windows_are_independent),
      UT_CASE(wake_from_another_thread_ends_a_wait),
      UT_CASE(cursor_shape_is_settable),
      UT_CASE(dpi_is_reported),
  };
  plat_enable_dpi_awareness();
  if (!native_available()) {
    printf("no display: skipped\n");
    return UT_SKIP_CODE;
  }
  int common = ut_run("plat_window", cases, UT_COUNT(cases));
  return native_run() | common;
}
