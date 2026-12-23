/*
 * media_player - "Reel", a media player laid out like VLC: menus, the
 * picture or the playlist, and the controls below.
 *
 *   media_player [file...]             in a window
 *   media_player --selftest            check it offscreen
 *   media_player --screenshot f.ppm [width height [list|full|video]]
 *
 * It lists the audio and video files of its media folder, and others chosen
 * in the system's file dialog (Ctrl+O). Its page, icons and media folder are
 * looked for next to the program, then in the current folder.
 *
 * Everything on screen is index.html and app.css. A button says what it does
 * in its data-do attribute, and k_actions below has a function for each; the
 * keys, VLC's, call the same ones. One <video> plays all files, music too.
 */
#include "ui_app.h"
#include "ui_mem.h"
#include "ui_os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAME "Reel"
#define DOUBLE_CLICK_MS 450
#define AWAKE_MS 2000 /* the controls stay this long in full screen */

static const plat_file_filter k_filters[] = {
    {"Music and videos",
     "*.mp3;*.flac;*.wav;*.ogg;*.oga;*.opus;*.m4a;*.aac;*.wma;"
     "*.mp4;*.m4v;*.webm;*.mkv;*.mov;*.avi;*.ogv;*.mpg;*.mpeg;*.wmv;*.3gp"},
    {"All files", "*"}};

/* One file of the playlist. Its row has the id "item<id>". */
typedef struct track {
  int id;
  char *path;
  int known; /* its title and length have been looked up */
} track;

enum { LOOP_OFF, LOOP_ALL, LOOP_ONE };

typedef struct player {
  ui_app *app;
  ui *u;
  char folder[OS_PATH_MAX]; /* of the page */
  track *tracks;
  int count, cap, next_id;
  int current; /* index, or -1 */
  int stopped; /* `current` is chosen but not loaded */
  int loop, random;
  float volume;
  int muted;
  double speed;
  int remaining;        /* the time on the right counts down */
  const char *dragging; /* the id of the slider held, or NULL */
  int clicked;          /* the row last clicked, by id, and when */
  uint64_t clicked_at;
  uint64_t awake_until;
  dom_node *probe; /* looks up the files that have not been played */
  int probing;     /* the id of the track it looks at */
} player;

static dom_node *by_id(const player *p, const char *id) {
  return dom_get_by_id(ui_document(p->u), id);
}

static dom_node *video_of(const player *p) { return by_id(p, "player"); }
static dom_node *body_of(const player *p) { return dom_body(ui_document(p->u)); }

static dom_node *child_with(dom_node *parent, const char *cls) {
  for (dom_node *n = parent ? dom_first_child(parent) : NULL; n != NULL;
       n = dom_next_sibling(n))
    if (dom_type(n) == DOM_NODE_ELEMENT && dom_has_class(n, cls))
      return n;
  return NULL;
}

static dom_node *first_element(dom_node *parent) {
  dom_node *n = parent ? dom_first_child(parent) : NULL;
  while (n != NULL && dom_type(n) != DOM_NODE_ELEMENT)
    n = dom_next_sibling(n);
  return n;
}

/* The next three change the page only if there is something to change: then
 * nothing is laid out again for nothing. */
