/*
 * ui_media.c - see ui_media.h.
 */
#include "ui_mem.h"
#include "ui_media.h"

#include "media.h"
#include "ui_internal.h"
#include "ui_os.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAX_SRC 1024
#define BAR 40.0f     /* height of the controls, CSS px */
#define AUDIO_W 300.0f
#define STEP 5.0      /* seconds an arrow key moves */

typedef enum { DRAG_NONE, DRAG_TIME, DRAG_VOLUME } drag;

typedef struct entry {
  dom_node *el; /* NULL: freed, to be dropped */
  media *m;
  char *src;    /* what m plays, as written */
  int choice;   /* which <source> */
  int failed;   /* none can be played */
  float volume;
  int muted;
  double speed;
  int wants;    /* it was last told to play, not to pause */
  int started;  /* has played or moved: the poster is gone */
  media_state last; /* as of the last tick */
  double told;  /* the last position told */
  uint64_t shown; /* the last picture's serial */
  drag drag;
  /* the texture its picture is in; 0: none */
  int texture;
  uint64_t in_texture;
  int painted; /* by the last paint */
  media_picture picture;
} entry;

struct ui_media {
  ui *ui;
  ui_images *images;
  layout_replaced_handler image_handler;
  char *folder;
  int no_device;
  void (*notify)(void *ud);
  void *notify_ud;
  media_system *sys; /* once there is something to play */
  entry **e;
  size_t n, cap;
  int ticking;
  const dom_document *doc; /* scanned, as of this generation of styles */
  uint32_t generation;
};

/* --- elements ----------------------------------------------------------------- */

static int is_media(const dom_node *el) {
  return ui__is_element(el) &&
         (ui__tag_is(el, "video") || ui__tag_is(el, "audio"));
}

static int copy_attr(const dom_node *el, const char *name, char *out,
                     size_t cap) {
  size_t len = 0;
  const char *v = dom_attr(el, name, &len);
  if (v == NULL || len == 0 || len >= cap)
    return 0;
  memcpy(out, v, len);
  out[len] = '\0';
  return 1;
}

/* Its src, or that of its <source> number `choice`. */
static int source_of(const dom_node *el, int choice, char *out, size_t cap) {
  if (ui__has_attr(el, "src"))
    return choice == 0 && copy_attr(el, "src", out, cap);
  for (const dom_node *c = dom_first_child(el); c; c = dom_next_sibling(c))
    if (ui__is_element(c) && ui__tag_is(c, "source") && choice-- == 0)
      return copy_attr(c, "src", out, cap);
  return 0;
}

static void close_file(entry *en) {
  media_close(en->m);
  ui_mem_free(en->src);
  en->m = NULL;
  en->src = NULL;
  en->shown = en->in_texture = 0;
  en->told = 0;
  en->started = 0;
  memset(&en->last, 0, sizeof en->last);
  memset(&en->picture, 0, sizeof en->picture);
}

/* Opens what the element says it plays, if that is not open already. */
static void sync_file(ui_media *m, entry *en) {
  char src[MAX_SRC], path[MAX_SRC * 2];
  /* what failed is still the last choice there was */
  if (en->src != NULL &&
      source_of(en->el, en->choice - en->failed, src, sizeof src) &&
      strcmp(en->src, src) == 0) {
    media_set_loop(en->m, ui__has_attr(en->el, "loop"));
    return;
  }
  if (en->src != NULL) { /* something else now: from the first choice */
    close_file(en);
    en->choice = en->failed = en->wants = 0;
  }
  if (!source_of(en->el, en->choice, src, sizeof src))
    return;
  if (m->sys == NULL) {
    media_options o = {0};
    o.no_device = m->no_device;
    o.notify = m->notify;
    o.userdata = m->notify_ud;
    if (media_system_create(&o, &m->sys) != MEDIA_OK)
      return;
  }
  en->src = ui_mem_strdup(src);
  if (en->src == NULL)
    return;
  /* (a URL goes on as it is, and is then found to be no file) */
  const char *name = ui_local_path(m->folder, src, path, sizeof path) ? path
                                                                     : src;
  if (media_open(m->sys, name, &en->m) != MEDIA_OK) {
    ui_mem_free(en->src);
    en->src = NULL;
    return;
  }
  media_set_volume(en->m, en->volume, en->muted);
  media_set_speed(en->m, en->speed);
  media_set_loop(en->m, ui__has_attr(en->el, "loop"));
  if (ui__has_attr(en->el, "autoplay"))
    en->wants = 1;
  if (en->wants) {
    media_play(en->m);
    en->started = 1;
  }
  if (m->no_device)
    media_wait(en->m, 10000); /* the same every time */
}

