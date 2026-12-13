/*
 * hello_world_app - an HTML page and its CSS as a desktop application.
 *
 *   hello_world_app                     index.html in a window, reloaded
 *                                       whenever you save the HTML or CSS
 *   hello_world_app --selftest          render it offscreen and check it
 *   hello_world_app --screenshot f.ppm  the same, saving the frame
 *
 * Paths are relative to the working directory: run it from this folder
 * (./scripts/run-example.ps1 hello_world_app does).
 */
#include "ui_app.h"

#include <stdio.h>
#include <string.h>

/* The text of the page's <title>, or NULL; free it with dom_free. */
static char *page_title(dom_document *doc) {
  for (dom_node *n = dom_first_child(dom_head(doc)); n != NULL;
       n = dom_next_sibling(n)) {
    size_t len;
    const char *tag = dom_tag(n, &len);
    if (tag != NULL && len == 5 && memcmp(tag, "title", 5) == 0) {
      char *text = NULL;
      size_t text_len;
      return dom_text_content(n, &text, &text_len) == DOM_OK ? text : NULL;
    }
  }
  return NULL;
}

/* Puts the page's <title> on the window (there is none when headless). */
static void show_title(ui_app *app, dom_document *doc) {
  plat_window *window = ui_app_window(app);
  char *title = page_title(doc);
  if (window != NULL && title != NULL)
    plat_window_set_title(window, title);
  dom_free(title);
}

/* Hot reload loaded a new document: its <title> may have changed. */
static void on_reload(page *pg, void *userdata) {
  ui_app *app = *(ui_app **)userdata;
  if (app != NULL)
    show_title(app, page_document(pg));
}

static int selftest(ui_app *app, const char *screenshot);

int main(int argc, char **argv) {
  int test = argc >= 2 && strcmp(argv[1], "--selftest") == 0;
  const char *shot =
      argc >= 3 && strcmp(argv[1], "--screenshot") == 0 ? argv[2] : NULL;
  int headless = test || shot != NULL;

  static ui_app *app; /* static: on_reload reads it */
  ui_app_options o = {0};
  o.html_path = "index.html";
  o.title = "hello world"; /* until the page's <title> replaces it */
  o.hot_reload = !headless;
  o.headless = headless;
  if (headless) {
    o.width = 900; /* pixels when headless; 0 means 1000 x 700 */
    o.height = 600;
  }
  o.on_reload = on_reload;
  o.reload_userdata = &app;

  ui_status st = ui_app_create(&o, &app);
  if (st != UI_OK) {
    fprintf(stderr, "hello_world_app: %s (run it from examples/hello_world_app)\n",
            ui_status_str(st));
    return 1;
  }
  show_title(app, ui_document(ui_app_ui(app)));

  int rc;
  if (headless)
    rc = selftest(app, shot);
  else
    rc = ui_app_run(app) == UI_OK ? 0 : 1; /* until the window closes */
  ui_app_destroy(app);
  return rc;
}

/* --- self-test: not needed by an app ------------------------------------- */

static int g_fail;
#define CHECK(cond, what)                                                      \
  do {                                                                         \
    int ok_ = (cond);                                                          \
    printf("  %s  %s\n", ok_ ? "ok" : "FAILED", what);                         \
    g_fail |= !ok_;                                                            \
  } while (0)

static int selftest(ui_app *app, const char *screenshot) {
  static uint8_t px[900 * 600 * 4];
  ui_app_step(app, 0); /* lay out and draw one frame */
  CHECK(ui_app_read_pixels(app, px, sizeof px) == UI_OK, "frame read back");

  char *title = page_title(ui_document(ui_app_ui(app)));
  CHECK(title != NULL &&
            strcmp(title, "hello world desktop application") == 0,
        "the page's <title> was found");
  dom_free(title);

  /* body's aliceblue fills the whole window, as in a browser */
  const uint8_t *corner = &px[(599 * 900 + 899) * 4];
  CHECK(corner[0] == 0xF0 && corner[1] == 0xF8 && corner[2] == 0xFF,
        "styles.css applied: aliceblue background");
  size_t ink = 0;
  for (size_t i = 0; i < sizeof px; i += 4)
    ink += px[i] < 0x80 && px[i + 1] < 0x80 && px[i + 2] < 0x80;
  CHECK(ink > 1000, "the text was drawn");

  if (screenshot != NULL) {
    FILE *f = fopen(screenshot, "wb");
    if (f != NULL) {
      fprintf(f, "P6\n900 600\n255\n");
      for (size_t i = 0; i < sizeof px; i += 4)
        fwrite(&px[i], 1, 3, f);
      fclose(f);
    }
    CHECK(f != NULL, "screenshot written");
  }
  ui_app_stats s;
  ui_app_get_stats(app, &s);
  CHECK(s.validation_errors == 0, "no Vulkan validation errors");
  printf(g_fail ? "selftest FAILED\n" : "selftest passed\n");
  return g_fail;
}
