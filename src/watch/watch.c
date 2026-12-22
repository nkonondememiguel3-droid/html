/*
 * watch.c - the watcher's thread, debounced batches and watch_take.
 *
 * A backend (watch_win32.c, watch_inotify.c) waits for changes, for the
 * stop signal, or for the debounce deadline. Changed names go into
 * `pending`; when no change has arrived for the debounce delay, pending
 * moves to `ready` and the callback runs. watch_take swaps `ready` out
 * under the lock, so the UI thread never waits on the file system.
 */
#include "ui_mem.h"
#include "watch_internal.h"

#include <stdlib.h>
#include <string.h>

static void names_clear(names *s) {
  for (size_t i = 0; i < s->n; ++i)
    ui_mem_free(s->v[i]);
  s->n = 0;
}

static void names_free(names *s) {
  names_clear(s);
  ui_mem_free(s->v);
  memset(s, 0, sizeof *s);
}

void watch_add(names *s, char *name, int own) {
  for (size_t i = 0; i < s->n; ++i)
    if (strcmp(s->v[i], name) == 0) {
      if (own)
        ui_mem_free(name);
      return;
    }
  if (s->n == s->cap) {
    size_t cap = s->cap ? s->cap * 2 : 16;
    char **v = ui_mem_realloc(s->v, cap * sizeof *v);
    if (v == NULL) {
      if (own)
        ui_mem_free(name);
      return; /* dropped: a later change will report it again */
    }
    s->v = v;
    s->cap = cap;
  }
  if (!own) {
    size_t len = strlen(name) + 1;
    char *copy = ui_mem_malloc(len);
    if (copy == NULL)
      return;
    memcpy(copy, name, len);
    name = copy;
  }
  s->v[s->n++] = name;
}

void watch_publish(watch *w) {
  os_lock_acquire(&w->lock);
  for (size_t i = 0; i < w->pending.n; ++i)
    watch_add(&w->ready, w->pending.v[i], 1);
  w->pending.n = 0; /* ownership moved (or freed) */
  os_lock_release(&w->lock);
  if (w->notify != NULL)
    w->notify(w->userdata);
}

static OS_THREAD_FN(watch_thread, arg) {
  watch_os_run(arg);
  return 0;
}

static void destroy(watch *w) {
  if (w->running) {
    watch_os_stop(w);
    os_thread_join(w->thread);
  }
  watch_os_close(w);
  names_free(&w->pending);
  names_free(&w->ready);
  names_free(&w->taken);
  os_lock_destroy(&w->lock);
  ui_mem_free(w);
}

watch_status watch_create(const char *dir, unsigned debounce_ms,
                          watch_notify_fn notify, void *userdata,
                          watch **out) {
  if (out != NULL)
    *out = NULL;
  if (dir == NULL || out == NULL || dir[0] == '\0')
    return WATCH_ERR_INVALID_ARG;
  watch *w = ui_mem_calloc(1, sizeof *w);
  if (w == NULL)
    return WATCH_ERR_NOMEM;
  w->debounce = debounce_ms;
  w->notify = notify;
  w->userdata = userdata;
  os_lock_init(&w->lock);
  watch_status st = watch_os_open(w, dir);
  if (st != WATCH_OK) {
    destroy(w);
    return st;
  }
  w->running = os_thread_start(&w->thread, watch_thread, w);
  if (!w->running) {
    destroy(w);
    return WATCH_ERR_NOMEM;
  }
  *out = w;
  return WATCH_OK;
}

void watch_destroy(watch *w) {
  if (w != NULL)
    destroy(w);
}

size_t watch_take(watch *w, const char *const **paths) {
  if (paths != NULL)
    *paths = NULL;
  if (w == NULL || paths == NULL)
    return 0;
  names_clear(&w->taken);
  os_lock_acquire(&w->lock);
  names t = w->taken;
  w->taken = w->ready;
  w->ready = t; /* the emptied array, reused */
  os_lock_release(&w->lock);
  *paths = (const char *const *)w->taken.v;
  return w->taken.n;
}

const char *watch_status_str(watch_status s) {
  switch (s) {
  case WATCH_OK:
    return "ok";
  case WATCH_ERR_INVALID_ARG:
    return "invalid argument";
  case WATCH_ERR_NOMEM:
    return "out of memory";
  case WATCH_ERR_IO:
    return "I/O error";
  }
  return "unknown status";
}