static entry *find(const ui_media *m, const dom_node *el) {
  for (size_t i = 0; i < m->n; ++i)
    if (m->e[i]->el == el)
      return m->e[i];
  return NULL;
}

static entry *get(ui_media *m, dom_node *el) {
  if (!is_media(el))
    return NULL;
  entry *en = find(m, el);
  if (en == NULL) {
    if (m->n == m->cap) {
      size_t cap = m->cap ? m->cap * 2 : 4;
      entry **e = ui_mem_realloc(m->e, cap * sizeof *e);
      if (e == NULL)
        return NULL;
      m->e = e;
      m->cap = cap;
    }
    en = ui_mem_calloc(1, sizeof *en);
    if (en == NULL)
      return NULL;
    /* one that was never in the page has no style record yet, and only those
     * with one are missed when they are freed */
    style_set_state(ui__styles(m->ui), el, style_state(ui__styles(m->ui), el));
    en->el = el;
    en->volume = 1;
    en->speed = 1;
    en->muted = ui__has_attr(el, "muted");
    m->e[m->n++] = en;
  }
  sync_file(m, en);
  return en;
}

/* Every media element of the page, when the page has changed. */
static void scan(ui_media *m) {
  dom_document *doc = ui_document(m->ui);
  uint32_t gen = style_generation(ui__styles(m->ui));
  dom_node *root = dom_root(doc);
  if (doc == m->doc && gen == m->generation && dom_dirty(root) == 0)
    return;
  m->doc = doc;
  m->generation = gen;
  for (dom_node *n = root; n != NULL; n = dom_next_in_tree(root, n))
    if (is_media(n))
      get(m, n);
}

/* --- events ---------------------------------------------------------------------- */

/* One element's news. Returns 1 if it looks different. */
static int tick_one(ui_media *m, entry *en) {
  if (en->m == NULL)
    return 0;
  const media *of = en->m;
  media_state now;
  media_get(en->m, &now);
  media_state was = en->last;
  en->last = now;
  int look = 0;
#define FIRE(type)                                                             \
  do {                                                                         \
    ui__fire(m->ui, type, en->el);                                             \
    look = 1;                                                                  \
    if (en->el == NULL || en->m != of)                                         \
      return 1; /* a handler removed it, or gave it another file */            \
  } while (0)

  if (now.ready && !was.ready) {
    if (now.status != MEDIA_OK) {
      char next[MAX_SRC];
      ++en->choice;
      if (source_of(en->el, en->choice, next, sizeof next)) {
        close_file(en);
        sync_file(m, en);
        return 0;
      }
      en->failed = 1;
      FIRE(UI_EV_MEDIA_ERROR);
      return 1;
    }
    if (now.has_video)
      page_invalidate_layout(ui_page(m->ui)); /* it has a size now */
    FIRE(UI_EV_MEDIA_LOADED);
  }
  if (now.status != MEDIA_OK || !now.ready)
    return look;
  if (now.playing != was.playing)
    FIRE(now.playing ? UI_EV_MEDIA_PLAY : UI_EV_MEDIA_PAUSE);
  double moved = fabs(now.position - en->told);
  if (moved >= 0.24 || (moved > 0 && !now.playing)) {
    en->told = now.position;
    FIRE(UI_EV_MEDIA_TIME);
  }
  if (now.ended && !was.ended)
    FIRE(UI_EV_MEDIA_ENDED);
#undef FIRE
  media_picture p;
  if (now.has_video && media_picture_now(en->m, &p)) {
    look |= p.serial != en->shown;
    en->shown = p.serial;
    en->picture = p;
  }
  return look;
}

/* Drops the entries of freed elements. */
static void sweep(ui_media *m) {
  size_t keep = 0;
  for (size_t i = 0; i < m->n; ++i) {
    if (m->e[i]->el != NULL) {
      m->e[keep++] = m->e[i];
    } else {
      close_file(m->e[i]);
      ui_mem_free(m->e[i]);
    }
  }
  m->n = keep;
}

