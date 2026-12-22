/*
 * todo - module 8 example: a task list driven by DOM events.
 *
 * The tasks live in C; the page shows them. Handlers are bound to CSS
 * selectors (".task", ".delete", "#add"...), so they serve tasks added
 * later and survive an HTML reload. Hover, press and focus styles come
 * from app.css (:hover, :active, :focus); the list scrolls with the
 * wheel and the keyboard; Tab and Enter work without the mouse. Saving
 * app.css or index.html reloads the page and keeps the tasks.
 *
 *   todo                        open the window
 *   todo --selftest             drive it headless with injected input
 *   todo --screenshot out.ppm   the self-test's last frame, as an image
 */
#include "dom.h"
#include "layout.h"
#include "page.h"
#include "text.h"
#include "ui_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TASKS 512

typedef struct task {
  unsigned id;
  int done;
  char text[80];
} task;

typedef struct todo {
  task tasks[MAX_TASKS];
  size_t n;
  unsigned next_id;
  ui_app *app;
  char status[160];
} todo;

static const char *const k_ideas[] = {
    "Water the plants",      "Reply to Sam",          "Book the train",
    "Fix the bike light",    "Read chapter 4",        "Call the bank",
    "Buy coffee beans",      "Back up the laptop",    "Plan the weekend",
    "Return library books",  "Clean the keyboard",    "Write the report",
    "Order printer paper",   "Renew the passport",    "Try the new recipe",
};
#define N_IDEAS (sizeof k_ideas / sizeof k_ideas[0])

static dom_document *doc_of(todo *t) {
  return ui_document(ui_app_ui(t->app));
}

/* --- the view ------------------------------------------------------------ */

static dom_node *child(dom_document *d, dom_node *parent, const char *tag,
                       const char *cls, const char *text) {
  dom_node *n = NULL, *tn = NULL;
  if (dom_create_element(d, tag, &n) != DOM_OK)
    return NULL;
  if (cls != NULL)
    dom_set_attr(n, "class", cls);
  if (text != NULL && dom_create_text(d, text, strlen(text), &tn) == DOM_OK)
    dom_append(n, tn);
  dom_append(parent, n);
  return n;
}

static void add_view(todo *t, dom_node *list, const task *k) {
  dom_document *d = doc_of(t);
  dom_node *row = child(d, list, "div", k->done ? "task done" : "task", NULL);
  if (row == NULL)
    return;
  char id[16];
  snprintf(id, sizeof id, "%u", k->id);
  dom_set_attr(row, "data-id", id);
  dom_set_attr(row, "tabindex", "0");
  child(d, row, "div", "box", NULL);
  child(d, row, "span", "label", k->text);
  dom_node *del = child(d, row, "button", "delete", "\xC3\x97"); /* x */
  if (del != NULL)
    dom_set_attr(del, "tabindex", "-1");
}

static void show_summary(todo *t) {
  size_t done = 0;
  for (size_t i = 0; i < t->n; ++i)
    done += t->tasks[i].done != 0;
  char buf[64];
  snprintf(buf, sizeof buf, "%zu of %zu done", done, t->n);
  dom_node *s = dom_get_by_id(doc_of(t), "summary");
  if (s != NULL)
    dom_set_text(s, buf, strlen(buf));
}

static void show_status(todo *t, const char *msg) {
  if (msg != t->status)
    snprintf(t->status, sizeof t->status, "%s", msg);
  dom_node *s = dom_get_by_id(doc_of(t), "status");
  if (s != NULL)
    dom_set_text(s, t->status, strlen(t->status));
}

/* Bindings: run at start and after each HTML reload. */
static void bind_list(page *p, dom_node *list, void *ud) {
  (void)p;
  todo *t = ud;
  dom_set_text(list, "", 0);
  for (size_t i = 0; i < t->n; ++i)
    add_view(t, list, &t->tasks[i]);
}

static void bind_summary(page *p, dom_node *el, void *ud) {
  (void)p;
  (void)el;
  show_summary(ud);
}

static void bind_status(page *p, dom_node *el, void *ud) {
  (void)p;
  (void)el;
  show_status(ud, ((todo *)ud)->status);
}

/* --- the model ----------------------------------------------------------- */

static task *find(todo *t, const dom_node *row, size_t *index) {
  size_t len = 0;
  const char *v = row ? dom_attr(row, "data-id", &len) : NULL;
  if (v == NULL)
    return NULL;
  unsigned id = (unsigned)strtoul(v, NULL, 10);
  for (size_t i = 0; i < t->n; ++i)
    if (t->tasks[i].id == id) {
      if (index != NULL)
        *index = i;
      return &t->tasks[i];
    }
  return NULL;
}

