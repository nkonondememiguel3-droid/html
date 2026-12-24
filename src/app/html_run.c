/*
 * html_run.c - see html_run.h.
 */
#include "html_run.h"

#include "bind.h"
#include "ui_app_internal.h"
#include "ui_mem.h"
#include "ui_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_SETTLE_MS 300
#define PROBLEM_ROOM 4000

struct html_running {
  const html_run_options *o;
  ui_app *app;
  binder *b;
  char problems[PROBLEM_ROOM]; /* of the page, a line each */
  char *title, *text;          /* html_run_say */
  int changed;                 /* what is shown over the page */
  int started;                 /* HTML_START has run */
};

/* --- mistakes ---------------------------------------------------------------- */

static void on_log(const char *file, unsigned line, unsigned col,
                   const char *message, void *ud) {
  html_running *r = ud;
  char at[320];
  if (line > 0)
    snprintf(at, sizeof at, "%s:%u:%u: ", file ? file : "", line, col);
  else
    snprintf(at, sizeof at, "%s: ", file ? file : "");
  fprintf(stderr, "%s%s\n", at, message);
  size_t n = strlen(r->problems);
  if (r->o->developing && n + strlen(at) + strlen(message) + 2 < PROBLEM_ROOM)
    snprintf(r->problems + n, PROBLEM_ROOM - n, "%s%s\n", at, message);
  r->changed = 1;
}

/* A file is read again: its mistakes may be gone. */
static void on_saved(const char *path, void *ud) {
  html_running *r = ud;
  if (r->problems[0])
    r->changed = 1;
  r->problems[0] = '\0';
  if (r->o->saved != NULL)
    r->o->saved(r->o->userdata, path);
}

static dom_node *element(dom_document *doc, dom_node *parent, const char *tag,
                         const char *style, const char *text) {
  dom_node *n = NULL;
  if (dom_create_element(doc, tag, &n) != DOM_OK)
    return NULL;
  dom_set_attr(n, "style", style);
  if (text != NULL)
    dom_set_text(n, text, strlen(text));
  dom_append(parent, n);
  return n;
}

/* The mistakes over the page, at its bottom. */
static void show_over(html_running *r) {
  dom_document *doc = ui_document(ui_app_ui(r->app));
  dom_node *body = dom_body(doc), *old = dom_get_by_id(doc, "html-says");
  r->changed = 0;
  if (old != NULL)
    dom_remove(old);
  if (body == NULL || (r->text == NULL && r->problems[0] == '\0'))
    return;
  dom_node *box = element(
      doc, body, "aside",
      "position:fixed;left:12px;right:12px;bottom:12px;top:auto;width:auto;"
      "max-height:60%;overflow:auto;box-sizing:border-box;margin:0;"
      "padding:14px 18px;border:0;border-left:5px solid #ff5f56;"
      "border-radius:8px;background:#1f2329;color:#e8eaed;"
      "font:13px/1.5 monospace;text-align:left;opacity:1;"
      "box-shadow:0 8px 30px rgba(0,0,0,.45);z-index:2147483647",
      NULL);
  if (box == NULL)
    return;
  dom_set_attr(box, "id", "html-says");
  element(doc, box, "b",
          "display:block;color:#ff8a80;font:bold 14px sans-serif;"
          "margin-bottom:6px",
          r->text != NULL ? r->title : "The page has mistakes");
  element(doc, box, "div", "white-space:pre-wrap;color:#e8eaed",
          r->text != NULL ? r->text : r->problems);
}

void html_run_say(html_running *r, const char *title, const char *text) {
  if (text == NULL && r->text == NULL)
    return;
  ui_mem_free(r->title);
  ui_mem_free(r->text);
  r->title = ui_mem_strdup(title);
  r->text = ui_mem_strdup(text);
  r->changed = 1;
  ui_app_invalidate(r->app);
}

/* --- running ------------------------------------------------------------------- */