int ui_media_tick(ui_media *m) {
  if (m == NULL || m->ui == NULL || m->ticking)
    return 0;
  m->ticking = 1;
  scan(m);
  int look = 0;
  for (size_t i = 0; i < m->n; ++i) /* handlers may add more */
    if (m->e[i]->el != NULL)
      look |= tick_one(m, m->e[i]);
  sweep(m);
  m->ticking = 0;
  return look;
}

void ui_media_advance(ui_media *m, double ms) {
  if (m->sys == NULL || !m->no_device || !(ms > 0))
    return;
  if (ms > 10000)
    ms = 10000;
  media_system_mix(m->sys, NULL, (uint32_t)(ms * MEDIA_RATE / 1000 + 0.5));
}

int ui_media_file_changed(ui_media *m, const char *path) {
  char want[MAX_SRC], key[MAX_SRC];
  int any = 0;
  if (m == NULL)
    return 0;
  os_path_key(path, want, sizeof want);
  for (size_t i = 0; i < m->n; ++i) {
    entry *en = m->e[i];
    if (en->src == NULL || en->el == NULL)
      continue;
    os_path_key(en->src, key, sizeof key);
    if (strcmp(key, want) != 0)
      continue;
    en->choice = en->failed = 0;
    close_file(en);
    sync_file(m, en);
    any = 1;
  }
  return any;
}

/* --- for ui.c ------------------------------------------------------------------------ */

static ui_status op_get(void *ud, dom_node *el, ui_media_state *out) {
  entry *en = get(ud, el);
  if (en == NULL || en->m == NULL)
    return UI_ERR_INVALID_ARG;
  media_state s;
  media_get(en->m, &s);
  out->ready = s.ready;
  out->error = s.status != MEDIA_OK ? media_status_str(s.status) : NULL;
  out->has_audio = s.has_audio;
  out->has_video = s.has_video;
  out->width = (int)s.width;
  out->height = (int)s.height;
  out->duration = s.duration;
  out->time = s.position;
  out->playing = s.playing;
  out->ended = s.ended;
  out->seeking = s.seeking;
  out->volume = s.volume;
  out->muted = s.muted;
  out->speed = s.speed;
  out->title = s.title;
  out->artist = s.artist;
  return UI_OK;
}

static ui_status op_play(void *ud, dom_node *el, int on) {
  ui_media *m = ud;
  entry *en = get(m, el);
  if (en == NULL || en->m == NULL)
    return UI_ERR_INVALID_ARG;
  en->wants = on;
  if (on) {
    media_play(en->m);
    en->started = 1;
  } else {
    media_pause(en->m);
  }
  if (m->notify != NULL)
    m->notify(m->notify_ud); /* for the event */
  return UI_OK;
}

static ui_status op_seek(void *ud, dom_node *el, double seconds) {
  ui_media *m = ud;
  entry *en = get(m, el);
  if (en == NULL || en->m == NULL)
    return UI_ERR_INVALID_ARG;
  media_seek(en->m, seconds);
  en->started = 1;
  if (m->no_device)
    media_wait(en->m, 10000);
  if (m->notify != NULL)
    m->notify(m->notify_ud);
  return UI_OK;
}

static ui_status op_volume(void *ud, dom_node *el, float volume, int muted) {
  entry *en = get(ud, el);
  if (en == NULL)
    return UI_ERR_INVALID_ARG;
  en->volume = volume > 0 ? (volume < 1 ? volume : 1) : 0;
  en->muted = muted != 0;
  media_set_volume(en->m, en->volume, en->muted);
  return UI_OK;
}

static ui_status op_speed(void *ud, dom_node *el, double speed) {
  ui_media *m = ud;
  entry *en = get(m, el);
  if (en == NULL || !(speed > 0))
    return UI_ERR_INVALID_ARG;
  en->speed = speed;
  media_set_speed(en->m, speed);
  if (m->no_device)
    media_wait(en->m, 10000);
  return UI_OK;
}

static void op_forget(void *ud, const dom_node *el) {
  ui_media *m = ud;
  entry *en = find(m, el);
  if (en == NULL)
    return;
  en->el = NULL;
  if (!m->ticking)
    sweep(m);
}

static void op_clear(void *ud) {
  ui_media *m = ud;
  for (size_t i = 0; i < m->n; ++i)
    m->e[i]->el = NULL;
  m->doc = NULL;
  if (!m->ticking)
    sweep(m);
}

/* --- the controls: where things are --------------------------------------------------- */

