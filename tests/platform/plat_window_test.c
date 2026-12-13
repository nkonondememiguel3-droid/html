/* Integration tests for the Win32 window backend. Windows are created hidden
 * unless a test needs a visible state change. */
#include "plat.h"
#include "ui_mem.h"
#include "ut.h"

#include <stdlib.h>
#include <string.h>

#include <windows.h>

static plat_window *make_window(int32_t w, int32_t h) {
  plat_window_desc d = {0};
  plat_window *win = NULL;
  d.title = "test";
  d.width = w;
  d.height = h;
  d.resizable = 1;
  UT_ASSERT_EQ_INT(PLAT_OK, plat_window_create(&d, &win));
  UT_ASSERT_NOT_NULL(win);
  return win;
}

/* Pumps until an event of `type` arrives (or ~2 s pass). */
static int wait_for(plat_window *w, plat_event_type type, plat_event *out) {
  for (int i = 0; i < 200; ++i) {
    plat_event ev;
    plat_poll_events(w);
    while (plat_next_event(w, &ev)) {
      if (ev.type == type) {
        if (out)
          *out = ev;
        return 1;
      }
    }
    Sleep(10);
  }
  return 0;
}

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

UT_TEST(os_close_message_does_not_destroy_window) {
  plat_window *w = make_window(100, 100);
  HWND hwnd = (HWND)plat_window_native(w);
  UT_ASSERT(IsWindow(hwnd));
  PostMessageW(hwnd, WM_CLOSE, 0, 0);
  UT_ASSERT(wait_for(w, PLAT_EV_CLOSE, NULL));
  UT_ASSERT_EQ_INT(1, plat_should_close(w));
  UT_ASSERT(IsWindow(hwnd)); /* the app decides when to destroy */
  plat_window_destroy(w);
  UT_ASSERT(!IsWindow(hwnd));
}

UT_TEST(minimize_and_restore) {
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

static DWORD WINAPI wake_later(LPVOID arg) {
  Sleep(50);
  plat_wake(arg);
  return 0;
}

UT_TEST(wake_from_another_thread_ends_a_wait) {
  plat_window *w = make_window(100, 100);
  plat_event ev;
  plat_poll_events(w);
  while (plat_next_event(w, &ev)) {
  }
  HANDLE t = CreateThread(NULL, 0, wake_later, w, 0, NULL);
  UT_ASSERT_NOT_NULL(t);
  DWORD t0 = GetTickCount();
  int woke = 0;
  /* plat_wait_events blocks until a message arrives: the wake */
  while (!woke && GetTickCount() - t0 < 2000) {
    plat_wait_events(w);
    while (plat_next_event(w, &ev))
      woke |= ev.type == PLAT_EV_WAKE;
  }
  WaitForSingleObject(t, INFINITE);
  CloseHandle(t);
  UT_ASSERT(woke);
  plat_wake(NULL); /* accepted */
  plat_window_destroy(w);
}

/* Sends a message to the window and returns the first event it queued. */
static plat_event send(plat_window *w, UINT msg, WPARAM wp, LPARAM lp) {
  plat_event ev, none = {PLAT_EV_NONE};
  plat_poll_events(w);
  while (plat_next_event(w, &ev)) {
  }
  SendMessageW((HWND)plat_window_native(w), msg, wp, lp);
  return plat_next_event(w, &ev) ? ev : none;
}

UT_TEST(mouse_events_carry_position_button_and_modifiers) {
  plat_window *w = make_window(200, 150);
  plat_event ev = send(w, WM_MOUSEMOVE, MK_SHIFT, MAKELPARAM(12, 34));
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_MOVE, ev.type);
  UT_ASSERT_EQ_INT(12, ev.x);
  UT_ASSERT_EQ_INT(34, ev.y);
  UT_ASSERT(ev.mods & PLAT_MOD_SHIFT);
  ev = send(w, WM_LBUTTONDOWN, MK_LBUTTON | MK_CONTROL, MAKELPARAM(5, 6));
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_DOWN, ev.type);
  UT_ASSERT_EQ_INT(PLAT_BUTTON_LEFT, ev.button);
  UT_ASSERT_EQ_INT(5, ev.x);
  UT_ASSERT(ev.mods & PLAT_MOD_CTRL);
  ev = send(w, WM_LBUTTONUP, 0, MAKELPARAM(7, 8));
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_UP, ev.type);
  UT_ASSERT_EQ_INT(PLAT_BUTTON_LEFT, ev.button);
  ev = send(w, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(1, 1));
  UT_ASSERT_EQ_INT(PLAT_BUTTON_RIGHT, ev.button);
  send(w, WM_RBUTTONUP, 0, MAKELPARAM(1, 1));
  ev = send(w, WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(1, 1));
  UT_ASSERT_EQ_INT(PLAT_BUTTON_MIDDLE, ev.button);
  send(w, WM_MBUTTONUP, 0, MAKELPARAM(1, 1));
  /* negative coordinates (a drag that left the window) stay signed */
  ev = send(w, WM_MOUSEMOVE, 0, MAKELPARAM(-5, -7));
  UT_ASSERT_EQ_INT(-5, ev.x);
  UT_ASSERT_EQ_INT(-7, ev.y);
  ev = send(w, WM_MOUSELEAVE, 0, 0);
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_LEAVE, ev.type);
  plat_window_destroy(w);
}