static void add_task(todo *t) {
  if (t->n == MAX_TASKS)
    return;
  task *k = &t->tasks[t->n++];
  k->id = ++t->next_id;
  k->done = 0;
  snprintf(k->text, sizeof k->text, "%s", k_ideas[(k->id - 1) % N_IDEAS]);
  dom_node *list = dom_get_by_id(doc_of(t), "list");
  if (list != NULL)
    add_view(t, list, k);
}

/* --- handlers ------------------------------------------------------------ */

static void on_task(ui *u, ui_event *ev, void *ud) {
  (void)u;
  todo *t = ud;
  task *k = find(t, ev->current, NULL);
  if (k == NULL)
    return;
  k->done = !k->done;
  if (k->done)
    dom_add_class(ev->current, "done");
  else
    dom_remove_class(ev->current, "done");
  show_summary(t);
  char msg[128];
  snprintf(msg, sizeof msg, "%s: %s", k->text, k->done ? "done" : "to do");
  show_status(t, msg);
}

static void on_delete(ui *u, ui_event *ev, void *ud) {
  (void)u;
  todo *t = ud;
  dom_node *row = dom_parent(ev->current);
  size_t i;
  task *k = find(t, row, &i);
  if (k == NULL)
    return;
  char msg[128];
  snprintf(msg, sizeof msg, "deleted: %s", k->text);
  memmove(&t->tasks[i], &t->tasks[i + 1], (t->n - i - 1) * sizeof *k);
  --t->n;
  ui_stop_propagation(ev); /* the row is gone: no toggle */
  dom_remove(row);
  show_summary(t);
  show_status(t, msg);
}

static void on_add(ui *u, ui_event *ev, void *ud) {
  (void)u;
  todo *t = ud;
  size_t how_many = dom_get_by_id(doc_of(t), "add10") == ev->current ? 10 : 1;
  for (size_t i = 0; i < how_many; ++i)
    add_task(t);
  show_summary(t);
  char msg[64];
  snprintf(msg, sizeof msg, "added %zu", how_many);
  show_status(t, msg);
}

static void on_clear(ui *u, ui_event *ev, void *ud) {
  (void)u;
  (void)ev;
  todo *t = ud;
  size_t kept = 0, before = t->n;
  for (size_t i = 0; i < t->n; ++i)
    if (!t->tasks[i].done)
      t->tasks[kept++] = t->tasks[i];
  t->n = kept;
  dom_node *list = dom_get_by_id(doc_of(t), "list");
  if (list != NULL)
    bind_list(NULL, list, t);
  show_summary(t);
  char msg[64];
  snprintf(msg, sizeof msg, "cleared %zu", before - kept);
  show_status(t, msg);
}

static void on_scroll(ui *u, ui_event *ev, void *ud) {
  layout_scroll sc;
  char msg[64];
  if (layout_scroll_get(page_layout(ui_page(u)), ev->target, &sc)) {
    snprintf(msg, sizeof msg, "list scrolled to %.0f of %.0f px", sc.y,
             sc.max_y);
    show_status(ud, msg);
  }
}

/* --- setup ---------------------------------------------------------------- */

static int open_app(todo *t, int headless, int w, int h) {
  ui_app_options o = {0};
  o.html_path = "index.html";
  o.title = "todo \xE2\x80\x94 module 8: events, focus, scrolling";
  o.width = w;
  o.height = h;
  o.headless = headless;
  o.hot_reload = !headless;
  ui_status st = ui_app_create(&o, &t->app);
  if (st != UI_OK) {
    fprintf(stderr, "todo: %s (run it from examples/todo)\n",
            ui_status_str(st));
    return 0;
  }
  for (size_t i = 0; i < 6; ++i) {
    task *k = &t->tasks[t->n++];
    k->id = ++t->next_id;
    k->done = i == 1;
    snprintf(k->text, sizeof k->text, "%s", k_ideas[i]);
  }
  snprintf(t->status, sizeof t->status, "ready");
  ui *u = ui_app_ui(t->app);
  page *p = ui_page(u);
  return page_bind(p, "#list", bind_list, t) == PAGE_OK &&
         page_bind(p, "#summary", bind_summary, t) == PAGE_OK &&
         page_bind(p, "#status", bind_status, t) == PAGE_OK &&
         ui_on(u, ".task", UI_EV_CLICK, on_task, t) == UI_OK &&
         ui_on(u, ".delete", UI_EV_CLICK, on_delete, t) == UI_OK &&
         ui_on(u, "#add, #add10", UI_EV_CLICK, on_add, t) == UI_OK &&
         ui_on(u, "#clear", UI_EV_CLICK, on_clear, t) == UI_OK &&
         ui_on(u, "#list", UI_EV_SCROLL, on_scroll, t) == UI_OK;
}

