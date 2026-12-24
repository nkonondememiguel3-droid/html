/*
 * ui_pick.c - the controls that choose from what there is: <input
 * type=range> and <select>, whose list is drawn over the page.
 *
 * The value of a range is kept with the other controls (ui_forms.c); the
 * choice of a <select> is the `selected` attribute of its options.
 */
#include "ui_mem.h"
#include "ui_internal.h"

#include "layout_top.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RANGE_W 129.0f
#define RANGE_H 16.0f
#define TRACK 4.0f
#define ARROW 18.0f    /* room for the mark at a <select>'s end */
#define ROW_PAD 4.0f   /* above and below each line of its list */
#define LIST_PAD 8.0f  /* left and right */
#define MAX_ROWS 12.0f

static const char *attr(const dom_node *n, const char *name) {
  size_t len;
  return dom_attr(n, name, &len);
}

int pick_is_range(const dom_node *n) {
  return ui__is_element(n) && ui__tag_is(n, "input") &&
         forms_attr_is(n, "type", "range");
}
int pick_is_select(const dom_node *n) {
  return ui__is_element(n) && ui__tag_is(n, "select");
}

/* --- ranges ---------------------------------------------------------------------- */

typedef struct limits {
  double min, max, step; /* 0: any */
} limits;

static double number_attr(const dom_node *n, const char *name, double other) {
  const char *s = attr(n, name);
  char *end;
  double x = s != NULL ? strtod(s, &end) : 0;
  return s != NULL && end != s && isfinite(x) ? x : other;
}

static limits limits_of(const dom_node *el) {
  limits l;
  l.min = number_attr(el, "min", 0);
  l.max = number_attr(el, "max", 100);
  if (l.max < l.min)
    l.max = l.min;
  l.step = forms_attr_is(el, "step", "any") ? 0 : number_attr(el, "step", 1);
  return l;
}

/* The nearest value that it can have. */
static double fit(const limits *l, double x) {
  if (!(x > l->min))
    x = l->min;
  if (x > l->max)
    x = l->max;
  if (l->step > 0) {
    x = l->min + round((x - l->min) / l->step) * l->step;
    if (x > l->max + l->step * 1e-6)
      x -= l->step;
  }
  return x;
}

static double range_value(ui *u, const dom_node *el) {
  const char *s = ui_value(u, (dom_node *)el);
  return s != NULL ? strtod(s, NULL) : 0;
}

/* By the user: 1 if it changed. The element may be gone afterwards. */
static int move_to(ui *u, dom_node *el, double x) {
  char text[32];
  limits l = limits_of(el);
  snprintf(text, sizeof text, "%.10g", fit(&l, x));
  const char *was = ui_value(u, el);
  if (was != NULL && strcmp(was, text) == 0)
    return 0;
  dom_node *slid = u->sliding;
  u->sliding = NULL; /* (else it holds on to where it is) */
  ui_set_value(u, el, text);
  u->sliding = slid;
  ui__fire(u, UI_EV_INPUT, el);
  return 1;
}

static void slide(ui *u, dom_node *el) {
  layout_rect r;
  float x = u->mx, y = u->my;
  if (!forms_content_box(u, el, &r) || r.w <= r.h)
    return;
  forms_local(u, el, &x, &y);
  float knob = r.h < RANGE_H ? r.h : RANGE_H;
  double part = (double)((x - r.x - knob / 2) / (r.w - knob));
  limits l = limits_of(el);
  move_to(u, el, l.min + part * (l.max - l.min));
}

static int range_key(ui *u, dom_node *el, int key) {
  limits l = limits_of(el);
  double x = range_value(u, el);
  double step = l.step > 0 ? l.step : (l.max - l.min) / 100;
  double leap = fmax(step, (l.max - l.min) / 10);
  switch (key) {
  case PLAT_KEY_LEFT:
  case PLAT_KEY_DOWN: x -= step; break;
  case PLAT_KEY_RIGHT:
  case PLAT_KEY_UP: x += step; break;
  case PLAT_KEY_PAGE_DOWN: x -= leap; break;
  case PLAT_KEY_PAGE_UP: x += leap; break;
  case PLAT_KEY_HOME: x = l.min; break;
  case PLAT_KEY_END: x = l.max; break;
  default: return 0;
  }
  frame f = {u->frames, &el, 1, NULL};
  u->frames = &f;
  if (move_to(u, el, x) && el != NULL)
    ui__fire(u, UI_EV_CHANGE, el);
  u->frames = f.outer;
  return 1;
}

