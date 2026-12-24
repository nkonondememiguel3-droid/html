/*
 * bind_names.c - what the names in a page stand for, their values, and how
 * these are written as text.
 */
#include "bind_internal.h"

#include "ui_mem.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int bind_grow(void **p, size_t *cap, size_t need, size_t size) {
  if (need <= *cap)
    return 1;
  size_t n = *cap ? *cap * 2 : 8;
  while (n < need)
    n *= 2;
  void *q = ui_mem_realloc(*p, n * size);
  if (q == NULL)
    return 0;
  *p = q;
  *cap = n;
  return 1;
}

/* Copies text, cut where the room ends but not inside a character. */
void bind_copy_text(char *out, size_t size, const char *text) {
  size_t n = strlen(text);
  if (size == 0)
    return;
  if (n >= size) {
    n = size - 1;
    while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80)
      --n;
  }
  memmove(out, text, n);
  out[n] = '\0';
}

/* --- properties of the library's own ----------------------------------------- */

enum {
  M_READY, M_PLAYING, M_ENDED, M_VIDEO, M_TIME, M_DURATION, M_LEFT, M_POSITION,
  M_VOLUME, M_MUTED, M_SPEED, M_TITLE, M_ARTIST, M_NAME, M_ERROR, M_COUNT
};
static const char *const k_media[M_COUNT] = {
    "ready", "playing", "ended", "has_video", "time", "duration", "left",
    "position", "volume", "muted", "speed", "title", "artist", "name",
    "error"};

enum { W_FULLSCREEN, W_IDLE, W_COUNT };
static const char *const k_window[W_COUNT] = {"fullscreen", "idle"};

static int find_name(const char *const *names, int n, const char *name) {
  for (int i = 0; i < n; ++i)
    if (strcmp(names[i], name) == 0)
      return i;
  return -1;
}

int bind_media_property(const char *name) {
  return find_name(k_media, M_COUNT, name);
}
int bind_window_property(const char *name) {
  return find_name(k_window, W_COUNT, name);
}

dom_node *bind_media_element(const binder *b, const char *id) {
  dom_node *n = dom_get_by_id(ui_document(b->ui), id);
  return n != NULL && (ui__tag_is(n, "audio") || ui__tag_is(n, "video")) ? n
                                                                         : NULL;
}

/* --- tables --------------------------------------------------------------------- */

static long long read_int(const void *at, char type, int size) {
  switch (size) {
  case 1: {
    unsigned char v;
    memcpy(&v, at, 1);
    return type == 'i' ? (signed char)v : v;
  }
  case 2: {
    unsigned short v;
    memcpy(&v, at, 2);
    return type == 'i' ? (short)v : v;
  }
  case 4: {
    unsigned v;
    memcpy(&v, at, 4);
    return type == 'i' ? (long long)(int)v : (long long)v;
  }
  default: {
    long long v = 0;
    memcpy(&v, at, sizeof v);
    return v;
  }
  }
}

static void write_int(void *at, int size, long long x) {
  signed char c = (signed char)x;
  short s = (short)x;
  int i = (int)x;
  if (size == 1)
    memcpy(at, &c, 1);
  else if (size == 2)
    memcpy(at, &s, 2);
  else if (size == 4)
    memcpy(at, &i, 4);
  else
    memcpy(at, &x, sizeof x);
}

void *bind_data(const html_table *t, long long *count) {
  void *data = t->at;
  long long n = 1;
  if (t->count != NULL) {
    if (t->is_pointer)
      memcpy(&data, t->at, sizeof data);
    n = read_int(t->count, t->count_type, t->count_size);
    if (!t->is_pointer && n > (long long)(t->size / t->stride))
      n = (long long)(t->size / t->stride);
    if (n < 0 || data == NULL)
      n = 0;
  }
  if (count != NULL)
    *count = n;
  return data;
}

static const html_field *field_of(const html_table *t, const char *name) {
  for (int i = 0; i < t->nfields; ++i)
    if (strcmp(t->fields[i].name, name) == 0)
      return &t->fields[i];
  return NULL;
}

html_entry *bind_action(const binder *b, const char *name) {
  html_entry *a = b->module->actions;
  while (a != NULL && strcmp(a->name, name) != 0)
    a = a->next;
  return a;
}