/* --- self test ------------------------------------------------------------ */

enum { SW = 1000, SH = 700 };
static uint8_t g_px[SW * SH * 4];
static int g_fail;

#define CHECK(cond, what)                                                      \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "selftest: FAILED: %s\n", what);                         \
      g_fail = 1;                                                              \
    } else {                                                                   \
      printf("  ok  %s\n", what);                                              \
    }                                                                          \
  } while (0)

static void send(todo *t, plat_event_type type, float x, float y, int key,
                 float wheel) {
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = type;
  e.x = (int32_t)x;
  e.y = (int32_t)y;
  e.key = key;
  e.wheel_y = wheel;
  e.button = PLAT_BUTTON_LEFT;
  ui_app_inject(t->app, &e);
  ui_app_step(t->app, 0);
}

/* The centre of an element in the window (the page scrolls). */
static int centre(todo *t, dom_node *el, float *x, float *y) {
  layout_box_info bi;
  ui *u = ui_app_ui(t->app);
  if (el == NULL || !layout_box(page_layout(ui_page(u)), el, &bi))
    return 0;
  *x = bi.border_box.x + bi.border_box.w / 2;
  *y = bi.border_box.y + bi.border_box.h / 2 - ui_scroll_y(u);
  return 1;
}

static int click_on(todo *t, dom_node *el) {
  float x, y;
  if (!centre(t, el, &x, &y))
    return 0;
  send(t, PLAT_EV_MOUSE_MOVE, x, y, 0, 0);
  send(t, PLAT_EV_MOUSE_DOWN, x, y, 0, 0);
  send(t, PLAT_EV_MOUSE_UP, x, y, 0, 0);
  return 1;
}

static void key(todo *t, int k) {
  send(t, PLAT_EV_KEY_DOWN, 0, 0, k, 0);
  send(t, PLAT_EV_KEY_UP, 0, 0, k, 0);
}

static size_t count_tasks(todo *t) {
  return dom_get_by_class(doc_of(t), "task", NULL, 0);
}

static dom_node *nth_task(todo *t, size_t i) {
  dom_node *rows[MAX_TASKS];
  size_t n = dom_get_by_class(doc_of(t), "task", rows, MAX_TASKS);
  return i < n ? rows[i] : NULL;
}

static uint32_t pixel(int x, int y) {
  const uint8_t *p = &g_px[((size_t)y * SW + (size_t)x) * 4];
  return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}

static float list_scroll(todo *t) {
  layout_scroll sc;
  ui *u = ui_app_ui(t->app);
  dom_node *list = dom_get_by_id(doc_of(t), "list");
  return layout_scroll_get(page_layout(ui_page(u)), list, &sc) ? sc.y : -1;
}

static int write_ppm(const char *path) {
  FILE *f = fopen(path, "wb");
  if (f == NULL)
    return 0;
  int ok = fprintf(f, "P6\n%d %d\n255\n", SW, SH) > 0;
  for (size_t i = 0; ok && i < (size_t)SW * SH; ++i)
    ok = fwrite(&g_px[i * 4], 1, 3, f) == 3;
  return (fclose(f) == 0) && ok;
}

