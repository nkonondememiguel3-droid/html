/*
 * ui_app.c - runs a ui in a window (or offscreen): platform events in,
 * frames out, the page's folder watched for saves.
 *
 * Threads: everything runs on the caller's thread except the watcher's
 * notify and ui_app_invalidate, which only set a flag and wake the
 * window (plat_wake is thread-safe).
 */
#include "ui_mem.h"
#include "ui_app.h"
#include "ui_app_internal.h"

#include "conc.h"
#include "ui_images.h"
#include "ui_media.h"
#include "render.h"
#include "text_layout.h"
#include "ui_os.h"
#include "watch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEBOUNCE_MS 30
#define DEFAULT_W 1000
#define DEFAULT_H 700
#define DEFAULT_IMAGE_ATLAS 2048

static const render_color k_clear = {1, 1, 1, 1};

/* A file dialog that is open, on a thread of its own. */
typedef struct file_job {
  ui_app *app;
  os_thread thread;
  char *title;
  plat_file_filter *filters; /* their strings are in the same block */
  int filter_count, multiple;
  void *parent;
  volatile long cancel, done;
  plat_status status;
  char **paths;
  size_t count;
  ui_files_fn fn;
  void *ud;
} file_job;

struct ui_app {
  file_job *files;
  ui *ui;
  conc_pool *pool;
  text_system *text;
  text_layout tl;
  ui_images *images;
  ui_media *media;
  watch *watch;
  plat_window *window; /* NULL when headless */
  render *renderer;
  dl_list *list;
  int headless;
  int32_t hw, hh; /* headless size */
  float scale;
  volatile long dirty; /* a frame is due; set from any thread */
  int failed;
  uint64_t frames;
  unsigned reloads;
  int32_t cursor;
  double now; /* the clock of ui_app_set_time */
  int own_clock;
  double played_to; /* headless: the clock when media last went on */
  int fullscreen; /* headless */
  void (*turn)(void *ud); /* may be NULL */
  void *turn_ud;
  void (*saved)(const char *path, void *ud); /* may be NULL */
  void *saved_ud;
  volatile long woken; /* headless: turn is due */
  int atlas_retry; /* this frame is the second try */
};

static void mark_dirty(ui_app *a) { os_atomic_swap(&a->dirty, 1); }

/* --- callbacks ------------------------------------------------------------ */

static void on_watch(void *ud) {
  ui_app *a = ud;
  if (a->window != NULL)
    plat_wake(a->window);
}

/* The media have news. From any thread. */
static void on_media(void *ud) {
  ui_app *a = ud;
  if (a->window != NULL)
    plat_wake(a->window);
  else if (a->headless)
    mark_dirty(a);
}

static int surface_cb(void *ud, void *instance, void *surface) {
  return plat_vk_create_surface(ud, instance, surface);
}

static void size_cb(void *ud, uint32_t *w, uint32_t *h) {
  int32_t sw, sh;
  plat_window_size(ud, &sw, &sh);
  *w = (uint32_t)(sw > 0 ? sw : 0);
  *h = (uint32_t)(sh > 0 ? sh : 0);
}

static char *clipboard_get(void *ud) { return plat_clipboard_get_text(ud); }
static void clipboard_set(void *ud, const char *utf8, size_t len) {
  plat_clipboard_set_text(ud, utf8, len);
}

static void on_render_log(void *ud, render_log_level level, const char *msg) {
  ui_app *a = ud;
  if (level == RENDER_LOG_INFO)
    return;
  a->failed = 1;
  fprintf(stderr, "[vulkan] %s\n", msg);
}

/* --- frames ------------------------------------------------------------------ */

static void physical_size(const ui_app *a, int32_t *w, int32_t *h) {
  if (a->headless) {
    *w = a->hw;
    *h = a->hh;
  } else {
    plat_window_size(a->window, w, h);
  }
}

