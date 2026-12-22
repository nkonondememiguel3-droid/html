/*
 * abi_test.c - htmlui.dll as an application or a binding sees it: only
 * htmlui.h, only the DLL.
 *
 * 1. The ABI is frozen: struct sizes and field offsets and enum values
 *    must match abi_golden.h. Changing one is a new major version; then
 *    regenerate the file with `abi_test --print > abi_golden.h`.
 * 2. Every function the public headers declare is exported.
 * 3. A counting allocator installed through the DLL sees its memory.
 * 4. A page driven end to end through the helpers bindings use.
 */
#include "htmlui.h"
#include "layout.h"
#include "ui_os.h"
#include "ut.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <dlfcn.h>
#endif

/* What the ABI is made of (x64). */
#define ABI_ENTRIES(X) \
  X(sizeof(ui_event)) \
  X(offsetof(ui_event, type)) \
  X(offsetof(ui_event, target)) \
  X(offsetof(ui_event, current)) \
  X(offsetof(ui_event, x)) \
  X(offsetof(ui_event, y)) \
  X(offsetof(ui_event, button)) \
  X(offsetof(ui_event, key)) \
  X(offsetof(ui_event, mods)) \
  X(offsetof(ui_event, codepoint)) \
  X(offsetof(ui_event, wheel_x)) \
  X(offsetof(ui_event, wheel_y)) \
  X(offsetof(ui_event, repeat)) \
  X(offsetof(ui_event, stopped)) \
  X(offsetof(ui_event, default_prevented)) \
  X(sizeof(ui_app_options)) \
  X(offsetof(ui_app_options, html_path)) \
  X(offsetof(ui_app_options, title)) \
  X(offsetof(ui_app_options, width)) \
  X(offsetof(ui_app_options, height)) \
  X(offsetof(ui_app_options, hot_reload)) \
  X(offsetof(ui_app_options, headless)) \
  X(offsetof(ui_app_options, log)) \
  X(offsetof(ui_app_options, log_userdata)) \
  X(offsetof(ui_app_options, on_reload)) \
  X(offsetof(ui_app_options, reload_userdata)) \
  X(offsetof(ui_app_options, image_atlas_size)) \
  X(sizeof(page_options)) \
  X(offsetof(page_options, log)) \
  X(offsetof(page_options, log_userdata)) \
  X(offsetof(page_options, measurer)) \
  X(offsetof(page_options, replaced)) \
  X(offsetof(page_options, on_reload)) \
  X(offsetof(page_options, reload_userdata)) \
  X(sizeof(plat_event)) \
  X(offsetof(plat_event, type)) \
  X(offsetof(plat_event, width)) \
  X(offsetof(plat_event, height)) \
  X(offsetof(plat_event, value)) \
  X(offsetof(plat_event, x)) \
  X(offsetof(plat_event, y)) \
  X(offsetof(plat_event, button)) \
  X(offsetof(plat_event, key)) \
  X(offsetof(plat_event, mods)) \
  X(offsetof(plat_event, codepoint)) \
  X(offsetof(plat_event, wheel_x)) \
  X(offsetof(plat_event, wheel_y)) \
  X(offsetof(plat_event, repeat)) \
  X(sizeof(ui_allocator)) \
  X(offsetof(ui_allocator, alloc)) \
  X(offsetof(ui_allocator, realloc)) \
  X(offsetof(ui_allocator, free)) \
  X(offsetof(ui_allocator, userdata)) \
  X(sizeof(ui_clipboard)) \
  X(offsetof(ui_clipboard, get)) \
  X(offsetof(ui_clipboard, set)) \
  X(offsetof(ui_clipboard, userdata)) \
  X(sizeof(ui_app_stats)) \
  X(offsetof(ui_app_stats, frames)) \
  X(offsetof(ui_app_stats, validation_errors)) \
  X(offsetof(ui_app_stats, validation_warnings)) \
  X(offsetof(ui_app_stats, reloads)) \
  X(sizeof(layout_text_measurer)) \
  X(offsetof(layout_text_measurer, metrics)) \
  X(offsetof(layout_text_measurer, userdata)) \
  X(offsetof(layout_text_measurer, breaks)) \
  X(sizeof(layout_replaced_handler)) \
  X(offsetof(layout_replaced_handler, size)) \
  X(offsetof(layout_replaced_handler, userdata)) \
  X((long long)UI_OK) \
  X((long long)UI_ERR_INVALID_ARG) \
  X((long long)UI_ERR_NOMEM) \
  X((long long)UI_ERR_IO) \
  X((long long)UI_ERR_PLATFORM) \
  X((long long)UI_EV_MOUSE_DOWN) \
  X((long long)UI_EV_MOUSE_UP) \
  X((long long)UI_EV_CLICK) \
  X((long long)UI_EV_MOUSE_MOVE) \
  X((long long)UI_EV_MOUSE_ENTER) \
  X((long long)UI_EV_MOUSE_LEAVE) \
  X((long long)UI_EV_WHEEL) \
  X((long long)UI_EV_KEY_DOWN) \
  X((long long)UI_EV_KEY_UP) \
  X((long long)UI_EV_TEXT) \
  X((long long)UI_EV_FOCUS) \
  X((long long)UI_EV_BLUR) \
  X((long long)UI_EV_SCROLL) \
  X((long long)UI_EV_INPUT) \
  X((long long)UI_EV_CHANGE) \
  X((long long)UI_EV_SUBMIT) \
  X((long long)UI_EV_MEDIA_LOADED) \
  X((long long)UI_EV_MEDIA_ERROR) \
  X((long long)UI_EV_MEDIA_PLAY) \
  X((long long)UI_EV_MEDIA_PAUSE) \
  X((long long)UI_EV_MEDIA_ENDED) \
  X((long long)UI_EV_MEDIA_TIME) \
  X((long long)UI_EV_COUNT) \
  X((long long)DOM_OK) \
  X((long long)DOM_ERR_INVALID_ARG) \
  X((long long)DOM_ERR_NOMEM) \
  X((long long)DOM_ERR_IO) \
  X((long long)DOM_ERR_PARSE) \
  X((long long)DOM_NODE_ELEMENT) \
  X((long long)DOM_NODE_TEXT) \
  X((long long)DOM_NODE_COMMENT) \
  X((long long)DOM_NODE_DOCUMENT) \
  X((long long)DOM_NODE_DOCTYPE) \
  X((long long)PAGE_OK) \
  X((long long)PAGE_ERR_INVALID_ARG) \
  X((long long)PAGE_ERR_NOMEM) \
  X((long long)PAGE_RELOAD_CSS) \
  X((long long)PAGE_RELOAD_HTML) \
  X((long long)PLAT_EV_NONE) \
  X((long long)PLAT_EV_CLOSE) \
  X((long long)PLAT_EV_RESIZE) \
  X((long long)PLAT_EV_MINIMIZE) \
  X((long long)PLAT_EV_RESTORE) \
  X((long long)PLAT_EV_FOCUS) \
  X((long long)PLAT_EV_DPI) \
  X((long long)PLAT_EV_MOUSE_MOVE) \
  X((long long)PLAT_EV_MOUSE_DOWN) \
  X((long long)PLAT_EV_MOUSE_UP) \
  X((long long)PLAT_EV_MOUSE_LEAVE) \
  X((long long)PLAT_EV_WHEEL) \
  X((long long)PLAT_EV_KEY_DOWN) \
  X((long long)PLAT_EV_KEY_UP) \
  X((long long)PLAT_EV_TEXT) \
  X((long long)PLAT_EV_WAKE) \
  X((long long)PLAT_BUTTON_LEFT) \
  X((long long)PLAT_BUTTON_RIGHT) \
  X((long long)PLAT_BUTTON_MIDDLE) \
  X((long long)PLAT_MOD_SHIFT) \
  X((long long)PLAT_MOD_CTRL) \
  X((long long)PLAT_MOD_ALT) \
  X((long long)PLAT_KEY_UNKNOWN) \
  X((long long)PLAT_KEY_ESCAPE) \
  X((long long)PLAT_KEY_ENTER) \
  X((long long)PLAT_KEY_TAB) \
  X((long long)PLAT_KEY_BACKSPACE) \
  X((long long)PLAT_KEY_INSERT) \
  X((long long)PLAT_KEY_DELETE) \
  X((long long)PLAT_KEY_RIGHT) \
  X((long long)PLAT_KEY_LEFT) \
  X((long long)PLAT_KEY_DOWN) \
  X((long long)PLAT_KEY_UP) \
  X((long long)PLAT_KEY_PAGE_UP) \
  X((long long)PLAT_KEY_PAGE_DOWN) \
  X((long long)PLAT_KEY_HOME) \
  X((long long)PLAT_KEY_END) \
  X((long long)PLAT_KEY_SPACE) \
  X((long long)PLAT_KEY_F1) \
  X((long long)PLAT_KEY_SHIFT) \
  X((long long)PLAT_KEY_CTRL) \
  X((long long)UI_MEM_OK) \
  X((long long)UI_MEM_INVALID) \
  X((long long)UI_MEM_IN_USE) \
  X((long long)HTMLUI_HEADLESS) \
  X((long long)HTMLUI_HOT_RELOAD)

