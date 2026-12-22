#include "conc.h"
#include "ui_os.h"
#include "ut.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static conc_pool *pool;

static void teardown(void) {
  conc_pool_destroy(pool);
  pool = NULL;
}

static void make_pool(unsigned n) {
  teardown();
  UT_ASSERT_EQ_INT(CONC_OK, conc_pool_create(n, &pool));
  UT_ASSERT_NOT_NULL(pool);
}

/* --- pool --------------------------------------------------------------- */

UT_TEST(rejects_bad_arguments) {
  conc_pool *p = (conc_pool *)1;
  UT_ASSERT_EQ_INT(CONC_ERR_INVALID_ARG, conc_pool_create(0, NULL));
  UT_ASSERT_EQ_INT(CONC_ERR_INVALID_ARG, conc_go(NULL, NULL, NULL));
  UT_ASSERT_EQ_INT(CONC_OK, conc_pool_create(1, &p));
  UT_ASSERT_EQ_INT(CONC_ERR_INVALID_ARG, conc_go(p, NULL, NULL));
  conc_pool_destroy(p);
  conc_pool_destroy(NULL);
  conc_chan *c = (conc_chan *)1;
  UT_ASSERT_EQ_INT(CONC_ERR_INVALID_ARG, conc_chan_create(0, 1, &c));
  UT_ASSERT_NULL(c);
  conc_chan_destroy(NULL);
  UT_ASSERT_EQ_STR("timed out", conc_status_str(CONC_TIMEOUT));
}

typedef struct counter {
  volatile long n;
  conc_wg *wg;
} counter;

static void bump(void *arg) {
  counter *c = arg;
  os_atomic_add(&c->n, 1);
  if (c->wg)
    conc_wg_done(c->wg);
}

UT_TEST(pool_runs_every_task) {
  make_pool(4);
  UT_ASSERT_EQ_UINT(4, conc_pool_threads(pool));
  conc_wg wg = {0};
  counter c = {0, &wg};
  for (int i = 0; i < 10000; ++i) {
    conc_wg_add(&wg, 1);
    UT_ASSERT_EQ_INT(CONC_OK, conc_go(pool, bump, &c));
  }
  conc_wg_wait(&wg);
  UT_ASSERT_EQ_INT(10000, (int)c.n);
  teardown();
}

UT_TEST(default_thread_count_matches_cores) {
  make_pool(0);
  UT_ASSERT_EQ_UINT(os_cpu_count(), conc_pool_threads(pool));
  teardown();
}

UT_TEST(destroy_drains_queued_tasks) {
  counter c = {0, NULL};
  make_pool(2);
  for (int i = 0; i < 500; ++i)
    UT_ASSERT_EQ_INT(CONC_OK, conc_go(pool, bump, &c));
  teardown(); /* joins after running everything */
  UT_ASSERT_EQ_INT(500, (int)c.n);
}

typedef struct tree {
  conc_pool *pool;
  conc_wg *wg;
  volatile long *leaves;
  int depth;
} tree;

static void spawn(void *arg) {
  tree *t = arg;
  if (t->depth == 0) {
    os_atomic_add(t->leaves, 1);
  } else {
    /* Each node waits for its children: nested waits on a small pool
     * would deadlock without workers helping while they wait. */
    conc_wg local = {0};
    tree kids[2];
    for (int i = 0; i < 2; ++i) {
      kids[i] = *t;
      kids[i].depth = t->depth - 1;
      kids[i].wg = &local;
      conc_wg_add(&local, 1);
      conc_go(t->pool, spawn, &kids[i]);
    }
    conc_wg_wait(&local);
  }
  conc_wg_done(t->wg);
}

UT_TEST(tasks_can_wait_for_tasks_they_spawn) {
  make_pool(2);
  conc_wg wg = {0};
  volatile long leaves = 0;
  tree root = {pool, &wg, &leaves, 8};
  conc_wg_add(&wg, 1);
  conc_go(pool, spawn, &root);
  UT_ASSERT_EQ_INT(CONC_OK, conc_wg_wait_timeout(&wg, 10000));
  UT_ASSERT_EQ_INT(256, (int)leaves);
  teardown();
}

static void check_in_pool(void *arg) {
  int *out = arg;
  *out = conc_in_pool(pool) ? 1 : 2;
}

