/*
 * dashboard - a page laid out with CSS grid, coloured through variables,
 * that rearranges itself in a narrow window (@media), with shadows,
 * generated content and transitions.
 *
 *   dashboard                                   in a window, reloaded when
 *                                               you save the HTML or CSS
 *   dashboard --selftest                        checks both layouts
 *   dashboard --screenshot out.ppm [w h]        saves one frame
 */
#include "ui_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The button puts class "dark" on the root: the CSS has other values for
 * its variables there. */
static void on_theme(ui *u, ui_event *ev, void *ud) {
  (void)ud;
  dom_node *root = dom_html(ui_document(u));
  int dark = !dom_has_class(root, "dark");
  if (dark)
    dom_add_class(root, "dark");
  else
    dom_remove_class(root, "dark");
  const char *label = dark ? "Light theme" : "Dark theme";
  dom_set_text(ev->current, label, strlen(label));
}

static ui_app *open_app(int headless, int w, int h) {
  ui_app_options o = {0};
  o.html_path = "index.html";
  o.title = "Dashboard";
  o.headless = headless;
  o.hot_reload = !headless;
  o.width = w;
  o.height = h;
  ui_app *app;
  ui_status st = ui_app_create(&o, &app);
  if (st != UI_OK) {
    fprintf(stderr, "dashboard: %s (run it from examples/dashboard)\n",
            ui_status_str(st));
    return NULL;
  }
  ui_on(ui_app_ui(app), "#theme", UI_EV_CLICK, on_theme, NULL);
  return app;
}

static int screenshot(const char *path, int w, int h) {
  ui_app *app = open_app(1, w, h);
  size_t size = (size_t)w * (size_t)h * 4;
  uint8_t *px = malloc(size);
  int ok = app != NULL && px != NULL && ui_app_step(app, 0) &&
           ui_app_read_pixels(app, px, size) == UI_OK;
  FILE *f = ok ? fopen(path, "wb") : NULL;
  if (f != NULL) {
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i < size; i += 4)
      fwrite(&px[i], 1, 3, f);
    fclose(f);
  }
  free(px);
  ui_app_destroy(app);
  return f != NULL ? 0 : 1;
}

static layout_rect rect(ui_app *app, const char *id) {
  layout_box_info b;
  memset(&b, 0, sizeof b);
  ui *u = ui_app_ui(app);
  layout_box(page_layout(ui_page(u)), dom_get_by_id(ui_document(u), id), &b);
  return b.border_box;
}

static int check(int ok, const char *what) {
  printf("  %s  %s\n", ok ? "ok" : "FAILED", what);
  return !ok;
}

static int selftest(void) {
  int bad = 0;
  for (int narrow = 0; narrow < 2; ++narrow) {
    ui_app *app = open_app(1, narrow ? 420 : 1000, 700);
    if (app == NULL)
      return 1;
    ui_app_set_time(app, 0);
    ui_app_step(app, 0);
    layout_rect side = rect(app, "side"), cards = rect(app, "main");
    layout_rect a = rect(app, "first"), b = rect(app, "second");
    layout_rect foot = rect(app, "foot");
    if (narrow)
      bad |= check(cards.x == 0 && cards.y >= side.y + side.h,
                   "narrow: the menu is above the cards");
    else
      bad |= check(side.w == 180 && cards.x == 180 && cards.y == side.y,
                   "wide: the menu is beside the cards");
    bad |= check(foot.y + foot.h >= 699.5f, "the footer is at the bottom");
    bad |= check(b.y > a.y && (narrow ? b.w == a.w : b.w < a.w / 2),
                 narrow ? "one card per row" : "several cards per row");
    if (!narrow) {
      ui *u = ui_app_ui(app);
      dom_node *button = dom_get_by_id(ui_document(u), "theme");
      layout_rect r = rect(app, "theme");
      plat_event e;
      memset(&e, 0, sizeof e);
      e.x = (int32_t)(r.x + r.w / 2);
      e.y = (int32_t)(r.y + r.h / 2);
      for (int i = 0; i < 3; ++i) {
        static const plat_event_type k[] = {
            PLAT_EV_MOUSE_MOVE, PLAT_EV_MOUSE_DOWN, PLAT_EV_MOUSE_UP};
        e.type = k[i];
        ui_app_inject(app, &e);
      }
      ui_app_step(app, 0);
      ui_app_set_time(app, 1000); /* once its transitions are over */
      ui_app_step(app, 0);
      style_color c = style_get(page_styles(ui_page(u)),
                                dom_body(ui_document(u)))->background_color;
      bad |= check(button != NULL && c.r == 0x13 && c.g == 0x1A,
                   "the button switches every colour");
    }
    ui_app_stats s;
    ui_app_get_stats(app, &s);
    bad |= check(s.validation_errors == 0, "no Vulkan validation errors");
    ui_app_destroy(app);
  }
  printf(bad ? "selftest FAILED\n" : "selftest passed\n");
  return bad;
}

int main(int argc, char **argv) {
  if (argc >= 2 && strcmp(argv[1], "--selftest") == 0)
    return selftest();
  if (argc >= 3 && strcmp(argv[1], "--screenshot") == 0) {
    int w = argc >= 5 ? atoi(argv[3]) : 1000, h = argc >= 5 ? atoi(argv[4]) : 700;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192)
      return 2;
    return screenshot(argv[2], w, h);
  }
  ui_app *app = open_app(0, 1000, 700);
  if (app == NULL)
    return 1;
  int rc = ui_app_run(app) == UI_OK ? 0 : 1;
  ui_app_destroy(app);
  return rc;
}