#define AS_VALUE(e) (long long)(e),
#define AS_NAME(e) #e,
static const long long abi_now[] = {ABI_ENTRIES(AS_VALUE)};
static const char *const abi_names[] = {ABI_ENTRIES(AS_NAME)};

#ifndef ABI_PRINT_ONLY
#include "abi_golden.h"
#endif

UT_TEST(the_abi_is_frozen) {
  size_t n = sizeof abi_now / sizeof abi_now[0];
  UT_ASSERT_EQ_INT((long long)n,
                   (long long)(sizeof abi_golden / sizeof abi_golden[0]));
  int changed = 0;
  for (size_t i = 0; i < n; ++i)
    if (abi_now[i] != abi_golden[i]) {
      fprintf(stderr, "  ABI changed: %s is %lld, was %lld\n", abi_names[i],
              abi_now[i], abi_golden[i]);
      changed = 1;
    }
  UT_ASSERT(!changed);
  UT_ASSERT_EQ_INT(HTMLUI_VERSION, htmlui_version());
  UT_ASSERT_EQ_INT(1, htmlui_version() >> 16);
}

/* Every prototype at column 0 of a public header names an export. */
UT_TEST(every_public_function_is_exported) {
#ifdef _WIN32
  HMODULE dll = GetModuleHandleA("htmlui.dll");
#else
  void *dll = dlopen("libhtmlui.so.1", RTLD_NOW | RTLD_NOLOAD);
#endif
  UT_ASSERT_NOT_NULL(dll);
  char headers[] = UI_PUBLIC_HEADERS;
  size_t found = 0, missing = 0;
  for (char *path = strtok(headers, ";"); path; path = strtok(NULL, ";")) {
    FILE *f = fopen(path, "r");
    UT_ASSERT_NOT_NULL(f);
    char line[512];
    while (fgets(line, sizeof line, f)) {
      if (strchr(" \t#/}{*\n", line[0]) || !strncmp(line, "typedef", 7) ||
          !strncmp(line, "struct", 6) || !strncmp(line, "enum", 4) ||
          !strncmp(line, "extern", 6))
        continue;
      char *paren = strchr(line, '(');
      if (paren == NULL)
        continue;
      char *end = paren, *start = paren;
      while (start > line && (isalnum((unsigned char)start[-1]) ||
                              start[-1] == '_'))
        --start;
      if (start == end || !islower((unsigned char)*start))
        continue;
      *end = '\0';
      ++found;
#ifdef _WIN32
      int exported = GetProcAddress(dll, start) != NULL;
#else
      int exported = dlsym(dll, start) != NULL;
#endif
      if (!exported) {
        fprintf(stderr, "  not exported: %s (%s)\n", start, path);
        ++missing;
      }
    }
    fclose(f);
  }
#ifndef _WIN32
  int leaks = dlsym(dll, "layout_run") != NULL; /* and nothing else is */
  dlclose(dll);
  UT_ASSERT(!leaks);
#endif
  UT_ASSERT(found > 100);
  UT_ASSERT_EQ_INT(0, (long long)missing);
}

