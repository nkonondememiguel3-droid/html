/*
 * conc_pages - concurrency example: lay out many HTML pages, first one
 * after another, then with a Go-style pipeline on a thread pool:
 *
 *   main --jobs--> N workers --results--> main
 *
 * Main feeds jobs and collects results in one select loop, so every pool
 * thread is a worker (a blocking producer task would occupy a thread).
 *
 * Each page gets its own document, style engine and layout engine, so the
 * workers share nothing but the channels. The program checks that both
 * runs produce the same page heights and reports the speed-up.
 *
 *   conc_pages [--pages N] [--threads T] [--cards C]
 */
#include "conc.h"
#include "dom.h"
#include "layout.h"
#include "style.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

static const char k_css[] =
    "body { margin: 0; font-size: 14px; font-family: sans-serif }\n"
    "header { display: flex; justify-content: space-between; padding: 12px;"
    "  background: #111827; color: white }\n"
    ".grid { display: flex; flex-wrap: wrap; gap: 12px; padding: 16px }\n"
    ".card { flex: 1 1 220px; padding: 12px; border: 1px solid #e5e7eb;"
    "  border-radius: 8px }\n"
    ".card h2 { font-size: 16px; margin: 0 0 6px }\n"
    ".card p { margin: 0; line-height: 1.4 }\n";