typedef struct bar {
  layout_rect all, play, time, track, mute, volume;
} bar;

static const style_computed *text_style(void) {
  static style_computed s;
  s.font_family = "sans-serif";
  s.font_size = 12;
  s.font_weight = 400;
  s.line_height.unit = STYLE_UNIT_NORMAL;
  return &s;
}

static void clock_text(double s, char *out, size_t cap) {
  long t = s > 0 ? (long)s : 0;
  if (t >= 3600)
    snprintf(out, cap, "%ld:%02ld:%02ld", t / 3600, t / 60 % 60, t % 60);
  else
    snprintf(out, cap, "%ld:%02ld", t / 60, t % 60);
}

static void time_text(const media_state *s, char out[48]) {
  char at[20], of[20];
  clock_text(s->position, at, sizeof at);
  clock_text(s->duration, of, sizeof of);
  snprintf(out, 48, "%s / %s", at, of);
}

static float text_width(const ui *u, const char *s) {
  layout_text_measurer ms;
  layout_get_measurer(ui__layout(u), &ms);
  return ms.advance(s, strlen(s), text_style(), ms.userdata);
}

/* The controls in a content box w x h, from its corner. Narrow ones leave
 * out the volume, then the time. */
static bar bar_of(const ui_media *m, const media_state *s, float w, float h) {
  bar b;
  memset(&b, 0, sizeof b);
  float bh = h < BAR ? h : BAR, y = h - bh;
  char t[48];
  time_text(s, t);
  float tw = text_width(m->ui, t) + 8;
  layout_rect all = {0, y, w, bh}, play = {4, y, 32, bh};
  b.all = all;
  b.play = play;
  float left = 40, right = w - 12;
  if (w >= 260) {
    layout_rect v = {right - 56, y, 56, bh};
    b.volume = v;
    right -= 60;
  }
  if (w >= 160) {
    layout_rect q = {right - 28, y, 28, bh};
    b.mute = q;
    right -= 36;
  }
  if (right - left > tw + 40) {
    layout_rect r = {left, y, tw, bh};
    b.time = r;
    left += tw + 4;
  }
  layout_rect k = {left, y, right > left ? right - left : 0, bh};
  b.track = k;
  return b;
}

static int inside(layout_rect r, float x, float y) {
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/* Playing videos show their controls only under the pointer. */
static int controls_shown(const ui_media *m, const entry *en) {
  if (!ui__has_controls(en->el))
    return 0;
  return ui__tag_is(en->el, "audio") || !en->last.playing ||
         en->drag != DRAG_NONE ||
         (style_state(ui__styles(m->ui), en->el) & STYLE_STATE_HOVER) != 0;
}

static void op_drag(void *ud, dom_node *el, float x, float y) {
  ui_media *m = ud;
  entry *en = find(m, el);
  layout_box_info bi;
  (void)y;
  if (en == NULL || en->m == NULL || en->drag == DRAG_NONE ||
      !layout_box(ui__layout(m->ui), el, &bi))
    return;
  media_state s;
  media_get(en->m, &s);
  bar b = bar_of(m, &s, bi.content_box.w, bi.content_box.h);
  layout_rect r = en->drag == DRAG_TIME ? b.track : b.volume;
  float f = r.w > 0 ? (x - bi.content_box.x - r.x) / r.w : 0;
  f = f < 0 ? 0 : f > 1 ? 1 : f;
  if (en->drag == DRAG_TIME)
    op_seek(m, el, f * s.duration);
  else
    op_volume(m, el, f, 0);
}

static int op_down(void *ud, dom_node *el, float x, float y) {
  ui_media *m = ud;
  entry *en = get(m, el);
  layout_box_info bi;
  if (en == NULL || en->m == NULL || !controls_shown(m, en) ||
      !layout_box(ui__layout(m->ui), el, &bi))
    return 0;
  media_state s;
  media_get(en->m, &s);
  bar b = bar_of(m, &s, bi.content_box.w, bi.content_box.h);
  float bx = x - bi.content_box.x, by = y - bi.content_box.y;
  en->drag = DRAG_NONE;
  if (!inside(b.all, bx, by))
    return 0;
  if (inside(b.play, bx, by))
    op_play(m, el, !s.playing);
  else if (inside(b.mute, bx, by))
    op_volume(m, el, en->volume, !en->muted);
  else if (inside(b.volume, bx, by))
    en->drag = DRAG_VOLUME;
  else if (inside(b.track, bx, by) && s.duration > 0)
    en->drag = DRAG_TIME;
  op_drag(m, el, x, y);
  return 1;
}

static void op_up(void *ud, dom_node *el) {
  entry *en = find(ud, el);
  if (en != NULL)
    en->drag = DRAG_NONE;
}

static void op_click(void *ud, dom_node *el) {
  entry *en = get(ud, el);
  if (en != NULL && en->m != NULL && ui__tag_is(el, "video"))
    op_play(ud, el, !en->last.playing);
}

static int op_key(void *ud, dom_node *el, const plat_event *e) {
  entry *en = get(ud, el);
  if (en == NULL || en->m == NULL || (e->mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT)))
    return 0;
  media_state s;
  media_get(en->m, &s);
  switch (e->key) {
  case PLAT_KEY_SPACE:
  case PLAT_KEY_ENTER:
    if (!e->repeat)
      op_play(ud, el, !s.playing);
    return 1;
  case PLAT_KEY_LEFT:
    op_seek(ud, el, s.position - STEP);
    return 1;
  case PLAT_KEY_RIGHT:
    op_seek(ud, el, s.position + STEP);
    return 1;
  case PLAT_KEY_UP:
  case PLAT_KEY_DOWN:
    op_volume(ud, el, en->volume + (e->key == PLAT_KEY_UP ? 0.1f : -0.1f), 0);
    return 1;
  case 'M':
    op_volume(ud, el, en->volume, !en->muted);
    return 1;
  default:
    return 0;
  }
}

