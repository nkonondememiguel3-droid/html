/*
 * html_api.c - the functions of html.h. An application calls them through
 * the table html__module.api, so its code needs no linking with the library.
 */
#include "bind_internal.h"

#include "ui_app_internal.h"
#include "ui_mem.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct timer {
  uint64_t due;
  char action[64]; /* "": only bind_turn */
} timer;

typedef struct probe {
  char *path;
  void (*fn)(const char *path, html_media m);
} probe;

struct api_state {
  /* timers; the thread sleeps until the first and wakes the window */
  os_lock lock;
  os_cond cond;
  os_thread thread;
  int started, stop;
  timer *timers;
  size_t ntimers, captimers;
  uint64_t woken; /* the time that the window was last woken for */
  /* files to look up, the first is in `player` */
  probe *probes;
  size_t nprobes, capprobes;
  dom_node *player;
  /* the file dialog */
  void (*picked)(const char *path, int nth);
  int picking;
};

static binder *the; /* the page of this process */
static int the_argc;
static char **the_argv;

/* --- small ones ------------------------------------------------------------------ */

static double f_arg(void) { return the ? the->arg : 0; }
static const char *f_arg_text(void) { return the ? the->arg_text : ""; }
static int f_row(void) { return the ? the->row : -1; }
static void f_pass(void) {
  if (the != NULL)
    the->passed = 1;
}

/* A name used from C; it is made if it is new and `create`. */
static ref look_up(const char *name, int create) {
  ref r = {0};
  if (the == NULL)
    return r;
  r = bind_resolve(the, name, NULL);
  if (r.kind == REF_NONE && create && strchr(name, '.') == NULL &&
      bind_var(the, name, 1) >= 0)
    r = bind_resolve(the, name, NULL);
  return r;
}

static double f_number(const char *name) {
  ref r = look_up(name, 0);
  datum v = {0};
  if (r.kind != REF_NONE)
    v = bind_get(the, &r, -1);
  return bind_number(&v);
}

static const char *f_text(const char *name) {
  static char room[64];
  ref r = look_up(name, 0);
  datum v = {0};
  if (r.kind != REF_NONE)
    v = bind_get(the, &r, -1);
  return bind_text(&v, room, sizeof room);
}

static void f_set_number(const char *name, double x) {
  ref r = look_up(name, 1);
  if (r.kind != REF_NONE)
    bind_set_number(the, &r, -1, x);
}

static void f_set_text(const char *name, const char *s) {
  ref r = look_up(name, 1);
  if (r.kind != REF_NONE)
    bind_set_text(the, &r, -1, s ? s : "");
}

static void f_flash(const char *id, const char *format, ...) {
  char text[512];
  va_list ap;
  va_start(ap, format);
  vsnprintf(text, sizeof text, format, ap);
  va_end(ap);
  dom_node *el = the ? dom_get_by_id(ui_document(the->ui), id) : NULL;
  if (el != NULL)
    bind_renew(the, el, text);
}

static void f_show(const char *id, int on) {
  dom_node *el = the ? dom_get_by_id(ui_document(the->ui), id) : NULL;
  if (el != NULL && on)
    popup_open(the->ui, el, NULL, 1);
  else if (el != NULL)
    popup_close(the->ui, el);
  if (the != NULL)
    the->stale = 1;
}

static void f_quit(void) {
  if (the != NULL)
    bind_run(the, "window.close", "", 0, -1);
}
static ui_app *f_app(void) { return the ? the->app : NULL; }

/* One of eight strings that take turns. */
static char *room_for(size_t *size) {
  static char rooms[8][256];
  static int next;
  next = (next + 1) % 8;
  *size = sizeof rooms[0];
  return rooms[next];
}

static const char *f_clock(double seconds) {
  size_t size;
  char *s = room_for(&size);
  bind_clock(seconds, s, size);
  return s;
}

static const char *f_name(const char *path) {
  size_t size;
  char *s = room_for(&size);
  return bind_file_name(path, s, size);
}

static int f_contains(const char *text, const char *part) {
  size_t n = strlen(part);
  if (n == 0)
    return 1;
  for (; *text; ++text)
    if (os_strnicmp(text, part, n) == 0)
      return 1;
  return 0;
}