/* --- through the DLL ------------------------------------------------------- */

#ifdef _WIN32 /* a heap the debug CRT does not watch */
static void *raw_alloc(size_t n) { return HeapAlloc(GetProcessHeap(), 0, n); }
static void *raw_realloc(void *p, size_t n) {
  return HeapReAlloc(GetProcessHeap(), 0, p, n);
}
static void raw_free(void *p) { HeapFree(GetProcessHeap(), 0, p); }
#else
static void *raw_alloc(size_t n) { return malloc(n); }
static void *raw_realloc(void *p, size_t n) { return realloc(p, n); }
static void raw_free(void *p) { free(p); }
#endif

static struct {
  long long calls, live;
} g;
static void *count_alloc(void *ud, size_t size) {
  (void)ud;
  ++g.calls;
  void *p = raw_alloc(size);
  g.live += p != NULL;
  return p;
}
static void *count_realloc(void *ud, void *p, size_t size) {
  (void)ud;
  ++g.calls;
  return raw_realloc(p, size);
}
static void count_free(void *ud, void *p) {
  (void)ud;
  --g.live;
  raw_free(p);
}

static char dir[OS_PATH_MAX], page_path[OS_PATH_MAX];

static void write_file(const char *name, const char *text) {
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *f = fopen(path, "wb");
  if (f != NULL) {
    fputs(text, f);
    fclose(f);
  }
}