int bind_var(binder *b, const char *name, int create) {
  for (size_t i = 0; i < b->nvars; ++i)
    if (strcmp(b->vars[i].name, name) == 0)
      return (int)i;
  if (!create || !bind_grow((void **)&b->vars, &b->capvars, b->nvars + 1,
                            sizeof *b->vars))
    return -1;
  var v = {ui_mem_strdup(name), ui_mem_strdup("")};
  if (v.name == NULL || v.text == NULL) {
    ui_mem_free(v.name);
    ui_mem_free(v.text);
    return -1;
  }
  b->vars[b->nvars] = v;
  return (int)b->nvars++;
}

ref bind_resolve(binder *b, const char *name, const list_view *list) {
  ref r;
  memset(&r, 0, sizeof r);
  const char *dot = strchr(name, '.');
  if (dot == NULL) {
    if (list != NULL && (r.field = field_of(list->table, name)) != NULL) {
      r.kind = REF_CELL;
      r.table = list->table;
      return r;
    }
    for (r.table = b->module->states; r.table != NULL; r.table = r.table->next)
      if ((r.field = field_of(r.table, name)) != NULL) {
        r.kind = REF_FIELD;
        return r;
      }
    r.index = bind_var(b, name, 0);
    r.kind = r.index >= 0 ? REF_VAR : REF_NONE;
    return r;
  }
  size_t n = (size_t)(dot - name);
  if (n >= sizeof r.id)
    return r;
  memcpy(r.id, name, n);
  ++dot;
  for (const html_table *t = b->module->lists; t != NULL; t = t->next)
    if (strcmp(t->name, r.id) == 0) {
      r.table = t;
      if (strcmp(dot, "count") == 0)
        r.kind = REF_COUNT;
      else if (strcmp(dot, "row") == 0 && list != NULL && list->table == t)
        r.kind = REF_ROW;
      return r;
    }
  if (strcmp(r.id, "window") == 0) {
    r.index = bind_window_property(dot);
    r.kind = r.index >= 0 ? REF_WINDOW : REF_NONE;
    if (r.index == W_IDLE && !b->uses_idle) {
      b->uses_idle = 1;
      b->moved_at = os_ticks_ms();
      api_wake_in(b, BIND_IDLE_MS);
    }
  } else if (bind_media_element(b, r.id) != NULL) {
    r.index = bind_media_property(dot);
    r.kind = r.index >= 0 ? REF_MEDIA : REF_NONE;
  }
  return r;
}

/* --- values ----------------------------------------------------------------------- */

static datum of_int(long long i) {
  datum v = {'i', i, 0, NULL};
  return v;
}
static datum of_float(double f) {
  datum v = {'f', 0, f, NULL};
  return v;
}
static datum of_text(const char *s) {
  datum v = {'s', 0, 0, s};
  return v;
}
static const datum k_nothing;

const char *bind_file_name(const char *path, char *out, size_t size) {
  const char *name = path;
  for (const char *c = path; *c; ++c)
    if (*c == '/' || *c == '\\')
      name = c + 1;
  bind_copy_text(out, size, name);
  char *dot = strrchr(out, '.');
  if (dot != NULL && dot != out)
    *dot = '\0';
  return out;
}

static datum media_value(binder *b, const ref *r) {
  static char name[256]; /* (one page, one thread) */
  ui_media_state s;
  size_t len;
  dom_node *el = bind_media_element(b, r->id);
  if (el == NULL || ui_media_get(b->ui, el, &s) != UI_OK)
    return r->index == M_READY || r->index == M_PLAYING ||
                   r->index == M_ENDED || r->index == M_VIDEO
               ? of_int(0)
           : r->index == M_ERROR ? of_text("")
                                 : k_nothing;
  const char *src = dom_attr(el, "src", &len);
  switch (r->index) {
  case M_READY: return of_int(s.ready);
  case M_PLAYING: return of_int(s.playing);
  case M_ENDED: return of_int(s.ended);
  case M_VIDEO: return of_int(s.has_video);
  case M_TIME: return s.ready ? of_float(s.time) : k_nothing;
  case M_DURATION: return s.duration > 0 ? of_float(s.duration) : k_nothing;
  case M_LEFT:
    return s.duration > 0 ? of_float(s.time - s.duration) : k_nothing;
  case M_POSITION:
    return of_float(s.duration > 0 ? fmin(s.time / s.duration, 1) : 0);
  case M_VOLUME: return of_float((double)s.volume);
  case M_MUTED: return of_int(s.muted);
  case M_SPEED: return of_float(s.speed);
  case M_ARTIST: return of_text(s.artist ? s.artist : "");
  case M_ERROR: return of_text(s.error ? s.error : "");
  default: /* the title, or else the file's name */
    if (r->index == M_TITLE && s.title != NULL && s.title[0])
      return of_text(s.title);
    return of_text(bind_file_name(src ? src : "", name, sizeof name));
  }
}

