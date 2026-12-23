/*
 * htmlui.c - version and the binding helpers of htmlui.h.
 */
#include "htmlui.h"

#include "layout.h"

#include <string.h>

unsigned htmlui_version(void) { return HTMLUI_VERSION; }

ui_status htmlui_open(const char *html_path, const char *title, int width,
                      int height, unsigned flags, ui_app **out) {
  ui_app_options o;
  memset(&o, 0, sizeof o);
  o.html_path = html_path;
  o.title = title;
  o.width = width;
  o.height = height;
  o.headless = (flags & HTMLUI_HEADLESS) != 0;
  o.hot_reload = (flags & HTMLUI_HOT_RELOAD) != 0;
  return ui_app_create(&o, out);
}

dom_node *htmlui_by_id(ui_app *app, const char *id) {
  if (app == NULL || id == NULL)
    return NULL;
  return dom_get_by_id(ui_document(ui_app_ui(app)), id);
}

/* --- events --------------------------------------------------------------- */

ui_event_type htmlui_event_type(const ui_event *e) {
  return e ? e->type : UI_EV_COUNT;
}
dom_node *htmlui_event_target(const ui_event *e) { return e ? e->target : NULL; }
dom_node *htmlui_event_current(const ui_event *e) {
  return e ? e->current : NULL;
}
int htmlui_event_key(const ui_event *e) { return e ? e->key : 0; }
unsigned htmlui_event_mods(const ui_event *e) { return e ? e->mods : 0; }
uint32_t htmlui_event_codepoint(const ui_event *e) {
  return e ? e->codepoint : 0;
}
float htmlui_event_x(const ui_event *e) { return e ? e->x : 0; }
float htmlui_event_y(const ui_event *e) { return e ? e->y : 0; }

/* --- text ------------------------------------------------------------------ */

char *htmlui_text(const dom_node *element) {
  char *s = NULL;
  size_t len = 0;
  if (element == NULL || dom_text_content(element, &s, &len) != DOM_OK)
    return NULL;
  return s;
}

dom_status htmlui_set_text(dom_node *element, const char *utf8) {
  if (utf8 == NULL)
    return DOM_ERR_INVALID_ARG;
  return dom_set_text(element, utf8, strlen(utf8));
}

/* --- driving ---------------------------------------------------------------- */

/* x, y: CSS px */
static void send(ui_app *app, plat_event_type type, float x, float y,
                 int key, unsigned mods, uint32_t cp) {
  float scale = ui_scale(ui_app_ui(app));
  plat_event e;
  memset(&e, 0, sizeof e);
  e.type = type;
  e.x = (int32_t)(x * scale);
  e.y = (int32_t)(y * scale);
  e.key = key;
  e.mods = mods;
  e.codepoint = cp;
  e.button = PLAT_BUTTON_LEFT;
  ui_app_inject(app, &e);
}

int htmlui_element_box(ui_app *app, const dom_node *element, float box[4]) {
  if (app == NULL || element == NULL || box == NULL)
    return 0;
  ui *u = ui_app_ui(app);
  layout_rect r;
  if (!layout_bounding_box(page_layout(ui_page(u)), element, &r))
    return 0;
  box[0] = r.x;
  box[1] = r.y - ui_scroll_y(u);
  box[2] = r.w;
  box[3] = r.h;
  return 1;
}

void htmlui_click_at(ui_app *app, float x, float y) {
  if (app == NULL)
    return;
  send(app, PLAT_EV_MOUSE_MOVE, x, y, 0, 0, 0);
  send(app, PLAT_EV_MOUSE_DOWN, x, y, 0, 0, 0);
  send(app, PLAT_EV_MOUSE_UP, x, y, 0, 0, 0);
  ui_app_step(app, 0);
}

int htmlui_click(ui_app *app, const dom_node *element) {
  float b[4];
  if (!htmlui_element_box(app, element, b))
    return 0;
  htmlui_click_at(app, b[0] + b[2] / 2, b[1] + b[3] / 2);
  return 1;
}

/* Next code point of UTF-8 text; malformed bytes give U+FFFD, one each. */
static uint32_t next_cp(const unsigned char **p) {
  const unsigned char *s = *p;
  uint32_t c = s[0];
  int n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2
          : (c & 0xF8) == 0xF0 ? 3 : -1;
  if (n < 0) {
    *p = s + 1;
    return 0xFFFD;
  }
  c &= n == 0 ? 0x7F : 0x3F >> n;
  for (int i = 1; i <= n; ++i) {
    if ((s[i] & 0xC0) != 0x80) {
      *p = s + i;
      return 0xFFFD;
    }
    c = c << 6 | (s[i] & 0x3F);
  }
  *p = s + n + 1;
  static const uint32_t min[] = {0, 0x80, 0x800, 0x10000};
  if (c < min[n] || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF))
    return 0xFFFD;
  return c;
}

void htmlui_type(ui_app *app, const char *utf8) {
  if (app == NULL || utf8 == NULL)
    return;
  const unsigned char *p = (const unsigned char *)utf8;
  while (*p)
    send(app, PLAT_EV_TEXT, 0, 0, 0, 0, next_cp(&p));
  ui_app_step(app, 0);
}

void htmlui_key(ui_app *app, int key, unsigned mods) {
  if (app == NULL)
    return;
  send(app, PLAT_EV_KEY_DOWN, 0, 0, key, mods, 0);
  send(app, PLAT_EV_KEY_UP, 0, 0, key, mods, 0);
  ui_app_step(app, 0);
}