static int clicks;
static void on_click(ui *u, ui_event *ev, void *ud) {
  (void)u;
  int *n = ud;
  if (htmlui_event_type(ev) != UI_EV_CLICK ||
      htmlui_event_current(ev) == NULL)
    return;
  char buf[32];
  snprintf(buf, sizeof buf, "%d", ++*n);
  htmlui_set_text(htmlui_event_target(ev), buf);
}

/* One app, start to end; 1 if everything behaved. */
#define FAIL(what)                                                       \
  do {                                                                       \
    fprintf(stderr, "  session failed at: %s\n", what);                      \
    goto done;                                                               \
  } while (0)

static int session(void) {
  ui_app *app = NULL;
  int ok = 0;
  clicks = 0;
  if (htmlui_open(page_path, "abi", 300, 200, HTMLUI_HEADLESS, &app) != UI_OK)
    return 0;
  ui *u = ui_app_ui(app);
  if (ui_on(u, "#count", UI_EV_CLICK, on_click, &clicks) != UI_OK)
    FAIL("ui_on");
  ui_app_step(app, 0);
  dom_node *count = htmlui_by_id(app, "count"), *name = htmlui_by_id(app, "name");
  float box[4];
  if (!htmlui_element_box(app, count, box) || box[2] != 120 || box[3] != 40)
    FAIL("element box");
  htmlui_click(app, count);
  htmlui_click(app, count);
  char *text = htmlui_text(count);
  int two = text != NULL && strcmp(text, "2") == 0;
  ui_mem_free(text);
  if (!two)
    FAIL("two clicks");
  htmlui_click(app, name);
  htmlui_type(app, "Ad\xC3\xA9le"); /* é */
  htmlui_key(app, PLAT_KEY_BACKSPACE, 0);
  const char *v = ui_value(u, name);
  if (v == NULL || strcmp(v, "Ad\xC3\xA9l") != 0)
    FAIL("typing");
  /* the button is drawn: its blue at its centre */
  int32_t w = 0, h = 0;
  ui_app_size(app, &w, &h);
  size_t size = (size_t)w * (size_t)h * 4;
  uint8_t *px = malloc(size);
  if (px == NULL || ui_app_read_pixels(app, px, size) != UI_OK) {
    free(px);
    FAIL("read pixels");
  }
  const uint8_t *c = &px[((size_t)(box[1] + 5) * (size_t)w + (size_t)(box[0] + 5)) * 4];
  int blue = c[0] < 40 && c[1] < 40 && c[2] > 200;
  free(px);
  ok = blue;
done:
  ui_app_destroy(app);
  return ok;
}

