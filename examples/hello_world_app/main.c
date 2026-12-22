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
static char *page_title(dom_document *doc)
{
  for (dom_node *n = dom_first_child(dom_head(doc)); n != NULL;
       n = dom_next_sibling(n))
  {
    size_t len;
    const char *tag = dom_tag(n, &len);
    if (tag != NULL && len == 5 && memcmp(tag, "title", 5) == 0)
    {
      char *text = NULL;
      size_t text_len;
      return dom_text_content(n, &text, &text_len) == DOM_OK ? text : NULL;
    }
  }
  return NULL;
}

/* Puts the page's <title> on the window (there is none when headless). */
static void show_title(ui_app *app, dom_document *doc)
{
  plat_window *window = ui_app_window(app);
  char *title = page_title(doc);
  if (window != NULL && title != NULL)
    plat_window_set_title(window, title);
  dom_free(title);
}

/* Hot reload loaded a new document: its <title> may have changed. */
static void on_reload(page *pg, void *userdata)
{
  ui_app *app = *(ui_app **)userdata;
  if (app != NULL)
    show_title(app, page_document(pg));
}

/* The button's action: ui_on in main connects it to the CSS selector
 * "button". Says how often it was clicked, in a <p> placed after it. */
static void on_click_me(ui *u, ui_event *event, void *userdata)
{
  int *clicks = userdata;
  dom_document *doc = ui_document(u);
  dom_node *button = event->current;
  dom_node *answer = dom_get_by_id(doc, "answer");
  if (answer == NULL) /* the first click, or the page was reloaded */
  {
    if (dom_create_element(doc, "p", &answer) != DOM_OK)
      return;
    dom_set_attr(answer, "id", "answer");
    dom_append(dom_parent(button), answer);
  }
  ++*clicks;
  char text[80];
  int n = snprintf(text, sizeof text, "You clicked me %d time%s.", *clicks,
                   *clicks == 1 ? "" : "s");
  dom_set_text(answer, text, (size_t)n);
}

static int selftest(ui_app *app, const char *screenshot);

int main(int argc, char **argv)
{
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
  if (headless)
  {
    o.width = 900; /* pixels when headless; 0 means 1000 x 700 */
    o.height = 600;
  }
  o.on_reload = on_reload;
  o.reload_userdata = &app;

  ui_status st = ui_app_create(&o, &app);
  if (st != UI_OK)
  {
    fprintf(stderr, "hello_world_app: %s (run it from examples/hello_world_app)\n",
            ui_status_str(st));
    return 1;
  }
  show_title(app, ui_document(ui_app_ui(app)));

  int clicks = 0;
  ui_on(ui_app_ui(app), "button", UI_EV_CLICK, on_click_me, &clicks);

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
#define CHECK(cond, what)                              \
  do                                                   \
  {                                                    \
    int ok_ = (cond);                                  \
    printf("  %s  %s\n", ok_ ? "ok" : "FAILED", what); \
    g_fail |= !ok_;                                    \
  } while (0)

/* Presses and releases the mouse in the middle of the <button>. */
static void click_button(ui_app *app)
{
  ui *u = ui_app_ui(app);
  dom_node *root = dom_body(ui_document(u)), *n = root;
  size_t len = 0;
  while (n != NULL && !(dom_type(n) == DOM_NODE_ELEMENT &&
                        strcmp(dom_tag(n, &len), "button") == 0))
    n = dom_next_in_tree(root, n);
  layout_box_info b;
  if (n == NULL || !layout_box(page_layout(ui_page(u)), n, &b))
    return;
  plat_event e = {0};
  e.x = (int32_t)(b.border_box.x + b.border_box.w / 2);
  e.y = (int32_t)(b.border_box.y + b.border_box.h / 2);
  e.type = PLAT_EV_MOUSE_DOWN;
  ui_app_inject(app, &e);
  e.type = PLAT_EV_MOUSE_UP;
  ui_app_inject(app, &e);
  ui_app_step(app, 0);
}

static int answer_is(ui_app *app, const char *want)
{
  dom_node *p = dom_get_by_id(ui_document(ui_app_ui(app)), "answer");
  char *text = NULL;
  size_t len;
  int same = p != NULL && dom_text_content(p, &text, &len) == DOM_OK &&
             strcmp(text, want) == 0;
  dom_free(text);
  return same;
}

static int selftest(ui_app *app, const char *screenshot)
{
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

  if (screenshot != NULL)
  {
    FILE *f = fopen(screenshot, "wb");
    if (f != NULL)
    {
      fprintf(f, "P6\n900 600\n255\n");
      for (size_t i = 0; i < sizeof px; i += 4)
        fwrite(&px[i], 1, 3, f);
      fclose(f);
    }
    CHECK(f != NULL, "screenshot written");
  }
  click_button(app);
  CHECK(answer_is(app, "You clicked me 1 time."), "the button answers a click");
  click_button(app);
  CHECK(answer_is(app, "You clicked me 2 times."), "and counts the next one");

  ui_app_stats s;
  ui_app_get_stats(app, &s);
  CHECK(s.validation_errors == 0, "no Vulkan validation errors");
  printf(g_fail ? "selftest FAILED\n" : "selftest passed\n");
  return g_fail;
}