/* Lays out, paints and renders one frame. */
static void draw(ui_app *a) {
  int32_t pw, ph;
  physical_size(a, &pw, &ph);
  if (pw <= 0 || ph <= 0 || a->failed)
    return;
  if (!a->headless)
    a->scale = (float)plat_window_dpi(a->window) / 96.0f;
  ui_set_scale(a->ui, a->scale);
  double now = a->own_clock ? a->now : (double)os_ticks_ms();
  ui_set_time(a->ui, now);
  if (a->headless) {
    ui_media_advance(a->media, now - a->played_to);
    a->played_to = now;
  }
  ui_media_tick(a->media);
  if (a->turn != NULL)
    a->turn(a->turn_ud);
  os_atomic_swap(&a->dirty, 0);
  if (ui_update(a->ui, (float)pw / a->scale, (float)ph / a->scale, NULL) !=
      UI_OK) {
    a->failed = 1;
    return;
  }
  /* (what the turn has changed is in this frame) */
  layout_engine *lay = page_layout(ui_page(a->ui));
  a->tl.scale = a->scale;
  text_layout_prepare(&a->tl, lay);
  /* If the frame's images do not all fit in the image atlas, empty it
   * and paint again: then only this frame's images are in it. */
  for (int pass = 0; pass < 2; ++pass) {
    dl_reset(a->list);
    ui_images_begin_paint(a->images);
    if (ui_paint(a->ui, a->list, text_layout_paint, &a->tl) != UI_OK) {
      a->failed = 1;
      return;
    }
    if (!ui_images_overflowed(a->images))
      break;
    ui_images_clear_atlas(a->images);
  }
  const uint8_t *px;
  uint32_t aw, ah, y0, y1;
  if (text_atlas_dirty(a->text, &px, &aw, &ah, &y0, &y1)) {
    if (render_update_atlas(a->renderer, px, aw, ah, y0, y1) != RENDER_OK) {
      a->failed = 1;
      return;
    }
    text_atlas_mark_clean(a->text);
  }
  image_atlas *ia = ui_images_atlas(a->images);
  if (image_atlas_dirty(ia, &px, &aw, &ah, &y0, &y1)) {
    if (render_update_image_atlas(a->renderer, px, aw, ah, y0, y1) !=
        RENDER_OK) {
      a->failed = 1;
      return;
    }
    image_atlas_mark_clean(ia);
  }
  int texture;
  while (ui_media_upload(a->media, &texture, &px, &aw, &ah))
    if (render_update_texture(a->renderer, texture, px, aw, ah) !=
        RENDER_OK) {
      a->failed = 1;
      return;
    }
  render_status st = render_begin_frame(a->renderer, k_clear);
  if (st == RENDER_SKIP) { /* the window's size is just changing: again */
    os_sleep_ms(5);
    mark_dirty(a);
    return;
  }
  if (st == RENDER_OK) {
    st = render_submit(a->renderer, a->list);
    render_status end = render_end_frame(a->renderer);
    if (st == RENDER_OK)
      st = end;
  }
  if (st != RENDER_OK) {
    fprintf(stderr, "ui_app: render: %s\n", render_status_str(st));
    a->failed = 1;
    return;
  }
  ++a->frames;
  /* glyphs were left out for want of room: again with an empty atlas */
  int again = a->tl.status == TEXT_ERR_ATLAS_FULL && !a->atlas_retry;
  a->atlas_retry = again;
  if (again || ui_animating(a->ui))
    mark_dirty(a); /* the next frame; showing this one sets the pace */
  if (!a->headless) {
    int c = ui_cursor(a->ui);
    if (c != a->cursor) {
      a->cursor = c;
      plat_set_cursor(a->window, c);
    }
  }
}

static void on_refresh(plat_window *w, void *ud) {
  (void)w;
  draw(ud); /* during a resize drag the loop is not running */
}

/* --- the file dialog --------------------------------------------------------- */

static OS_THREAD_FN(pick_files, arg) {
  file_job *j = arg;
  plat_pick_files_desc d = {0};
  d.parent = j->parent;
  d.title = j->title;
  d.filters = j->filters;
  d.filter_count = j->filter_count;
  d.multiple = j->multiple;
  d.cancel = &j->cancel;
  j->status = plat_pick_files(&d, &j->paths, &j->count);
  os_atomic_swap(&j->done, 1);
  plat_wake(j->app->window);
  return 0;
}