UT_TEST(wheel_reports_notches_at_the_client_position) {
  plat_window *w = make_window(200, 150);
  POINT p = {20, 30};
  ClientToScreen((HWND)plat_window_native(w), &p);
  plat_event ev = send(w, WM_MOUSEWHEEL, MAKEWPARAM(0, -240),
                       MAKELPARAM(p.x, p.y));
  UT_ASSERT_EQ_INT(PLAT_EV_WHEEL, ev.type);
  UT_ASSERT(ev.wheel_y == -2.0f); /* two notches towards the user */
  UT_ASSERT(ev.wheel_x == 0.0f);
  UT_ASSERT_EQ_INT(20, ev.x);
  UT_ASSERT_EQ_INT(30, ev.y);
  ev = send(w, WM_MOUSEHWHEEL, MAKEWPARAM(0, 60), MAKELPARAM(p.x, p.y));
  UT_ASSERT(ev.wheel_x == 0.5f);
  plat_window_destroy(w);
}

UT_TEST(keys_are_translated) {
  plat_window *w = make_window(100, 100);
  plat_event ev = send(w, WM_KEYDOWN, VK_TAB, 1);
  UT_ASSERT_EQ_INT(PLAT_EV_KEY_DOWN, ev.type);
  UT_ASSERT_EQ_INT(PLAT_KEY_TAB, ev.key);
  UT_ASSERT_EQ_INT(0, ev.repeat);
  ev = send(w, WM_KEYDOWN, VK_NEXT, 1 | (1 << 30)); /* auto-repeat */
  UT_ASSERT_EQ_INT(PLAT_KEY_PAGE_DOWN, ev.key);
  UT_ASSERT_EQ_INT(1, ev.repeat);
  ev = send(w, WM_KEYDOWN, 'A', 1);
  UT_ASSERT_EQ_INT('A', ev.key);
  ev = send(w, WM_KEYUP, VK_RETURN, 1);
  UT_ASSERT_EQ_INT(PLAT_EV_KEY_UP, ev.type);
  UT_ASSERT_EQ_INT(PLAT_KEY_ENTER, ev.key);
  ev = send(w, WM_SYSKEYDOWN, VK_F4 - 3, 1); /* F1 */
  UT_ASSERT_EQ_INT(PLAT_KEY_F1, ev.key);
  plat_window_destroy(w);
}

