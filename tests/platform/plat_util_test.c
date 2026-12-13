/* Tests for the OS-independent platform helpers: event queue and UTF. */
#include "plat_internal.h"
#include "ut.h"

#include <string.h>

static plat_event ev_resize(int32_t w, int32_t h) {
  plat_event e = {PLAT_EV_RESIZE, w, h, 0};
  return e;
}
static plat_event ev_focus(int32_t v) {
  plat_event e = {PLAT_EV_FOCUS, 0, 0, v};
  return e;
}

UT_TEST(queue_starts_empty) {
  plat_event_queue q;
  plat_event e;
  plat_queue_init(&q);
  UT_ASSERT_EQ_INT(0, plat_queue_pop(&q, &e));
}

UT_TEST(queue_is_fifo) {
  plat_event_queue q;
  plat_event e;
  plat_queue_init(&q);
  for (int i = 0; i < 5; ++i) {
    plat_event f = ev_focus(i);
    plat_queue_push(&q, &f);
  }
  for (int i = 0; i < 5; ++i) {
    UT_ASSERT_EQ_INT(1, plat_queue_pop(&q, &e));
    UT_ASSERT_EQ_INT(PLAT_EV_FOCUS, e.type);
    UT_ASSERT_EQ_INT(i, e.value);
  }
  UT_ASSERT_EQ_INT(0, plat_queue_pop(&q, &e));
}

UT_TEST(queue_coalesces_consecutive_resizes) {
  plat_event_queue q;
  plat_event e;
  plat_queue_init(&q);
  plat_event a = ev_resize(10, 10), b = ev_resize(20, 30), f = ev_focus(1),
             c = ev_resize(40, 50);
  plat_queue_push(&q, &a);
  plat_queue_push(&q, &b);
  plat_queue_push(&q, &f);
  plat_queue_push(&q, &c);
  UT_ASSERT_EQ_INT(1, plat_queue_pop(&q, &e));
  UT_ASSERT_EQ_INT(PLAT_EV_RESIZE, e.type);
  UT_ASSERT_EQ_INT(20, e.width);
  UT_ASSERT_EQ_INT(30, e.height);
  UT_ASSERT_EQ_INT(1, plat_queue_pop(&q, &e));
  UT_ASSERT_EQ_INT(PLAT_EV_FOCUS, e.type);
  UT_ASSERT_EQ_INT(1, plat_queue_pop(&q, &e));
  UT_ASSERT_EQ_INT(40, e.width);
  UT_ASSERT_EQ_INT(0, plat_queue_pop(&q, &e));
  UT_ASSERT_EQ_UINT(0, q.dropped);
}

UT_TEST(queue_coalesces_consecutive_mouse_moves) {
  plat_event_queue q;
  plat_event e;
  plat_queue_init(&q);
  plat_event m1 = {PLAT_EV_MOUSE_MOVE}, m2 = {PLAT_EV_MOUSE_MOVE},
             down = {PLAT_EV_MOUSE_DOWN}, m3 = {PLAT_EV_MOUSE_MOVE};
  m1.x = 1;
  m2.x = 2;
  m3.x = 3;
  plat_queue_push(&q, &m1);
  plat_queue_push(&q, &m2);
  plat_queue_push(&q, &down); /* a click between moves keeps its place */
  plat_queue_push(&q, &m3);
  UT_ASSERT_EQ_INT(1, plat_queue_pop(&q, &e));
  UT_ASSERT_EQ_INT(2, e.x);
  UT_ASSERT_EQ_INT(1, plat_queue_pop(&q, &e));
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_DOWN, e.type);
  UT_ASSERT_EQ_INT(1, plat_queue_pop(&q, &e));
  UT_ASSERT_EQ_INT(3, e.x);
  UT_ASSERT_EQ_INT(0, plat_queue_pop(&q, &e));
}

UT_TEST(queue_drops_oldest_when_full_and_wraps) {
  plat_event_queue q;
  plat_event e;
  plat_queue_init(&q);
  const int total = PLAT_EVENT_QUEUE_CAP + 7;
  for (int i = 0; i < total; ++i) {
    plat_event f = ev_focus(i);
    plat_queue_push(&q, &f);
  }
  UT_ASSERT_EQ_UINT(7, q.dropped);
  for (int i = 7; i < total; ++i) {
    UT_ASSERT_EQ_INT(1, plat_queue_pop(&q, &e));
    UT_ASSERT_EQ_INT(i, e.value);
  }
  UT_ASSERT_EQ_INT(0, plat_queue_pop(&q, &e));
}