static void on_turn(void *ud) {
  html_running *r = ud;
  if (r->o->turn != NULL)
    r->o->turn(r->o->userdata, r);
  bind_turn(r->b);
  dom_node *body = dom_body(ui_document(ui_app_ui(r->app)));
  int gone = r->o->developing && body != NULL &&
             (r->text != NULL || r->problems[0]) &&
             dom_get_by_id(ui_document(ui_app_ui(r->app)), "html-says") == NULL;
  if (r->o->developing && (r->changed || gone)) {
    show_over(r);
    ui_app_invalidate(r->app);
  }
}

int html_run_swap(html_running *r, html_module *module) {
  if (!bind_can_swap(r->b))
    return 0;
  if (module != NULL)
    module->api = bind_api();
  r->problems[0] = '\0';
  r->changed = 1;
  bind_set_module(r->b, module);
  if (module != NULL && !r->started) {
    r->started = 1;
    bind_start(r->b);
  }
  return 1;
}

void html_run_wake(html_running *r) { ui_app__wake(r->app); }

/* Steps for a while, or until the application quits; saves the last frame. */
static int take_screenshot(html_running *r) {
  int32_t w, h;
  int settle = r->o->settle_ms > 0 ? r->o->settle_ms : DEFAULT_SETTLE_MS;
  for (uint64_t start = os_ticks_ms();
       os_ticks_ms() - start < (uint64_t)settle && !bind_closed(r->b);
       os_sleep_ms(5)) {
    ui_app_invalidate(r->app);
    if (!ui_app_step(r->app, 0))
      return 1;
  }
  ui_app_size(r->app, &w, &h);
  size_t size = (size_t)w * (size_t)h * 4;
  uint8_t *px = ui_mem_malloc(size);
  FILE *f = px != NULL && ui_app_read_pixels(r->app, px, size) == UI_OK
                ? fopen(r->o->screenshot, "wb")
                : NULL;
  if (f == NULL) {
    fprintf(stderr, "%s cannot be written\n", r->o->screenshot);
    ui_mem_free(px);
    return 1;
  }
  fprintf(f, "P6\n%d %d\n255\n", (int)w, (int)h);
  for (size_t i = 0; i < size; i += 4)
    fwrite(px + i, 1, 3, f);
  ui_mem_free(px);
  return fclose(f) != 0;
}

void html_run_arguments(html_run_options *o, int argc, char **argv) {
  if (argc >= 2 && strcmp(argv[0], "--screenshot") == 0) {
    o->screenshot = argv[1];
    o->width = argc >= 4 ? atoi(argv[2]) : 0;
    o->height = argc >= 4 ? atoi(argv[3]) : 0;
    o->settle_ms = argc >= 5 ? atoi(argv[4]) : 0;
    argc = 0;
  }
  o->argc = argc;
  o->argv = argv;
}

int html_run(const html_run_options *o) {
  html_running r;
  memset(&r, 0, sizeof r);
  r.o = o;
  ui_app_options ao = {0};
  ao.html_path = o->page;
  ao.title = "html";
  ao.width = o->width;
  ao.height = o->height;
  ao.headless = o->screenshot != NULL;
  ao.hot_reload = o->developing;
  ao.log = on_log;
  ao.log_userdata = &r;
  ui_status st = ui_app_create(&ao, &r.app);
  if (st != UI_OK) {
    fprintf(stderr, "%s: %s\n", o->page, ui_status_str(st));
    return 1;
  }
  if (o->module != NULL)
    o->module->api = bind_api();
  bind_set_arguments(o->argc, o->argv);
  r.b = bind_create(r.app, o->module, on_log, &r);
  int rc = 1;
  if (r.b != NULL) {
    ui_app__set_turn(r.app, on_turn, &r);
    ui_app__set_saved(r.app, on_saved, &r);
    r.started = o->module != NULL;
    bind_start(r.b);
    rc = o->screenshot != NULL ? take_screenshot(&r)
                               : ui_app_run(r.app) != UI_OK;
  }
  ui_app__set_turn(r.app, NULL, NULL);
  ui_app__set_saved(r.app, NULL, NULL);
  bind_destroy(r.b);
  ui_app_destroy(r.app);
  ui_mem_free(r.title);
  ui_mem_free(r.text);
  return rc;
}