static void f_copy(char *out, size_t size, const char *text) {
  bind_copy_text(out, size, text ? text : "");
}

/* --- timers -------------------------------------------------------------------------- */

static OS_THREAD_FN(timer_thread, arg) {
  binder *b = arg;
  struct api_state *a = b->api;
  os_lock_acquire(&a->lock);
  while (!a->stop) {
    uint64_t now = os_ticks_ms(), first = UINT64_MAX;
    for (size_t i = 0; i < a->ntimers; ++i)
      if (a->timers[i].due < first)
        first = a->timers[i].due;
    if (first <= now && first != a->woken) {
      a->woken = first; /* once: the window takes the timer off itself */
      ui_app__wake(b->app);
      continue;
    }
    os_cond_wait(&a->cond, &a->lock,
                 first == UINT64_MAX || first <= now ? OS_FOREVER
                                                     : (uint32_t)(first - now));
  }
  os_lock_release(&a->lock);
  return 0;
}

static void add_timer(binder *b, int ms, const char *action) {
  struct api_state *a = b->api;
  timer t = {os_ticks_ms() + (uint64_t)(ms > 0 ? ms : 0), ""};
  bind_copy_text(t.action, sizeof t.action, action);
  os_lock_acquire(&a->lock);
  if (!a->started)
    a->started = os_thread_start(&a->thread, timer_thread, b);
  if (bind_grow((void **)&a->timers, &a->captimers, a->ntimers + 1,
                sizeof *a->timers))
    a->timers[a->ntimers++] = t;
  a->woken = 0;
  os_cond_signal(&a->cond);
  os_lock_release(&a->lock);
}

static void f_after(int ms, const char *action) {
  if (the != NULL)
    add_timer(the, ms, action);
}

void api_wake_in(binder *b, int ms) { add_timer(b, ms, ""); }

/* Takes the first timer that is due. */
static int take_timer(struct api_state *a, uint64_t now, timer *out) {
  size_t best = SIZE_MAX;
  os_lock_acquire(&a->lock);
  for (size_t i = 0; i < a->ntimers; ++i)
    if (a->timers[i].due <= now &&
        (best == SIZE_MAX || a->timers[i].due < a->timers[best].due))
      best = i;
  if (best != SIZE_MAX) {
    *out = a->timers[best];
    memmove(&a->timers[best], &a->timers[best + 1],
            (a->ntimers - best - 1) * sizeof *a->timers);
    --a->ntimers;
    a->woken = 0;
  }
  os_cond_signal(&a->cond);
  os_lock_release(&a->lock);
  return best != SIZE_MAX;
}

void api_turn(binder *b) {
  uint64_t now = os_ticks_ms(); /* (one set meanwhile waits a turn) */
  timer t;
  while (take_timer(b->api, now, &t))
    if (t.action[0]) {
      char name[64];
      const char *arg = strchr(t.action, ' ');
      size_t n = arg != NULL ? (size_t)(arg - t.action) : strlen(t.action);
      memcpy(name, t.action, n);
      name[n] = '\0';
      bind_run(b, name, arg != NULL ? arg + 1 : "", 0, -1);
    }
}

/* --- audio and video --------------------------------------------------------------------- */

static html_media media_from(const ui_media_state *s) {
  html_media m;
  m.ready = s->ready;
  m.error = s->error;
  m.playing = s->playing;
  m.has_video = s->has_video;
  m.title = s->title ? s->title : "";
  m.artist = s->artist ? s->artist : "";
  m.duration = s->duration;
  m.time = s->time;
  return m;
}

static html_media f_media(const char *id) {
  ui_media_state s;
  dom_node *el = the ? bind_media_element(the, id) : NULL;
  if (el == NULL || ui_media_get(the->ui, el, &s) != UI_OK)
    memset(&s, 0, sizeof s);
  return media_from(&s);
}