static void paint_range(ui *u, const dom_node *el, dl_list *list, dl_rect r,
                        float opacity) {
  form_metrics mt;
  if (!forms_metrics_of(u, el, &mt))
    return;
  int off = forms_disabled(el);
  float s = u->scale, knob = fminf(r.h, RANGE_H * s);
  float track = fminf(TRACK * s, r.h), mid = r.y + r.h / 2;
  limits l = limits_of(el);
  double span = l.max - l.min;
  float part = span > 0 ? (float)((range_value(u, el) - l.min) / span) : 0;
  float x = r.x + part * (r.w - knob);
  dl_color ink = off ? forms_rgba(0xA0, 0xA0, 0xA0, opacity)
                     : forms_accent(mt.cs, opacity);
  dl_radii round = dl_uniform_radii(track / 2);
  /* (halfway between dark and light, it shows on both) */
  dl_fill_rounded_rect(list, dl_make_rect(r.x, mid - track / 2, r.w, track),
                       round, forms_rgba(0x80, 0x80, 0x80, 0.4f * opacity));
  dl_fill_rounded_rect(
      list, dl_make_rect(r.x, mid - track / 2, x - r.x + knob / 2, track),
      round, ink);
  dl_fill_rounded_rect(list, dl_make_rect(x, mid - knob / 2, knob, knob),
                       dl_uniform_radii(knob / 2), ink);
}

/* --- a <select>'s options ------------------------------------------------------------- */

static dom_node *next_option(const dom_node *select, const dom_node *n) {
  dom_node *o = dom_next_in_tree(select, n);
  while (o != NULL && !(ui__is_element(o) && ui__tag_is(o, "option")))
    o = dom_next_in_tree(select, o);
  return o;
}

static int count_options(const dom_node *select) {
  int n = 0;
  for (const dom_node *o = select; (o = next_option(select, o)) != NULL;)
    ++n;
  return n;
}

static dom_node *option_at(const dom_node *select, int i) {
  dom_node *o = next_option(select, select);
  while (o != NULL && i-- > 0)
    o = next_option(select, o);
  return o;
}

/* The one that is chosen, or NULL if it is empty; *index of it. */
static dom_node *chosen(const dom_node *select, int *index) {
  dom_node *found = NULL, *first = NULL;
  int i = 0, at = 0, first_at = 0;
  for (dom_node *o = next_option(select, select); o != NULL;
       o = next_option(select, o), ++i) {
    if (attr(o, "selected") != NULL) {
      found = o;
      at = i;
    }
    if (first == NULL && attr(o, "disabled") == NULL) {
      first = o;
      first_at = i;
    }
  }
  if (index != NULL)
    *index = found != NULL ? at : first != NULL ? first_at : -1;
  return found != NULL ? found : first;
}

/* Its text, with single spaces; to free with ui_mem_free. */
static char *label_of(const dom_node *option) {
  char *s = NULL;
  size_t len, o = 0;
  if (option == NULL || dom_text_content(option, &s, &len) != DOM_OK)
    return ui_mem_strdup("");
  for (size_t i = 0; i < len; ++i) {
    int space = strchr(" \t\r\n", s[i]) != NULL;
    if (!space)
      s[o++] = s[i];
    else if (o > 0 && s[o - 1] != ' ')
      s[o++] = ' ';
  }
  while (o > 0 && s[o - 1] == ' ')
    --o;
  s[o] = '\0';
  return s;
}

const char *pick_value(const dom_node *el, char **kept) {
  const dom_node *o = chosen(el, NULL);
  const char *v = o != NULL ? attr(o, "value") : NULL;
  char *now = o == NULL ? NULL : v != NULL ? ui_mem_strdup(v) : label_of(o);
  ui_mem_free(*kept);
  *kept = now;
  return now != NULL ? now : "";
}

static void choose(dom_node *select, const dom_node *option) {
  for (dom_node *o = next_option(select, select); o != NULL;
       o = next_option(select, o))
    if (o == option && attr(o, "selected") == NULL)
      dom_set_attr(o, "selected", "");
    else if (o != option && attr(o, "selected") != NULL)
      dom_remove_attr(o, "selected");
}