UT_TEST(a_page_runs_through_the_dll) {
  UT_ASSERT(session());
}

UT_TEST(the_embedders_allocator_serves_the_dll) {
  long long calls = g.calls;
  UT_ASSERT(session());
  long long live = g.live; /* process-wide tables made once are kept */
  UT_ASSERT(g.calls - calls > 100);
  UT_ASSERT(session());
  UT_ASSERT_EQ_INT(live, g.live); /* a second session gives all back */
  ui_allocator other = {count_alloc, count_realloc, count_free, NULL};
  UT_ASSERT_EQ_INT(UI_MEM_IN_USE, ui_set_allocator(&other));
}

UT_TEST(helpers_accept_null) {
  UT_ASSERT(htmlui_by_id(NULL, "x") == NULL);
  UT_ASSERT(htmlui_text(NULL) == NULL);
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, htmlui_set_text(NULL, NULL));
  float b[4];
  UT_ASSERT_EQ_INT(0, htmlui_element_box(NULL, NULL, b));
  UT_ASSERT_EQ_INT(0, htmlui_click(NULL, NULL));
  htmlui_type(NULL, "x");
  htmlui_key(NULL, 'A', 0);
  htmlui_click_at(NULL, 0, 0);
  UT_ASSERT_EQ_INT(UI_EV_COUNT, htmlui_event_type(NULL));
  UT_ASSERT(htmlui_event_target(NULL) == NULL);
  UT_ASSERT_EQ_INT(0, htmlui_event_key(NULL));
  UT_ASSERT_EQ_INT(UI_ERR_INVALID_ARG,
                   htmlui_open(NULL, NULL, 0, 0, HTMLUI_HEADLESS, NULL));
}

int main(int argc, char **argv) {
  if (argc > 1 && strcmp(argv[1], "--print") == 0) {
    printf("/* abi_golden.h - the frozen ABI of htmlui 1.x (x64), in the\n"
           " * order of ABI_ENTRIES in abi_test.c. Generated by\n"
           " * `abi_test --print`; change only with a new major version. */\n"
           "static const long long abi_golden[] = {\n");
    for (size_t i = 0; i < sizeof abi_now / sizeof abi_now[0]; ++i)
      printf("    %lld, /* %s */\n", abi_now[i], abi_names[i]);
    printf("};\n");
    return 0;
  }
  /* the embedder's allocator, first */
  ui_allocator a = {count_alloc, count_realloc, count_free, NULL};
  if (ui_set_allocator(&a) != UI_MEM_OK) {
    fprintf(stderr, "abi_test: the allocator could not be set\n");
    return 1;
  }
  if (!os_make_temp_dir("ui_abi", dir, sizeof dir))
    return 1;
  snprintf(page_path, sizeof page_path, "%s/index.html", dir);
  write_file("index.html",
             "<!doctype html><style>body{margin:0}"
             "#count{display:block;width:120px;height:40px;border:0;"
             "padding:0;background:rgb(0,0,255);color:white}"
             "#name{display:block;width:200px}</style>"
             "<button id=count>0</button><input id=name>");
  static const ut_case cases[] = {
      UT_CASE(the_abi_is_frozen),
      UT_CASE(every_public_function_is_exported),
      UT_CASE(a_page_runs_through_the_dll),
      UT_CASE(the_embedders_allocator_serves_the_dll),
      UT_CASE(helpers_accept_null),
  };
  int rc = ut_run("abi", cases, UT_COUNT(cases));
  os_remove_tree(dir);
  return rc;
}