/* Carried out once the page shows the data: src may just be changing. */
static void command(const char *id, int seek, int on, double at) {
  if (the == NULL ||
      !bind_grow((void **)&the->commands, &the->capcommands,
                 the->ncommands + 1, sizeof *the->commands))
    return;
  media_command *c = &the->commands[the->ncommands++];
  bind_copy_text(c->id, sizeof c->id, id);
  c->seek = seek;
  c->on = on;
  c->at = at;
  the->stale = 1;
}
static void f_play(const char *id, int on) { command(id, 0, on, 0); }
static void f_seek(const char *id, double at) { command(id, 1, 0, at); }

/* Starts looking up the first of the files; those that cannot be tried at
 * all are done at once. */
static void probe_first(binder *b) {
  struct api_state *a = b->api;
  while (a->nprobes > 0) {
    if (a->player == NULL &&
        dom_create_element(ui_document(b->ui), "audio", &a->player) != DOM_OK)
      return;
    ui_media_state s;
    dom_set_attr(a->player, "src", a->probes[0].path);
    if (ui_media_get(b->ui, a->player, &s) == UI_OK)
      return;
    probe p = a->probes[0];
    memmove(a->probes, a->probes + 1, --a->nprobes * sizeof *a->probes);
    memset(&s, 0, sizeof s);
    s.error = "it cannot be opened";
    ++b->running;
    p.fn(p.path, media_from(&s));
    --b->running;
    b->stale = 1;
    ui_mem_free(p.path);
  }
  if (a->player != NULL) {
    dom_node *gone = a->player;
    a->player = NULL;
    dom_remove(gone);
  }
}

int api_probe_event(binder *b, const ui_event *ev) {
  struct api_state *a = b->api;
  ui_media_state s;
  if (a->player == NULL || ev->target != a->player)
    return 0;
  if (a->nprobes == 0 || ui_media_get(b->ui, a->player, &s) != UI_OK)
    return 1;
  probe p = a->probes[0];
  memmove(a->probes, a->probes + 1, --a->nprobes * sizeof *a->probes);
  ++b->running;
  p.fn(p.path, media_from(&s));
  --b->running;
  ui_mem_free(p.path);
  probe_first(b);
  return 1;
}

static void f_probe(const char *path, void (*fn)(const char *, html_media)) {
  if (the == NULL)
    return;
  struct api_state *a = the->api;
  probe p = {ui_mem_strdup(path), fn};
  if (p.path == NULL || !bind_grow((void **)&a->probes, &a->capprobes,
                                   a->nprobes + 1, sizeof *a->probes)) {
    ui_mem_free(p.path);
    return;
  }
  a->probes[a->nprobes++] = p;
  if (a->nprobes == 1 && a->player == NULL)
    probe_first(the);
}

/* --- files ----------------------------------------------------------------------------------- */

/* Is the file's ending one of "mp3 flac"? */
static int has_type(const char *name, const char *types) {
  const char *dot = strrchr(name, '.');
  if (types[strspn(types, " ")] == '\0')
    return 1;
  size_t n = dot != NULL ? strlen(dot + 1) : 0;
  while (n > 0 && *types) {
    types += strspn(types, " ");
    size_t len = strcspn(types, " ");
    if (len == n && os_strnicmp(types, dot + 1, n) == 0)
      return 1;
    types += len;
  }
  return 0;
}

static void on_picked(ui_app *app, const char *const *paths, size_t count,
                      void *ud) {
  (void)app, (void)ud;
  if (the == NULL)
    return;
  the->api->picking = 0;
  ++the->running;
  for (size_t i = 0; i < count; ++i)
    the->api->picked(paths[i], (int)i);
  --the->running;
  the->stale = 1;
}

static void f_pick_files(const char *title, const char *types,
                         void (*fn)(const char *, int)) {
  char patterns[1024] = "";
  size_t o = 0;
  if (the == NULL)
    return;
  while (*(types += strspn(types, " "))) {
    size_t n = strcspn(types, " ");
    if (o + n + 4 < sizeof patterns)
      o += (size_t)snprintf(patterns + o, sizeof patterns - o, "%s*.%.*s",
                            o ? ";" : "", (int)n, types);
    types += n;
  }
  plat_file_filter f[2] = {{title, patterns}, {"All files", "*"}};
  if (ui_app_pick_files(the->app, title, o ? f : f + 1, o ? 2 : 1, 1,
                        on_picked, NULL) == UI_OK) {
    the->api->picked = fn;
    the->api->picking = 1;
  }
}

