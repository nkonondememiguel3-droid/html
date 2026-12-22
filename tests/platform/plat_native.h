/*
 * plat_native.h - the window tests of one backend, and helpers both files
 * of the test use.
 */
#ifndef PLAT_NATIVE_H
#define PLAT_NATIVE_H

#include "plat.h"
#include "ui_mem.h"
#include "ui_os.h"
#include "ut.h"

int native_available(void); /* 0: there is no display to test on */
int native_has_window_manager(void);
int native_run(void); /* runs the backend's own suite, as ut_run */

static inline plat_window *make_window(int32_t w, int32_t h) {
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
static inline int wait_for(plat_window *w, plat_event_type type, plat_event *out) {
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
    os_sleep_ms(10);
  }
  return 0;
}

#endif /* PLAT_NATIVE_H */