int pick_set_value(ui *u, dom_node *el, const char *text) {
  (void)u;
  for (dom_node *o = next_option(el, el); o != NULL; o = next_option(el, o)) {
    char *label = NULL;
    const char *v = attr(o, "value");
    if (v == NULL)
      v = label = label_of(o);
    int found = v != NULL && strcmp(v, text) == 0;
    ui_mem_free(label);
    if (found) {
      choose(el, o);
      return 1;
    }
  }
  return 0;
}

/* The user's choice. */
static void take(ui *u, dom_node *el, int i) {
  dom_node *o = option_at(el, i);
  int was;
  chosen(el, &was);
  if (o == NULL || i == was || attr(o, "disabled") != NULL)
    return;
  choose(el, o);
  frame f = {u->frames, &el, 1, NULL};
  u->frames = &f;
  ui__fire(u, UI_EV_INPUT, el);
  if (el != NULL)
    ui__fire(u, UI_EV_CHANGE, el);
  u->frames = f.outer;
}

/* From i on in direction `by`, the first that can be chosen; i if none. */
static int step_from(const dom_node *el, int i, int by) {
  int n = count_options(el);
  for (int j = i + by; j >= 0 && j < n; j += by)
    if (attr(option_at(el, j), "disabled") == NULL)
      return j;
  return i;
}

static float widest(const dom_node *el, const form_metrics *mt) {
  float w = 0;
  for (const dom_node *o = el; (o = next_option(el, o)) != NULL;) {
    char *s = label_of(o);
    if (s != NULL)
      w = fmaxf(w, forms_adv(mt, s, strlen(s)));
    ui_mem_free(s);
  }
  return w;
}

/* A small triangle that points down. */
static void paint_mark(dl_list *list, float x, float y, float s, dl_color c) {
  for (int i = 0; i < 4; ++i)
    dl_fill_rect(list,
                 dl_make_rect(x + (float)i * s, y + (float)i * s,
                              (8 - 2 * (float)i) * s, s),
                 c);
}

static void paint_select(ui *u, const dom_node *el, dl_list *list, dl_rect r,
                         float opacity) {
  form_metrics mt;
  if (!forms_metrics_of(u, el, &mt))
    return;
  float s = u->scale;
  char *label = label_of(chosen(el, NULL));
  dl_color ink = forms_fade(mt.cs->color, opacity);
  dl_radii none = dl_uniform_radii(0);
  dl_push_clip(list, dl_make_rect(r.x, r.y, r.w - (ARROW - 4) * s, r.h), none);
  if (label != NULL)
    forms_run(u, list, &mt, label, strlen(label), r.x + 2 * s,
              r.y + (r.h - mt.lh * s) / 2 + forms_baseline(&mt) * s, ink);
  dl_pop_clip(list);
  ui_mem_free(label);
  paint_mark(list, r.x + r.w - 12 * s, r.y + r.h / 2 - 2 * s, s, ink);
}

/* --- its list -------------------------------------------------------------------------- */

/* Where the list is in the viewport, CSS px, and how high a row is. */
static int list_box(const ui *u, dl_rect *out, float *row) {
  layout_rect r;
  form_metrics mt;
  const dom_node *el = u->choosing;
  if (el == NULL || !layout_bounding_box(ui__layout(u), el, &r) ||
      !forms_metrics_of(u, el, &mt))
    return 0;
  if (!layout_is_fixed(ui__layout(u), el))
    r.y -= u->scroll_y;
  *row = mt.lh + 2 * ROW_PAD;
  float rows = fminf((float)count_options(el), MAX_ROWS);
  float h = rows * *row + 2, w = fmaxf(r.w, widest(el, &mt) + 2 * LIST_PAD);
  float y = r.y + r.h;
  if (y + h > u->vh && r.y - h >= 0)
    y = r.y - h;
  *out = dl_make_rect(fmaxf(0, fminf(r.x, u->vw - w)), y, w, h);
  return 1;
}

static void show_choice(ui *u) {
  dl_rect box;
  float row;
  if (!list_box(u, &box, &row))
    return;
  float max = (float)count_options(u->choosing) * row - (box.h - 2);
  float top = (float)u->choice * row;
  if (top < u->choice_y)
    u->choice_y = top;
  if (top + row > u->choice_y + box.h - 2)
    u->choice_y = top + row - (box.h - 2);
  u->choice_y = fmaxf(0, fminf(u->choice_y, max));
}

static void open_list(ui *u, dom_node *el) {
  if (count_options(el) == 0)
    return;
  u->choosing = el;
  u->choice_y = 0;
  u->choice_pressed = 1;
  chosen(el, &u->choice);
  show_choice(u);
}