static void set_text(dom_node *n, const char *text) {
  char *old = NULL;
  size_t len;
  if (n == NULL || dom_text_content(n, &old, &len) != DOM_OK)
    return;
  if (strcmp(old, text) != 0)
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

static void set_attr(dom_node *n, const char *name, const char *value) {
  size_t len;
  const char *was = n ? dom_attr(n, name, &len) : NULL;
  if (n != NULL && (was == NULL || strcmp(was, value) != 0))
    dom_set_attr(n, name, value);
}

static void set_percent(dom_node *n, const char *property, double part) {
  char style[48];
  snprintf(style, sizeof style, "%s: %.2f%%", property, part * 100);
  set_attr(n, "style", style);
}

static void set_icon(const player *p, const char *button, const char *icon) {
  char src[40];
  snprintf(src, sizeof src, "icons/%s.png", icon);
  set_attr(first_element(by_id(p, button)), "src", src);
}

static void clock_text(double seconds, char *out, size_t size) {
  long s = seconds > 0 ? (long)seconds : 0;
  if (s >= 3600)
    snprintf(out, size, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
  else
    snprintf(out, size, "%02ld:%02ld", s / 60, s % 60);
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

static int index_of_id(const player *p, int id) {
  for (int i = 0; i < p->count; ++i)
    if (p->tracks[i].id == id)
      return i;
  return -1;
}

/* The state of what is loaded; 0 if nothing is. */
static int state_of(const player *p, ui_media_state *s) {
  memset(s, 0, sizeof *s);
  return !p->stopped && p->current >= 0 &&
         ui_media_get(p->u, video_of(p), s) == UI_OK;
}

/* A few words over the picture that fade away by themselves: a new element
 * each time, so that its animation starts again. */
static void tell(player *p, const char *text) {
  dom_node *stage = by_id(p, "stage"), *n = child_with(stage, "osd");
  if (n != NULL)
    dom_remove(n);
  if (dom_create_element(ui_document(p->u), "div", &n) != DOM_OK)
    return;
  dom_set_attr(n, "class", "osd");
  dom_set_text(n, text, strlen(text));
  dom_append(stage, n);
}

static void show_state(player *p) {
  static const char *const loop_icon[] = {"loop", "loop", "loop1"};
  ui_media_state s;
  int any = state_of(p, &s);
  char text[300], name[256] = "";
  double part = s.duration > 0 ? s.time / s.duration : 0;
  part = part > 1 ? 1 : part;

  dom_node *body = body_of(p);
  set_class(body, "playing", any && s.playing);
  set_class(body, "video", any && s.has_video);
  set_class(body, "loaded", any && s.ready);
  set_class(body, "muted", p->muted);
  set_icon(p, "play", any && s.playing ? "pause" : "play");
  set_icon(p, "mute", p->muted || p->volume == 0 ? "mute" : "sound");
  set_icon(p, "loop", loop_icon[p->loop]);
  set_icon(p, "full", ui_app_fullscreen(p->app) ? "window" : "full");
  set_class(by_id(p, "loop"), "on", p->loop != LOOP_OFF);
  set_class(by_id(p, "random"), "on", p->random);
  set_class(by_id(p, "list"), "on", dom_has_class(body, "listing"));

  if (any && s.ready)
    clock_text(s.time, text, sizeof text);
  set_text(by_id(p, "at"), any && s.ready ? text : "--:--");
  if (any && p->remaining) {
    text[0] = '-';
    clock_text(s.duration - s.time, text + 1, sizeof text - 1);
  } else if (any) {
    clock_text(s.duration, text, sizeof text);
  }
  set_text(by_id(p, "of"), any && s.duration > 0 ? text : "--:--");
  set_percent(child_with(child_with(by_id(p, "seek"), "rail"), "fill"),
              "width", part);
  set_percent(child_with(by_id(p, "seek"), "knob"), "left", part);
  set_percent(child_with(by_id(p, "volume"), "fill"), "width", p->volume);
  snprintf(text, sizeof text, "%.0f%%", (double)p->volume * 100);
  set_text(by_id(p, "percent"), text);
  snprintf(text, sizeof text, "%.2fx", p->speed);
  set_text(by_id(p, "speed"), text);
  set_class(by_id(p, "speed"), "on", p->speed != 1);

  if (any) {
    name_of(p->tracks[p->current].path, name, sizeof name);
    snprintf(text, sizeof text, "%s%s%s", s.title[0] ? s.title : name,
             s.artist[0] ? " \xE2\x80\x93 " : "", s.artist);
  }
  set_text(by_id(p, "now"), any ? text : "");
  plat_window *w = ui_app_window(p->app);
  if (w != NULL) {
    char title[320], was[320];
    snprintf(title, sizeof title, any ? "%s - " NAME : "%s" NAME,
             any ? text : "");
    plat_window_title(w, was, sizeof was);
    if (strcmp(title, was) != 0)
      plat_window_set_title(w, title);
  }
}

static void show_count(player *p) {
  char text[40];
  snprintf(text, sizeof text, "%d file%s", p->count, p->count == 1 ? "" : "s");
  set_text(by_id(p, "count"), text);
  set_attr(by_id(p, "empty"), "style",
           p->count == 0 ? "display: block" : "display: none");
}

/* Shows the rows whose title or artist has what is written in the search
 * field. */
static void lower(char *s) {
  for (; *s; ++s)
    *s = (char)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s);
}

static void filter_row(player *p, dom_node *row) {
  char want[128], *text = NULL;
  size_t len;
  const char *v = ui_value(p->u, by_id(p, "search"));
  snprintf(want, sizeof want, "%s", v ? v : "");
  lower(want);
  if (row == NULL || dom_text_content(row, &text, &len) != DOM_OK)
    return;
  lower(text);
  set_class(row, "other", strstr(text, want) == NULL);
  dom_free(text);
}

static void show_row(player *p, const track *t) {
  static const char *const cells[] = {"title", "artist", "length"};
  char id[24], name[256];
  dom_node *row = NULL;
  if (dom_create_element(ui_document(p->u), "div", &row) != DOM_OK)
    return;
  snprintf(id, sizeof id, "item%d", t->id);
  dom_set_attr(row, "id", id);
  dom_set_attr(row, "class", "row");
  name_of(t->path, name, sizeof name);
  for (int i = 0; i < 3; ++i) {
    dom_node *c = NULL;
    if (dom_create_element(ui_document(p->u), "span", &c) != DOM_OK)
      continue;
    dom_set_attr(c, "class", cells[i]);
    if (i == 0)
      dom_set_text(c, name, strlen(name));
    dom_append(row, c);
  }
  dom_append(by_id(p, "rows"), row);
  filter_row(p, row);
}

/* Fills a row in with what the file says of itself. */
static void describe(player *p, track *t, const ui_media_state *s) {
  dom_node *row = row_of(p, t->id);
  char length[24];
  t->known = 1;
  set_class(row, "broken", s->error != NULL);
  if (s->error == NULL) {
    clock_text(s->duration, length, sizeof length);
    if (s->title[0])
      set_text(child_with(row, "title"), s->title);
    set_text(child_with(row, "artist"), s->artist);
    set_text(child_with(row, "length"), s->duration > 0 ? length : "");
  }
  filter_row(p, row);
}

/* Looks up the next file that nothing is known of, with an <audio> that is
 * not in the page. on_probed goes on. */
static void probe_next(player *p) {
  for (int i = 0; i < p->count; ++i) {
    if (p->tracks[i].known)
      continue;
    if (p->probe == NULL) {
      if (dom_create_element(ui_document(p->u), "audio", &p->probe) != DOM_OK)
        return;
      dom_set_attr(p->probe, "class", "probe");
    }
    ui_media_state s;
    p->probing = p->tracks[i].id;
    dom_set_attr(p->probe, "src", p->tracks[i].path);
    if (ui_media_get(p->u, p->probe, &s) == UI_OK) /* opens it */
      return;
    p->tracks[i].known = 1; /* it cannot be tried: no event would come */
  }
  if (p->probe != NULL)
    dom_remove(p->probe);
  p->probe = NULL;
}

static void on_probed(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  ui_media_state s;
  int i = index_of_id(p, p->probing);
  if (i >= 0 && ui_media_get(u, ev->target, &s) == UI_OK)
    describe(p, &p->tracks[i], &s);
  probe_next(p);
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
  t->known = 0;
  show_row(p, t);
  return p->count++;
}

static void unload(player *p) {
  p->stopped = 1;
  dom_remove_attr(video_of(p), "src");
  set_text(by_id(p, "message"), "");
}

/* Says so if what is loaded cannot be played. */
static void show_error(player *p) {
  ui_media_state s;
  char text[200] = "";
  if (state_of(p, &s) && s.error != NULL)
    snprintf(text, sizeof text, "This file cannot be played: %s.", s.error);
  set_text(by_id(p, "message"), text);
}

static void play_track(player *p, int i) {
  dom_node *video = video_of(p);
  if (p->current >= 0)
    set_class(row_of(p, p->tracks[p->current].id), "current", 0);
  p->current = i;
  p->stopped = 0;
  set_class(row_of(p, p->tracks[i].id), "current", 1);
  dom_set_attr(video, "src", p->tracks[i].path);
  ui_media_set_volume(p->u, video, p->volume, p->muted);
  ui_media_set_speed(p->u, video, p->speed);
  ui_media_seek(p->u, video, 0); /* the same file again starts again */
  ui_media_play(p->u, video);
  show_error(p); /* known at once if it was loaded already */
  show_state(p);
}

/* The next file to play, or the previous; -1: there is none. */
static int neighbour(const player *p, int step) {
  if (p->count == 0)
    return -1;
  if (p->random && p->count > 1) {
    int i = rand() % (p->count - 1);
    return i >= p->current ? i + 1 : i; /* not the same again */
  }
  int i = p->current + step;
  if (i >= 0 && i < p->count)
    return i;
  return p->loop == LOOP_ALL ? (i + p->count) % p->count : -1;
}

static void remove_track(player *p, int i) {
  if (i == p->current) {
    unload(p);
    p->current = -1;
  } else if (i < p->current) {
    --p->current;
  }
  dom_remove(row_of(p, p->tracks[i].id));
  ui_mem_free(p->tracks[i].path);
  memmove(&p->tracks[i], &p->tracks[i + 1],
          (size_t)(p->count - i - 1) * sizeof *p->tracks);
  --p->count;
  show_count(p);
  show_state(p);
}

typedef struct names {
  char **v;
  size_t n, cap;
} names;

static int is_media_name(const char *name) {
  char want[16], all[256];
  const char *dot = strrchr(name, '.');
  size_t len = dot != NULL ? strlen(dot) : 0;
  if (len < 2 || len + 3 > sizeof want)
    return 0;
  snprintf(want, sizeof want, "*%s;", dot);
  lower(want);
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
  show_count(p);
  if (first >= 0)
    play_track(p, first);
  probe_next(p);
}

static void do_play(player *p) {
  ui_media_state s;
  if (state_of(p, &s)) {
    if (s.playing)
      ui_media_pause(p->u, video_of(p));
    else
      ui_media_play(p->u, video_of(p));
    tell(p, s.playing ? "Paused" : "Play");
  } else if (p->count > 0) {
    int i = index_of_id(p, p->clicked); /* the chosen row, if there is one */
    play_track(p, p->current >= 0 ? p->current : i >= 0 ? i : 0);
  }
}

static void do_stop(player *p) {
  unload(p);
  show_state(p);
}

static void step(player *p, int by) {
  int i = neighbour(p, by);
  if (i >= 0)
    play_track(p, i);
}
static void do_next(player *p) { step(p, 1); }
static void do_prev(player *p) { step(p, -1); }

static void jump(player *p, double seconds) {
  ui_media_state s;
  char at[24], of[24], text[64];
  if (!state_of(p, &s) || !s.ready)
    return;
  double t = s.time + seconds;
  t = t < 0 ? 0 : s.duration > 0 && t > s.duration ? s.duration : t;
  ui_media_seek(p->u, video_of(p), t);
  clock_text(t, at, sizeof at);
  clock_text(s.duration, of, sizeof of);
  snprintf(text, sizeof text, "%s / %s", at, of);
  tell(p, text);
  show_state(p);
}
static void do_back(player *p) { jump(p, -10); }
static void do_forward(player *p) { jump(p, 10); }
static void do_time(player *p) { jump(p, 0); }

static void set_speed(player *p, double speed) {
  char text[32];
  p->speed = speed < 0.25 ? 0.25 : speed > 4 ? 4 : speed;
  ui_media_set_speed(p->u, video_of(p), p->speed);
  snprintf(text, sizeof text, "Speed: %.2fx", p->speed);
  tell(p, text);
  show_state(p);
}
/* VLC's steps: as many up as down get back to 1 */
static double notch(double speed, int by) {
  static const double at[] = {0.25, 0.33, 0.5, 0.67, 0.8, 0.9, 1, 1.1,
                              1.25, 1.5,  2,   3,    4};
  int n = sizeof at / sizeof at[0], i = 0;
  while (i + 1 < n && at[i + 1] <= speed + 1e-6)
    ++i;
  i += by;
  return at[i < 0 ? 0 : i >= n ? n - 1 : i];
}
static void do_faster(player *p) { set_speed(p, notch(p->speed, 1)); }
static void do_slower(player *p) { set_speed(p, notch(p->speed, -1)); }
static void do_normal(player *p) { set_speed(p, 1); }

static void set_volume(player *p, float volume, int muted) {
  char text[32];
  p->volume = volume < 0 ? 0 : volume > 1 ? 1 : volume;
  p->muted = muted;
  ui_media_set_volume(p->u, video_of(p), p->volume, muted);
  snprintf(text, sizeof text, "Volume: %.0f%%", (double)p->volume * 100);
  tell(p, muted ? "Muted" : text);
  show_state(p);
}
static void do_louder(player *p) { set_volume(p, p->volume + 0.05f, 0); }
static void do_quieter(player *p) { set_volume(p, p->volume - 0.05f, 0); }
static void do_mute(player *p) { set_volume(p, p->volume, !p->muted); }

static void do_loop(player *p) {
  static const char *const says[] = {"Loop: off", "Loop: all", "Loop: one"};
  p->loop = (p->loop + 1) % 3;
  tell(p, says[p->loop]);
  show_state(p);
}

static void do_random(player *p) {
  p->random = !p->random;
  tell(p, p->random ? "Random: on" : "Random: off");
  show_state(p);
}

static void wake(player *p) {
  p->awake_until = os_ticks_ms() + AWAKE_MS;
  set_class(body_of(p), "awake", 1);
}

static void set_full(player *p, int on) {
  ui_app_set_fullscreen(p->app, on);
  set_class(body_of(p), "full", on);
  set_icon(p, "full", on ? "window" : "full");
  wake(p);
}
static void do_full(player *p) {
  set_full(p, !dom_has_class(body_of(p), "full"));
}

static void do_crop(player *p) {
  int on = !dom_has_class(body_of(p), "crop");
  set_class(body_of(p), "crop", on);
  tell(p, on ? "Crop: fill the window" : "Crop: off");
}

static void do_list(player *p) {
  int on = !dom_has_class(body_of(p), "listing");
  set_class(body_of(p), "listing", on);
  if (!on && ui_focused(p->u) == by_id(p, "search"))
    ui_focus(p->u, NULL);
  show_state(p);
}

static void do_remaining(player *p) {
  p->remaining = !p->remaining;
  show_state(p);
}

static void do_open(player *p) {
  ui_app_pick_files(p->app, "Open files", k_filters, 2, 1, on_picked, p);
}

static void do_clear(player *p) {
  while (p->count > 0)
    remove_track(p, p->count - 1);
}

static void do_quit(player *p) {
  plat_request_close(ui_app_window(p->app));
}

static const struct {
  const char *name;
  void (*run)(player *p);
} k_actions[] = {
    {"play", do_play},       {"stop", do_stop},     {"next", do_next},
    {"prev", do_prev},       {"back", do_back},     {"forward", do_forward},
    {"faster", do_faster},   {"slower", do_slower}, {"normal", do_normal},
    {"louder", do_louder},   {"quieter", do_quieter}, {"mute", do_mute},
    {"loop", do_loop},       {"random", do_random}, {"full", do_full},
    {"crop", do_crop},       {"list", do_list},     {"time", do_time},
    {"remaining", do_remaining}, {"open", do_open}, {"clear", do_clear},
    {"quit", do_quit}};

static void close_menus(player *p) {
  for (dom_node *m = dom_first_child(by_id(p, "menubar")); m != NULL;
       m = dom_next_sibling(m))
    if (dom_type(m) == DOM_NODE_ELEMENT)
      set_class(m, "open", 0);
}

static int menu_is_open(const player *p) {
  return child_with(by_id(p, "menubar"), "open") != NULL;
}

static void on_action(ui *u, ui_event *ev, void *ud) {
  size_t len;
  const char *name = dom_attr(ev->current, "data-do", &len);
  (void)u;
  close_menus(ud);
  for (size_t i = 0; i < sizeof k_actions / sizeof k_actions[0]; ++i)
    if (strcmp(name, k_actions[i].name) == 0) {
      k_actions[i].run(ud);
      return;
    }
}

static void on_menu(ui *u, ui_event *ev, void *ud) {
  dom_node *menu = dom_parent(ev->current);
  int open = dom_has_class(menu, "open");
  (void)u;
  close_menus(ud);
  set_class(menu, "open", !open);
}

/* With one menu open, the pointer opens the others. */
static void on_menu_enter(ui *u, ui_event *ev, void *ud) {
  (void)u;
  if (menu_is_open(ud)) {
    close_menus(ud);
    set_class(dom_parent(ev->current), "open", 1);
  }
}

static void on_down(ui *u, ui_event *ev, void *ud) {
  (void)u;
  for (dom_node *n = ev->target; n != NULL; n = dom_parent(n))
    if (n == by_id(ud, "menubar"))
      return;
  close_menus(ud);
}

/* Is this the second click of two on the same thing? */
static int second_click(player *p, int what) {
  uint64_t now = os_ticks_ms();
  int second = p->clicked == what && now - p->clicked_at < DOUBLE_CLICK_MS;
  p->clicked = what;
  p->clicked_at = second ? 0 : now;
  return second;
}

static void on_row(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  size_t len;
  const char *id = dom_attr(ev->current, "id", &len);
  (void)u;
  if (id == NULL)
    return;
  dom_node *was = row_of(p, p->clicked);
  int want = atoi(id + 4);
  set_class(was, "chosen", 0);
  set_class(ev->current, "chosen", 1);
  if (second_click(p, want))
    play_track(p, index_of_id(p, want));
}

static void on_stage(ui *u, ui_event *ev, void *ud) {
  (void)u, (void)ev;
  if (second_click(ud, -1))
    do_full(ud);
}

static void on_wheel(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  (void)u;
  set_volume(p, p->volume + 0.05f * ev->wheel_y, 0);
}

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
  else if (state_of(p, &s))
    ui_media_seek(p->u, video_of(p), part * s.duration);
  show_state(p);
}

static void on_slider(ui *u, ui_event *ev, void *ud) {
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
  if (dom_has_class(body_of(p), "full"))
    wake(p);
}

static void on_up(ui *u, ui_event *ev, void *ud) {
  (void)u, (void)ev;
  ((player *)ud)->dragging = NULL;
}

static int typing(const player *p) {
  return ui_focused(p->u) == by_id(p, "search");
}

static void on_key(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  int ctrl = (ev->mods & PLAT_MOD_CTRL) != 0;
  int shift = (ev->mods & PLAT_MOD_SHIFT) != 0;
  double jumps = shift ? 3 : ctrl ? 60 : 10;
  int with_ctrl = ev->key == 'O' || ev->key == 'Q' || ev->key == 'L';
  if (typing(p) && !(ctrl && with_ctrl)) {
    if (ev->key == PLAT_KEY_ESCAPE)
      ui_focus(u, NULL);
    return; /* the keys are for the search, Ctrl+C and the like too */
  }
  if (ctrl && ev->key >= 'A' && ev->key <= 'Z' && !with_ctrl)
    return;
  switch (ev->key) {
  case PLAT_KEY_SPACE:
    if (!ev->repeat)
      do_play(p);
    break;
  case PLAT_KEY_LEFT: jump(p, -jumps); break;
  case PLAT_KEY_RIGHT: jump(p, jumps); break;
  case PLAT_KEY_UP:
  case PLAT_KEY_DOWN:
    if (!ctrl && dom_has_class(body_of(p), "listing"))
      return; /* scrolls */
    set_volume(p, p->volume + (ev->key == PLAT_KEY_UP ? 0.05f : -0.05f), 0);
    break;
  case PLAT_KEY_ENTER: {
    int i = index_of_id(p, p->clicked);
    if (i < 0 || !dom_has_class(body_of(p), "listing"))
      return;
    play_track(p, i);
    break;
  }
  case PLAT_KEY_DELETE: {
    int i = index_of_id(p, p->clicked);
    if (i >= 0 && dom_has_class(body_of(p), "listing"))
      remove_track(p, i);
    break;
  }
  case PLAT_KEY_ESCAPE:
    if (menu_is_open(p))
      close_menus(p);
    else if (dom_has_class(body_of(p), "full"))
      set_full(p, 0);
    break;
  case PLAT_KEY_F1 + 10: do_full(p); break;
  case 'O': if (ctrl) do_open(p); break;
  case 'Q': if (ctrl) do_quit(p); break;
  case 'L': ctrl ? do_list(p) : do_loop(p); break;
  case 'F': do_full(p); break;
  case 'S': do_stop(p); break;
  case 'N': do_next(p); break;
  case 'P': do_prev(p); break;
  case 'M': do_mute(p); break;
  case 'R': do_random(p); break;
  case 'C': do_crop(p); break;
  case 'T': do_time(p); break;
  default: return;
  }
  ui_prevent_default(ev); /* no scrolling, no second click on a button */
}

/* Where + and = are depends on the keyboard: by what they write. */
static void on_text(ui *u, ui_event *ev, void *ud) {
  (void)u;
  if (typing(ud))
    return;
  if (ev->codepoint == '+' || ev->codepoint == ']')
    do_faster(ud);
  else if (ev->codepoint == '-' || ev->codepoint == '[')
    do_slower(ud);
  else if (ev->codepoint == '=')
    do_normal(ud);
}

static void on_search(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  (void)u, (void)ev;
  for (int i = 0; i < p->count; ++i)
    filter_row(p, row_of(p, p->tracks[i].id));
}

static void on_media(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  ui_media_state s;
  if (p->current < 0 || p->stopped)
    return;
  if (ev->type == UI_EV_MEDIA_LOADED &&
      ui_media_get(u, ev->target, &s) == UI_OK) {
    describe(p, &p->tracks[p->current], &s);
    if (s.title[0])
      tell(p, s.title);
  }
  if (ev->type == UI_EV_MEDIA_TIME && os_ticks_ms() > p->awake_until)
    set_class(body_of(p), "awake", 0);
  if (ev->type == UI_EV_MEDIA_ENDED) {
    int i = p->loop == LOOP_ONE ? p->current : neighbour(p, 1);
    if (i >= 0)
      play_track(p, i);
    else
      do_stop(p);
    return;
  }
  show_state(p);
}

static void on_error(ui *u, ui_event *ev, void *ud) {
  player *p = ud;
  ui_media_state s;
  if (p->current < 0 || p->stopped ||
      ui_media_get(u, ev->target, &s) != UI_OK || s.error == NULL)
    return;
  describe(p, &p->tracks[p->current], &s);
  show_error(p);
  show_state(p);
}

static void connect(player *p) {
  static const ui_event_type media[] = {
      UI_EV_MEDIA_LOADED, UI_EV_MEDIA_PLAY, UI_EV_MEDIA_PAUSE,
      UI_EV_MEDIA_TIME, UI_EV_MEDIA_ENDED};
  ui *u = p->u;
  ui_on(u, "[data-do]", UI_EV_CLICK, on_action, p);
  ui_on(u, ".menu > button", UI_EV_CLICK, on_menu, p);
  ui_on(u, ".menu > button", UI_EV_MOUSE_ENTER, on_menu_enter, p);
  ui_on(u, "html", UI_EV_MOUSE_DOWN, on_down, p);
  ui_on(u, "#rows .row", UI_EV_CLICK, on_row, p);
  ui_on(u, "#stage", UI_EV_CLICK, on_stage, p);
  ui_on(u, "#stage, #volume", UI_EV_WHEEL, on_wheel, p);
  ui_on(u, "#seek, #volume", UI_EV_MOUSE_DOWN, on_slider, p);
  ui_on(u, "html", UI_EV_MOUSE_MOVE, on_move, p);
  ui_on(u, "html", UI_EV_MOUSE_UP, on_up, p);
  ui_on(u, "html", UI_EV_KEY_DOWN, on_key, p);
  ui_on(u, "html", UI_EV_TEXT, on_text, p);
  ui_on(u, "#search", UI_EV_INPUT, on_search, p);
  for (size_t i = 0; i < sizeof media / sizeof media[0]; ++i)
    ui_on(u, "#player", media[i], on_media, p);
  ui_on(u, "#player", UI_EV_MEDIA_ERROR, on_error, p);
  ui_on(u, ".probe", UI_EV_MEDIA_LOADED, on_probed, p);
  ui_on(u, ".probe", UI_EV_MEDIA_ERROR, on_probed, p);
}

/* The page's folder: the program's, or the current one. */
static void find_folder(char *out, size_t size) {
  char file[OS_PATH_MAX];
  if (os_program_folder(out, size)) {
    snprintf(file, sizeof file, "%s/index.html", out);
    if (os_file_exists(file))
      return;
  }
  snprintf(out, size, ".");
}

/* A file named on the command line, from wherever that was. */
static void add_argument(player *p, const char *path) {
#ifdef _WIN32
  char full[OS_PATH_MAX];
  add_track(p, _fullpath(full, path, sizeof full) ? full : path);
#else
  char *full = realpath(path, NULL);
  add_track(p, full != NULL ? full : path);
  free(full);
#endif
}

static int selftest(player *p, const char *screenshot, int w, int h,
                    const char *view);

int main(int argc, char **argv) {
  int test = argc >= 2 && strcmp(argv[1], "--selftest") == 0;
  const char *shot =
      argc >= 3 && strcmp(argv[1], "--screenshot") == 0 ? argv[2] : NULL;
  int headless = test || shot != NULL;
  static player p;
  char html[OS_PATH_MAX], media[OS_PATH_MAX];
  find_folder(p.folder, sizeof p.folder);
  snprintf(html, sizeof html, "%s/index.html", p.folder);
  ui_app_options o = {0};
  o.html_path = html;
  o.title = NAME;
  o.headless = headless;
  o.width = shot != NULL && argc >= 5 ? atoi(argv[3]) : 860;
  o.height = shot != NULL && argc >= 5 ? atoi(argv[4]) : 560;

  p.current = p.clicked = -1;
  p.stopped = 1;
  p.volume = 0.8f;
  p.speed = 1;
  ui_status st = ui_app_create(&o, &p.app);
  if (st != UI_OK) {
    fprintf(stderr,
            "media_player: %s. index.html, app.css, icons and media must be "
            "next to the program or in the current folder.\n",
            ui_status_str(st));
    return 1;
  }
  p.u = ui_app_ui(p.app);
  srand((unsigned)os_ticks_ms());
  connect(&p);
  /* (paths in the page are from its folder) */
  if (strcmp(p.folder, ".") == 0)
    snprintf(media, sizeof media, "media");
  else
    snprintf(media, sizeof media, "%s/media", p.folder);
  int first = -1;
  add_folder(&p, media);
  for (int i = 1; i < argc && !headless; ++i) {
    first = first < 0 ? p.count : first;
    add_argument(&p, argv[i]);
  }
  show_count(&p);
  show_state(&p);
  if (first >= 0 && first < p.count)
    play_track(&p, first);
  probe_next(&p);

  int rc = headless ? selftest(&p, shot, o.width, o.height,
                               argc >= 6 ? argv[5] : "")
                    : ui_app_run(p.app) != UI_OK;
  ui_app_destroy(p.app);
  for (int i = 0; i < p.count; ++i)
    ui_mem_free(p.tracks[i].path);
  ui_mem_free(p.tracks);
  return rc;
}