UT_TEST(in_pool_reports_worker_threads) {
  make_pool(1);
  int r = 0;
  UT_ASSERT_EQ_INT(0, conc_in_pool(pool));
  conc_go(pool, check_in_pool, &r);
  teardown();
  UT_ASSERT_EQ_INT(1, r);
}

/* --- parallel_for ------------------------------------------------------- */

typedef struct cover {
  volatile long *hits;
  volatile long calls;
} cover;

static void mark(size_t b, size_t e, void *arg) {
  cover *c = arg;
  os_atomic_add(&c->calls, 1);
  for (size_t i = b; i < e; ++i)
    os_atomic_add(&c->hits[i], 1);
}

UT_TEST(parallel_for_covers_each_index_once) {
  make_pool(4);
  static const size_t sizes[] = {0, 1, 7, 1000, 100003};
  static const size_t grains[] = {0, 1, 64, 5000};
  for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; ++s)
    for (size_t g = 0; g < sizeof grains / sizeof grains[0]; ++g) {
      size_t n = sizes[s];
      cover c = {calloc(n + 1, sizeof(long)), 0};
      UT_ASSERT_NOT_NULL(c.hits);
      UT_ASSERT_EQ_INT(CONC_OK,
                       conc_parallel_for(pool, n, grains[g], mark, &c));
      for (size_t i = 0; i < n; ++i)
        UT_ASSERT_EQ_INT(1, (int)c.hits[i]);
      if (n == 0)
        UT_ASSERT_EQ_INT(0, (int)c.calls);
      free((void *)c.hits);
    }
  teardown();
}

/* --- wait group and mutex ----------------------------------------------- */

UT_TEST(wait_group_timeout_and_zero_value) {
  conc_wg wg = {0};
  conc_wg_wait(&wg); /* nothing to wait for */
  conc_wg_add(&wg, 2);
  conc_wg_done(&wg);
  UT_ASSERT_EQ_INT(CONC_TIMEOUT, conc_wg_wait_timeout(&wg, 20));
  conc_wg_done(&wg);
  UT_ASSERT_EQ_INT(CONC_OK, conc_wg_wait_timeout(&wg, 0));
}

typedef struct shared {
  conc_mutex mu;
  long value; /* plain: only touched under mu */
  conc_wg *wg;
} shared;

static void add_many(void *arg) {
  shared *s = arg;
  for (int i = 0; i < 1000; ++i) {
    conc_mutex_lock(&s->mu);
    ++s->value;
    conc_mutex_unlock(&s->mu);
  }
  conc_wg_done(s->wg);
}

UT_TEST(mutex_protects_shared_state) {
  make_pool(4);
  conc_wg wg = {0};
  shared s;
  memset(&s, 0, sizeof s);
  s.wg = &wg;
  conc_wg_add(&wg, 16);
  for (int i = 0; i < 16; ++i)
    conc_go(pool, add_many, &s);
  conc_wg_wait(&wg);
  UT_ASSERT_EQ_INT(16000, (int)s.value);
  UT_ASSERT_EQ_INT(1, conc_mutex_trylock(&s.mu));
  UT_ASSERT_EQ_INT(0, conc_mutex_trylock(&s.mu));
  conc_mutex_unlock(&s.mu);
  teardown();
}

/* --- channels ----------------------------------------------------------- */

UT_TEST(buffered_channel_is_fifo_and_bounded) {
  conc_chan *c;
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 3, &c));
  for (int i = 1; i <= 3; ++i)
    UT_ASSERT_EQ_INT(CONC_OK, conc_chan_send(c, &i, 0));
  int x = 4;
  UT_ASSERT_EQ_INT(CONC_WOULD_BLOCK, conc_chan_send(c, &x, 0));
  UT_ASSERT_EQ_INT(CONC_TIMEOUT, conc_chan_send(c, &x, 10));
  UT_ASSERT_EQ_UINT(3, conc_chan_len(c));
  for (int i = 1; i <= 3; ++i) {
    UT_ASSERT_EQ_INT(CONC_OK, conc_chan_recv(c, &x, 0));
    UT_ASSERT_EQ_INT(i, x);
  }
  UT_ASSERT_EQ_INT(CONC_WOULD_BLOCK, conc_chan_recv(c, &x, 0));
  UT_ASSERT_EQ_INT(CONC_TIMEOUT, conc_chan_recv(c, &x, 10));
  conc_chan_destroy(c);
}

