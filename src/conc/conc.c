/*
 * conc.c - Win32 implementation of conc.h with slim reader/writer locks,
 * condition variables and Interlocked operations.
 *
 * Waits that cannot sit on a single condition variable (a pool worker
 * waiting on a wait group while helping run tasks, select over several
 * channels) use one global "progress" event: every channel change, task
 * submission and wait-group completion bumps an epoch and wakes those
 * waiters, who then re-check. That keeps the common paths (a plain send,
 * receive or wait) on their own primitives and cheap.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "ui_mem.h"
#include <windows.h>

#include "conc.h"

#include <process.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(SRWLOCK) == sizeof(void *), "SRWLOCK size");
_Static_assert(sizeof(CONDITION_VARIABLE) == sizeof(void *), "CV size");

#ifdef _MSC_VER
#define THREAD_LOCAL __declspec(thread)
#else
#define THREAD_LOCAL _Thread_local
#endif

static THREAD_LOCAL conc_pool *tls_pool;

/* --- time --------------------------------------------------------------- */

static ULONGLONG deadline_of(int timeout_ms) {
  return timeout_ms < 0 ? 0 : GetTickCount64() + (ULONGLONG)timeout_ms;
}

/* Milliseconds left: INFINITE for no deadline, 0 when it has passed. */
static DWORD remaining(int timeout_ms, ULONGLONG deadline) {
  if (timeout_ms < 0)
    return INFINITE;
  ULONGLONG now = GetTickCount64();
  return now >= deadline ? 0 : (DWORD)(deadline - now);
}

/* --- global progress ---------------------------------------------------- */

static SRWLOCK g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_cv = CONDITION_VARIABLE_INIT;
static volatile LONG64 g_epoch;
static volatile LONG g_waiters;

static void notify(void) {
  InterlockedIncrement64(&g_epoch);
  if (InterlockedCompareExchange(&g_waiters, 0, 0) > 0) {
    /* Taking the lock orders this wake after a waiter's epoch check. */
    AcquireSRWLockExclusive(&g_lock);
    ReleaseSRWLockExclusive(&g_lock);
    WakeAllConditionVariable(&g_cv);
  }
}

static LONG64 epoch(void) { return InterlockedCompareExchange64(&g_epoch, 0, 0); }

/* Sleeps until something changes after `seen`, or `ms` pass. */
static void progress_wait(LONG64 seen, DWORD ms) {
  AcquireSRWLockExclusive(&g_lock);
  InterlockedIncrement(&g_waiters);
  if (epoch() == seen && ms > 0)
    SleepConditionVariableSRW(&g_cv, &g_lock, ms, 0);
  InterlockedDecrement(&g_waiters);
  ReleaseSRWLockExclusive(&g_lock);
}

/* --- pool --------------------------------------------------------------- */

typedef struct task {
  conc_fn fn;
  void *arg;
} task;

struct conc_pool {
  SRWLOCK lock;
  CONDITION_VARIABLE has_work;
  task *q;
  size_t head, count, cap;
  int stopping;
  unsigned nthreads;
  HANDLE *threads;
};

static int pop_locked(conc_pool *p, task *t) {
  if (p->count == 0)
    return 0;
  *t = p->q[p->head];
  p->head = (p->head + 1) % p->cap;
  --p->count;
  return 1;
}

static int try_run_one(conc_pool *p) {
  task t;
  AcquireSRWLockExclusive(&p->lock);
  int got = pop_locked(p, &t);
  ReleaseSRWLockExclusive(&p->lock);
  if (got)
    t.fn(t.arg);
  return got;
}

static unsigned __stdcall worker_main(void *arg) {
  conc_pool *p = arg;
  tls_pool = p;
  AcquireSRWLockExclusive(&p->lock);
  for (;;) {
    while (p->count == 0 && !p->stopping)
      SleepConditionVariableSRW(&p->has_work, &p->lock, INFINITE, 0);
    task t;
    if (!pop_locked(p, &t))
      break; /* stopping and drained */
    ReleaseSRWLockExclusive(&p->lock);
    t.fn(t.arg);
    AcquireSRWLockExclusive(&p->lock);
  }
  ReleaseSRWLockExclusive(&p->lock);
  tls_pool = NULL;
  return 0;
}

