/*
 * conc.h - Go-style concurrency: a thread pool to run tasks ("go"),
 * wait groups, mutexes, channels and select.
 *
 *   conc_pool *pool;
 *   conc_pool_create(0, &pool);              // one worker per core
 *
 *   conc_wg wg = {0};                        // zero value is ready
 *   for (int i = 0; i < n; ++i) {
 *     conc_wg_add(&wg, 1);
 *     conc_go(pool, work, &jobs[i]);         // work() calls conc_wg_done
 *   }
 *   conc_wg_wait(&wg);
 *
 *   conc_chan *results;
 *   conc_chan_create(sizeof(result), 16, &results);
 *   conc_chan_send(results, &r, CONC_FOREVER);
 *   while (conc_chan_recv(results, &r, CONC_FOREVER) == CONC_OK) ...
 *
 * Tasks run on OS threads, so a task that blocks (on a channel, a lock,
 * I/O) occupies a worker until it returns. Waiting on a wait group from
 * inside a pool task is safe: the waiting worker runs other queued tasks
 * meanwhile. All functions are thread-safe unless noted.
 */
#ifndef UI_CONC_H
#define UI_CONC_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum conc_status {
  CONC_OK = 0,
  CONC_ERR_INVALID_ARG,
  CONC_ERR_NOMEM,
  CONC_ERR_SYSTEM,  /* the OS refused (thread creation) */
  CONC_CLOSED,      /* channel closed (and, for receives, drained) */
  CONC_TIMEOUT,     /* the timeout passed first */
  CONC_WOULD_BLOCK  /* a zero timeout found nothing ready */
} conc_status;

/* Timeouts are in milliseconds: 0 = do not wait, CONC_FOREVER = no limit. */
#define CONC_FOREVER (-1)

/* --- thread pool -------------------------------------------------------- */

typedef struct conc_pool conc_pool;
typedef void (*conc_fn)(void *arg);

/* threads = 0 uses the number of logical processors. */
conc_status conc_pool_create(unsigned threads, conc_pool **out);

/* Runs every task already queued (including ones they queue), then
 * joins the workers. Must not be called from one of its own tasks. */
void conc_pool_destroy(conc_pool *pool); /* accepts NULL */

unsigned conc_pool_threads(const conc_pool *pool);

/* Queues fn(arg) to run on a worker. Never blocks. */
conc_status conc_go(conc_pool *pool, conc_fn fn, void *arg);

/* Calls fn on [begin, end) ranges that cover [0, n) exactly once, in
 * chunks of `grain` items (0 picks one), using the workers and the
 * calling thread; returns when all are done. */
typedef void (*conc_range_fn)(size_t begin, size_t end, void *arg);
conc_status conc_parallel_for(conc_pool *pool, size_t n, size_t grain,
                              conc_range_fn fn, void *arg);

/* 1 if the calling thread is one of pool's workers. */
int conc_in_pool(const conc_pool *pool);

/* Room for the system's lock and condition variable (ui_os.h), in
 * pointers. */
#ifdef _WIN32
#define CONC_LOCK_WORDS 1
#define CONC_COND_WORDS 1
#else
#define CONC_LOCK_WORDS 6
#define CONC_COND_WORDS 6
#endif

/* --- wait group (zero-initialize, never copy while in use) -------------- */

typedef struct conc_wg {
  void *lock_[CONC_LOCK_WORDS];
  void *cond_[CONC_COND_WORDS];
  long count_;
} conc_wg;

void conc_wg_add(conc_wg *wg, long delta);
void conc_wg_done(conc_wg *wg);
void conc_wg_wait(conc_wg *wg);
conc_status conc_wg_wait_timeout(conc_wg *wg, int timeout_ms);

/* --- mutex (zero-initialize; not recursive) ----------------------------- */

typedef struct conc_mutex {
  void *opaque_[CONC_LOCK_WORDS];
} conc_mutex;

void conc_mutex_lock(conc_mutex *m);
int conc_mutex_trylock(conc_mutex *m); /* 1 = locked */
void conc_mutex_unlock(conc_mutex *m);

/* --- channels ----------------------------------------------------------- */

typedef struct conc_chan conc_chan;

/* Elements are copied in and out by value. capacity 0 makes an
 * unbuffered channel: a send completes when a receiver has taken the
 * value. */
conc_status conc_chan_create(size_t elem_size, size_t capacity,
                             conc_chan **out);

/* No thread may be using the channel any more. Accepts NULL. */
void conc_chan_destroy(conc_chan *chan);

/* CONC_CLOSED if the channel was closed before the value was queued. */
conc_status conc_chan_send(conc_chan *chan, const void *elem, int timeout_ms);

/* Values sent before close are still delivered; afterwards CONC_CLOSED. */
conc_status conc_chan_recv(conc_chan *chan, void *out, int timeout_ms);

/* Wakes everyone blocked on the channel. Closing twice is harmless. */
void conc_chan_close(conc_chan *chan);

size_t conc_chan_len(conc_chan *chan); /* values waiting to be received */

/* select: completes the first ready case (scanning from a rotating
 * start so no case starves). Returns its index, with *status CONC_OK or
 * CONC_CLOSED; or -1 with CONC_TIMEOUT / CONC_WOULD_BLOCK. NULL chan
 * entries are ignored, as in Go. */
typedef struct conc_select_case {
  conc_chan *chan;
  int send;    /* 1 = send *value, 0 = receive into *value */
  void *value;
} conc_select_case;

int conc_select(conc_select_case *cases, size_t count, int timeout_ms,
                conc_status *status);

const char *conc_status_str(conc_status status);

#ifdef __cplusplus
}
#endif

#endif /* UI_CONC_H */
