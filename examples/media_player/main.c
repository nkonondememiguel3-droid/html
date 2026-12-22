/*
 * media_player - plays the audio and video files of its media folder, and
 * any others chosen in the system's file dialog.
 *
 *   media_player                       the player, in a window
 *   media_player file...               with these in the playlist too
 *   media_player --selftest            check it offscreen
 *   media_player --screenshot f.ppm [width height]
 *
 * Everything on screen is index.html and app.css; this file is what the
 * buttons do. One <video> plays all files, music as well. Run it from this
 * folder (./scripts/run-example.sh media_player does).
 *
 * Keys: Space plays and pauses, Left and Right move 5 seconds, Up and Down
 * change the volume, M mutes, N and P go to the next and previous file.
 */
#include "ui_app.h"
#include "ui_mem.h"
#include "ui_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEDIA_FOLDER "media"

static const plat_file_filter k_filters[] = {
    {"Music and videos",
     "*.mp3;*.flac;*.wav;*.ogg;*.oga;*.opus;*.m4a;*.aac;*.wma;"
     "*.mp4;*.m4v;*.webm;*.mkv;*.mov;*.avi;*.ogv;*.mpg;*.mpeg;*.wmv;*.3gp"},
    {"All files", "*"}};

/* One file of the playlist. Its row is the <li> with the id "item<id>". */
typedef struct track {
  int id;
  char *path;
} track;

typedef struct player {
  ui_app *app;
  ui *u;
  track *tracks;
  int count, cap, next_id;
  int current; /* index, or -1 */
  int shuffle, repeat;
  float volume;
  int muted;
  const char *dragging; /* the id of the slider held, or NULL */
} player;

/* --- small helpers ------------------------------------------------------------ */

static dom_node *by_id(const player *p, const char *id) {
  return dom_get_by_id(ui_document(p->u), id);
}

static void set_text(const player *p, const char *id, const char *text) {
  dom_node *n = by_id(p, id);
  char *old = NULL;
  size_t len;
  if (n == NULL || dom_text_content(n, &old, &len) != DOM_OK)
    return;
  if (strcmp(old, text) != 0) /* nothing is laid out again for nothing */
    dom_set_text(n, text, strlen(text));
  dom_free(old);
}

static void set_class(dom_node *n, const char *name, int on) {
  if (n == NULL || dom_has_class(n, name) == (on != 0))
    return;
  if (on)
    dom_add_class(n, name);
  else
    dom_remove_class(n, name);
}

static void set_width(const player *p, const char *slider, double part) {
  char style[40];
  dom_node *fill = by_id(p, slider);
  for (fill = fill ? dom_first_child(fill) : NULL;
       fill != NULL && dom_type(fill) != DOM_NODE_ELEMENT;
       fill = dom_next_sibling(fill)) {
  }
  part = part < 0 ? 0 : part > 1 ? 1 : part;
  snprintf(style, sizeof style, "width: %.2f%%", part * 100);
  size_t len;
  const char *was = fill ? dom_attr(fill, "style", &len) : NULL;
  if (fill != NULL && (was == NULL || strcmp(was, style) != 0))
    dom_set_attr(fill, "style", style);
}