UT_TEST(close_delivers_pending_values_then_reports_closed) {
  conc_chan *c;
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 4, &c));
  int v = 7;
  conc_chan_send(c, &v, 0);
  conc_chan_close(c);
  conc_chan_close(c);
  UT_ASSERT_EQ_INT(CONC_CLOSED, conc_chan_send(c, &v, 0));
  int x = 0;
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_recv(c, &x, CONC_FOREVER));
  UT_ASSERT_EQ_INT(7, x);
  UT_ASSERT_EQ_INT(CONC_CLOSED, conc_chan_recv(c, &x, CONC_FOREVER));
  conc_chan_destroy(c);
}

typedef struct pingpong {
  conc_chan *ping, *pong;
  int rounds;
  conc_wg *wg;
} pingpong;

static void ponger(void *arg) {
  pingpong *p = arg;
  int v;
  while (conc_chan_recv(p->ping, &v, CONC_FOREVER) == CONC_OK) {
    ++v;
    conc_chan_send(p->pong, &v, CONC_FOREVER);
  }
  conc_chan_close(p->pong);
  conc_wg_done(p->wg);
}

UT_TEST(unbuffered_channels_hand_off) {
  make_pool(2);
  conc_wg wg = {0};
  pingpong p = {NULL, NULL, 1000, &wg};
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 0, &p.ping));
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 0, &p.pong));
  /* Unbuffered: nobody is receiving, so a send cannot complete. */
  int v = 0;
  UT_ASSERT_EQ_INT(CONC_WOULD_BLOCK, conc_chan_send(p.ping, &v, 0));
  UT_ASSERT_EQ_INT(CONC_TIMEOUT, conc_chan_send(p.ping, &v, 10));
  UT_ASSERT_EQ_UINT(0, conc_chan_len(p.ping)); /* the value was taken back */
  conc_wg_add(&wg, 1);
  conc_go(pool, ponger, &p);
  for (int i = 0; i < 1000; ++i) {
    UT_ASSERT_EQ_INT(CONC_OK, conc_chan_send(p.ping, &v, CONC_FOREVER));
    UT_ASSERT_EQ_INT(CONC_OK, conc_chan_recv(p.pong, &v, CONC_FOREVER));
  }
  UT_ASSERT_EQ_INT(1000, v);
  conc_chan_close(p.ping);
  UT_ASSERT_EQ_INT(CONC_CLOSED, conc_chan_recv(p.pong, &v, CONC_FOREVER));
  conc_wg_wait(&wg);
  conc_chan_destroy(p.ping);
  conc_chan_destroy(p.pong);
  teardown();
}

typedef struct mpmc {
  conc_chan *c;
  int from, count;
  volatile long long *sum;
  conc_wg *wg;
} mpmc;

static void producer(void *arg) {
  mpmc *m = arg;
  for (int i = 0; i < m->count; ++i) {
    int v = m->from + i;
    conc_chan_send(m->c, &v, CONC_FOREVER);
  }
  conc_wg_done(m->wg);
}

static void consumer(void *arg) {
  mpmc *m = arg;
  int v;
  long long local = 0;
  while (conc_chan_recv(m->c, &v, CONC_FOREVER) == CONC_OK)
    local += v;
  os_atomic_add64(m->sum, local);
  conc_wg_done(m->wg);
}

UT_TEST(many_producers_many_consumers) {
  make_pool(8);
  conc_chan *c;
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 8, &c));
  volatile long long sum = 0;
  conc_wg producers = {0}, consumers = {0};
  mpmc p[4], q[4];
  for (int i = 0; i < 4; ++i) {
    p[i] = (mpmc){c, i * 10000, 10000, &sum, &producers};
    q[i] = (mpmc){c, 0, 0, &sum, &consumers};
    conc_wg_add(&producers, 1);
    conc_wg_add(&consumers, 1);
    conc_go(pool, producer, &p[i]);
    conc_go(pool, consumer, &q[i]);
  }
  conc_wg_wait(&producers);
  conc_chan_close(c);
  conc_wg_wait(&consumers);
  long long n = 40000;
  UT_ASSERT(sum == n * (n - 1) / 2);
  conc_chan_destroy(c);
  teardown();
}