static void free_job(file_job *j) {
  if (j == NULL)
    return;
  ui_mem_free(j->paths);
  ui_mem_free(j->filters);
  ui_mem_free(j->title);
  ui_mem_free(j);
}

/* Hands over what was picked, when the dialog has closed. */
static void finish_files(ui_app *a) {
  file_job *j = a->files;
  if (j == NULL || !os_atomic_load(&j->done))
    return;
  a->files = NULL; /* so that fn can open the next one */
  os_thread_join(j->thread);
  if (j->status != PLAT_OK)
    fprintf(stderr, "ui_app: no file dialog could be shown\n");
  j->fn(a, (const char *const *)j->paths, j->count, j->ud);
  free_job(j);
  mark_dirty(a);
}

/* Copies the filters and their strings into one block. */
static plat_file_filter *copy_filters(const plat_file_filter *f, int n) {
  size_t size = (size_t)n * sizeof *f;
  for (int i = 0; i < n; ++i)
    size += strlen(f[i].name) + strlen(f[i].patterns) + 2;
  plat_file_filter *c = ui_mem_malloc(size ? size : 1);
  char *s = (char *)(c + n);
  for (int i = 0; c != NULL && i < n; ++i) {
    c[i].name = strcpy(s, f[i].name);
    s += strlen(s) + 1;
    c[i].patterns = strcpy(s, f[i].patterns);
    s += strlen(s) + 1;
  }
  return c;
}

ui_status ui_app_pick_files(ui_app *a, const char *title,
                            const plat_file_filter *filters, int filter_count,
                            int multiple, ui_files_fn fn, void *ud) {
  if (a == NULL || fn == NULL || a->window == NULL || a->files != NULL ||
      filter_count < 0 || (filter_count > 0 && filters == NULL))
    return UI_ERR_INVALID_ARG;
  file_job *j = ui_mem_calloc(1, sizeof *j);
  if (j == NULL)
    return UI_ERR_NOMEM;
  j->app = a;
  j->title = ui_mem_strdup(title);
  j->filters = copy_filters(filters, filter_count);
  j->filter_count = filter_count;
  j->multiple = multiple;
  j->parent = plat_window_native(a->window);
  j->fn = fn;
  j->ud = ud;
  if ((title != NULL && j->title == NULL) || j->filters == NULL ||
      !os_thread_start(&j->thread, pick_files, j)) {
    free_job(j);
    return UI_ERR_NOMEM;
  }
  a->files = j;
  return UI_OK;
}

/* --- events -------------------------------------------------------------------- */

/* Saved files: reload what changed. */
static void apply_changes(ui_app *a) {
  if (a->watch == NULL)
    return;
  const char *const *paths;
  size_t n = watch_take(a->watch, &paths);
  unsigned done = 0;
  for (size_t i = 0; i < n; ++i) {
    if (a->saved != NULL)
      a->saved(paths[i], a->saved_ud);
    done |= ui_file_changed(a->ui, paths[i]);
    if (ui_images_file_changed(a->images, paths[i])) {
      /* its natural size may differ: lay everything out again */
      page_invalidate_layout(ui_page(a->ui));
      done |= 1;
    }
    if (ui_media_file_changed(a->media, paths[i]))
      done |= 1;
  }
  if (done != 0) {
    ++a->reloads;
    mark_dirty(a);
  }
}

static void handle(ui_app *a, const plat_event *e) {
  switch (e->type) {
  case PLAT_EV_RESIZE:
  case PLAT_EV_DPI:
    if (a->renderer != NULL)
      render_notify_resize(a->renderer);
    mark_dirty(a);
    break;
  case PLAT_EV_RESTORE:
    mark_dirty(a);
    break;
  case PLAT_EV_WAKE:
    apply_changes(a);
    finish_files(a);
    if (ui_media_tick(a->media))
      mark_dirty(a);
    if (a->turn != NULL)
      a->turn(a->turn_ud);
    break;
  default:
    /* states and DOM settle in the layout of the next frame */
    if (ui_handle(a->ui, e))
      mark_dirty(a);
    break;
  }
}

