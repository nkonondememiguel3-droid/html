/*
 * htmlui.h - the header an application or a language binding includes.
 *
 * The library ships as one DLL (htmlui.dll; libhtmlui.so on Linux) with
 * this ABI, frozen at version 1: what these headers declare keeps its
 * names, signatures, struct layouts and enum values for every 1.x release.
 * New functions
 * may be added in a minor release; anything else is a new major version.
 * Check htmlui_version() against HTMLUI_VERSION_MAJOR at startup.
 *
 * Plain C ABI: opaque handles, no globals visible, every callback gets a
 * userdata pointer, errors are status codes, nothing calls exit(). One ui
 * belongs to the thread that created it. Memory the library returns is
 * freed with ui_mem_free (or dom_free); an embedder may supply the
 * allocator (ui_set_allocator, before any other call).
 *
 * The htmlui_* helpers below take and return handles and scalars only,
 * which keeps bindings (Java FFM, Python ctypes, C#) small: no struct
 * has to be built or read by the host language.
 *
 *   ui_app *app;
 *   if (htmlui_open("ui/index.html", "My app", 900, 600, 0, &app) == UI_OK) {
 *     ui_on(ui_app_ui(app), "#save", UI_EV_CLICK, on_save, &state);
 *     ui_app_run(app);
 *     ui_app_destroy(app);
 *   }
 */
#ifndef HTMLUI_H
#define HTMLUI_H

#include "dom.h"
#include "page.h"
#include "ui.h"
#include "ui_app.h"
#include "ui_mem.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HTMLUI_VERSION_MAJOR 1
#define HTMLUI_VERSION_MINOR 0
#define HTMLUI_VERSION_PATCH 0
#define HTMLUI_VERSION                                                        \
  ((HTMLUI_VERSION_MAJOR << 16) | (HTMLUI_VERSION_MINOR << 8) |               \
   HTMLUI_VERSION_PATCH)

/* The library's version, as HTMLUI_VERSION: major << 16 | minor << 8 |
 * patch. A binding built against major M works with any M.x library. */
unsigned htmlui_version(void);

/* --- opening ------------------------------------------------------------- */

enum {
  HTMLUI_HEADLESS = 1,  /* render offscreen (tests, servers, screenshots) */
  HTMLUI_HOT_RELOAD = 2 /* reload when a file in the page's folder changes */
};

/* ui_app_create with the common options: width and height in CSS px
 * (0: 1000 x 700), title NULL for "ui". */
ui_status htmlui_open(const char *html_path, const char *title, int width,
                      int height, unsigned flags, ui_app **out);

/* The element with that id in the current document, or NULL. */
dom_node *htmlui_by_id(ui_app *app, const char *id);

/* --- events (for handlers registered with ui_on) ------------------------ */

ui_event_type htmlui_event_type(const ui_event *event);
dom_node *htmlui_event_target(const ui_event *event);  /* may be NULL */
dom_node *htmlui_event_current(const ui_event *event); /* matched element */
int htmlui_event_key(const ui_event *event);           /* PLAT_KEY_* */
unsigned htmlui_event_mods(const ui_event *event);     /* PLAT_MOD_* */
uint32_t htmlui_event_codepoint(const ui_event *event);
float htmlui_event_x(const ui_event *event); /* viewport CSS px */
float htmlui_event_y(const ui_event *event);

/* --- text ------------------------------------------------------------------ */

/* The element's text content, NUL terminated; free it with ui_mem_free.
 * NULL for a NULL element or when out of memory. */
char *htmlui_text(const dom_node *element);
/* Replaces the element's children with this text (NUL terminated). */
dom_status htmlui_set_text(dom_node *element, const char *utf8);

/* --- driving the ui (tests, automation, accessibility tools) ------------- */

/* The element's border box in viewport CSS px: box = {x, y, w, h}.
 * 0 if it has no box (not displayed, or not in the document). */
int htmlui_element_box(ui_app *app, const dom_node *element, float box[4]);
/* Moves the pointer to the element's centre, presses and releases the
 * left button there, and handles the result (one ui_app_step). 0 if the
 * element has no box. */
int htmlui_click(ui_app *app, const dom_node *element);
void htmlui_click_at(ui_app *app, float x, float y);
/* Types UTF-8 text into the focused element, one code point at a time. */
void htmlui_type(ui_app *app, const char *utf8);
/* Presses and releases a key (PLAT_KEY_*, or 'A'..'Z', '0'..'9'). */
void htmlui_key(ui_app *app, int key, unsigned mods);

#ifdef __cplusplus
}
#endif

#endif /* HTMLUI_H */