/* A group on the stack dies as soon as its wait returns; the last done()
 * must not touch it any more. */
static void done_only(void *arg) { conc_wg_done(arg); }

static void short_lived_wg(void) {
  conc_wg wg;
  memset(&wg, 0, sizeof wg);
  conc_wg_add(&wg, 1);
  conc_go(pool, done_only, &wg);
  conc_wg_wait(&wg);
  memset(&wg, 0xFF, sizeof wg); /* a lock nobody could take */
}

UT_TEST(a_wait_group_may_die_after_its_wait) {
  make_pool(2);
  for (int i = 0; i < 20000; ++i)
    short_lived_wg();
  teardown();
}

/* --- select ------------------------------------------------------------- */

static void delayed_send(void *arg) {
  conc_chan *c = arg;
  os_sleep_ms(20);
  int v = 42;
  conc_chan_send(c, &v, CONC_FOREVER);
}

UT_TEST(select_picks_ready_cases) {
  make_pool(2);
  conc_chan *a, *b, *out;
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 1, &a));
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 1, &b));
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 1, &out));
  int ra = 0, rb = 0, s = 5;
  conc_status st;
  conc_select_case cases[] = {
      {a, 0, &ra}, {b, 0, &rb}, {NULL, 0, NULL}, {out, 1, &s}};
  /* only the send to `out` can proceed */
  UT_ASSERT_EQ_INT(3, conc_select(cases, 4, 0, &st));
  UT_ASSERT_EQ_INT(CONC_OK, st);
  /* now nothing is ready */
  UT_ASSERT_EQ_INT(-1, conc_select(cases, 4, 0, &st));
  UT_ASSERT_EQ_INT(CONC_WOULD_BLOCK, st);
  UT_ASSERT_EQ_INT(-1, conc_select(cases, 4, 15, &st));
  UT_ASSERT_EQ_INT(CONC_TIMEOUT, st);
  /* a value arriving later wakes the select */
  conc_go(pool, delayed_send, b);
  UT_ASSERT_EQ_INT(1, conc_select(cases, 3, CONC_FOREVER, &st));
  UT_ASSERT_EQ_INT(42, rb);
  /* closed channels complete receive cases */
  conc_chan_close(a);
  UT_ASSERT_EQ_INT(0, conc_select(cases, 2, CONC_FOREVER, &st));
  UT_ASSERT_EQ_INT(CONC_CLOSED, st);
  teardown();
  conc_chan_destroy(a);
  conc_chan_destroy(b);
  conc_chan_destroy(out);
}

UT_TEST(select_is_fair) {
  conc_chan *a, *b;
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 64, &a));
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 64, &b));
  for (int i = 0; i < 64; ++i) {
    conc_chan_send(a, &i, 0);
    conc_chan_send(b, &i, 0);
  }
  int v, got[2] = {0, 0};
  conc_status st;
  conc_select_case cases[] = {{a, 0, &v}, {b, 0, &v}};
  for (int i = 0; i < 64; ++i)
    ++got[conc_select(cases, 2, 0, &st)];
  UT_ASSERT(got[0] >= 16 && got[1] >= 16);
  conc_chan_destroy(a);
  conc_chan_destroy(b);
}

static void late_consumer(void *arg) {
  os_sleep_ms(30); /* arrive after the select below is already waiting */
  consumer(arg);
}

UT_TEST(unbuffered_select_send_wakes_for_late_receiver) {
  make_pool(1);
  conc_chan *c;
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 0, &c));
  conc_wg wg = {0};
  volatile long long sum = 0;
  mpmc q = {c, 0, 0, &sum, &wg};
  conc_wg_add(&wg, 1);
  conc_go(pool, late_consumer, &q);
  int v = 11;
  conc_status st = CONC_OK;
  conc_select_case cs[] = {{c, 1, &v}};
  uint64_t t0 = os_ticks_ms();
  UT_ASSERT_EQ_INT(0, conc_select(cs, 1, 2000, &st));
  UT_ASSERT_MSG(os_ticks_ms() - t0 < 1000, "select woke late: %llu ms",
                (unsigned long long)(os_ticks_ms() - t0));
  conc_chan_close(c);
  conc_wg_wait(&wg);
  UT_ASSERT(sum == 11);
  conc_chan_destroy(c);
  teardown();
}