/* --- public ------------------------------------------------------------------ */

void ui_app_inject(ui_app *a, const plat_event *e) {
  if (a != NULL && e != NULL)
    handle(a, e);
}

void ui_app_set_time(ui_app *a, double ms) {
  if (a == NULL)
    return;
  a->now = ms;
  a->own_clock = 1;
  mark_dirty(a);
}

void ui_app_invalidate(ui_app *a) {
  if (a == NULL)
    return;
  mark_dirty(a);
  if (a->window != NULL)
    plat_wake(a->window);
}

void ui_app__set_turn(ui_app *a, void (*turn)(void *), void *ud) {
  a->turn = turn;
  a->turn_ud = ud;
}

void ui_app__set_saved(ui_app *a, void (*saved)(const char *, void *),
                       void *ud) {
  a->saved = saved;
  a->saved_ud = ud;
}

void ui_app__wake(ui_app *a) {
  if (a->window != NULL)
    plat_wake(a->window);
  else
    os_atomic_swap(&a->woken, 1);
}

int ui_app_step(ui_app *a, int wait) {
  if (a == NULL)
    return 0;
  if (a->headless) {
    apply_changes(a);
    if (os_atomic_swap(&a->woken, 0) && a->turn != NULL)
      a->turn(a->turn_ud);
    if (a->dirty)
      draw(a);
    return !a->failed;
  }
  if (plat_should_close(a->window))
    return 0;
  /* (minimized, nothing can be drawn: sleep all the same) */
  if (wait && (!a->dirty ||
               plat_window_get_state(a->window) == PLAT_WINDOW_MINIMIZED))
    plat_wait_events(a->window);
  else
    plat_poll_events(a->window);
  plat_event e;
  while (plat_next_event(a->window, &e))
    handle(a, &e);
  if (a->dirty &&
      plat_window_get_state(a->window) != PLAT_WINDOW_MINIMIZED)
    draw(a);
  if (a->failed)
    plat_request_close(a->window);
  return !plat_should_close(a->window);
}

ui_status ui_app_run(ui_app *a) {
  if (a == NULL || a->headless)
    return UI_ERR_INVALID_ARG;
  while (ui_app_step(a, 1)) {
  }
  ui_app_stats s;
  ui_app_get_stats(a, &s);
  return a->failed || s.validation_errors ? UI_ERR_PLATFORM : UI_OK;
}

ui_status ui_app_read_pixels(ui_app *a, uint8_t *rgba, size_t size) {
  if (a == NULL || !a->headless || rgba == NULL)
    return UI_ERR_INVALID_ARG;
  return render_read_pixels(a->renderer, rgba, size) == RENDER_OK
             ? UI_OK
             : UI_ERR_PLATFORM;
}

void ui_app_size(const ui_app *a, int32_t *w, int32_t *h) {
  int32_t x = 0, y = 0;
  if (a != NULL)
    physical_size(a, &x, &y);
  if (w != NULL)
    *w = x;
  if (h != NULL)
    *h = y;
}

void ui_app_get_stats(const ui_app *a, ui_app_stats *out) {
  if (out == NULL)
    return;
  memset(out, 0, sizeof *out);
  if (a == NULL)
    return;
  out->frames = a->frames;
  out->reloads = a->reloads;
  if (a->renderer != NULL) {
    render_stats rs;
    render_get_stats(a->renderer, &rs);
    out->validation_errors = rs.validation_errors;
    out->validation_warnings = rs.validation_warnings;
  }
}

ui *ui_app_ui(const ui_app *a) { return a ? a->ui : NULL; }
plat_window *ui_app_window(const ui_app *a) { return a ? a->window : NULL; }

void ui_app_set_fullscreen(ui_app *a, int on) {
  if (a == NULL)
    return;
  a->fullscreen = on != 0;
  if (a->window != NULL)
    plat_window_set_fullscreen(a->window, on);
}

int ui_app_fullscreen(const ui_app *a) {
  if (a == NULL)
    return 0;
  return a->window != NULL ? plat_window_fullscreen(a->window) : a->fullscreen;
}

