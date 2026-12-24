/*
 * ui_app.h - a ui (ui.h) in a window: Vulkan rendering, real text,
 * input, cursor, DPI, and optional hot reload of the page's folder.
 *
 *   ui_app_options o = {0};
 *   o.html_path = "app/index.html";
 *   o.title = "My app";
 *   o.hot_reload = 1;
 *   ui_app *app;
 *   if (ui_app_create(&o, &app) == UI_OK) {
 *     ui_on(ui_app_ui(app), "button.add", UI_EV_CLICK, on_add, &state);
 *     ui_app_run(app);
 *     ui_app_destroy(app);
 *   }
 *
 * It sleeps until something happens (input, resize, a file saved) and
 * draws a frame only then, or one after the other while CSS transitions
 * run. Headless mode renders offscreen at a fixed
 * size with no window: feed it events with ui_app_inject and read the
 * frame back, for tests and screenshots.
 *
 * Validation layers are on in debug builds (problems go to stderr and
 * make ui_app_run return UI_ERR_PLATFORM).
 */
#ifndef UI_APP_H
#define UI_APP_H

#include "plat.h"
#include "ui.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ui_app_options {
  const char *html_path;
  const char *title;  /* NULL: "ui" */
  int width, height;  /* client area; window: CSS px (scaled by DPI),
                         headless: pixels. 0: as the page says with
                         <meta name="window" content="width=860, height=560">,
                         or 1000 x 700 */
  int hot_reload;     /* reload the page when a file in its folder changes */
  int headless;
  page_log_fn log;    /* page problems; NULL: stderr */
  void *log_userdata;
  page_reload_fn on_reload; /* after an HTML reload, before bindings */
  void *reload_userdata;
  int image_atlas_size; /* side of the <img> atlas in pixels; 0: 2048 */
} ui_app_options;

typedef struct ui_app ui_app;

/* What ui_app_pick_files found: `count` absolute UTF-8 paths, good during
 * the call; none if the user cancelled. */
typedef void (*ui_files_fn)(ui_app *app, const char *const *paths,
                            size_t count, void *userdata);

ui_status ui_app_create(const ui_app_options *options, ui_app **out);
void ui_app_destroy(ui_app *app); /* accepts NULL */

ui *ui_app_ui(const ui_app *app);
plat_window *ui_app_window(const ui_app *app); /* NULL when headless */

/* The whole screen, or back (see plat_window_set_fullscreen). Headless, it is
 * only remembered. */
void ui_app_set_fullscreen(ui_app *app, int on);
int ui_app_fullscreen(const ui_app *app);

/* Opens the system's file dialog for the window; the page goes on
 * meanwhile. fn is called later, from ui_app_run or _step, once. `filters`
 * as in plat_pick_files; they are copied. UI_ERR_INVALID_ARG while one is
 * open. If the system has no dialog that is as if it was cancelled, and
 * said on stderr. */
ui_status ui_app_pick_files(ui_app *app, const char *title,
                            const plat_file_filter *filters, int filter_count,
                            int multiple, ui_files_fn fn, void *userdata);

/* Window: handles events and draws until the window is closed.
 * UI_ERR_PLATFORM if rendering failed or validation complained. */
ui_status ui_app_run(ui_app *app);

/* Handles what is pending (waiting for something first if `wait`) and
 * draws if anything changed. Returns 0 once the window was closed.
 * Headless: applies saved files (hot reload) and draws if needed. */
int ui_app_step(ui_app *app, int wait);

/* Headless (or tests of a window): handles an input event as if it came
 * from the window. The next step draws. */
void ui_app_inject(ui_app *app, const plat_event *event);

/* Marks the page for a redraw (after changing the DOM from outside a
 * handler, e.g. a timer). Thread-safe: may be called from any thread. */
void ui_app_invalidate(ui_app *app);

/* Runs CSS transitions by this clock (ms) instead of the real one, for
 * tests and screenshots: each step then shows the given moment. */
void ui_app_set_time(ui_app *app, double ms);

/* Headless: the last frame as RGBA8 rows, width * height * 4 bytes. */
ui_status ui_app_read_pixels(ui_app *app, uint8_t *rgba, size_t size);
void ui_app_size(const ui_app *app, int32_t *width, int32_t *height);

/* Rendering statistics of the app so far. */
typedef struct ui_app_stats {
  uint64_t frames;
  uint32_t validation_errors, validation_warnings;
  unsigned reloads;
} ui_app_stats;
void ui_app_get_stats(const ui_app *app, ui_app_stats *out);

#ifdef __cplusplus
}
#endif

#endif /* UI_APP_H */