typedef struct names {
  const char *types;
  char **v;
  size_t n, cap;
} names;

static void on_name(const char *name, int is_folder, void *ud) {
  names *l = ud;
  if (is_folder || name[0] == '.' || !has_type(name, l->types) ||
      !bind_grow((void **)&l->v, &l->cap, l->n + 1, sizeof *l->v))
    return;
  l->v[l->n] = ui_mem_strdup(name);
  l->n += l->v[l->n] != NULL;
}

static int by_name(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

static int is_absolute(const char *path) {
  return path[0] == '/' || path[0] == '\\' ||
         (path[0] != '\0' && path[1] == ':');
}

static void f_folder(const char *folder, const char *types,
                     void (*fn)(const char *, int)) {
  char path[OS_PATH_MAX];
  names l = {types, NULL, 0, 0};
  if (the == NULL)
    return;
  if (is_absolute(folder))
    bind_copy_text(path, sizeof path, folder);
  else
    snprintf(path, sizeof path, "%s/%s", page_folder(ui_page(the->ui)),
             folder);
  os_list_folder(path, on_name, &l);
  if (l.n > 1)
    qsort(l.v, l.n, sizeof *l.v, by_name);
  for (size_t i = 0; i < l.n; ++i) {
    snprintf(path, sizeof path, "%s/%s", folder, l.v[i]);
    fn(path, (int)i);
    ui_mem_free(l.v[i]);
  }
  ui_mem_free(l.v);
}

static void f_each_argument(void (*fn)(const char *, int)) {
  for (int i = 0; i < the_argc; ++i) {
#ifdef _WIN32
    char full[OS_PATH_MAX];
    fn(_fullpath(full, the_argv[i], sizeof full) ? full : the_argv[i], i);
#else
    char *full = realpath(the_argv[i], NULL);
    fn(full != NULL ? full : the_argv[i], i);
    free(full);
#endif
  }
}

/* --- the table ----------------------------------------------------------------------------------- */

static const html_api k_api = {
    f_arg,     f_arg_text,   f_row,    f_pass,          f_number, f_text,
    f_set_number, f_set_text, f_flash, f_show, f_after, f_quit,   f_app,
    f_media,   f_play,       f_seek,   f_probe,         f_pick_files,
    f_folder,  f_each_argument, f_clock, f_name,        f_contains, f_copy};

const html_api *bind_api(void) { return &k_api; }

void bind_set_arguments(int argc, char **argv) {
  the_argc = argc;
  the_argv = argv;
}

int api_create(binder *b) {
  b->api = ui_mem_calloc(1, sizeof *b->api);
  if (b->api == NULL)
    return 0;
  os_lock_init(&b->api->lock);
  os_cond_init(&b->api->cond);
  the = b;
  return 1;
}

static void drop_probes(struct api_state *a) {
  for (size_t i = 0; i < a->nprobes; ++i)
    ui_mem_free(a->probes[i].path);
  a->nprobes = 0;
}

void api_destroy(binder *b) {
  struct api_state *a = b->api;
  if (a->started) {
    os_lock_acquire(&a->lock);
    a->stop = 1;
    os_cond_signal(&a->cond);
    os_lock_release(&a->lock);
    os_thread_join(a->thread);
  }
  os_lock_destroy(&a->lock);
  os_cond_destroy(&a->cond);
  if (a->player != NULL)
    dom_remove(a->player);
  drop_probes(a);
  ui_mem_free(a->probes);
  ui_mem_free(a->timers);
  ui_mem_free(a);
  b->api = NULL;
  if (the == b)
    the = NULL;
}

/* The document has been replaced: what was being looked up starts again. */
void api_page_gone(binder *b) {
  b->api->player = NULL;
  probe_first(b);
}

void api_forget(binder *b, const dom_node *el) {
  if (b->api->player == el)
    b->api->player = NULL;
}

int api_busy(const binder *b) { return b->api->nprobes > 0 || b->api->picking; }
