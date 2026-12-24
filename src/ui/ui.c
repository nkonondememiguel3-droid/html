/*
 * ui.c - DOM events from platform input; hover, active, focus, scrolling.
 *
 * Element pointers held here (the hover and active chains, the pressed
 * element, the focus, the paths of events being dispatched) are dropped
 * by a style release listener the moment the document frees an element,
 * so handlers may change the DOM freely. Layout is brought up to date
 * before every hit test, so a hit never returns a freed element.
 */
#include "ui_mem.h"
#include "ui_internal.h"

#include "style.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define WHEEL_STEP 48.0f /* CSS px per wheel notch: three 16px lines */
#define ARROW_STEP 40.0f
#define PAGE_FRACTION 0.875f
#define HOVER_PASSES 3 /* hover restyles that move the page under it */

/* --- small helpers -------------------------------------------------------- */

static int grow(void **p, size_t *cap, size_t need, size_t size) {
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

static int list_push(node_list *l, dom_node *n) {
  if (!grow((void **)&l->n, &l->cap, l->len + 1, sizeof *l->n))
    return 0;
  l->n[l->len++] = n;
  return 1;
}

static int list_has(const dom_node *const *n, size_t len, const dom_node *x) {
  for (size_t i = 0; i < len; ++i)
    if (n[i] == x)
      return 1;
  return 0;
}

static style_engine *styles(const ui *u) { return page_styles(u->page); }
static layout_engine *lay(const ui *u) { return page_layout(u->page); }

static int is_element(const dom_node *n) {
  return n != NULL && dom_type(n) == DOM_NODE_ELEMENT;
}

static int tag_is(const dom_node *n, const char *tag) {
  size_t len = 0;
  const char *t = dom_tag(n, &len);
  return t != NULL && len == strlen(tag) && memcmp(t, tag, len) == 0;
}

static int has_attr(const dom_node *n, const char *name) {
  size_t len;
  return dom_attr(n, name, &len) != NULL;
}

style_engine *ui__styles(const ui *u) { return styles(u); }
layout_engine *ui__layout(const ui *u) { return lay(u); }
int ui__is_element(const dom_node *n) { return is_element(n); }
int ui__tag_is(const dom_node *n, const char *tag) { return tag_is(n, tag); }
int ui__has_attr(const dom_node *n, const char *name) {
  return has_attr(n, name);
}

static void set_bits(ui *u, dom_node *n, unsigned bits, int on) {
  unsigned st = style_state(styles(u), n);
  unsigned to = on ? st | bits : st & ~bits;
  if (to != st)
    style_set_state(styles(u), n, to);
}

/* The element and its element ancestors, innermost first. */
static int path_of(dom_node *n, node_list *out) {
  out->len = 0;
  for (; is_element(n); n = dom_parent(n))
    if (!list_push(out, n))
      return 0;
  return 1;
}

/* --- pointers to freed elements ------------------------------------------ */

static void forget(dom_node **slot, const dom_node *gone) {
  if (*slot == gone)
    *slot = NULL;
}

static void on_release(dom_node *el, void *ud) {
  ui *u = ud;
  for (size_t i = 0; i < u->hover.len; ++i)
    forget(&u->hover.n[i], el);
  for (size_t i = 0; i < u->active.len; ++i)
    forget(&u->active.n[i], el);
  forget(&u->pressed, el);
  forget(&u->last_down, el);
  forget(&u->focused, el);
  forget(&u->media_drag, el);
  forms_forget(u, el);
  popup_forget(u, el);
  if (u->media != NULL)
    u->media->forget(u->media_ud, el);
  if (u->ops != NULL)
    u->ops->forget(u->ops_ud, el);
  for (frame *f = u->frames; f != NULL; f = f->outer) {
    for (size_t i = 0; i < f->len; ++i)
      forget(&f->nodes[i], el);
    if (f->ev != NULL) {
      forget(&f->ev->target, el);
      forget(&f->ev->current, el);
    }
  }
}

/* --- dispatch -------------------------------------------------------------- */

static int bubbles(ui_event_type t) {
  return t != UI_EV_MOUSE_ENTER && t != UI_EV_MOUSE_LEAVE &&
         t != UI_EV_FOCUS && t != UI_EV_BLUR && t != UI_EV_SCROLL &&
         !(t >= UI_EV_MEDIA_LOADED && t <= UI_EV_MEDIA_TIME);
}

/* Runs the handlers for ev on its target and (if it bubbles) up the
 * ancestors. Returns 0 when out of memory (nothing ran). */
static int dispatch(ui *u, ui_event *ev) {
  if (!is_element(ev->target))
    return 1;
  node_list path = {0};
  if (!path_of(ev->target, &path)) {
    ui_mem_free(path.n);
    return 0;
  }
  frame f = {u->frames, path.n, path.len, ev};
  u->frames = &f;
  ++u->dispatching;
  size_t reach = bubbles(ev->type) ? path.len : 1;
  for (size_t i = 0; i < reach && !ev->stopped; ++i) {
    /* handlers added meanwhile run too: index, not a saved count */
    for (size_t k = 0; k < u->nh && path.n[i] != NULL; ++k) {
      handler *h = &u->h[k];
      if (h->type != ev->type ||
          !style_selector_matches(styles(u), h->sel, path.n[i]))
        continue;
      ev->current = path.n[i];
      u->handlers_ran = 1;
      u->h[k].fn(u, ev, u->h[k].ud);
    }
    if (u->ops != NULL && path.n[i] != NULL) {
      ev->current = path.n[i];
      u->ops->event(u->ops_ud, ev, path.n[i]);
    }
  }
  ev->current = NULL;
  --u->dispatching;
  u->frames = f.outer;
  ui_mem_free(path.n);
  if (u->dispatching == 0 && u->ops != NULL)
    u->ops->settle(u->ops_ud);
  return 1;
}

static ui_event make_event(const ui *u, ui_event_type type, dom_node *target) {
  ui_event ev;
  memset(&ev, 0, sizeof ev);
  ev.type = type;
  ev.target = target;
  ev.x = u->mx;
  ev.y = u->my;
  return ev;
}

static void fire(ui *u, ui_event_type type, dom_node *target) {
  ui_event ev = make_event(u, type, target);
  dispatch(u, &ev);
}

int ui__fire(ui *u, ui_event_type type, dom_node *target) {
  ui_event ev = make_event(u, type, target);
  dispatch(u, &ev);
  return !ev.default_prevented;
}

/* A click and its default action: toggle, submit, follow a label. */
static void click_with(ui *u, dom_node *target, const plat_event *e) {
  ui_event ev = make_event(u, UI_EV_CLICK, target);
  if (e != NULL) {
    ev.button = e->button;
    ev.mods = e->mods;
  }
  dispatch(u, &ev); /* clears ev.target if a handler frees it */
  if (ev.default_prevented || ev.target == NULL)
    return;
  if (!popup_activate(u, ev.target) && !forms_activate(u, ev.target) && e != NULL &&
      ui__has_controls(ev.target) && u->media != NULL)
    u->media->click(u->media_ud, ev.target);
}

void ui__set_ops(ui *u, const page_ops *ops, void *ud) {
  u->ops = ops;
  u->ops_ud = ud;
}

int ui__reachable(const ui *u, const dom_node *el) {
  const dom_node *modal = popup_modal(u);
  return modal == NULL || popup_inside(el, modal);
}

void ui__click(ui *u, dom_node *target) { click_with(u, target, NULL); }

/* --- media: passed on to whoever plays it ----------------------------------- */

int ui__has_controls(const dom_node *n) {
  return (tag_is(n, "video") || tag_is(n, "audio")) && has_attr(n, "controls");
}

void ui__set_media(ui *u, const media_ops *ops, void *ud) {
  u->media = ops;
  u->media_ud = ud;
}

static int media_ready(const ui *u, const dom_node *el) {
  return u != NULL && u->media != NULL && el != NULL;
}

ui_status ui_media_get(ui *u, dom_node *el, ui_media_state *out) {
  if (out != NULL)
    memset(out, 0, sizeof *out);
  return media_ready(u, el) && out != NULL
             ? u->media->get(u->media_ud, el, out)
             : UI_ERR_INVALID_ARG;
}

ui_status ui_media_play(ui *u, dom_node *el) {
  return media_ready(u, el) ? u->media->play(u->media_ud, el, 1)
                            : UI_ERR_INVALID_ARG;
}

ui_status ui_media_pause(ui *u, dom_node *el) {
  return media_ready(u, el) ? u->media->play(u->media_ud, el, 0)
                            : UI_ERR_INVALID_ARG;
}

ui_status ui_media_seek(ui *u, dom_node *el, double seconds) {
  return media_ready(u, el) ? u->media->seek(u->media_ud, el, seconds)
                            : UI_ERR_INVALID_ARG;
}

ui_status ui_media_set_volume(ui *u, dom_node *el, float volume, int muted) {
  return media_ready(u, el)
             ? u->media->volume(u->media_ud, el, volume, muted)
             : UI_ERR_INVALID_ARG;
}

ui_status ui_media_set_speed(ui *u, dom_node *el, double speed) {
  return media_ready(u, el) ? u->media->speed(u->media_ud, el, speed)
                            : UI_ERR_INVALID_ARG;
}

/* --- layout and hit testing ---------------------------------------------- */

/* Layout for the current DOM, so hit tests see no freed element. */
static void fresh_layout(ui *u) {
  if (u->has_size)
    page_update(u->page, u->vw, u->vh, NULL);
}

static float max_scroll(const ui *u) {
  float m = layout_document_height(lay(u)) - u->vh;
  return m > 0 ? m : 0;
}

static dom_node *hit(ui *u, float x, float y) {
  if (!u->has_size)
    return NULL;
  fresh_layout(u); /* a handler may just have removed something */
  return layout_hit_test_viewport(lay(u), x, y, u->scroll_y);
}

/* The hover chain for the pointer; ENTER / LEAVE for what changed.
 * Returns 1 if it changed. */
static int update_hover(ui *u) {
  dom_node *target = u->mouse_in ? hit(u, u->mx, u->my) : NULL;
  node_list now = {0};
  if (!path_of(target, &now)) {
    ui_mem_free(now.n);
    return 0;
  }
  node_list old = u->hover;
  int same = old.len == now.len;
  for (size_t i = 0; same && i < now.len; ++i)
    same = old.n[i] == now.n[i];
  if (same) {
    ui_mem_free(now.n);
    return 0;
  }
  for (size_t i = 0; i < old.len; ++i)
    if (old.n[i] != NULL && !list_has((const dom_node *const *)now.n,
                                      now.len, old.n[i]))
      set_bits(u, old.n[i], STYLE_STATE_HOVER, 0);
  for (size_t i = 0; i < now.len; ++i)
    set_bits(u, now.n[i], STYLE_STATE_HOVER, 1);
  u->hover = now;
  /* the old chain stays visible to the release listener while handlers
   * run */
  frame f = {u->frames, old.n, old.len, NULL};
  u->frames = &f;
  for (size_t i = 0; i < old.len; ++i)
    if (old.n[i] != NULL &&
        !list_has((const dom_node *const *)u->hover.n, u->hover.len,
                  old.n[i]))
      fire(u, UI_EV_MOUSE_LEAVE, old.n[i]);
  for (size_t i = u->hover.len; i-- > 0;) {
    dom_node *n = u->hover.n[i];
    if (n != NULL && !list_has((const dom_node *const *)old.n, old.len, n))
      fire(u, UI_EV_MOUSE_ENTER, n);
  }
  u->frames = f.outer;
  ui_mem_free(old.n);
  return 1;
}

/* --- focus ------------------------------------------------------------------ */

static int tabindex_of(const dom_node *n, int *out) {
  size_t len;
  const char *v = dom_attr(n, "tabindex", &len);
  if (v == NULL || len == 0 || len > 10)
    return 0;
  char buf[12];
  memcpy(buf, v, len);
  buf[len] = '\0';
  char *end;
  long x = strtol(buf, &end, 10);
  if (end == buf)
    return 0;
  *out = x < -1 ? -1 : x > 32767 ? 32767 : (int)x;
  return 1;
}

static int rendered(const ui *u, const dom_node *n) {
  layout_box_info bi;
  return layout_box(lay(u), n, &bi);
}

/* -2: not focusable; else its tab index (-1 never comes from Tab). */
static int focus_index(const ui *u, const dom_node *n) {
  if (!is_element(n) || !rendered(u, n))
    return -2;
  const style_computed *cs = style_get(styles(u), n);
  if (cs != NULL && cs->visibility != STYLE_VISIBILITY_VISIBLE)
    return -2;
  int ti;
  if (tabindex_of(n, &ti))
    return ti;
  if ((tag_is(n, "button") || tag_is(n, "input") || tag_is(n, "select") ||
       tag_is(n, "textarea") || tag_is(n, "summary")) &&
      !has_attr(n, "disabled"))
    return 0;
  if ((tag_is(n, "a") && has_attr(n, "href")) || ui__has_controls(n))
    return 0;
  return -2;
}

static int focusable(const ui *u, const dom_node *n) {
  return focus_index(u, n) >= -1;
}

int ui_focus(ui *u, dom_node *el) {
  if (u == NULL || (el != NULL && !focusable(u, el)))
    return 0;
  if (u->focused == el)
    return 1;
  dom_node *both[2] = {u->focused, el}; /* CHANGE handlers may free them */
  frame f = {u->frames, both, 2, NULL};
  u->frames = &f;
  if (both[0] != NULL)
    forms_focus_left(u, both[0]);
  if (both[1] != NULL)
    forms_focus_came(u, both[1]);
  if (both[0] != NULL)
    set_bits(u, both[0], STYLE_STATE_FOCUS, 0);
  if (both[1] != NULL)
    set_bits(u, both[1], STYLE_STATE_FOCUS, 1);
  u->focused = both[1];
  if (both[0] != NULL)
    fire(u, UI_EV_BLUR, both[0]);
  if (both[1] != NULL && u->focused == both[1])
    fire(u, UI_EV_FOCUS, both[1]);
  u->frames = f.outer;
  return el == NULL || both[1] != NULL;
}

dom_node *ui_focused(const ui *u) { return u ? u->focused : NULL; }

typedef struct tab_stop {
  dom_node *n;
  int index;
  size_t order; /* document order */
} tab_stop;

static int by_tab_order(const void *a, const void *b) {
  const tab_stop *x = a, *y = b;
  /* positive indexes first, ascending; then zeros; document order */
  int kx = x->index > 0 ? x->index : 1 << 16;
  int ky = y->index > 0 ? y->index : 1 << 16;
  if (kx != ky)
    return kx < ky ? -1 : 1;
  return x->order < y->order ? -1 : x->order > y->order;
}

static void tab(ui *u, int backwards) {
  tab_stop *stops = NULL;
  size_t n = 0, cap = 0, focus_order = 0;
  dom_node *root = dom_root(ui_document(u));
  size_t order = 0;
  for (dom_node *el = root; el != NULL; el = dom_next_in_tree(root, el)) {
    if (!is_element(el))
      continue;
    ++order;
    if (el == u->focused)
      focus_order = order;
    int ti = focus_index(u, el);
    if (ti < 0 || !ui__reachable(u, el))
      continue;
    if (!grow((void **)&stops, &cap, n + 1, sizeof *stops)) {
      ui_mem_free(stops);
      return;
    }
    stops[n].n = el;
    stops[n].index = ti;
    stops[n].order = order;
    ++n;
  }
  if (n == 0) {
    ui_mem_free(stops);
    return;
  }
  qsort(stops, n, sizeof *stops, by_tab_order);
  /* where the focus sits in the sequence: on a stop, or (tabindex -1,
   * nothing) just before the first zero-index stop that follows it */
  size_t at = n; /* "before stop `at`", n: at the end */
  int on_stop = 0;
  for (size_t i = 0; i < n; ++i)
    if (stops[i].n == u->focused) {
      at = i;
      on_stop = 1;
      break;
    }
  if (!on_stop && u->focused != NULL) {
    for (size_t i = 0; i < n; ++i)
      if (stops[i].index == 0 && stops[i].order > focus_order) {
        at = i;
        break;
      }
  }
  size_t next;
  if (u->focused == NULL)
    next = backwards ? n - 1 : 0;
  else if (backwards)
    next = at == 0 ? n - 1 : at - 1;
  else if (on_stop)
    next = (at + 1) % n;
  else
    next = at % n;
  dom_node *target = stops[next].n;
  ui_mem_free(stops);
  ui_focus(u, target);
}

/* --- scrolling -------------------------------------------------------------- */

static void scroll_page(ui *u, float y) {
  float m = max_scroll(u);
  if (y > m)
    y = m;
  if (y < 0)
    y = 0;
  if (y == u->scroll_y)
    return;
  u->scroll_y = y;
  fire(u, UI_EV_SCROLL, dom_html(ui_document(u)));
}

/* Scrolls the nearest scroll container (from `from` up) that can move
 * by (dx, dy), or the page. A "jump" (Home/End) moves to the end. */
static void scroll_by(ui *u, dom_node *from, float dx, float dy) {
  for (dom_node *n = from; is_element(n); n = dom_parent(n)) {
    layout_scroll sc;
    if (!layout_scroll_get(lay(u), n, &sc))
      continue;
    float x = fminf(fmaxf(sc.x + dx, 0), sc.max_x);
    float y = fminf(fmaxf(sc.y + dy, 0), sc.max_y);
    if (x == sc.x && y == sc.y)
      continue;
    layout_scroll_set(lay(u), n, x, y);
    fresh_layout(u); /* handlers read the new position */
    fire(u, UI_EV_SCROLL, n);
    return;
  }
  scroll_page(u, u->scroll_y + dy);
}

/* The view height that a page step moves: the scroll container's or the
 * viewport's. */
static float page_step(ui *u, dom_node *from, float dir) {
  for (dom_node *n = from; is_element(n); n = dom_parent(n)) {
    layout_scroll sc;
    if (!layout_scroll_get(lay(u), n, &sc))
      continue;
    if ((dir > 0 && sc.y < sc.max_y) || (dir < 0 && sc.y > 0))
      return sc.viewport.h * PAGE_FRACTION;
  }
  return u->vh * PAGE_FRACTION;
}

void ui_scroll_to(ui *u, float y) {
  if (u == NULL)
    return;
  float m = max_scroll(u);
  u->scroll_y = y < 0 ? 0 : y > m ? m : y;
}

float ui_scroll_y(const ui *u) { return u ? u->scroll_y : 0; }

/* --- input -------------------------------------------------------------------- */

static dom_node *common_ancestor(dom_node *a, dom_node *b) {
  for (dom_node *x = a; is_element(x); x = dom_parent(x))
    for (dom_node *y = b; is_element(y); y = dom_parent(y))
      if (x == y)
        return x;
  return NULL;
}

static dom_node *key_target(const ui *u) {
  if (u->focused != NULL)
    return u->focused;
  dom_node *b = dom_body(ui_document(u));
  return b != NULL ? b : dom_html(ui_document(u));
}

static int is_button(const dom_node *n) {
  if (tag_is(n, "button") || forms_is_button(n) || tag_is(n, "summary"))
    return 1;
  size_t len = 0;
  const char *role = dom_attr(n, "role", &len);
  return role != NULL && len == 6 && memcmp(role, "button", 6) == 0;
}

static void set_pointer(ui *u, const plat_event *e) {
  u->mx = (float)e->x / u->scale;
  u->my = (float)e->y / u->scale;
}

static void mouse_down(ui *u, const plat_event *e) {
  dom_node *target = hit(u, u->mx, u->my);
  if (target == NULL)
    return;
  u->last_down = target;
  if (e->button == PLAT_BUTTON_LEFT) {
    dom_node *was = target;
    frame gone = {u->frames, &was, 1, NULL};
    u->frames = &gone;
    popup_mouse_down(u, target);
    u->frames = gone.outer;
    if ((target = was) == NULL)
      return;
  }
  if (e->button == PLAT_BUTTON_LEFT) {
    for (size_t i = 0; i < u->active.len; ++i)
      if (u->active.n[i] != NULL)
        set_bits(u, u->active.n[i], STYLE_STATE_ACTIVE, 0);
    if (path_of(target, &u->active))
      for (size_t i = 0; i < u->active.len; ++i)
        set_bits(u, u->active.n[i], STYLE_STATE_ACTIVE, 1);
    u->pressed = target;
  }
  ui_event ev = make_event(u, UI_EV_MOUSE_DOWN, target);
  ev.button = e->button;
  ev.mods = e->mods;
  frame f = {u->frames, &target, 1, NULL}; /* survives the handlers? */
  u->frames = &f;
  dispatch(u, &ev);
  if (!ev.default_prevented) {
    dom_node *n = target;
    while (is_element(n) && !focusable(u, n))
      n = dom_parent(n);
    ui_focus(u, is_element(n) ? n : NULL);
  }
  u->frames = f.outer;
  if (ev.default_prevented || target == NULL || e->button != PLAT_BUTTON_LEFT)
    return;
  float x = u->mx, y = u->my + u->scroll_y;
  if (ui__has_controls(target) && u->media != NULL &&
      layout_to_local(lay(u), target, &x, &y)) {
    if (u->media->mouse_down(u->media_ud, target, x, y))
      u->media_drag = target;
    return;
  }
  forms_mouse_down(u, target, e->mods);
}

static void mouse_up(ui *u, const plat_event *e) {
  dom_node *target = hit(u, u->mx, u->my);
  if (e->button == PLAT_BUTTON_LEFT) {
    for (size_t i = 0; i < u->active.len; ++i)
      if (u->active.n[i] != NULL)
        set_bits(u, u->active.n[i], STYLE_STATE_ACTIVE, 0);
    u->active.len = 0;
  }
  if (target != NULL) {
    ui_event ev = make_event(u, UI_EV_MOUSE_UP, target);
    ev.button = e->button;
    ev.mods = e->mods;
    frame f = {u->frames, &target, 1, NULL};
    u->frames = &f;
    dispatch(u, &ev);
    u->frames = f.outer;
  }
  if (e->button != PLAT_BUTTON_LEFT)
    return;
  u->selecting = NULL;
  pick_mouse_up(u);
  dom_node *pressed = u->pressed;
  u->pressed = NULL;
  dom_node *c = pressed && target ? common_ancestor(pressed, target) : NULL;
  if (u->media_drag != NULL) { /* the press was for the controls */
    if (u->media != NULL)
      u->media->mouse_up(u->media_ud, u->media_drag);
    u->media_drag = NULL;
    return;
  }
  if (c != NULL)
    click_with(u, c, e);
}

static void wheel(ui *u, const plat_event *e) {
  dom_node *target = hit(u, u->mx, u->my);
  if (target == NULL)
    return;
  ui_event ev = make_event(u, UI_EV_WHEEL, target);
  ev.wheel_x = e->wheel_x;
  ev.wheel_y = e->wheel_y;
  ev.mods = e->mods;
  frame f = {u->frames, &target, 1, NULL};
  u->frames = &f;
  dispatch(u, &ev);
  u->frames = f.outer;
  if (!ev.default_prevented && !forms_wheel(u, target, e->wheel_y))
    scroll_by(u, target, e->wheel_x * WHEEL_STEP, -e->wheel_y * WHEEL_STEP);
}

static void key_down(ui *u, const plat_event *e) {
  ui_event ev = make_event(u, UI_EV_KEY_DOWN, key_target(u));
  ev.key = e->key;
  ev.mods = e->mods;
  ev.repeat = e->repeat;
  dispatch(u, &ev);
  if (ev.default_prevented || (e->key == PLAT_KEY_ESCAPE && popup_escape(u)) ||
      (u->ops != NULL && u->ops->key(u->ops_ud, e)) || forms_key(u, e))
    return;
  if (u->focused != NULL && ui__has_controls(u->focused) && u->media != NULL &&
      u->media->key(u->media_ud, u->focused, e))
    return;
  dom_node *from = u->focused != NULL ? u->focused : u->last_down;
  int shift = (e->mods & PLAT_MOD_SHIFT) != 0;
  float big = 1e9f;
  switch (e->key) {
  case PLAT_KEY_TAB:
    tab(u, shift);
    break;
  case PLAT_KEY_ENTER:
    if (u->focused != NULL)
      ui__click(u, u->focused);
    break;
  case PLAT_KEY_SPACE:
    if (u->focused != NULL && is_button(u->focused))
      ui__click(u, u->focused);
    else
      scroll_by(u, from, 0,
                (shift ? -1.0f : 1.0f) * page_step(u, from, shift ? -1.0f : 1.0f));
    break;
  case PLAT_KEY_DOWN:
    scroll_by(u, from, 0, ARROW_STEP);
    break;
  case PLAT_KEY_UP:
    scroll_by(u, from, 0, -ARROW_STEP);
    break;
  case PLAT_KEY_RIGHT:
    scroll_by(u, from, ARROW_STEP, 0);
    break;
  case PLAT_KEY_LEFT:
    scroll_by(u, from, -ARROW_STEP, 0);
    break;
  case PLAT_KEY_PAGE_DOWN:
    scroll_by(u, from, 0, page_step(u, from, 1));
    break;
  case PLAT_KEY_PAGE_UP:
    scroll_by(u, from, 0, -page_step(u, from, -1));
    break;
  case PLAT_KEY_HOME:
    scroll_by(u, from, 0, -big);
    break;
  case PLAT_KEY_END:
    scroll_by(u, from, 0, big);
    break;
  default:
    break;
  }
}

int ui_handle(ui *u, const plat_event *e) {
  if (u == NULL || e == NULL || u->dispatching)
    return 0;
  u->handlers_ran = 0;
  int changed = 0;
  float sy = u->scroll_y;
  fresh_layout(u);
  if (u->choosing != NULL) {
    if (e->type == PLAT_EV_MOUSE_MOVE || e->type == PLAT_EV_MOUSE_DOWN ||
        e->type == PLAT_EV_MOUSE_UP || e->type == PLAT_EV_WHEEL)
      set_pointer(u, e);
    if (pick_list_event(u, e))
      return 1;
  }
  switch (e->type) {
  case PLAT_EV_MOUSE_MOVE: {
    set_pointer(u, e);
    u->mouse_in = 1;
    changed = update_hover(u);
    if (changed)
      popup_hover(u, hit(u, u->mx, u->my));
    dom_node *target = hit(u, u->mx, u->my);
    if (target != NULL) {
      ui_event ev = make_event(u, UI_EV_MOUSE_MOVE, target);
      ev.mods = e->mods;
      dispatch(u, &ev);
    }
    float x = u->mx, y = u->my + u->scroll_y;
    if (u->media_drag != NULL && u->media != NULL &&
        layout_to_local(lay(u), u->media_drag, &x, &y)) {
      u->media->mouse_drag(u->media_ud, u->media_drag, x, y);
      changed = 1;
    }
    if (pick_mouse_drag(u))
      changed = 1;
    if (u->selecting != NULL && u->pressed != NULL) {
      forms_mouse_drag(u);
      changed = 1;
    }
    break;
  }
  case PLAT_EV_MOUSE_LEAVE:
    u->mouse_in = 0;
    changed = update_hover(u);
    break;
  case PLAT_EV_MOUSE_DOWN:
    set_pointer(u, e);
    update_hover(u);
    mouse_down(u, e);
    changed = 1;
    break;
  case PLAT_EV_MOUSE_UP:
    set_pointer(u, e);
    if (u->mouse_in)
      update_hover(u);
    mouse_up(u, e);
    changed = 1;
    break;
  case PLAT_EV_WHEEL:
    set_pointer(u, e);
    wheel(u, e);
    break;
  case PLAT_EV_KEY_DOWN:
    key_down(u, e);
    changed = 1;
    break;
  case PLAT_EV_KEY_UP: {
    ui_event ev = make_event(u, UI_EV_KEY_UP, key_target(u));
    ev.key = e->key;
    ev.mods = e->mods;
    dispatch(u, &ev);
    break;
  }
  case PLAT_EV_TEXT: {
    ui_event ev = make_event(u, UI_EV_TEXT, key_target(u));
    ev.codepoint = e->codepoint;
    ev.mods = e->mods;
    dispatch(u, &ev);
    if (!ev.default_prevented &&
        !(u->ops != NULL && u->ops->key(u->ops_ud, e)))
      forms_text(u, e->codepoint, e->mods);
    changed = 1;
    break;
  }
  default:
    return 0;
  }
  return changed || u->handlers_ran || sy != u->scroll_y ||
         dom_dirty(dom_root(ui_document(u))) != 0 ||
         e->type == PLAT_EV_WHEEL; /* a scroll container may have moved */
}

/* --- page ------------------------------------------------------------------------ */

/* The old document is gone: every element pointer with it. Hover and
 * active are found again from the pointer; focus came across by id. */
static void on_reload(page *p, void *ud) {
  ui *u = ud;
  u->hover.len = u->active.len = 0;
  u->pressed = u->last_down = NULL;
  forms_clear(u);
  popup_clear(u);
  popup_attach(u);
  u->media_drag = NULL;
  if (u->media != NULL)
    u->media->clear(u->media_ud);
  style_engine *s = page_styles(p);
  style_set_release_listener(s, on_release, u);
  dom_node *root = dom_root(page_document(p));
  for (dom_node *n = root; n != NULL; n = dom_next_in_tree(root, n))
    if (is_element(n))
      set_bits(u, n, STYLE_STATE_HOVER | STYLE_STATE_ACTIVE, 0);
  u->focused = style_focused(s);
  if (u->ops != NULL)
    u->ops->reload(u->ops_ud);
  if (u->user_reload != NULL)
    u->user_reload(p, u->user_reload_ud);
}

unsigned ui_file_changed(ui *u, const char *path) {
  if (u == NULL || u->dispatching)
    return 0;
  return page_file_changed(u->page, path);
}

ui_status ui_create(const char *html_path, const page_options *options,
                    ui **out) {
  if (out == NULL)
    return UI_ERR_INVALID_ARG;
  *out = NULL;
  if (html_path == NULL)
    return UI_ERR_INVALID_ARG;
  ui *u = ui_mem_calloc(1, sizeof *u);
  if (u == NULL)
    return UI_ERR_NOMEM;
  u->scale = 1;
  page_options po = {0};
  if (options != NULL)
    po = *options;
  u->user_reload = po.on_reload;
  u->user_reload_ud = po.reload_userdata;
  po.on_reload = on_reload;
  po.reload_userdata = u;
  /* form controls first, then the caller's replaced elements (images) */
  if (po.replaced != NULL) {
    u->user_replaced = *po.replaced;
    u->has_user_replaced = 1;
  }
  layout_replaced_handler rh;
  forms_handler(u, &rh);
  po.replaced = &rh;
  page_status ps = page_open(html_path, &po, &u->page);
  if (ps != PAGE_OK) {
    ui_mem_free(u);
    return ps == PAGE_ERR_NOMEM ? UI_ERR_NOMEM
           : ps == PAGE_ERR_IO  ? UI_ERR_IO
                                : UI_ERR_INVALID_ARG;
  }
  style_set_release_listener(page_styles(u->page), on_release, u);
  popup_attach(u);
  *out = u;
  return UI_OK;
}

void ui_destroy(ui *u) {
  if (u == NULL)
    return;
  style_set_release_listener(page_styles(u->page), NULL, NULL);
  page_close(u->page);
  forms_free(u);
  popup_free(u);
  for (size_t i = 0; i < u->nh; ++i)
    style_selector_free(u->h[i].sel);
  ui_mem_free(u->h);
  ui_mem_free(u->hover.n);
  ui_mem_free(u->active.n);
  ui_mem_free(u);
}

page *ui_page(const ui *u) { return u ? u->page : NULL; }

dom_document *ui_document(const ui *u) {
  return u ? page_document(u->page) : NULL;
}

ui_status ui_on(ui *u, const char *selector, ui_event_type type,
                ui_handler_fn fn, void *userdata) {
  if (u == NULL || selector == NULL || fn == NULL || (int)type < 0 ||
      type >= UI_EV_COUNT)
    return UI_ERR_INVALID_ARG;
  style_selector *sel = NULL;
  style_status st = style_selector_parse(selector, &sel);
  if (st != STYLE_OK)
    return st == STYLE_ERR_NOMEM ? UI_ERR_NOMEM : UI_ERR_INVALID_ARG;
  if (!grow((void **)&u->h, &u->caph, u->nh + 1, sizeof *u->h)) {
    style_selector_free(sel);
    return UI_ERR_NOMEM;
  }
  handler *h = &u->h[u->nh++];
  h->sel = sel;
  h->type = type;
  h->fn = fn;
  h->ud = userdata;
  return UI_OK;
}

void ui_stop_propagation(ui_event *ev) {
  if (ev != NULL)
    ev->stopped = 1;
}

void ui_prevent_default(ui_event *ev) {
  if (ev != NULL)
    ev->default_prevented = 1;
}

void ui_set_scale(ui *u, float scale) {
  if (u != NULL && scale > 0)
    u->scale = scale;
}

float ui_scale(const ui *u) { return u != NULL ? u->scale : 1; }

void ui_set_time(ui *u, double ms) {
  if (u != NULL)
    page_set_time(u->page, ms);
}

int ui_animating(const ui *u) { return u != NULL && page_animating(u->page); }

ui_status ui_update(ui *u, float width, float height, int *changed) {
  if (changed != NULL)
    *changed = 0;
  if (u == NULL || !(width >= 0) || !(height >= 0))
    return UI_ERR_INVALID_ARG;
  u->vw = width;
  u->vh = height;
  u->has_size = 1;
  for (int pass = 0;; ++pass) {
    int c = 0;
    page_status ps = page_update(u->page, width, height, &c);
    if (ps != PAGE_OK)
      return ps == PAGE_ERR_NOMEM ? UI_ERR_NOMEM : UI_ERR_INVALID_ARG;
    if (changed != NULL)
      *changed |= c;
    ui_scroll_to(u, u->scroll_y); /* the page may have become shorter */
    /* (after handlers that hovering runs, the page is always updated) */
    if (u->dispatching || pass == HOVER_PASSES || !update_hover(u))
      break;
  }
  return UI_OK;
}

ui_status ui_paint(ui *u, dl_list *list, layout_text_paint_fn paint_text,
                   void *userdata) {
  if (u == NULL || list == NULL)
    return UI_ERR_INVALID_ARG;
  u->paint_text = paint_text;
  u->paint_ud = userdata;
  layout_status ls = layout_paint(lay(u), list, u->scroll_y, u->scale,
                                  paint_text, userdata);
  if (u->choosing != NULL)
    pick_list_paint(u, list);
  u->paint_text = NULL;
  u->paint_ud = NULL;
  return ls == LAYOUT_OK ? UI_OK
         : ls == LAYOUT_ERR_NOMEM ? UI_ERR_NOMEM
                                  : UI_ERR_INVALID_ARG;
}

dom_node *ui_hovered(const ui *u) {
  return u != NULL && u->hover.len > 0 ? u->hover.n[0] : NULL;
}

int ui_cursor(const ui *u) {
  const dom_node *n = ui_hovered(u);
  const style_computed *cs = n ? style_get(styles(u), n) : NULL;
  if (cs == NULL)
    return PLAT_CURSOR_ARROW;
  switch (cs->cursor) {
  case STYLE_CURSOR_POINTER:
    return PLAT_CURSOR_HAND;
  case STYLE_CURSOR_TEXT:
    return PLAT_CURSOR_TEXT;
  case STYLE_CURSOR_MOVE:
  case STYLE_CURSOR_GRAB:
    return PLAT_CURSOR_MOVE;
  case STYLE_CURSOR_NOT_ALLOWED:
    return PLAT_CURSOR_NOT_ALLOWED;
  case STYLE_CURSOR_NONE:
    return PLAT_CURSOR_NONE;
  case STYLE_CURSOR_WAIT:
    return PLAT_CURSOR_WAIT;
  default:
    return PLAT_CURSOR_ARROW;
  }
}

const char *ui_status_str(ui_status s) {
  switch (s) {
  case UI_OK:
    return "ok";
  case UI_ERR_INVALID_ARG:
    return "invalid argument";
  case UI_ERR_NOMEM:
    return "out of memory";
  case UI_ERR_IO:
    return "I/O error";
  case UI_ERR_PLATFORM:
    return "window or renderer error";
  }
  return "unknown status";
}