/* The row under the pointer, -1: none; *inside the list at all? */
static int row_at(const ui *u, int *inside) {
  dl_rect box;
  float row;
  *inside = list_box(u, &box, &row) && u->mx >= box.x &&
            u->mx < box.x + box.w && u->my >= box.y && u->my < box.y + box.h;
  if (!*inside)
    return -1;
  int i = (int)((u->my - box.y - 1 + u->choice_y) / row);
  return i >= 0 && i < count_options(u->choosing) ? i : -1;
}

static void close_list(ui *u, int choose_it) {
  dom_node *el = u->choosing;
  u->choosing = NULL;
  if (choose_it)
    take(u, el, u->choice);
}

int pick_list_event(ui *u, const plat_event *e) {
  int inside, i, was = u->choice;
  dl_rect box;
  float row;
  if (u->choosing == NULL)
    return 0;
  switch (e->type) {
  case PLAT_EV_MOUSE_MOVE:
    i = row_at(u, &inside);
    if (i >= 0 && attr(option_at(u->choosing, i), "disabled") == NULL)
      u->choice = i;
    return 1;
  case PLAT_EV_MOUSE_DOWN:
    row_at(u, &inside);
    if (!inside)
      close_list(u, 0);
    return 1;
  case PLAT_EV_MOUSE_UP:
    i = row_at(u, &inside);
    /* opened with this very press, it stays until the next click */
    if (i >= 0 && i == u->choice)
      close_list(u, 1);
    u->choice_pressed = 0;
    return 1;
  case PLAT_EV_WHEEL:
    if (list_box(u, &box, &row)) {
      float max = (float)count_options(u->choosing) * row - (box.h - 2);
      u->choice_y =
          fmaxf(0, fminf(u->choice_y - e->wheel_y * 3 * row, max));
    }
    return 1;
  case PLAT_EV_KEY_DOWN:
    switch (e->key) {
    case PLAT_KEY_UP: u->choice = step_from(u->choosing, was, -1); break;
    case PLAT_KEY_DOWN: u->choice = step_from(u->choosing, was, 1); break;
    case PLAT_KEY_HOME: u->choice = step_from(u->choosing, -1, 1); break;
    case PLAT_KEY_END:
      u->choice = step_from(u->choosing, count_options(u->choosing), -1);
      break;
    case PLAT_KEY_ENTER:
    case PLAT_KEY_SPACE:
    case PLAT_KEY_TAB: close_list(u, 1); return 1;
    case PLAT_KEY_ESCAPE: close_list(u, 0); return 1;
    default: return 1;
    }
    show_choice(u);
    return 1;
  case PLAT_EV_TEXT: return e->codepoint == ' ' || pick_text(u, e->codepoint);
  default: return 0;
  }
}

void pick_list_paint(ui *u, dl_list *list) {
  dl_rect box;
  float row, s = u->scale;
  form_metrics mt;
  if (!list_box(u, &box, &row) || !forms_metrics_of(u, u->choosing, &mt))
    return;
  const style_computed *cs = mt.cs;
  dl_rect r = dl_make_rect(box.x * s, box.y * s, box.w * s, box.h * s);
  dl_radii round = dl_uniform_radii(4 * s);
  style_color back = cs->background_color, white = {255, 255, 255, 255};
  if (back.a < 255) /* the list covers what is under it */
    back = cs->color.r + cs->color.g + cs->color.b > 384
               ? (style_color){32, 32, 32, 255}
               : white;
  dl_fill_rounded_rect(list,
                       dl_make_rect(r.x, r.y + 2 * s, r.w, r.h + 2 * s),
                       round, forms_rgba(0, 0, 0, 0.18f));
  dl_fill_rounded_rect(list, r, round, forms_fade(back, 1));
  dl_border(list, r, dl_edges_init(s, s, s, s), round,
            forms_rgba(0x80, 0x80, 0x80, 0.6f));
  dl_rect in = dl_make_rect(r.x + s, r.y + s, r.w - 2 * s, r.h - 2 * s);
  dl_push_clip(list, in, dl_uniform_radii(3 * s));
  int i = 0;
  for (const dom_node *o = u->choosing;
       (o = next_option(u->choosing, o)) != NULL; ++i) {
    float y = in.y + ((float)i * row - u->choice_y) * s;
    if (y + row * s < in.y || y > in.y + in.h)
      continue;
    int off = attr(o, "disabled") != NULL, on = i == u->choice;
    if (on)
      dl_fill_rect(list, dl_make_rect(in.x, y, in.w, row * s),
                   forms_accent(cs, 1));
    char *label = label_of(o);
    if (label != NULL)
      forms_run(u, list, &mt, label, strlen(label), in.x + (LIST_PAD - 1) * s,
                y + (ROW_PAD + forms_baseline(&mt)) * s,
                on ? forms_rgba(255, 255, 255, 1)
                   : forms_fade(cs->color, off ? 0.45f : 1));
    ui_mem_free(label);
  }
  dl_pop_clip(list);
}