static unsigned processor_count(void) {
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  return si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1;
}

conc_status conc_pool_create(unsigned threads, conc_pool **out) {
  if (out == NULL)
    return CONC_ERR_INVALID_ARG;
  *out = NULL;
  if (threads == 0)
    threads = processor_count();
  conc_pool *p = ui_mem_calloc(1, sizeof *p);
  if (p == NULL)
    return CONC_ERR_NOMEM;
  InitializeSRWLock(&p->lock);
  InitializeConditionVariable(&p->has_work);
  p->cap = 64;
  p->q = ui_mem_malloc(p->cap * sizeof *p->q);
  p->threads = ui_mem_calloc(threads, sizeof *p->threads);
  if (p->q == NULL || p->threads == NULL) {
    ui_mem_free(p->q);
    ui_mem_free(p->threads);
    ui_mem_free(p);
    return CONC_ERR_NOMEM;
  }
  for (unsigned i = 0; i < threads; ++i) {
    uintptr_t h = _beginthreadex(NULL, 0, worker_main, p, 0, NULL);
    if (h == 0) {
      conc_pool_destroy(p);
      return CONC_ERR_SYSTEM;
    }
    p->threads[p->nthreads++] = (HANDLE)h;
  }
  *out = p;
  return CONC_OK;
}

void conc_pool_destroy(conc_pool *p) {
  if (p == NULL)
    return;
  AcquireSRWLockExclusive(&p->lock);
  p->stopping = 1;
  ReleaseSRWLockExclusive(&p->lock);
  WakeAllConditionVariable(&p->has_work);
  for (unsigned i = 0; i < p->nthreads; ++i) {
    WaitForSingleObject(p->threads[i], INFINITE);
    CloseHandle(p->threads[i]);
  }
  /* With no workers (creation failed), run what was queued here. */
  while (p->nthreads == 0 && try_run_one(p))
    ;
  ui_mem_free(p->threads);
  ui_mem_free(p->q);
  ui_mem_free(p);
}

unsigned conc_pool_threads(const conc_pool *p) { return p ? p->nthreads : 0; }

int conc_in_pool(const conc_pool *p) { return p != NULL && tls_pool == p; }

conc_status conc_go(conc_pool *p, conc_fn fn, void *arg) {
  if (p == NULL || fn == NULL)
    return CONC_ERR_INVALID_ARG;
  AcquireSRWLockExclusive(&p->lock);
  if (p->count == p->cap) {
    size_t cap = p->cap * 2;
    task *q = ui_mem_malloc(cap * sizeof *q);
    if (q == NULL) {
      ReleaseSRWLockExclusive(&p->lock);
      return CONC_ERR_NOMEM;
    }
    for (size_t i = 0; i < p->count; ++i)
      q[i] = p->q[(p->head + i) % p->cap];
    ui_mem_free(p->q);
    p->q = q;
    p->head = 0;
    p->cap = cap;
  }
  p->q[(p->head + p->count) % p->cap].fn = fn;
  p->q[(p->head + p->count) % p->cap].arg = arg;
  ++p->count;
  ReleaseSRWLockExclusive(&p->lock);
  WakeConditionVariable(&p->has_work);
  notify(); /* workers helping inside a wait */
  return CONC_OK;
}

/* --- wait group --------------------------------------------------------- */

static SRWLOCK *wg_lock(conc_wg *wg) { return (SRWLOCK *)&wg->opaque_[0]; }
static CONDITION_VARIABLE *wg_cv(conc_wg *wg) {
  return (CONDITION_VARIABLE *)&wg->opaque_[1];
}