static void clock_text(double seconds, char *out, size_t size) {
  long s = seconds > 0 ? (long)seconds : 0;
  if (s >= 3600)
    snprintf(out, size, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
  else
    snprintf(out, size, "%ld:%02ld", s / 60, s % 60);
}

/* "/music/A song.mp3" -> "A song" */
static void name_of(const char *path, char *out, size_t size) {
  const char *name = path;
  for (const char *c = path; *c; ++c)
    if (*c == '/' || *c == '\\')
      name = c + 1;
  snprintf(out, size, "%s", name);
  char *dot = strrchr(out, '.');
  if (dot != NULL && dot != out)
    *dot = '\0';
}

static dom_node *row_of(const player *p, int id) {
  char name[24];
  snprintf(name, sizeof name, "item%d", id);
  return by_id(p, name);
}

/* --- what is on screen ---------------------------------------------------------- */

static void show_state(player *p) {
  ui_media_state s;
  dom_node *body = dom_body(ui_document(p->u));
  int any = ui_media_get(p->u, by_id(p, "player"), &s) == UI_OK;
  char at[24], of[24], name[256];
  clock_text(s.time, at, sizeof at);
  clock_text(s.duration, of, sizeof of);
  set_text(p, "at", at);
  set_text(p, "of", of);
  set_width(p, "seek", s.duration > 0 ? s.time / s.duration : 0);
  set_width(p, "volume", p->muted ? 0 : p->volume);
  set_class(by_id(p, "mute"), "on", p->muted);
  set_text(p, "mute", p->muted ? "Muted" : "Sound");
  set_class(by_id(p, "shuffle"), "on", p->shuffle);
  set_class(by_id(p, "repeat"), "on", p->repeat);
  set_class(body, "playing", any && s.playing);
  set_class(body, "video", any && s.has_video);
  dom_node *icon = dom_first_child(by_id(p, "play"));
  set_class(icon, "pause", any && s.playing);
  set_class(icon, "play", !(any && s.playing));
  if (p->current >= 0) {
    name_of(p->tracks[p->current].path, name, sizeof name);
    set_text(p, "title", any && s.title[0] ? s.title : name);
    set_text(p, "artist", any ? s.artist : "");
  } else {
    set_text(p, "title", "Nothing playing");
    set_text(p, "artist", "");
  }
}

static dom_node *add_child(dom_node *parent, const char *tag, const char *cls,
                           const char *text) {
  dom_node *n = NULL;
  if (dom_create_element(dom_owner(parent), tag, &n) != DOM_OK)
    return NULL;
  dom_set_attr(n, "class", cls);
  if (text != NULL)
    dom_set_text(n, text, strlen(text));
  dom_append(parent, n);
  return n;
}

static void show_row(player *p, const track *t) {
  char id[24], name[256];
  dom_node *list = by_id(p, "list"), *row = NULL;
  if (list == NULL ||
      dom_create_element(ui_document(p->u), "li", &row) != DOM_OK)
    return;
  snprintf(id, sizeof id, "item%d", t->id);
  dom_set_attr(row, "id", id);
  name_of(t->path, name, sizeof name);
  add_child(row, "span", "name", name);
  add_child(row, "span", "length", "");
  add_child(row, "button", "drop", "\xC3\x97");
  dom_append(list, row);
}

/* --- the playlist ----------------------------------------------------------------- */

static int index_of_row(const player *p, const dom_node *row) {
  size_t len;
  const char *id = row ? dom_attr(row, "id", &len) : NULL;
  if (id == NULL || strncmp(id, "item", 4) != 0)
    return -1;
  int want = atoi(id + 4);
  for (int i = 0; i < p->count; ++i)
    if (p->tracks[i].id == want)
      return i;
  return -1;
}

/* Returns its index; the one it has if the file is there already. */
static int add_track(player *p, const char *path) {
  for (int i = 0; i < p->count; ++i)
    if (strcmp(p->tracks[i].path, path) == 0)
      return i;
  if (p->count == p->cap) {
    int cap = p->cap ? p->cap * 2 : 16;
    track *t = ui_mem_realloc(p->tracks, (size_t)cap * sizeof *t);
    if (t == NULL)
      return -1;
    p->tracks = t;
    p->cap = cap;
  }
  track *t = &p->tracks[p->count];
  t->path = ui_mem_strdup(path);
  if (t->path == NULL)
    return -1;
  t->id = ++p->next_id;
  show_row(p, t);
  return p->count++;
}

static void choose(player *p, int i, int play) {
  dom_node *video = by_id(p, "player");
  if (p->current >= 0)
    set_class(row_of(p, p->tracks[p->current].id), "current", 0);
  p->current = i;
  set_text(p, "message", "");
  if (i < 0) {
    dom_remove_attr(video, "src");
    ui_media_pause(p->u, video);
  } else {
    set_class(row_of(p, p->tracks[i].id), "current", 1);
    dom_set_attr(video, "src", p->tracks[i].path);
    ui_media_set_volume(p->u, video, p->volume, p->muted);
    if (play)
      ui_media_play(p->u, video);
  }
  show_state(p);
}

/* The next file to play, or the previous; -1 at the end. */
static int neighbour(const player *p, int step) {
  if (p->count == 0)
    return -1;
  if (p->shuffle && p->count > 1) {
    int i = rand() % (p->count - 1);
    return i >= p->current ? i + 1 : i; /* not the same again */
  }
  int i = p->current + step;
  if (i >= 0 && i < p->count)
    return i;
  return p->repeat ? (i + p->count) % p->count : -1;
}

static void go(player *p, int step) {
  int i = neighbour(p, step);
  if (i >= 0)
    choose(p, i, 1);
}

static void remove_track(player *p, int i) {
  int was_current = i == p->current;
  dom_remove(row_of(p, p->tracks[i].id));
  ui_mem_free(p->tracks[i].path);
  memmove(&p->tracks[i], &p->tracks[i + 1],
          (size_t)(p->count - i - 1) * sizeof *p->tracks);
  --p->count;
  if (was_current) {
    p->current = -1;
    choose(p, p->count == 0 ? -1 : i < p->count ? i : p->count - 1, 0);
  } else if (i < p->current) {
    --p->current;
  }
}

typedef struct names {
  char **v;
  size_t n, cap;
} names;

static int is_media_name(const char *name) {
  char want[16];
  const char *dot = strrchr(name, '.');
  size_t len = dot != NULL ? strlen(dot) : 0;
  if (len < 2 || len + 3 > sizeof want)
    return 0;
  snprintf(want, sizeof want, "*%s;", dot);
  for (char *c = want; *c; ++c)
    *c = (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
  char all[256];
  snprintf(all, sizeof all, "%s;", k_filters[0].patterns);
  return strstr(all, want) != NULL;
}

static void on_name(const char *name, int is_folder, void *userdata) {
  names *l = userdata;
  if (is_folder || !is_media_name(name))
    return;
  if (l->n == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 32;
    char **v = ui_mem_realloc(l->v, cap * sizeof *v);
    if (v == NULL)
      return;
    l->v = v;
    l->cap = cap;
  }
  l->v[l->n] = ui_mem_strdup(name);
  l->n += l->v[l->n] != NULL;
}

static int by_name(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

static void add_folder(player *p, const char *folder) {
  names l = {0};
  os_list_folder(folder, on_name, &l);
  if (l.n > 1)
    qsort(l.v, l.n, sizeof *l.v, by_name);
  for (size_t i = 0; i < l.n; ++i) {
    char path[OS_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", folder, l.v[i]);
    add_track(p, path);
    ui_mem_free(l.v[i]);
  }
  ui_mem_free(l.v);
}

/* The system's file dialog was closed. */
static void on_picked(ui_app *app, const char *const *paths, size_t count,
                      void *userdata) {
  player *p = userdata;
  (void)app;
  int first = -1;
  for (size_t i = 0; i < count; ++i) {
    int at = add_track(p, paths[i]);
    first = first < 0 ? at : first;
  }
  if (first >= 0)
    choose(p, first, 1);
}

/* --- buttons ------------------------------------------------------------------------ */

static void toggle_play(player *p) {
  ui_media_state s;
  dom_node *video = by_id(p, "player");
  if (p->current < 0) {
    go(p, 1);
    return;
  }
  if (ui_media_get(p->u, video, &s) == UI_OK && s.playing)
    ui_media_pause(p->u, video);
  else
    ui_media_play(p->u, video);
}

static void on_play(ui *u, ui_event *ev, void *ud) {
  (void)u, (void)ev;
  toggle_play(ud);
}

static void on_next(ui *u, ui_event *ev, void *ud) {
  (void)u, (void)ev;
  go(ud, 1);
}

static void on_prev(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  ui_media_state s;
  (void)ev;
  /* back to the start first, as players do */
  if (ui_media_get(u, by_id(p, "player"), &s) == UI_OK && s.time > 3)
    ui_media_seek(u, by_id(p, "player"), 0);
  else
    go(p, -1);
}

static void on_shuffle(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  (void)u, (void)ev;
  p->shuffle = !p->shuffle;
  show_state(p);
}

static void on_repeat(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  (void)u, (void)ev;
  p->repeat = !p->repeat;
  show_state(p);
}

static void set_volume(player *p, float volume, int muted) {
  p->volume = volume < 0 ? 0 : volume > 1 ? 1 : volume;
  p->muted = muted;
  ui_media_set_volume(p->u, by_id(p, "player"), p->volume, muted);
  show_state(p);
}

static void on_mute(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  (void)u, (void)ev;
  set_volume(p, p->volume, !p->muted);
}

static void on_open(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  (void)u, (void)ev;
  ui_app_pick_files(p->app, "Add to the playlist", k_filters, 2, 1, on_picked,
                    p);
}

static void on_row(ui *u, ui_event *ev, void *ud) {
  int i = index_of_row(ud, ev->current);
  (void)u;
  if (i >= 0)
    choose(ud, i, 1);
}

static void on_drop(ui *u, ui_event *ev, void *ud) {
  int i = index_of_row(ud, dom_parent(ev->current));
  (void)u;
  ui_stop_propagation(ev); /* the row would play */
  if (i >= 0)
    remove_track(ud, i);
}

/* --- the sliders --------------------------------------------------------------------- */

static void slide(player *p, float x) {
  layout_rect r;
  ui_media_state s;
  dom_node *slider = by_id(p, p->dragging);
  if (!layout_bounding_box(page_layout(ui_page(p->u)), slider, &r) || r.w <= 0)
    return;
  float part = (x - r.x) / r.w;
  part = part < 0 ? 0 : part > 1 ? 1 : part;
  if (strcmp(p->dragging, "volume") == 0)
    set_volume(p, part, 0);
  else if (ui_media_get(p->u, by_id(p, "player"), &s) == UI_OK)
    ui_media_seek(p->u, by_id(p, "player"), part * s.duration);
  show_state(p);
}

static void on_slider_down(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  (void)u;
  p->dragging = ev->current == by_id(p, "volume") ? "volume" : "seek";
  slide(p, ev->x);
}

static void on_move(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  (void)u;
  if (p->dragging != NULL)
    slide(p, ev->x);
}

static void on_up(ui *u, ui_event *ev, void *ud) {
  (void)u, (void)ev;
  ((player *)ud)->dragging = NULL;
}

/* --- keys and what the file being played reports -------------------------------------- */

static void on_key(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  dom_node *video = by_id(p, "player");
  ui_media_state s;
  if (ev->mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT))
    return;
  ui_media_get(u, video, &s);
  switch (ev->key) {
  case PLAT_KEY_SPACE:
    if (!ev->repeat)
      toggle_play(p);
    break;
  case PLAT_KEY_LEFT: ui_media_seek(u, video, s.time - 5); break;
  case PLAT_KEY_RIGHT: ui_media_seek(u, video, s.time + 5); break;
  case PLAT_KEY_UP: set_volume(p, p->volume + 0.05f, 0); break;
  case PLAT_KEY_DOWN: set_volume(p, p->volume - 0.05f, 0); break;
  case 'M': set_volume(p, p->volume, !p->muted); break;
  case 'N': go(p, 1); break;
  case 'P': go(p, -1); break;
  default: return;
  }
  ui_prevent_default(ev); /* no scrolling, no second click on a button */
}

static void on_media(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  ui_media_state s;
  if (ev->type == UI_EV_MEDIA_LOADED && p->current >= 0 &&
      ui_media_get(u, ev->target, &s) == UI_OK) {
    /* now its length is known */
    char length[24];
    dom_node *n = row_of(p, p->tracks[p->current].id);
    clock_text(s.duration, length, sizeof length);
    for (n = n ? dom_first_child(n) : NULL; n; n = dom_next_sibling(n))
      if (dom_has_class(n, "length"))
        dom_set_text(n, length, strlen(length));
  }
  if (ev->type == UI_EV_MEDIA_ENDED)
    go(p, 1);
  show_state(p);
}

static void on_error(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  ui_media_state s;
  char text[200];
  if (p->current < 0 || ui_media_get(u, ev->target, &s) != UI_OK)
    return;
  set_class(row_of(p, p->tracks[p->current].id), "broken", 1);
  snprintf(text, sizeof text, "This file cannot be played: %s.", s.error);
  set_text(p, "message", text);
  show_state(p);
}

/* --- main -------------------------------------------------------------------------------- */

static void connect(player *p) {
  ui *u = p->u;
  ui_on(u, "#play", UI_EV_CLICK, on_play, p);
  ui_on(u, "#player", UI_EV_CLICK, on_play, p);
  ui_on(u, "#next", UI_EV_CLICK, on_next, p);
  ui_on(u, "#prev", UI_EV_CLICK, on_prev, p);
  ui_on(u, "#shuffle", UI_EV_CLICK, on_shuffle, p);
  ui_on(u, "#repeat", UI_EV_CLICK, on_repeat, p);
  ui_on(u, "#mute", UI_EV_CLICK, on_mute, p);
  ui_on(u, "#open", UI_EV_CLICK, on_open, p);
  ui_on(u, "#list .drop", UI_EV_CLICK, on_drop, p); /* before the row's */
  ui_on(u, "#list li", UI_EV_CLICK, on_row, p);
  ui_on(u, ".slider", UI_EV_MOUSE_DOWN, on_slider_down, p);
  ui_on(u, "html", UI_EV_MOUSE_MOVE, on_move, p);
  ui_on(u, "html", UI_EV_MOUSE_UP, on_up, p);
  ui_on(u, "html", UI_EV_KEY_DOWN, on_key, p);
  ui_on(u, "#player", UI_EV_MEDIA_LOADED, on_media, p);
  ui_on(u, "#player", UI_EV_MEDIA_PLAY, on_media, p);
  ui_on(u, "#player", UI_EV_MEDIA_PAUSE, on_media, p);
  ui_on(u, "#player", UI_EV_MEDIA_TIME, on_media, p);
  ui_on(u, "#player", UI_EV_MEDIA_ENDED, on_media, p);
  ui_on(u, "#player", UI_EV_MEDIA_ERROR, on_error, p);
}

static int selftest(player *p, const char *screenshot, int w, int h);

int main(int argc, char **argv) {
  int test = argc >= 2 && strcmp(argv[1], "--selftest") == 0;
  const char *shot =
      argc >= 3 && strcmp(argv[1], "--screenshot") == 0 ? argv[2] : NULL;
  int headless = test || shot != NULL;
  ui_app_options o = {0};
  o.html_path = "index.html";
  o.title = "Media player";
  o.headless = headless;
  o.width = shot != NULL && argc >= 5 ? atoi(argv[3]) : 900;
  o.height = shot != NULL && argc >= 5 ? atoi(argv[4]) : 600;

  player p = {0};
  p.current = -1;
  p.volume = 0.8f;
  ui_status st = ui_app_create(&o, &p.app);
  if (st != UI_OK) {
    fprintf(stderr, "media_player: %s (run it from examples/media_player)\n",
            ui_status_str(st));
    return 1;
  }
  p.u = ui_app_ui(p.app);
  srand((unsigned)os_ticks_ms());
  connect(&p);
  add_folder(&p, MEDIA_FOLDER);
  for (int i = 1; i < argc && !headless; ++i)
    add_track(&p, argv[i]);
  show_state(&p);

  int rc = headless ? selftest(&p, shot, o.width, o.height)
                    : ui_app_run(p.app) != UI_OK;
  ui_app_destroy(p.app);
  for (int i = 0; i < p.count; ++i)
    ui_mem_free(p.tracks[i].path);
  ui_mem_free(p.tracks);
  return rc;
}

/* --- self-test: not needed by an app ----------------------------------------------------- */

static int g_fail;
#define CHECK(cond, what)                                                      \
  do {                                                                         \
    int ok_ = (cond);                                                          \
    printf("  %s  %s\n", ok_ ? "ok" : "FAILED", what);                         \
    g_fail |= !ok_;                                                            \
  } while (0)

static double g_now;

static void wait_ms(player *p, double ms) {
  for (int i = 0; i < 2; ++i) { /* events, then what they changed */
    ui_app_set_time(p->app, g_now += ms / 2);
    ui_app_step(p->app, 0);
  }
}

static void press_at(player *p, plat_event_type type, float x, float y) {
  plat_event e = {0};
  e.type = type;
  e.x = (int32_t)x;
  e.y = (int32_t)y;
  ui_app_inject(p->app, &e);
}

static void click(player *p, dom_node *n, float part) {
  layout_rect r;
  if (!layout_bounding_box(page_layout(ui_page(p->u)), n, &r)) {
    CHECK(0, "something to click is on screen");
    return;
  }
  press_at(p, PLAT_EV_MOUSE_MOVE, r.x + r.w * part, r.y + r.h / 2);
  press_at(p, PLAT_EV_MOUSE_DOWN, r.x + r.w * part, r.y + r.h / 2);
  press_at(p, PLAT_EV_MOUSE_UP, r.x + r.w * part, r.y + r.h / 2);
  wait_ms(p, 20);
}

static ui_media_state now(player *p) {
  ui_media_state s;
  ui_media_get(p->u, by_id(p, "player"), &s);
  return s;
}

static int title_is(player *p, const char *want) {
  char *text = NULL;
  size_t len;
  int same = dom_text_content(by_id(p, "title"), &text, &len) == DOM_OK &&
             strcmp(text, want) == 0;
  dom_free(text);
  return same;
}

static int selftest(player *p, const char *screenshot, int w, int h) {
  wait_ms(p, 0);
  CHECK(p->count >= 3, "the media folder is listed");
  int song = -1;
  for (int i = 0; i < p->count; ++i)
    if (strstr(p->tracks[i].path, "Morning Steps") != NULL)
      song = i;
  CHECK(song >= 0, "with its songs");
  if (song < 0)
    return 1;
  click(p, row_of(p, p->tracks[song].id), 0.4f);
  wait_ms(p, 2000);
  ui_media_state s = now(p);
  CHECK(s.playing && s.time > 1.9 && s.time < 2.1, "a click on a row plays it");
  CHECK(title_is(p, "Morning Steps"), "its title is shown");
  CHECK(dom_has_class(dom_body(ui_document(p->u)), "playing"),
        "and the record turns");
  if (screenshot != NULL) {
    size_t size = (size_t)w * (size_t)h * 4;
    uint8_t *px = ui_mem_malloc(size);
    FILE *f = fopen(screenshot, "wb");
    int ok = px != NULL && f != NULL &&
             ui_app_read_pixels(p->app, px, size) == UI_OK;
    if (ok) {
      fprintf(f, "P6\n%d %d\n255\n", w, h);
      for (size_t i = 0; i < size; i += 4)
        fwrite(&px[i], 1, 3, f);
    }
    if (f != NULL)
      fclose(f);
    ui_mem_free(px);
    CHECK(ok, "screenshot written");
    return g_fail;
  }
  click(p, by_id(p, "seek"), 0.5f);
  s = now(p);
  CHECK(s.time > s.duration * 0.49 && s.time < s.duration * 0.52,
        "the slider moves it");
  click(p, by_id(p, "volume"), 0.25f);
  CHECK(now(p).volume > 0.2f && now(p).volume < 0.3f, "and sets the volume");
  click(p, by_id(p, "play"), 0.5f);
  CHECK(!now(p).playing, "the button pauses");
  click(p, by_id(p, "play"), 0.5f);
  CHECK(now(p).playing, "and plays on");
  int count = p->count;
  const char *more[] = {"media/Slow Rain.mp3", "/nowhere/else.mp3"};
  on_picked(p->app, more, 2, p);
  wait_ms(p, 100);
  CHECK(p->count == count + 1 && title_is(p, "Slow Rain"),
        "chosen files are added once, and the first one plays");
  choose(p, count, 1);
  wait_ms(p, 100);
  wait_ms(p, 100);
  CHECK(dom_has_class(row_of(p, p->tracks[count].id), "broken"),
        "one that is not there is marked");
  remove_track(p, count);
  CHECK(p->count == count, "and can be removed");
  choose(p, song, 1);
  wait_ms(p, 100);
  ui_media_seek(p->u, by_id(p, "player"), now(p).duration - 0.1);
  wait_ms(p, 400);
  wait_ms(p, 400);
  CHECK(p->current == song + 1 && now(p).playing,
        "at its end the next one starts");
  ui_app_stats st;
  ui_app_get_stats(p->app, &st);
  CHECK(st.validation_errors == 0, "no Vulkan validation errors");
  printf(g_fail ? "selftest FAILED\n" : "selftest passed\n");
  return g_fail;
}