UT_TEST(text_input_joins_surrogate_pairs) {
  plat_window *w = make_window(100, 100);
  plat_event ev = send(w, WM_CHAR, 0x05D0, 1); /* Hebrew alef */
  UT_ASSERT_EQ_INT(PLAT_EV_TEXT, ev.type);
  UT_ASSERT_EQ_UINT(0x05D0, ev.codepoint);
  /* U+1F600 arrives as two WM_CHARs */
  ev = send(w, WM_CHAR, 0xD83D, 1);
  UT_ASSERT_EQ_INT(PLAT_EV_NONE, ev.type);
  ev = send(w, WM_CHAR, 0xDE00, 1);
  UT_ASSERT_EQ_INT(PLAT_EV_TEXT, ev.type);
  UT_ASSERT_EQ_UINT(0x1F600, ev.codepoint);
  /* control characters are keys, not text */
  ev = send(w, WM_CHAR, 0x08, 1);
  UT_ASSERT_EQ_INT(PLAT_EV_NONE, ev.type);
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

UT_TEST(clipboard_text_round_trips) {
  /* Only when the clipboard holds text or nothing: it is put back after. */
  if (CountClipboardFormats() > 0 && !IsClipboardFormatAvailable(CF_UNICODETEXT))
    UT_SKIP("the clipboard holds something other than text");
  plat_window *w = make_window(100, 100);
  char *saved = plat_clipboard_get_text(w);
  const char *text = "h\xC3\xA9llo \xE2\x9C\x93 \xF0\x9F\x98\x80\nline 2";
  UT_ASSERT_EQ_INT(PLAT_OK, plat_clipboard_set_text(w, text, strlen(text)));
  char *got = plat_clipboard_get_text(w);
  int same = got != NULL && strcmp(got, text) == 0;
  ui_mem_free(got);
  /* on the clipboard itself, lines end in CRLF */
  int crlf = 0;
  if (OpenClipboard(NULL)) {
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *s = h ? GlobalLock(h) : NULL;
    crlf = s != NULL && wcsstr(s, L"\r\nline 2") != NULL;
    if (s != NULL)
      GlobalUnlock(h);
    CloseClipboard();
  }
  UT_ASSERT_EQ_INT(PLAT_OK, plat_clipboard_set_text(w, "", 0));
  char *empty = plat_clipboard_get_text(w);
  if (saved != NULL)
    plat_clipboard_set_text(w, saved, strlen(saved));
  ui_mem_free(saved);
  UT_ASSERT(same);
  UT_ASSERT(crlf);
  UT_ASSERT(empty == NULL);
  ui_mem_free(empty);
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_clipboard_set_text(NULL, "x", 1));
  UT_ASSERT(plat_clipboard_get_text(NULL) == NULL);
  plat_window_destroy(w);
}

UT_TEST(dpi_is_reported) {
  plat_window *w = make_window(100, 100);
  UT_ASSERT(plat_window_dpi(w) >= 96);
  plat_window_destroy(w);
}

UT_TEST(vk_instance_extensions_include_surface) {
  uint32_t n = 0;
  const char *const *ext = plat_vk_instance_extensions(&n);
  int has_surface = 0, has_win32 = 0;
  UT_ASSERT_NOT_NULL(ext);
  for (uint32_t i = 0; i < n; ++i) {
    has_surface |= strcmp(ext[i], "VK_KHR_surface") == 0;
    has_win32 |= strcmp(ext[i], "VK_KHR_win32_surface") == 0;
  }
  UT_ASSERT(has_surface && has_win32);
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
      UT_CASE(os_close_message_does_not_destroy_window),
      UT_CASE(minimize_and_restore),
      UT_CASE(windows_are_independent),
      UT_CASE(wake_from_another_thread_ends_a_wait),
      UT_CASE(mouse_events_carry_position_button_and_modifiers),
      UT_CASE(wheel_reports_notches_at_the_client_position),
      UT_CASE(keys_are_translated),
      UT_CASE(text_input_joins_surrogate_pairs),
      UT_CASE(cursor_shape_is_settable),
      UT_CASE(clipboard_text_round_trips),
      UT_CASE(dpi_is_reported),
      UT_CASE(vk_instance_extensions_include_surface),
  };
  plat_enable_dpi_awareness();
  return ut_run("plat_window", cases, UT_COUNT(cases));
}