/* <link rel=icon href=...>: the window's picture. */
static void set_icon(ui_app *a) {
  dom_node *head = dom_head(ui_document(a->ui));
  for (dom_node *n = head; n != NULL; n = dom_next_in_tree(head, n)) {
    size_t len = 0, rlen = 0;
    const char *tag = dom_tag(n, &len);
    const char *rel = dom_attr(n, "rel", &rlen);
    if (tag == NULL || len != 4 || memcmp(tag, "link", 4) != 0 ||
        rel == NULL || strcmp(rel, "icon") != 0)
      continue;
    char path[OS_PATH_MAX];
    const char *href = dom_attr(n, "href", &len);
    image img;
    if (href == NULL || !ui_local_path(ui_images_folder(a->images), href, path,
                                       sizeof path) ||
        image_load_file(path, &img) != IMAGE_OK)
      return;
    if (image_fit(&img, 128) == IMAGE_OK)
      plat_window_set_icon(a->window, img.rgba, img.width, img.height);
    image_free(&img);
    return;
  }
}

/* <meta name="window" content="width=860, height=560">: how large the window
 * is to be, if the program does not say. */
static void size_from_page(const ui_app *a, int *w, int *h) {
  dom_node *head = dom_head(ui_document(a->ui));
  for (dom_node *n = head; n != NULL; n = dom_next_in_tree(head, n)) {
    size_t len = 0;
    const char *name = dom_type(n) == DOM_NODE_ELEMENT
                           ? dom_attr(n, "name", &len)
                           : NULL;
    const char *c = name != NULL && strcmp(name, "window") == 0
                        ? dom_attr(n, "content", &len)
                        : NULL;
    if (c == NULL)
      continue;
    const char *ws = strstr(c, "width="), *hs = strstr(c, "height=");
    int x = ws != NULL ? atoi(ws + 6) : 0, y = hs != NULL ? atoi(hs + 7) : 0;
    if (*w <= 0 && x >= 50 && x <= 10000)
      *w = x;
    if (*h <= 0 && y >= 50 && y <= 10000)
      *h = y;
    return;
  }
}

static ui_status open_window(ui_app *a, const ui_app_options *o) {
  plat_enable_dpi_awareness();
  plat_window_desc wd = {0};
  wd.title = o->title ? o->title : "ui";
  int w = o->width, h = o->height;
  size_from_page(a, &w, &h);
  wd.width = w > 0 ? w : DEFAULT_W;
  wd.height = h > 0 ? h : DEFAULT_H;
  wd.visible = 1;
  wd.resizable = 1;
  wd.on_refresh = on_refresh;
  wd.userdata = a;
  if (plat_window_create(&wd, &a->window) != PLAT_OK)
    return UI_ERR_PLATFORM;
  /* the size is in CSS px, and how many pixels those are is known now */
  uint32_t dpi = plat_window_dpi(a->window);
  if (dpi != 96 && dpi != 0)
    plat_window_set_size(a->window, (int32_t)((int64_t)wd.width * dpi / 96),
                         (int32_t)((int64_t)wd.height * dpi / 96));
  return UI_OK;
}