static int selftest(const char *screenshot) {
  static todo t;
  memset(&t, 0, sizeof t);
  text_global_init();
  if (!open_app(&t, 1, SW, SH)) {
    ui_app_destroy(t.app);
    return 1;
  }
  ui_app_step(t.app, 0);
  ui *u = ui_app_ui(t.app);
  dom_document *d = doc_of(&t);
  CHECK(count_tasks(&t) == 6, "six tasks to start with");

  /* hover changes the button colour on screen */
  float ax, ay;
  centre(&t, dom_get_by_id(d, "add"), &ax, &ay);
  /* beside the label, whose width depends on the installed fonts */
  layout_box_info add = {0};
  layout_box(page_layout(ui_page(u)), dom_get_by_id(d, "add"), &add);
  int px = (int)add.border_box.x + 6;
  ui_app_read_pixels(t.app, g_px, sizeof g_px);
  uint32_t before = pixel(px, (int)ay);
  send(&t, PLAT_EV_MOUSE_MOVE, ax, ay, 0, 0);
  ui_app_read_pixels(t.app, g_px, sizeof g_px);
  CHECK(before == 0x2F5BEA && pixel(px, (int)ay) == 0x2448C4,
        ":hover restyles #add");

  click_on(&t, dom_get_by_id(d, "add"));
  CHECK(count_tasks(&t) == 7 && t.n == 7, "click on #add adds a task");

  click_on(&t, nth_task(&t, 0));
  CHECK(t.tasks[0].done && dom_has_class(nth_task(&t, 0), "done"),
        "click on a task ticks it");

  dom_node *dels[MAX_TASKS];
  dom_node *del =
      dom_get_by_class(d, "delete", dels, MAX_TASKS) > 2 ? dels[2] : NULL;
  unsigned gone = t.tasks[2].id;
  click_on(&t, del);
  CHECK(count_tasks(&t) == 6 && t.n == 6 && t.tasks[2].id != gone,
        "click on x deletes that task (and does not tick it)");

  click_on(&t, dom_get_by_id(d, "add10"));
  CHECK(count_tasks(&t) == 16, "#add10 adds ten");

  float lx, ly;
  centre(&t, dom_get_by_id(d, "list"), &lx, &ly);
  send(&t, PLAT_EV_WHEEL, lx, ly, 0, -2);
  CHECK(list_scroll(&t) == 96, "the wheel scrolls the list (2 notches)");
  CHECK(strstr(t.status, "scrolled to 96") != NULL,
        "the list's scroll event updates the status line");

  /* keyboard only: Tab to the first task, Enter ticks it */
  ui_focus(u, NULL);
  key(&t, PLAT_KEY_TAB); /* #add */
  key(&t, PLAT_KEY_TAB); /* #add10 */
  key(&t, PLAT_KEY_TAB); /* #clear */
  key(&t, PLAT_KEY_TAB); /* first task */
  CHECK(ui_focused(u) == nth_task(&t, 0), "Tab reaches the first task");
  int was = t.tasks[0].done;
  key(&t, PLAT_KEY_ENTER);
  CHECK(t.tasks[0].done != was, "Enter ticks the focused task");
  key(&t, PLAT_KEY_PAGE_DOWN);
  CHECK(list_scroll(&t) > 96, "Page Down scrolls the list holding focus");

  click_on(&t, dom_get_by_id(d, "clear"));
  size_t done = 0;
  for (size_t i = 0; i < t.n; ++i)
    done += t.tasks[i].done;
  CHECK(done == 0 && count_tasks(&t) == t.n, "Clear done removes them");

  /* a frame worth looking at: back at the top, some ticked, hovering */
  send(&t, PLAT_EV_WHEEL, lx, ly, 0, 50);
  CHECK(list_scroll(&t) == 0, "the wheel scrolls the list back up");
  click_on(&t, nth_task(&t, 1));
  click_on(&t, nth_task(&t, 3));
  float tx, ty;
  centre(&t, nth_task(&t, 4), &tx, &ty);
  send(&t, PLAT_EV_MOUSE_MOVE, tx, ty, 0, 0);
  ui_app_read_pixels(t.app, g_px, sizeof g_px);
  if (screenshot != NULL)
    CHECK(write_ppm(screenshot), "screenshot written");

  ui_app_stats s;
  ui_app_get_stats(t.app, &s);
  CHECK(s.validation_errors == 0, "no Vulkan validation errors");
  printf("frames drawn: %llu (only when something changed)\n",
         (unsigned long long)s.frames);
  ui_app_destroy(t.app);
  printf(g_fail ? "selftest FAILED\n" : "selftest passed\n");
  return g_fail;
}

/* --- main ------------------------------------------------------------------ */

int main(int argc, char **argv) {
  if (argc >= 2 && strcmp(argv[1], "--selftest") == 0)
    return selftest(NULL);
  if (argc >= 3 && strcmp(argv[1], "--screenshot") == 0)
    return selftest(argv[2]);
  static todo t;
  if (!open_app(&t, 0, 1000, 700)) {
    ui_app_destroy(t.app);
    return 1;
  }
  printf("todo: watching %s for saves\n", page_folder(ui_page(ui_app_ui(t.app))));
  ui_status st = ui_app_run(t.app);
  ui_app_stats s;
  ui_app_get_stats(t.app, &s);
  printf("frames: %llu, reloads: %u, validation errors: %u\n",
         (unsigned long long)s.frames, s.reloads, s.validation_errors);
  ui_app_destroy(t.app);
  return st == UI_OK ? 0 : 1;
}