/* --- painting ------------------------------------------------------------------------- */

static dl_color shade(uint8_t v, float a) {
  dl_color c = {v, v, v, (uint8_t)(a * 255 + 0.5f)};
  return c;
}

/* The right (or left) half of a square on its tip: a triangle hw wide and
 * 2 hh high, its upright side at x. */
static void triangle(dl_list *l, float x, float cy, float hw, float hh,
                     int left, dl_color c) {
  dl_push_clip(l, dl_make_rect(left ? x - hw : x, cy - hh, hw, hh * 2),
               dl_uniform_radii(0));
  dl_matrix m = {hw, hh, -hw, hh, x, cy};
  dl_push_transform(l, m);
  dl_fill_rect(l, dl_make_rect(-0.5f, -0.5f, 1, 1), c);
  dl_pop_transform(l);
  dl_pop_clip(l);
}

/* A slider in r (CSS px from the box's corner at x0, y0), filled to f. */
static void slider(dl_list *l, layout_rect r, float x0, float y0, float s,
                   float f, dl_color rail, dl_color ink) {
  if (r.w <= 0)
    return;
  f = f < 0 ? 0 : f > 1 ? 1 : f;
  float x = x0 + r.x * s, cy = y0 + (r.y + r.h / 2) * s, w = r.w * s;
  dl_radii round = dl_uniform_radii(2 * s);
  dl_fill_rounded_rect(l, dl_make_rect(x, cy - 2 * s, w, 4 * s), round, rail);
  dl_fill_rounded_rect(l, dl_make_rect(x, cy - 2 * s, w * f, 4 * s), round,
                       ink);
  dl_fill_rounded_rect(
      l, dl_make_rect(x + w * f - 6 * s, cy - 6 * s, 12 * s, 12 * s),
      dl_uniform_radii(6 * s), ink);
}