UT_TEST(unbuffered_select_send_meets_waiting_receiver) {
  make_pool(1);
  conc_chan *c;
  UT_ASSERT_EQ_INT(CONC_OK, conc_chan_create(sizeof(int), 0, &c));
  conc_wg wg = {0};
  mpmc q = {c, 0, 0, NULL, &wg};
  volatile long long sum = 0;
  q.sum = &sum;
  conc_wg_add(&wg, 1);
  conc_go(pool, consumer, &q);
  int v = 9;
  conc_status st;
  conc_select_case cs[] = {{c, 1, &v}};
  UT_ASSERT_EQ_INT(0, conc_select(cs, 1, 2000, &st));
  conc_chan_close(c);
  conc_wg_wait(&wg);
  UT_ASSERT(sum == 9);
  conc_chan_destroy(c);
  teardown();
}

/* --- stress ------------------------------------------------------------- */

typedef struct stage {
  conc_chan *in, *out;
  conc_wg *wg;
} stage;

static void doubler(void *arg) {
  stage *s = arg;
  long long v;
  while (conc_chan_recv(s->in, &v, CONC_FOREVER) == CONC_OK) {
    v *= 2;
    conc_chan_send(s->out, &v, CONC_FOREVER);
  }
  conc_chan_close(s->out); /* closing cascades down the pipeline */
  conc_wg_done(s->wg);
}

UT_TEST(pipeline_of_stages) {
  make_pool(6);
  enum { STAGES = 5, N = 20000 };
  conc_chan *ch[STAGES + 1];
  for (int i = 0; i <= STAGES; ++i)
    UT_ASSERT_EQ_INT(CONC_OK,
                     conc_chan_create(sizeof(long long), i % 2 ? 0 : 4, &ch[i]));
  conc_wg wg[STAGES];
  stage st[STAGES];
  memset(wg, 0, sizeof wg);
  for (int i = 0; i < STAGES; ++i) {
    st[i] = (stage){ch[i], ch[i + 1], &wg[i]};
    conc_wg_add(&wg[i], 1);
    conc_go(pool, doubler, &st[i]);
  }
  long long total = 0, v;
  for (long long i = 0; i < N; ++i) {
    conc_chan_send(ch[0], &i, CONC_FOREVER);
    if (i >= 8) { /* keep the pipe moving without deadlocking */
      UT_ASSERT_EQ_INT(CONC_OK, conc_chan_recv(ch[STAGES], &v, CONC_FOREVER));
      total += v;
    }
  }
  conc_chan_close(ch[0]);
  while (conc_chan_recv(ch[STAGES], &v, CONC_FOREVER) == CONC_OK)
    total += v;
  for (int i = 0; i < STAGES; ++i)
    conc_wg_wait(&wg[i]);
  UT_ASSERT(total == 32LL * (long long)N * (N - 1) / 2);
  teardown();
  for (int i = 0; i <= STAGES; ++i)
    conc_chan_destroy(ch[i]);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(rejects_bad_arguments),
      UT_CASE(pool_runs_every_task),
      UT_CASE(default_thread_count_matches_cores),
      UT_CASE(destroy_drains_queued_tasks),
      UT_CASE(tasks_can_wait_for_tasks_they_spawn),
      UT_CASE(in_pool_reports_worker_threads),
      UT_CASE(parallel_for_covers_each_index_once),
      UT_CASE(wait_group_timeout_and_zero_value),
      UT_CASE(mutex_protects_shared_state),
      UT_CASE(buffered_channel_is_fifo_and_bounded),
      UT_CASE(close_delivers_pending_values_then_reports_closed),
      UT_CASE(unbuffered_channels_hand_off),
      UT_CASE(many_producers_many_consumers),
      UT_CASE(a_wait_group_may_die_after_its_wait),
      UT_CASE(select_picks_ready_cases),
      UT_CASE(select_is_fair),
      UT_CASE(unbuffered_select_send_meets_waiting_receiver),
      UT_CASE(unbuffered_select_send_wakes_for_late_receiver),
      UT_CASE(pipeline_of_stages),
  };
  ut_set_teardown(teardown);
  return ut_run("conc", cases, UT_COUNT(cases));
}