datum bind_get(binder *b, const ref *r, int row) {
  long long n;
  switch (r->kind) {
  case REF_COUNT:
    bind_data(r->table, &n);
    return of_int(n);
  case REF_ROW: return of_int(row + 1);
  case REF_VAR: return of_text(b->vars[r->index].text);
  case REF_MEDIA: return media_value(b, r);
  case REF_WINDOW:
    return of_int(r->index == W_IDLE ? b->idle : ui_app_fullscreen(b->app));
  case REF_FIELD:
  case REF_CELL: break;
  default: return k_nothing;
  }
  const char *at = bind_data(r->table, &n);
  if (r->kind == REF_CELL) {
    if (row < 0 || row >= n)
      return k_nothing;
    at += (size_t)row * r->table->stride;
  }
  at += r->field->at;
  const char *text;
  switch (r->field->type) {
  case 's': return of_text(at);
  case 'p':
    memcpy(&text, at, sizeof text);
    return of_text(text ? text : "");
  case 'f':
    if (r->field->size == (int)sizeof(float)) {
      float f;
      memcpy(&f, at, sizeof f);
      /* (0.1f is shown as 0.1) */
      char s[32];
      snprintf(s, sizeof s, "%.7g", (double)f);
      return of_float(strtod(s, NULL));
    } else {
      double d = 0;
      memcpy(&d, at, r->field->size == (int)sizeof d ? sizeof d : 0);
      return of_float(d);
    }
  default: return of_int(read_int(at, r->field->type, r->field->size));
  }
}

int bind_true(const datum *v) {
  return v->type == 'i'   ? v->i != 0
         : v->type == 'f' ? v->f != 0
         : v->type == 's' ? v->s[0] != '\0' && strcmp(v->s, "0") != 0
                          : 0;
}

double bind_number(const datum *v) {
  return v->type == 'i'   ? (double)v->i
         : v->type == 'f' ? v->f
         : v->type == 's' ? strtod(v->s, NULL)
                          : 0;
}

const char *bind_text(const datum *v, char *room, size_t size) {
  if (v->type == 's')
    return v->s;
  if (v->type == 'i')
    snprintf(room, size, "%lld", v->i);
  else if (v->type == 'f')
    snprintf(room, size, "%.10g", v->f == 0 ? 0.0 : v->f);
  else
    room[0] = '\0';
  return room;
}

void bind_clock(double seconds, char *out, size_t size) {
  const char *sign = seconds <= -1 ? "-" : "";
  double x = floor(fabs(seconds));
  long s = x < 1e8 ? (long)x : 0; /* (nor is NaN a time) */
  if (s >= 3600)
    snprintf(out, size, "%s%ld:%02ld:%02ld", sign, s / 3600, s / 60 % 60,
             s % 60);
  else
    snprintf(out, size, "%s%ld:%02ld", sign, s / 60, s % 60);
}

const char *bind_format(const datum *v, bind_as as, int digits, char *room,
                        size_t size) {
  static const char *const k_units[] = {"bytes", "KB", "MB", "GB", "TB"};
  double x = bind_number(v);
  int unit = 0;
  if (v->type == 0)
    return bind_text(v, room, size);
  switch (as) {
  case AS_CLOCK: bind_clock(x, room, size); break;
  case AS_PERCENT: snprintf(room, size, "%.0f%%", x * 100); break;
  case AS_FIXED: snprintf(room, size, "%.*f", digits, x); break;
  case AS_SIZE:
    for (; fabs(x) >= 1000 && unit < 4; ++unit)
      x /= 1000;
    snprintf(room, size, unit > 0 && fabs(x) < 10 ? "%.1f %s" : "%.0f %s", x,
             k_units[unit]);
    break;
  default: return bind_text(v, room, size);
  }
  return room;
}

/* --- changing them ------------------------------------------------------------------ */

static int set_media(binder *b, const ref *r, double x) {
  ui_media_state s;
  dom_node *el = bind_media_element(b, r->id);
  if (el == NULL || ui_media_get(b->ui, el, &s) != UI_OK)
    return 0;
  switch (r->index) {
  case M_TIME: ui_media_seek(b->ui, el, x); return 1;
  case M_POSITION: ui_media_seek(b->ui, el, x * s.duration); return 1;
  case M_VOLUME: ui_media_set_volume(b->ui, el, (float)x, s.muted); return 1;
  case M_MUTED: ui_media_set_volume(b->ui, el, s.volume, x != 0); return 1;
  case M_SPEED: ui_media_set_speed(b->ui, el, x); return 1;
  case M_PLAYING:
    if (x != 0)
      ui_media_play(b->ui, el);
    else
      ui_media_pause(b->ui, el);
    return 1;
  default: return 0;
  }
}