ui_status ui_app_create(const ui_app_options *o, ui_app **out) {
  if (out == NULL)
    return UI_ERR_INVALID_ARG;
  *out = NULL;
  if (o == NULL || o->html_path == NULL)
    return UI_ERR_INVALID_ARG;
  ui_app *a = ui_mem_calloc(1, sizeof *a);
  if (a == NULL)
    return UI_ERR_NOMEM;
  a->headless = o->headless != 0;
  a->hw = o->width > 0 ? o->width : DEFAULT_W;
  a->hh = o->height > 0 ? o->height : DEFAULT_H;
  a->scale = 1;
  a->dirty = 1;
  ui_status st = UI_OK;

  text_options to = {0};
  to.use_system_fonts = 1;
  if (conc_pool_create(0, &a->pool) != CONC_OK) {
    st = UI_ERR_NOMEM;
    goto fail;
  }
  to.pool = a->pool;
  if (text_create(&to, &a->text) != TEXT_OK) {
    st = UI_ERR_NOMEM;
    goto fail;
  }
  text_layout_init(&a->tl, a->text);
  layout_text_measurer m;
  text_layout_measurer(&a->tl, &m);
  page_options po = {0};
  po.log = o->log;
  po.log_userdata = o->log_userdata;
  po.measurer = &m;
  /* the folder is known once the page is open: create the images with the
   * HTML file's folder now */
  {
    char folder[1024];
    snprintf(folder, sizeof folder, "%s", o->html_path);
    char *cut = NULL;
    for (char *c = folder; *c; ++c)
      if (*c == '/' || *c == '\\')
        cut = c;
    if (cut != NULL)
      *cut = '\0';
    else
      snprintf(folder, sizeof folder, ".");
    uint32_t size = o->image_atlas_size > 0 ? (uint32_t)o->image_atlas_size
                                            : DEFAULT_IMAGE_ATLAS;
    a->images = ui_images_create(folder, size);
    if (a->images == NULL) {
      st = UI_ERR_NOMEM;
      goto fail;
    }
  }
  a->media = ui_media_create(ui_images_folder(a->images), a->images,
                             a->headless, on_media, a);
  if (a->media == NULL) {
    st = UI_ERR_NOMEM;
    goto fail;
  }
  layout_replaced_handler rh;
  ui_media_handler(a->media, &rh);
  po.replaced = &rh;
  po.on_reload = o->on_reload;
  po.reload_userdata = o->reload_userdata;
  st = ui_create(o->html_path, &po, &a->ui);
  if (st != UI_OK)
    goto fail;
  ui_images_set_ui(a->images, a->ui);
  ui_media_set_ui(a->media, a->ui);
  if (dl_create(&a->list) != DL_OK) {
    st = UI_ERR_NOMEM;
    goto fail;
  }
  if (a->headless) {
    int w = o->width, h = o->height;
    size_from_page(a, &w, &h);
    a->hw = w > 0 ? w : DEFAULT_W;
    a->hh = h > 0 ? h : DEFAULT_H;
  }
  if (!a->headless) {
    if ((st = open_window(a, o)) != UI_OK)
      goto fail;
    ui_clipboard cb = {clipboard_get, clipboard_set, a->window};
    set_icon(a);
    ui_set_clipboard(a->ui, &cb); /* headless: ui's own clipboard */
  }

  render_desc rd = {0};
  if (a->headless) {
    rd.headless_width = (uint32_t)a->hw;
    rd.headless_height = (uint32_t)a->hh;
  } else {
    rd.instance_extensions =
        plat_vk_instance_extensions(&rd.instance_extension_count);
    rd.create_surface = surface_cb;
    rd.get_size = size_cb;
    rd.window_userdata = a->window;
    rd.vsync = 1;
  }
#ifndef NDEBUG
  rd.enable_validation = 1;
#endif
  rd.log = on_render_log;
  rd.log_userdata = a;
  if (render_create(&rd, &a->renderer) != RENDER_OK) {
    st = UI_ERR_PLATFORM;
    goto fail;
  }
  if (o->hot_reload) {
    watch_status ws = watch_create(page_folder(ui_page(a->ui)), DEBOUNCE_MS,
                                   on_watch, a, &a->watch);
    if (ws != WATCH_OK) {
      st = ws == WATCH_ERR_NOMEM ? UI_ERR_NOMEM : UI_ERR_IO;
      goto fail;
    }
  }
  *out = a;
  return UI_OK;
fail:
  ui_app_destroy(a);
  return st;
}

void ui_app_destroy(ui_app *a) {
  if (a == NULL)
    return;
  watch_destroy(a->watch); /* first: their threads may wake the window */
  if (a->files != NULL) {
    os_atomic_swap(&a->files->cancel, 1);
    os_thread_join(a->files->thread);
    free_job(a->files);
  }
  ui_media_destroy(a->media);
  render_destroy(a->renderer);
  plat_window_destroy(a->window);
  dl_destroy(a->list);
  ui_destroy(a->ui);
  ui_images_destroy(a->images);
  text_destroy(a->text);
  conc_pool_destroy(a->pool);
  ui_mem_free(a);
}