/* --- both ------------------------------------------------------------------------------- */

int pick_size(ui *u, const dom_node *el, float *w, float *h) {
  form_metrics mt;
  if (pick_is_range(el)) {
    *w = RANGE_W;
    *h = RANGE_H;
    return LAYOUT_REPLACED_NO_RATIO;
  }
  if (!pick_is_select(el) || !forms_metrics_of(u, el, &mt))
    return LAYOUT_NOT_REPLACED;
  *w = widest(el, &mt) + 4 + ARROW;
  *h = mt.lh;
  return LAYOUT_REPLACED_NO_RATIO;
}

void pick_paint(ui *u, const dom_node *el, dl_list *list, dl_rect r,
                float opacity) {
  if (pick_is_range(el))
    paint_range(u, el, list, r, opacity);
  else
    paint_select(u, el, list, r, opacity);
}

int pick_mouse_down(ui *u, dom_node *target) {
  while (ui__is_element(target) && ui__tag_is(target, "option"))
    target = dom_parent(target);
  if (target == NULL || forms_disabled(target))
    return 0;
  if (pick_is_select(target)) {
    open_list(u, target);
    return 1;
  }
  if (!pick_is_range(target))
    return 0;
  u->sliding = target;
  slide(u, target);
  return 1;
}

int pick_mouse_drag(ui *u) {
  if (u->sliding == NULL)
    return 0;
  slide(u, u->sliding);
  return 1;
}

int pick_mouse_up(ui *u) {
  dom_node *el = u->sliding;
  u->sliding = NULL;
  if (el != NULL)
    ui__fire(u, UI_EV_CHANGE, el);
  return el != NULL;
}

int pick_key(ui *u, const plat_event *e) {
  dom_node *el = u->focused;
  if (el == NULL || forms_disabled(el) ||
      (e->mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT)) != 0)
    return 0;
  if (pick_is_range(el))
    return range_key(u, el, e->key);
  if (!pick_is_select(el))
    return 0;
  int at;
  chosen(el, &at);
  if (e->key == PLAT_KEY_SPACE || e->key == PLAT_KEY_ENTER)
    open_list(u, el);
  else if (e->key == PLAT_KEY_UP || e->key == PLAT_KEY_LEFT)
    take(u, el, step_from(el, at, -1));
  else if (e->key == PLAT_KEY_DOWN || e->key == PLAT_KEY_RIGHT)
    take(u, el, step_from(el, at, 1));
  else
    return 0;
  return 1;
}

/* A letter goes to the next option that begins with it. */
int pick_text(ui *u, uint32_t cp) {
  dom_node *el = u->choosing != NULL ? u->choosing : u->focused;
  if (el == NULL || !pick_is_select(el) || forms_disabled(el) || cp <= ' ' ||
      cp > 126)
    return 0;
  int n = count_options(el), at = u->choice;
  if (u->choosing == NULL)
    chosen(el, &at);
  char want = (char)(cp >= 'A' && cp <= 'Z' ? cp + 32 : cp);
  for (int k = 1; k <= n; ++k) {
    int i = (at + k + n) % n;
    dom_node *o = option_at(el, i);
    char *label = label_of(o);
    char c = label != NULL ? label[0] : '\0';
    ui_mem_free(label);
    if ((char)(c >= 'A' && c <= 'Z' ? c + 32 : c) != want ||
        attr(o, "disabled") != NULL)
      continue;
    if (u->choosing != NULL) {
      u->choice = i;
      show_choice(u);
    } else {
      take(u, el, i);
    }
    return 1;
  }
  return 1;
}

void pick_forget(ui *u, const dom_node *el) {
  if (u->choosing == el)
    u->choosing = NULL;
  if (u->sliding == el)
    u->sliding = NULL;
}