UT_TEST(utf8_to_utf16_ascii_and_bmp) {
  uint16_t buf[16];
  /* "Héllo ✓" */
  size_t n = plat_utf8_to_utf16("H\xC3\xA9llo \xE2\x9C\x93", buf, 16);
  UT_ASSERT_EQ_UINT(7, n);
  UT_ASSERT_EQ_UINT('H', buf[0]);
  UT_ASSERT_EQ_UINT(0x00E9, buf[1]);
  UT_ASSERT_EQ_UINT(0x2713, buf[6]);
  UT_ASSERT_EQ_UINT(0, buf[7]);
}

UT_TEST(utf8_to_utf16_supplementary_plane) {
  uint16_t buf[4];
  /* U+1F600 -> D83D DE00 */
  UT_ASSERT_EQ_UINT(2, plat_utf8_to_utf16("\xF0\x9F\x98\x80", buf, 4));
  UT_ASSERT_EQ_UINT(0xD83D, buf[0]);
  UT_ASSERT_EQ_UINT(0xDE00, buf[1]);
}

UT_TEST(utf8_to_utf16_rejects_malformed) {
  uint16_t buf[8];
  const size_t bad = (size_t)-1;
  UT_ASSERT_EQ_UINT(bad, plat_utf8_to_utf16("\xC3", buf, 8));         /* cut */
  UT_ASSERT_EQ_UINT(bad, plat_utf8_to_utf16("\xC0\xAF", buf, 8));     /* overlong */
  UT_ASSERT_EQ_UINT(bad, plat_utf8_to_utf16("\xED\xA0\x80", buf, 8)); /* surrogate */
  UT_ASSERT_EQ_UINT(bad, plat_utf8_to_utf16("\xF4\x90\x80\x80", buf, 8)); /* >10FFFF */
  UT_ASSERT_EQ_UINT(bad, plat_utf8_to_utf16("\x80", buf, 8)); /* stray continuation */
}

UT_TEST(utf8_to_utf16_truncates_on_code_point_boundary) {
  uint16_t buf[3];
  /* "a" + U+1F600: needs 3 units; cap 3 leaves room for 2 + NUL, and the
   * surrogate pair must not be split. */
  size_t n = plat_utf8_to_utf16("a\xF0\x9F\x98\x80", buf, 3);
  UT_ASSERT_EQ_UINT(3, n);
  UT_ASSERT_EQ_UINT('a', buf[0]);
  UT_ASSERT_EQ_UINT(0, buf[1]);
}

UT_TEST(utf8_to_utf16_measures_with_null_buffer) {
  UT_ASSERT_EQ_UINT(3, plat_utf8_to_utf16("abc", NULL, 0));
}

UT_TEST(utf16_to_utf8_round_trip) {
  static const char src[] = "H\xC3\xA9llo \xE2\x9C\x93 \xF0\x9F\x98\x80";
  uint16_t wide[32];
  char back[32];
  UT_ASSERT(plat_utf8_to_utf16(src, wide, 32) < 32);
  UT_ASSERT_EQ_UINT(strlen(src), plat_utf16_to_utf8(wide, back, sizeof back));
  UT_ASSERT_EQ_STR(src, back);
}

UT_TEST(utf16_to_utf8_rejects_lone_surrogates) {
  const uint16_t high_only[] = {0xD83D, 'a', 0};
  const uint16_t low_only[] = {0xDE00, 0};
  char out[8];
  UT_ASSERT_EQ_UINT((size_t)-1, plat_utf16_to_utf8(high_only, out, 8));
  UT_ASSERT_EQ_UINT((size_t)-1, plat_utf16_to_utf8(low_only, out, 8));
}

UT_TEST(utf16_to_utf8_truncates_on_code_point_boundary) {
  const uint16_t src[] = {'a', 0x2713, 0}; /* "a✓" = 1 + 3 bytes */
  char out[3];
  UT_ASSERT_EQ_UINT(4, plat_utf16_to_utf8(src, out, sizeof out));
  UT_ASSERT_EQ_STR("a", out);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(queue_starts_empty),
      UT_CASE(queue_is_fifo),
      UT_CASE(queue_coalesces_consecutive_resizes),
      UT_CASE(queue_coalesces_consecutive_mouse_moves),
      UT_CASE(queue_drops_oldest_when_full_and_wraps),
      UT_CASE(utf8_to_utf16_ascii_and_bmp),
      UT_CASE(utf8_to_utf16_supplementary_plane),
      UT_CASE(utf8_to_utf16_rejects_malformed),
      UT_CASE(utf8_to_utf16_truncates_on_code_point_boundary),
      UT_CASE(utf8_to_utf16_measures_with_null_buffer),
      UT_CASE(utf16_to_utf8_round_trip),
      UT_CASE(utf16_to_utf8_rejects_lone_surrogates),
      UT_CASE(utf16_to_utf8_truncates_on_code_point_boundary),
  };
  return ut_run("plat_util", cases, UT_COUNT(cases));
}