/* One of the two is what it is set to. */
static int set(binder *b, const ref *r, int row, const char *text, double x) {
  char room[64];
  datum v = of_float(x);
  if (r->kind == REF_VAR) {
    char *s = ui_mem_strdup(text ? text : bind_text(&v, room, sizeof room));
    if (s == NULL)
      return 0;
    ui_mem_free(b->vars[r->index].text);
    b->vars[r->index].text = s;
    return 1;
  }
  if (text != NULL)
    x = strtod(text, NULL);
  if (r->kind == REF_MEDIA)
    return set_media(b, r, x);
  if (r->kind == REF_WINDOW && r->index == W_FULLSCREEN) {
    ui_app_set_fullscreen(b->app, x != 0);
    return 1;
  }
  if (r->kind != REF_FIELD && r->kind != REF_CELL)
    return 0;
  long long n;
  char *at = bind_data(r->table, &n);
  if (r->kind == REF_CELL) {
    if (row < 0 || row >= n)
      return 0;
    at += (size_t)row * r->table->stride;
  }
  at += r->field->at;
  float f = (float)x;
  switch (r->field->type) {
  case 's':
    bind_copy_text(at, (size_t)r->field->size,
                   text ? text : bind_text(&v, room, sizeof room));
    return 1;
  case 'p': return 0;
  case 'b': write_int(at, r->field->size, x != 0); return 1;
  case 'f':
    if (r->field->size == (int)sizeof f)
      memcpy(at, &f, sizeof f);
    else
      memcpy(at, &x, sizeof x);
    return 1;
  default:
    if (!(fabs(x) < 9e18))
      return 0;
    write_int(at, r->field->size, llround(x));
    return 1;
  }
}

int bind_set_text(binder *b, const ref *r, int row, const char *text) {
  return set(b, r, row, text, 0);
}
int bind_set_number(binder *b, const ref *r, int row, double x) {
  return set(b, r, row, NULL, x);
}

/* --- "did you mean" ------------------------------------------------------------------- */

/* How many letters to change, add or leave out; 99: too many. */
static int distance(const char *a, const char *b) {
  size_t n = strlen(a), m = strlen(b);
  int row[48];
  if (n >= 47 || m >= 47)
    return 99;
  for (size_t j = 0; j <= m; ++j)
    row[j] = (int)j;
  for (size_t i = 1; i <= n; ++i) {
    int corner = row[0];
    row[0] = (int)i;
    for (size_t j = 1; j <= m; ++j) {
      int up = row[j];
      int d = corner + (a[i - 1] != b[j - 1]);
      d = d < up + 1 ? d : up + 1;
      d = d < row[j - 1] + 1 ? d : row[j - 1] + 1;
      corner = up;
      row[j] = d;
    }
  }
  return row[m];
}

typedef struct nearest {
  const char *want, *best;
  int d;
} nearest;

static void consider(nearest *n, const char *name) {
  int d = distance(n->want, name);
  if (d < n->d) {
    n->d = d;
    n->best = name;
  }
}

static void consider_fields(nearest *n, const html_table *t) {
  for (int i = 0; i < t->nfields; ++i)
    consider(n, t->fields[i].name);
}

const char *bind_nearest(binder *b, const char *name, const list_view *list,
                         int actions) {
  nearest n = {name, NULL, (int)strlen(name) / 3 + 2};
  if (n.d > 4)
    n.d = 4;
  const char *dot = strchr(name, '.');
  if (actions) {
    for (html_entry *a = b->module->actions; a != NULL; a = a->next)
      consider(&n, a->name);
    return n.best;
  }
  if (dot != NULL) { /* only what is after the dot */
    n.want = dot + 1;
    int window = strncmp(name, "window.", 7) == 0;
    for (int i = 0; i < (window ? (int)W_COUNT : (int)M_COUNT); ++i)
      consider(&n, window ? k_window[i] : k_media[i]);
    return n.best;
  }
  if (list != NULL)
    consider_fields(&n, list->table);
  for (const html_table *t = b->module->states; t != NULL; t = t->next)
    consider_fields(&n, t);
  for (size_t i = 0; i < b->nvars; ++i)
    consider(&n, b->vars[i].name);
  return n.best;
}