static void paint_controls(ui_media *m, const entry *en, dl_list *l,
                           dl_rect r, float opacity) {
  ui *u = m->ui;
  float s = u->scale;
  int dark = ui__tag_is(en->el, "video"); /* over the picture */
  dl_color ink = shade(dark ? 255 : 32, opacity);
  dl_color rail = shade(dark ? 255 : 32, 0.3f * opacity);
  media_state st;
  media_get(en->m, &st);
  bar b = bar_of(m, &st, r.w / s, r.h / s);
  dl_rect all = {r.x, r.y + b.all.y * s, r.w, b.all.h * s};
  if (dark)
    dl_fill_rect(l, all, shade(0, 0.55f * opacity));
  else
    dl_fill_rounded_rect(l, all, dl_uniform_radii(all.h / 2),
                         shade(240, opacity));
  float cy = all.y + all.h / 2;
  float x = r.x + (b.play.x + b.play.w / 2) * s;
  if (st.playing) {
    dl_fill_rect(l, dl_make_rect(x - 6 * s, cy - 7 * s, 4 * s, 14 * s), ink);
    dl_fill_rect(l, dl_make_rect(x + 2 * s, cy - 7 * s, 4 * s, 14 * s), ink);
  } else {
    triangle(l, x - 5 * s, cy, 12 * s, 8 * s, 0, ink);
  }
  if (b.time.w > 0 && u->paint_text != NULL) {
    char t[48];
    time_text(&st, t);
    layout_text_measurer ms;
    layout_get_measurer(ui__layout(u), &ms);
    layout_font_metrics fm = ms.metrics(text_style(), ms.userdata);
    layout_text_run run;
    memset(&run, 0, sizeof run);
    run.style = text_style();
    run.text = t;
    run.len = strlen(t);
    run.x = r.x + b.time.x * s;
    run.baseline = cy + (fm.ascent - fm.descent) / 2 * s;
    run.width = text_width(u, t) * s;
    run.ascent = fm.ascent * s;
    run.descent = fm.descent * s;
    run.opacity = 1;
    u->paint_text(l, &run, ink, u->paint_ud);
  }
  slider(l, b.track, r.x, r.y, s,
         st.duration > 0 ? (float)(st.position / st.duration) : 0, rail, ink);
  if (b.mute.w > 0) {
    float mx = r.x + (b.mute.x + b.mute.w / 2) * s;
    int silent = st.muted || st.volume == 0;
    dl_color c = silent ? shade(dark ? 255 : 32, 0.5f * opacity) : ink;
    dl_fill_rect(l, dl_make_rect(mx - 7 * s, cy - 3 * s, 5 * s, 6 * s), c);
    triangle(l, mx + 2 * s, cy, 8 * s, 8 * s, 1, c);
    if (silent) { /* crossed out */
      dl_matrix turn = {0.7071f, 0.7071f, -0.7071f, 0.7071f, mx, cy};
      dl_push_transform(l, turn);
      dl_fill_rect(l, dl_make_rect(-10 * s, -s, 20 * s, 2 * s), ink);
      dl_pop_transform(l);
    } else {
      dl_fill_rounded_rect(l, dl_make_rect(mx + 5 * s, cy - 4 * s, 2 * s, 8 * s),
                           dl_uniform_radii(s), c);
    }
  }
  slider(l, b.volume, r.x, r.y, s, st.muted ? 0 : st.volume, rail, ink);
}

/* A texture that no other element's picture is in. */
static int claim_texture(ui_media *m, entry *en) {
  if (en->texture != 0)
    return en->texture;
  for (int t = 1; t <= DL_TEXTURES; ++t) {
    int used = 0;
    for (size_t i = 0; i < m->n; ++i)
      used |= m->e[i]->texture == t;
    if (!used)
      return en->texture = t;
  }
  for (size_t i = 0; i < m->n; ++i) /* take one that is not in view */
    if (m->e[i]->texture != 0 && !m->e[i]->painted) {
      en->texture = m->e[i]->texture;
      m->e[i]->texture = 0;
      en->in_texture = m->e[i]->in_texture = 0;
      return en->texture;
    }
  return 0;
}

static void paint_picture(ui_media *m, entry *en, dl_list *l, dl_rect r,
                          dl_radii radii, float opacity) {
  const media_picture *p = &en->picture;
  int texture = claim_texture(m, en);
  if (texture == 0)
    return;
  en->painted = 1;
  dl_rect o = ui_object_rect(m->ui, en->el, r, (float)en->last.width,
                             (float)en->last.height);
  float k = dl_scale(l);
  media_set_drawn_size(en->m, (uint32_t)ceilf(o.w * k),
                       (uint32_t)ceilf(o.h * k));
  dl_color full = {255, 255, 255, (uint8_t)(opacity * 255 + 0.5f)};
  dl_rect uv = {0, 0, (float)p->width, (float)p->height};
  if (p->turn == 0 && memcmp(&o, &r, sizeof o) == 0) {
    dl_texture(l, r, radii, texture, uv, full);
    return;
  }
  dl_push_clip(l, r, radii);
  /* about the middle, where it lies on its side or not */
  static const int8_t cos4[4] = {1, 0, -1, 0}, sin4[4] = {0, 1, 0, -1};
  int q = p->turn / 90 % 4;
  dl_matrix turn = {cos4[q],      sin4[q],
                    (float)-sin4[q], cos4[q],
                    o.x + o.w / 2, o.y + o.h / 2};
  float w = q % 2 ? o.h : o.w, h = q % 2 ? o.w : o.h;
  dl_push_transform(l, turn);
  dl_texture(l, dl_make_rect(-w / 2, -h / 2, w, h), dl_uniform_radii(0),
             texture, uv, full);
  dl_pop_transform(l);
  dl_pop_clip(l);
}