void conc_wg_add(conc_wg *wg, long delta) {
  if (wg == NULL)
    return;
  long n = InterlockedAdd(&wg->count_, delta);
  if (n < 0)
    abort(); /* more done() than add(): a bug in the caller */
  if (n == 0) {
    AcquireSRWLockExclusive(wg_lock(wg));
    ReleaseSRWLockExclusive(wg_lock(wg));
    WakeAllConditionVariable(wg_cv(wg));
    notify();
  }
}

void conc_wg_done(conc_wg *wg) { conc_wg_add(wg, -1); }

static long wg_count(conc_wg *wg) {
  return InterlockedCompareExchange(&wg->count_, 0, 0);
}

conc_status conc_wg_wait_timeout(conc_wg *wg, int timeout_ms) {
  if (wg == NULL)
    return CONC_ERR_INVALID_ARG;
  ULONGLONG deadline = deadline_of(timeout_ms);
  conc_pool *helper = tls_pool;
  if (helper != NULL) {
    /* A worker waiting: keep the pool moving by running queued tasks. */
    for (;;) {
      LONG64 seen = epoch();
      if (wg_count(wg) == 0)
        return CONC_OK;
      if (try_run_one(helper))
        continue;
      DWORD ms = remaining(timeout_ms, deadline);
      if (ms == 0)
        return CONC_TIMEOUT;
      progress_wait(seen, ms);
    }
  }
  AcquireSRWLockExclusive(wg_lock(wg));
  while (wg_count(wg) != 0) {
    DWORD ms = remaining(timeout_ms, deadline);
    if (ms == 0) {
      ReleaseSRWLockExclusive(wg_lock(wg));
      return CONC_TIMEOUT;
    }
    SleepConditionVariableSRW(wg_cv(wg), wg_lock(wg), ms, 0);
  }
  ReleaseSRWLockExclusive(wg_lock(wg));
  return CONC_OK;
}

void conc_wg_wait(conc_wg *wg) { conc_wg_wait_timeout(wg, CONC_FOREVER); }

/* --- mutex -------------------------------------------------------------- */

void conc_mutex_lock(conc_mutex *m) {
  AcquireSRWLockExclusive((SRWLOCK *)&m->opaque_);
}

int conc_mutex_trylock(conc_mutex *m) {
  return TryAcquireSRWLockExclusive((SRWLOCK *)&m->opaque_) != 0;
}

void conc_mutex_unlock(conc_mutex *m) {
  ReleaseSRWLockExclusive((SRWLOCK *)&m->opaque_);
}

/* --- parallel for ------------------------------------------------------- */

typedef struct pfor {
  volatile LONG64 next;
  LONG64 chunks;
  size_t n, grain;
  conc_range_fn fn;
  void *arg;
  conc_wg wg;
} pfor;

static void pfor_run(pfor *s) {
  for (;;) {
    LONG64 c = InterlockedIncrement64(&s->next) - 1;
    if (c >= s->chunks)
      return;
    size_t b = (size_t)c * s->grain;
    size_t e = b + s->grain < s->n ? b + s->grain : s->n;
    s->fn(b, e, s->arg);
  }
}

static void pfor_helper(void *arg) {
  pfor *s = arg;
  pfor_run(s);
  conc_wg_done(&s->wg);
}

conc_status conc_parallel_for(conc_pool *p, size_t n, size_t grain,
                              conc_range_fn fn, void *arg) {
  if (p == NULL || fn == NULL)
    return CONC_ERR_INVALID_ARG;
  if (n == 0)
    return CONC_OK;
  if (grain == 0) {
    grain = n / ((size_t)p->nthreads * 8 + 1);
    if (grain == 0)
      grain = 1;
  }
  pfor s;
  memset(&s, 0, sizeof s);
  s.chunks = (LONG64)((n + grain - 1) / grain);
  s.n = n;
  s.grain = grain;
  s.fn = fn;
  s.arg = arg;
  LONG64 helpers = s.chunks - 1;
  if (helpers > (LONG64)p->nthreads)
    helpers = p->nthreads;
  for (LONG64 i = 0; i < helpers; ++i) {
    conc_wg_add(&s.wg, 1);
    if (conc_go(p, pfor_helper, &s) != CONC_OK) {
      conc_wg_done(&s.wg); /* the caller covers the rest */
      break;
    }
  }
  pfor_run(&s);
  conc_wg_wait(&s.wg);
  return CONC_OK;
}

