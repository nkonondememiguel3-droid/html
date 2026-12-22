/*
 * watch.h - watches a folder tree for changed files (for hot reload).
 *
 *   watch *w;
 *   watch_create("ui", 30, wake_ui, window, &w);  // 30 ms debounce
 *   ...on the UI thread, when woken:
 *   const char *const *paths;
 *   size_t n = watch_take(w, &paths);             // "app.css", "css/a.css"
 *   watch_destroy(w);
 *
 * A thread of its own waits for the system to report changes. They are
 * collected until none has arrived for the debounce delay (an editor's
 * save is often several writes, or a write to a temporary file and a
 * rename), then `notify` is called once, on the watcher thread.
 */
#ifndef UI_WATCH_H
#define UI_WATCH_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum watch_status {
  WATCH_OK = 0,
  WATCH_ERR_INVALID_ARG,
  WATCH_ERR_NOMEM,
  WATCH_ERR_IO /* the folder cannot be opened or watched */
} watch_status;

typedef struct watch watch;

/* Called on the watcher thread when a batch of changes is ready. Keep it
 * short and thread-safe (plat_wake is a good fit). */
typedef void (*watch_notify_fn)(void *userdata);

/* `dir` is UTF-8; its whole tree is watched. notify may be NULL (poll with
 * watch_take). */
watch_status watch_create(const char *dir, unsigned debounce_ms,
                          watch_notify_fn notify, void *userdata,
                          watch **out);

/* Stops the thread; pending changes are dropped. Accepts NULL. */
void watch_destroy(watch *w);

/* Takes the changed files of the batches ready so far: UTF-8 paths
 * relative to the folder, with '/' separators, each once. "*" means
 * changes were lost (too many at once): reload everything. *paths stays
 * valid until the next call or watch_destroy. Call from one thread. */
size_t watch_take(watch *w, const char *const **paths);

const char *watch_status_str(watch_status status);

#ifdef __cplusplus
}
#endif

#endif /* UI_WATCH_H */