static void paint_cb(void *ud, const dom_node *el, dl_list *l, dl_rect r,
                     dl_radii radii, float opacity) {
  ui_media *m = ud;
  if (!is_media(el)) {
    m->image_handler.paint(m->image_handler.userdata, el, l, r, radii,
                           opacity);
    return;
  }
  entry *en = find(m, el);
  char poster[MAX_SRC];
  int wants_poster = ui__tag_is(el, "video") &&
                     copy_attr(el, "poster", poster, sizeof poster);
  int have = en != NULL && en->picture.rgba != NULL;
  if (!(wants_poster && (!have || !en->started) &&
        ui_images_draw(m->images, poster, el, l, r, radii, opacity)) &&
      have)
    paint_picture(m, en, l, r, radii, opacity);
  if (en != NULL && en->m != NULL && controls_shown(m, en))
    paint_controls(m, en, l, r, opacity);
}

static int size_cb(void *ud, const dom_node *el, float *w, float *h) {
  ui_media *m = ud;
  if (!is_media(el))
    return m->image_handler.size(m->image_handler.userdata, el, w, h);
  if (ui__tag_is(el, "audio")) {
    *w = AUDIO_W;
    *h = BAR;
    return LAYOUT_REPLACED_NO_RATIO;
  }
  char poster[MAX_SRC];
  const entry *en = find(m, el);
  if (en != NULL && en->last.has_video) {
    *w = (float)en->last.width;
    *h = (float)en->last.height;
  } else if (copy_attr(el, "poster", poster, sizeof poster)) {
    ui_images_size(m->images, poster, w, h);
  }
  return LAYOUT_REPLACED;
}

int ui_media_upload(ui_media *m, int *texture, const uint8_t **rgba,
                    uint32_t *w, uint32_t *h) {
  for (size_t i = 0; m != NULL && i < m->n; ++i) {
    entry *en = m->e[i];
    if (!en->painted)
      continue;
    en->painted = 0;
    if (en->in_texture == en->picture.serial)
      continue;
    en->in_texture = en->picture.serial;
    *texture = en->texture;
    *rgba = en->picture.rgba;
    *w = en->picture.width;
    *h = en->picture.height;
    return 1;
  }
  return 0;
}

/* --- lifecycle --------------------------------------------------------------------------- */

ui_media *ui_media_create(const char *folder, ui_images *images,
                          int no_device, void (*notify)(void *ud), void *ud) {
  ui_media *m = ui_mem_calloc(1, sizeof *m);
  if (m == NULL)
    return NULL;
  m->folder = ui_mem_strdup(folder);
  if (m->folder == NULL) {
    ui_mem_free(m);
    return NULL;
  }
  m->images = images;
  m->no_device = no_device;
  m->notify = notify;
  m->notify_ud = ud;
  ui_images_handler(images, &m->image_handler);
  return m;
}

void ui_media_set_ui(ui_media *m, ui *u) {
  static const media_ops ops = {
      .get = op_get,       .play = op_play,     .seek = op_seek,
      .volume = op_volume, .speed = op_speed, .mouse_down = op_down, .mouse_drag = op_drag,
      .mouse_up = op_up,
      .click = op_click,   .key = op_key,       .forget = op_forget,
      .clear = op_clear};
  m->ui = u;
  ui__set_media(u, &ops, m);
}

void ui_media_handler(ui_media *m, layout_replaced_handler *out) {
  out->size = size_cb;
  out->paint = paint_cb;
  out->userdata = m;
}

void ui_media_destroy(ui_media *m) {
  if (m == NULL)
    return;
  if (m->ui != NULL)
    ui__set_media(m->ui, NULL, NULL);
  for (size_t i = 0; i < m->n; ++i) {
    close_file(m->e[i]);
    ui_mem_free(m->e[i]);
  }
  media_system_destroy(m->sys);
  ui_mem_free(m->e);
  ui_mem_free(m->folder);
  ui_mem_free(m);
}