static double now_ms(void) {
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* Page `index` has a different number of cards and words, so the work
 * per page varies the way real documents do. */
static char *make_page(int index, int cards, size_t *len) {
  int n = cards / 2 + (index * 7919) % (cards + 1);
  size_t cap = 256 + (size_t)n * 420;
  char *html = malloc(cap);
  if (html == NULL)
    return NULL;
  size_t at = (size_t)snprintf(html, cap,
                               "<header><b>Page %d</b><span>%d cards</span>"
                               "</header><div class=grid>",
                               index, n);
  for (int i = 0; i < n; ++i) {
    int words = 8 + (index + i * 13) % 40;
    at += (size_t)snprintf(html + at, cap - at,
                           "<div class=card><h2>Card %d</h2><p>", i);
    for (int w = 0; w < words && at + 16 < cap; ++w)
      at += (size_t)snprintf(html + at, cap - at, "%s ",
                             (w % 3) ? "lorem" : "ipsum");
    at += (size_t)snprintf(html + at, cap - at, "</p></div>");
  }
  at += (size_t)snprintf(html + at, cap - at, "</div>");
  *len = at;
  return html;
}

/* Parse, style and lay out one page; returns its height or -1. */
static float lay_out_page(int index, int cards) {
  size_t len = 0;
  char *html = make_page(index, cards, &len);
  if (html == NULL)
    return -1;
  float height = -1;
  dom_document *doc = NULL;
  style_engine *st = NULL;
  layout_engine *lay = NULL;
  if (dom_parse(html, len, &doc) == DOM_OK &&
      style_engine_create(doc, &st) == STYLE_OK &&
      layout_create(doc, st, &lay) == LAYOUT_OK &&
      style_add_sheet(st, "page.css", k_css, sizeof k_css - 1, NULL) ==
          STYLE_OK) {
    int width = 900 + (index % 5) * 100;
    style_set_viewport(st, (float)width, 800);
    style_compute(st, NULL);
    layout_run(lay, (float)width, 800, 0, NULL);
    height = layout_document_height(lay);
  }
  layout_destroy(lay);
  style_engine_destroy(st);
  dom_destroy(doc);
  free(html);
  return height;
}

/* --- the pipeline ------------------------------------------------------- */

typedef struct result {
  int index;
  float height;
} result;

typedef struct shared {
  conc_chan *jobs;    /* int: page index */
  conc_chan *results; /* result */
  int pages, cards;
  conc_wg workers;
} shared;

static void worker(void *arg) {
  shared *s = arg;
  int index;
  while (conc_chan_recv(s->jobs, &index, CONC_FOREVER) == CONC_OK) {
    result r = {index, lay_out_page(index, s->cards)};
    conc_chan_send(s->results, &r, CONC_FOREVER);
  }
  conc_wg_done(&s->workers);
}

/* parallel_for: compare the two runs in chunks across the pool. */
typedef struct compare {
  const float *a, *b;
  volatile LONG mismatches;
} compare;

static void compare_range(size_t begin, size_t end, void *arg) {
  compare *c = arg;
  LONG bad = 0;
  for (size_t i = begin; i < end; ++i)
    bad += c->a[i] != c->b[i] || c->a[i] < 0;
  InterlockedAdd(&c->mismatches, bad);
}

static int arg_int(int argc, char **argv, const char *name, int fallback) {
  for (int i = 1; i + 1 < argc; ++i)
    if (strcmp(argv[i], name) == 0)
      return atoi(argv[i + 1]);
  return fallback;
}

int main(int argc, char **argv) {
  int pages = arg_int(argc, argv, "--pages", 400);
  int threads = arg_int(argc, argv, "--threads", 0);
  int cards = arg_int(argc, argv, "--cards", 40);
  if (pages < 1 || threads < 0 || cards < 1) {
    fprintf(stderr, "usage: conc_pages [--pages N] [--threads T] "
                    "[--cards C]\n");
    return 2;
  }
  float *serial = calloc((size_t)pages, sizeof *serial);
  float *parallel = calloc((size_t)pages, sizeof *parallel);
  if (serial == NULL || parallel == NULL) {
    free(serial);
    free(parallel);
    return 1;
  }

  printf("%d pages, up to %d cards each\n", pages, cards + cards / 2);
  double t0 = now_ms();
  for (int i = 0; i < pages; ++i)
    serial[i] = lay_out_page(i, cards);
  double serial_ms = now_ms() - t0;
  printf("  one after another  %8.1f ms\n", serial_ms);

  conc_pool *pool = NULL;
  shared s;
  memset(&s, 0, sizeof s);
  s.pages = pages;
  s.cards = cards;
  int rc = 1;
  if (conc_pool_create((unsigned)threads, &pool) != CONC_OK ||
      conc_chan_create(sizeof(int), 16, &s.jobs) != CONC_OK ||
      conc_chan_create(sizeof(result), 16, &s.results) != CONC_OK) {
    fprintf(stderr, "conc_pages: cannot start the pool\n");
    goto done;
  }
  unsigned nworkers = conc_pool_threads(pool);

  t0 = now_ms();
  for (unsigned i = 0; i < nworkers; ++i) {
    conc_wg_add(&s.workers, 1);
    conc_go(pool, worker, &s);
  }

  /* One loop sends the next job or takes a finished result, whichever
   * is ready; a NULL channel disables the send case once all jobs are
   * out. The timeout prints progress when nothing happens for 100 ms. */
  int sent = 0, received = 0;
  result r;
  conc_select_case cases[] = {{s.jobs, 1, &sent}, {s.results, 0, &r}};
  while (received < pages) {
    conc_status st;
    int which = conc_select(cases, 2, 100, &st);
    if (which == 0 && ++sent == pages) {
      cases[0].chan = NULL;
      conc_chan_close(s.jobs); /* workers stop when it drains */
    } else if (which == 1) {
      parallel[r.index] = r.height;
      ++received;
    } else if (which < 0) {
      printf("  ... %d/%d pages\n", received, pages);
    }
  }
  conc_wg_wait(&s.workers);
  double parallel_ms = now_ms() - t0;
  printf("  pipeline, %2u workers %6.1f ms  (%.1fx)\n", nworkers, parallel_ms,
         serial_ms / (parallel_ms > 0 ? parallel_ms : 1));

  compare cmp = {serial, parallel, 0};
  conc_parallel_for(pool, (size_t)pages, 0, compare_range, &cmp);
  int mismatches = (int)cmp.mismatches;
  printf("  %d pages received, %d differ from the serial run\n", received,
         mismatches);
  rc = (received == pages && mismatches == 0) ? 0 : 1;

done:
  conc_pool_destroy(pool);
  conc_chan_destroy(s.jobs);
  conc_chan_destroy(s.results);
  free(serial);
  free(parallel);
  return rc;
}