/* --- channels ----------------------------------------------------------- */

struct conc_chan {
  SRWLOCK lock;
  CONDITION_VARIABLE cv;
  size_t elem, cap, slots, head, count;
  unsigned long long put_seq, take_seq;
  long recv_waiting;
  int closed;
  unsigned char *buf;
};

conc_status conc_chan_create(size_t elem, size_t cap, conc_chan **out) {
  if (out == NULL)
    return CONC_ERR_INVALID_ARG;
  *out = NULL;
  if (elem == 0 || cap > ((size_t)-1) / 2 / elem)
    return CONC_ERR_INVALID_ARG;
  conc_chan *c = ui_mem_calloc(1, sizeof *c);
  if (c == NULL)
    return CONC_ERR_NOMEM;
  InitializeSRWLock(&c->lock);
  InitializeConditionVariable(&c->cv);
  c->elem = elem;
  c->cap = cap;
  c->slots = cap ? cap : 1; /* unbuffered: one hand-off slot */
  c->buf = ui_mem_malloc(c->slots * elem);
  if (c->buf == NULL) {
    ui_mem_free(c);
    return CONC_ERR_NOMEM;
  }
  *out = c;
  return CONC_OK;
}

void conc_chan_destroy(conc_chan *c) {
  if (c == NULL)
    return;
  ui_mem_free(c->buf);
  ui_mem_free(c);
}

static void changed(conc_chan *c) {
  WakeAllConditionVariable(&c->cv);
  notify();
}

/* Waits on the channel; 0 when the deadline passed. Lock held. */
static int chan_wait(conc_chan *c, int timeout_ms, ULONGLONG deadline) {
  DWORD ms = remaining(timeout_ms, deadline);
  if (ms == 0)
    return 0;
  SleepConditionVariableSRW(&c->cv, &c->lock, ms, 0);
  return 1;
}

conc_status conc_chan_send(conc_chan *c, const void *elem, int timeout_ms) {
  if (c == NULL || elem == NULL)
    return CONC_ERR_INVALID_ARG;
  ULONGLONG deadline = deadline_of(timeout_ms);
  AcquireSRWLockExclusive(&c->lock);
  for (;;) {
    if (c->closed) {
      ReleaseSRWLockExclusive(&c->lock);
      return CONC_CLOSED;
    }
    /* An unbuffered try-send (select) only proceeds if a receiver is
     * waiting; the value is then handed to it without waiting for the
     * take, since a zero timeout cannot block. */
    if (c->count < c->slots &&
        (c->cap > 0 || c->recv_waiting > 0 || timeout_ms != 0))
      break;
    if (timeout_ms == 0 || !chan_wait(c, timeout_ms, deadline)) {
      ReleaseSRWLockExclusive(&c->lock);
      return timeout_ms == 0 ? CONC_WOULD_BLOCK : CONC_TIMEOUT;
    }
  }
  memcpy(c->buf + ((c->head + c->count) % c->slots) * c->elem, elem, c->elem);
  ++c->count;
  unsigned long long mine = ++c->put_seq;
  changed(c);
  if (c->cap == 0 && !(timeout_ms == 0 && c->recv_waiting > 0)) {
    /* Unbuffered: complete only when a receiver has taken the value. */
    while (c->take_seq < mine && !c->closed) {
      if (!chan_wait(c, timeout_ms, deadline)) {
        /* Take it back: with one slot it is still at the head. */
        if (c->take_seq < mine) {
          --c->count;
          --c->put_seq;
          changed(c);
          ReleaseSRWLockExclusive(&c->lock);
          return timeout_ms == 0 ? CONC_WOULD_BLOCK : CONC_TIMEOUT;
        }
      }
    }
  }
  ReleaseSRWLockExclusive(&c->lock);
  return CONC_OK;
}

