/*
 * watch_internal.h - what watch.c and its system backends share.
 */
#ifndef UI_WATCH_INTERNAL_H
#define UI_WATCH_INTERNAL_H

#include "ui_os.h"
#include "watch.h"

typedef struct names {
  char **v;
  size_t n, cap;
} names;

struct watch {
  void *os; /* the backend's state */
  os_thread thread;
  int running;
  unsigned debounce;
  watch_notify_fn notify;
  void *userdata;
  os_lock lock;
  names pending; /* watcher thread only */
  names ready;   /* under lock */
  names taken;   /* the caller's, from the last watch_take */
};

/* Adds a copy of `name` unless present; takes ownership when `own`. */
void watch_add(names *s, char *name, int own);
/* Moves pending to ready and calls notify. */
void watch_publish(watch *w);

/* --- backends (watch_win32.c, watch_inotify.c) --------------------------- */

/* Starts watching `dir`; on failure watch_os_close follows. */
watch_status watch_os_open(watch *w, const char *dir);
/* The watcher thread's work: collects changes into w->pending, publishes
 * them when none has come for w->debounce ms, returns after
 * watch_os_stop. */
void watch_os_run(watch *w);
void watch_os_stop(watch *w); /* from any thread */
void watch_os_close(watch *w); /* the thread has ended; accepts no state */

#endif /* UI_WATCH_INTERNAL_H */