conc_status conc_chan_recv(conc_chan *c, void *out, int timeout_ms) {
  if (c == NULL || out == NULL)
    return CONC_ERR_INVALID_ARG;
  ULONGLONG deadline = deadline_of(timeout_ms);
  AcquireSRWLockExclusive(&c->lock);
  for (;;) {
    if (c->count > 0) {
      memcpy(out, c->buf + c->head * c->elem, c->elem);
      c->head = (c->head + 1) % c->slots;
      --c->count;
      ++c->take_seq;
      changed(c);
      ReleaseSRWLockExclusive(&c->lock);
      return CONC_OK;
    }
    if (c->closed) {
      ReleaseSRWLockExclusive(&c->lock);
      return CONC_CLOSED;
    }
    if (timeout_ms == 0) {
      ReleaseSRWLockExclusive(&c->lock);
      return CONC_WOULD_BLOCK;
    }
    ++c->recv_waiting;
    notify(); /* a select send may now hand off to us */
    int ok = chan_wait(c, timeout_ms, deadline);
    --c->recv_waiting;
    if (!ok && c->count == 0) {
      ReleaseSRWLockExclusive(&c->lock);
      return CONC_TIMEOUT;
    }
  }
}

void conc_chan_close(conc_chan *c) {
  if (c == NULL)
    return;
  AcquireSRWLockExclusive(&c->lock);
  c->closed = 1;
  changed(c);
  ReleaseSRWLockExclusive(&c->lock);
}

size_t conc_chan_len(conc_chan *c) {
  if (c == NULL)
    return 0;
  AcquireSRWLockShared(&c->lock);
  size_t n = c->count;
  ReleaseSRWLockShared(&c->lock);
  return n;
}

/* --- select ------------------------------------------------------------- */

static volatile LONG g_select_turn;

int conc_select(conc_select_case *cases, size_t n, int timeout_ms,
                conc_status *status) {
  conc_status dummy;
  if (status == NULL)
    status = &dummy;
  if (cases == NULL && n > 0) {
    *status = CONC_ERR_INVALID_ARG;
    return -1;
  }
  ULONGLONG deadline = deadline_of(timeout_ms);
  size_t start = n ? (size_t)(ULONG)InterlockedIncrement(&g_select_turn) % n
                   : 0;
  for (;;) {
    LONG64 seen = epoch();
    for (size_t k = 0; k < n; ++k) {
      size_t i = (start + k) % n;
      conc_select_case *cs = &cases[i];
      if (cs->chan == NULL || cs->value == NULL)
        continue;
      conc_status st = cs->send ? conc_chan_send(cs->chan, cs->value, 0)
                                : conc_chan_recv(cs->chan, cs->value, 0);
      if (st == CONC_OK || st == CONC_CLOSED) {
        *status = st;
        return (int)i;
      }
    }
    if (timeout_ms == 0) {
      *status = CONC_WOULD_BLOCK;
      return -1;
    }
    DWORD ms = remaining(timeout_ms, deadline);
    if (ms == 0) {
      *status = CONC_TIMEOUT;
      return -1;
    }
    progress_wait(seen, ms);
  }
}

const char *conc_status_str(conc_status status) {
  switch (status) {
  case CONC_OK:
    return "ok";
  case CONC_ERR_INVALID_ARG:
    return "invalid argument";
  case CONC_ERR_NOMEM:
    return "out of memory";
  case CONC_ERR_SYSTEM:
    return "system error";
  case CONC_CLOSED:
    return "closed";
  case CONC_TIMEOUT:
    return "timed out";
  case CONC_WOULD_BLOCK:
    return "would block";
  }
  return "unknown error";
}
