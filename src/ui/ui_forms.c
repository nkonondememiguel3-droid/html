/*
 * ui_forms.c - form controls: text fields and textareas (edited with a
 * textedit), checkboxes, radio buttons, submit buttons and labels.
 *
 * Controls are replaced elements (layout.h): ui sizes them from the
 * font and their attributes, and paints their content box: the text
 * (scrolled to keep the caret in view), selection and caret, or the box
 * and mark of a checkbox. A control's state is created on first use and
 * freed with its element (forms_forget, from the style release
 * listener). Checked state is the `checked` attribute.
 */
#include "ui_mem.h"
#include "ui_internal.h"

#include "layout_top.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK_SIZE 13.0f
#define DEFAULT_SIZE 20 /* input size=, textarea cols= */
#define DEFAULT_ROWS 2
#define WHEEL_STEP 48.0f

static const char k_bullet[] = "\xE2\x80\xA2"; /* U+2022 */

typedef enum kind {
  C_NONE,
  C_TEXT,     /* single-line text input */
  C_AREA,     /* textarea */
  C_CHECK,    /* checkbox */
  C_RADIO,    /* radio button */
  C_BUTTON,   /* input type=submit / button / reset / image */
  C_RANGE,    /* input type=range (ui_pick.c) */
  C_SELECT,   /* select (ui_pick.c) */
} kind;

typedef struct control {
  dom_node *el;
  kind kind;
  textedit ed;
  char *at_focus; /* the value when it got focus: CHANGE if it differs */
  char *value;    /* checkbox, radio: the value attribute; range, select:
                     the value */
  float sx, sy;   /* scroll of the text inside the content box */
} control;

typedef struct line {
  size_t start, end, next; /* end: before trailing spaces / '\n' */
} line;

/* --- elements ----------------------------------------------------------- */

/* The attribute as a C string in `buf`; NULL if absent. */
static const char *attr(const dom_node *n, const char *name, char *buf,
                        size_t size) {
  size_t len = 0;
  const char *v = dom_attr(n, name, &len);
  if (v == NULL)
    return NULL;
  if (len >= size)
    len = size - 1;
  memcpy(buf, v, len);
  buf[len] = '\0';
  return buf;
}

int forms_attr_is(const dom_node *n, const char *name, const char *value) {
  size_t len = 0;
  const char *v = dom_attr(n, name, &len);
  if (v == NULL || len != strlen(value))
    return 0;
  for (size_t i = 0; i < len; ++i) {
    char c = v[i];
    if (c >= 'A' && c <= 'Z')
      c = (char)(c - 'A' + 'a');
    if (c != value[i])
      return 0;
  }
  return 1;
}

static int positive_attr(const dom_node *n, const char *name, int fallback) {
  char buf[16];
  const char *v = attr(n, name, buf, sizeof buf);
  if (v == NULL)
    return fallback;
  long x = strtol(v, NULL, 10);
  return x > 0 && x < 100000 ? (int)x : fallback;
}

static kind kind_of(const dom_node *n) {
  if (!ui__is_element(n))
    return C_NONE;
  if (ui__tag_is(n, "textarea"))
    return C_AREA;
  if (pick_is_select(n))
    return C_SELECT;
  if (!ui__tag_is(n, "input"))
    return C_NONE;
  if (pick_is_range(n))
    return C_RANGE;
  if (forms_attr_is(n, "type", "checkbox"))
    return C_CHECK;
  if (forms_attr_is(n, "type", "radio"))
    return C_RADIO;
  if (forms_attr_is(n, "type", "submit") || forms_attr_is(n, "type", "button") ||
      forms_attr_is(n, "type", "reset") || forms_attr_is(n, "type", "image"))
    return C_BUTTON;
  if (forms_attr_is(n, "type", "hidden"))
    return C_NONE;
  return C_TEXT; /* text, password, email, search... and unknown types */
}

static int is_text(kind k) { return k == C_TEXT || k == C_AREA; }
int forms_disabled(const dom_node *n) { return ui__has_attr(n, "disabled"); }
static int editable(const dom_node *n) {
  return !forms_disabled(n) && !ui__has_attr(n, "readonly");
}
static int masked(const control *c) {
  return c->kind == C_TEXT && forms_attr_is(c->el, "type", "password");
}

static dom_node *form_of(dom_node *n) {
  for (n = dom_parent(n); ui__is_element(n); n = dom_parent(n))
    if (ui__tag_is(n, "form"))
      return n;
  return NULL;
}

static int is_submit(const dom_node *n) {
  if (ui__tag_is(n, "button"))
    return !ui__has_attr(n, "type") || forms_attr_is(n, "type", "submit");
  return kind_of(n) == C_BUTTON &&
         (forms_attr_is(n, "type", "submit") || forms_attr_is(n, "type", "image"));
}

int forms_is_button(const dom_node *n) {
  kind k = kind_of(n);
  return k == C_CHECK || k == C_RADIO || k == C_BUTTON;
}

/* --- control state ------------------------------------------------------ */

static control *find(const ui *u, const dom_node *el) {
  for (size_t i = 0; i < u->ncontrols; ++i)
    if (u->controls[i].el == el)
      return &u->controls[i];
  return NULL;
}

static char *dup_n(const char *s, size_t n) {
  char *d = ui_mem_malloc(n + 1);
  if (d != NULL) {
    memcpy(d, s, n);
    d[n] = '\0';
  }
  return d;
}

/* The element's state, created from its markup on first use. */
static control *get(ui *u, dom_node *el) {
  control *c = find(u, el);
  if (c != NULL)
    return c;
  kind k = kind_of(el);
  if (k == C_NONE)
    return NULL;
  if (u->ncontrols == u->capcontrols) {
    size_t cap = u->capcontrols ? u->capcontrols * 2 : 8;
    control *n = ui_mem_realloc(u->controls, cap * sizeof *n);
    if (n == NULL)
      return NULL;
    u->controls = n;
    u->capcontrols = cap;
  }
  c = &u->controls[u->ncontrols];
  memset(c, 0, sizeof *c);
  c->el = el;
  c->kind = k;
  te_init(&c->ed, k == C_AREA);
  int ok = 1;
  if (k == C_TEXT) {
    size_t len = 0;
    const char *v = dom_attr(el, "value", &len);
    ok = te_set(&c->ed, v ? v : "", v ? len : 0);
    c->ed.max_chars = (size_t)positive_attr(el, "maxlength", 0);
  } else if (k == C_AREA) {
    char *text = NULL;
    size_t len = 0;
    ok = dom_text_content(el, &text, &len) == DOM_OK &&
         te_set(&c->ed, text ? text : "", text ? len : 0);
    ui_mem_free(text);
    c->ed.max_chars = (size_t)positive_attr(el, "maxlength", 0);
  } else if (k == C_CHECK || k == C_RADIO) {
    size_t len = 0;
    const char *v = dom_attr(el, "value", &len);
    c->value = v ? dup_n(v, len) : dup_n("on", 2);
    ok = c->value != NULL;
  }
  if (k == C_RANGE) { /* in the middle without a value */
    char text[32], buf[32];
    const char *v = attr(el, "value", buf, sizeof buf);
    const char *lo = attr(el, "min", text, sizeof text);
    double min = lo ? strtod(lo, NULL) : 0;
    const char *hi = attr(el, "max", text, sizeof text);
    double max = hi ? strtod(hi, NULL) : 100;
    snprintf(text, sizeof text, "%.10g",
             v ? strtod(v, NULL) : max > min ? (min + max) / 2 : min);
    c->value = ui_mem_strdup(text);
    ok = c->value != NULL;
  }
  if (!ok) {
    te_free(&c->ed);
    ui_mem_free(c->value);
    return NULL;
  }
  ++u->ncontrols;
  return c;
}

static void drop(control *c) {
  te_free(&c->ed);
  ui_mem_free(c->at_focus);
  ui_mem_free(c->value);
}

void forms_forget(ui *u, const dom_node *el) {
  if (u->selecting == el)
    u->selecting = NULL;
  pick_forget(u, el);
  control *c = find(u, el);
  if (c == NULL)
    return;
  drop(c);
  *c = u->controls[--u->ncontrols];
}

void forms_clear(ui *u) {
  for (size_t i = 0; i < u->ncontrols; ++i)
    drop(&u->controls[i]);
  u->ncontrols = 0;
  u->selecting = u->choosing = u->sliding = NULL;
}

void forms_free(ui *u) {
  forms_clear(u);
  ui_mem_free(u->controls);
  u->controls = NULL;
  u->capcontrols = 0;
  ui_mem_free(u->clip);
  u->clip = NULL;
}

/* --- text metrics --------------------------------------------------------- */

int forms_metrics_of(const ui *u, const dom_node *el, form_metrics *out) {
  out->cs = style_get(ui__styles(u), el);
  if (out->cs == NULL)
    return 0;
  layout_get_measurer(ui__layout(u), &out->m);
  layout_font_metrics fm = out->m.metrics(out->cs, out->m.userdata);
  out->ascent = fm.ascent;
  out->descent = fm.descent;
  switch (out->cs->line_height.unit) {
  case STYLE_UNIT_PX:
    out->lh = out->cs->line_height.value;
    break;
  case STYLE_UNIT_NUMBER:
    out->lh = out->cs->line_height.value * out->cs->font_size;
    break;
  default:
    out->lh = fm.ascent + fm.descent + fm.line_gap;
    break;
  }
  return 1;
}

float forms_adv(const form_metrics *mt, const char *s, size_t len) {
  return len ? mt->m.advance(s, len, mt->cs, mt->m.userdata) : 0;
}

/* Width of the text between two positions, as drawn (bullets for a
 * password). */
static float span(const control *c, const form_metrics *mt, size_t a, size_t b) {
  if (b <= a)
    return 0;
  if (!masked(c))
    return forms_adv(mt, c->ed.text + a, b - a);
  size_t n = 0;
  for (size_t i = a; i < b; ++i)
    n += ((unsigned char)c->ed.text[i] & 0xC0) != 0x80;
  return (float)n * forms_adv(mt, k_bullet, 3);
}

/* Baseline below the top of a line box. */
float forms_baseline(const form_metrics *mt) {
  return (mt->lh - (mt->ascent + mt->descent)) / 2 + mt->ascent;
}

/* --- textarea lines ---------------------------------------------------------- */

static int is_space(char ch) { return ch == ' ' || ch == '\t'; }

/* Lines of a textarea `width` wide: hard breaks at '\n', soft ones after
 * runs of spaces (or inside a word too long for a line). The caller
 * frees *out. Returns the count (at least 1); 0 when out of memory. */
static size_t wrap(const control *c, const form_metrics *mt, float width,
                   line **out) {
  const char *t = c->ed.text;
  size_t len = c->ed.len, n = 0, cap = 8;
  line *ls = ui_mem_malloc(cap * sizeof *ls);
  if (ls == NULL)
    return 0;
  size_t pos = 0;
  for (;;) {
    size_t pend = pos;
    while (pend < len && t[pend] != '\n')
      ++pend;
    size_t ls0 = pos;
    do {
      /* the furthest break that fits: after spaces, or the paragraph end */
      size_t fit = 0, fit_end = 0;
      int found = 0;
      for (size_t b = ls0; b <= pend; ++b) {
        int brk = b == pend || (b > ls0 && is_space(t[b - 1]) && !is_space(t[b]));
        if (!brk)
          continue;
        size_t e = b;
        while (e > ls0 && is_space(t[e - 1]))
          --e;
        if (found && forms_adv(mt, t + ls0, e - ls0) > width)
          break;
        if (!found && e > ls0 && forms_adv(mt, t + ls0, e - ls0) > width) {
          /* the first word does not fit: fall through to a hard cut */
          break;
        }
        fit = b;
        fit_end = e;
        found = 1;
      }
      if (!found || fit == ls0) {
        /* cut inside the word: as many characters as fit, at least one */
        size_t at = te_next(&c->ed, ls0);
        for (;;) {
          size_t next = te_next(&c->ed, at);
          if (at >= pend || next > pend || forms_adv(mt, t + ls0, next - ls0) > width)
            break;
          at = next;
        }
        if (at > pend)
          at = pend;
        fit = fit_end = at;
      }
      if (n == cap) {
        cap *= 2;
        line *g = ui_mem_realloc(ls, cap * sizeof *g);
        if (g == NULL) {
          ui_mem_free(ls);
          return 0;
        }
        ls = g;
      }
      ls[n].start = ls0;
      ls[n].end = fit_end;
      ls[n].next = fit;
      ++n;
      ls0 = fit;
    } while (ls0 < pend);
    if (pend >= len)
      break;
    ls[n - 1].next = pend + 1;
    pos = pend + 1;
    if (pos == len) { /* a final '\n': an empty last line */
      if (n == cap) {
        line *g = ui_mem_realloc(ls, (cap + 1) * sizeof *g);
        if (g == NULL) {
          ui_mem_free(ls);
          return 0;
        }
        ls = g;
      }
      ls[n].start = ls[n].end = ls[n].next = len;
      ++n;
      break;
    }
  }
  *out = ls;
  return n;
}

static size_t line_of(const line *ls, size_t n, size_t pos) {
  size_t i = 0;
  while (i + 1 < n && ls[i + 1].start <= pos)
    ++i;
  return i;
}

/* The character boundary in [a, b] nearest to x px from a. */
static size_t nearest(const control *c, const form_metrics *mt, size_t a,
                      size_t b, float x) {
  size_t best = a;
  float best_d = fabsf(x);
  for (size_t p = te_next(&c->ed, a); p <= b && p > a;
       p = p < c->ed.len ? te_next(&c->ed, p) : p + 1) {
    float d = fabsf(span(c, mt, a, p) - x);
    if (d < best_d) {
      best_d = d;
      best = p;
    }
    if (p >= c->ed.len)
      break;
  }
  return best;
}

/* --- geometry -------------------------------------------------------------- */

int forms_content_box(const ui *u, const dom_node *el, layout_rect *out) {
  layout_box_info bi;
  if (!layout_box(ui__layout(u), el, &bi))
    return 0;
  *out = bi.content_box;
  return 1;
}

void forms_local(const ui *u, const dom_node *el, float *x, float *y) {
  if (!layout_is_fixed(ui__layout(u), el))
    *y += u->scroll_y;
  layout_to_local(ui__layout(u), el, x, y);
}

/* Scrolls the text so the caret shows. */
static void reveal(ui *u, control *c) {
  layout_rect r;
  form_metrics mt;
  if (!forms_content_box(u, c->el, &r) || !forms_metrics_of(u, c->el, &mt))
    return;
  if (c->kind == C_TEXT) {
    float x = span(c, &mt, 0, c->ed.caret);
    float total = span(c, &mt, 0, c->ed.len);
    if (x - c->sx > r.w - 1)
      c->sx = x - r.w + 1;
    if (x - c->sx < 0)
      c->sx = x;
    float max = total - r.w + 1;
    if (c->sx > max)
      c->sx = max;
    if (c->sx < 0)
      c->sx = 0;
    return;
  }
  line *ls = NULL;
  size_t n = wrap(c, &mt, r.w, &ls);
  if (n == 0)
    return;
  float top = (float)line_of(ls, n, c->ed.caret) * mt.lh;
  if (top < c->sy)
    c->sy = top;
  if (top + mt.lh > c->sy + r.h)
    c->sy = top + mt.lh - r.h;
  float max = (float)n * mt.lh - r.h;
  if (c->sy > max)
    c->sy = max;
  if (c->sy < 0)
    c->sy = 0;
  ui_mem_free(ls);
}

/* The text position under the pointer (viewport CSS px). */
static size_t position_at(ui *u, control *c, float vx, float vy) {
  layout_rect r;
  form_metrics mt;
  if (!forms_content_box(u, c->el, &r) || !forms_metrics_of(u, c->el, &mt))
    return c->ed.caret;
  float x = vx, y = vy;
  forms_local(u, c->el, &x, &y);
  x += c->sx - r.x;
  y += c->sy - r.y;
  if (c->kind == C_TEXT)
    return nearest(c, &mt, 0, c->ed.len, x);
  line *ls = NULL;
  size_t n = wrap(c, &mt, r.w, &ls);
  if (n == 0)
    return c->ed.caret;
  float fi = floorf(y / mt.lh);
  size_t i = fi < 0 ? 0 : fi >= (float)n ? n - 1 : (size_t)fi;
  size_t p = nearest(c, &mt, ls[i].start, ls[i].end, x);
  ui_mem_free(ls);
  return p;
}

/* --- events ----------------------------------------------------------------- */

static control *focused_text(ui *u) {
  control *c = u->focused ? get(u, u->focused) : NULL;
  return c != NULL && is_text(c->kind) ? c : NULL;
}

static void input_event(ui *u, control *c) {
  reveal(u, c);
  ui__fire(u, UI_EV_INPUT, c->el); /* may free the element */
}

/* CHANGE if the value differs from when the field got focus. */
static void commit(ui *u, control *c) {
  if (c->at_focus == NULL || strcmp(c->at_focus, c->ed.text) == 0)
    return;
  char *now = dup_n(c->ed.text, c->ed.len);
  if (now == NULL)
    return;
  ui_mem_free(c->at_focus);
  c->at_focus = now;
  ui__fire(u, UI_EV_CHANGE, c->el);
}

void forms_focus_left(ui *u, dom_node *from) {
  control *c = find(u, from);
  if (c != NULL && is_text(c->kind)) {
    dom_node *el = c->el;
    commit(u, c);
    c = find(u, el); /* handlers may have changed the controls */
    if (c != NULL) {
      ui_mem_free(c->at_focus);
      c->at_focus = NULL;
      c->ed.anchor = c->ed.caret;
    }
  }
}

void forms_focus_came(ui *u, dom_node *to) {
  control *c = get(u, to);
  if (c != NULL && is_text(c->kind)) {
    ui_mem_free(c->at_focus);
    c->at_focus = dup_n(c->ed.text, c->ed.len);
  }
}

static void submit(ui *u, dom_node *from) {
  dom_node *form = form_of(from);
  frame f = {u->frames, &form, 1, NULL};
  u->frames = &f;
  if (form != NULL && ui__fire(u, UI_EV_SUBMIT, form) && form != NULL)
    popup_submit(u, form);
  u->frames = f.outer;
}

static void set_checked_attr(dom_node *el, int on) {
  if (on)
    dom_set_attr(el, "checked", "");
  else
    dom_remove_attr(el, "checked");
}

/* Checks a radio and unchecks the others of its group. */
static void check_radio(ui *u, dom_node *el) {
  set_checked_attr(el, 1);
  size_t nlen = 0;
  const char *name = dom_attr(el, "name", &nlen);
  if (name == NULL || nlen == 0)
    return;
  dom_node *form = form_of(el);
  dom_node *root = dom_root(ui_document(u));
  for (dom_node *n = root; n != NULL; n = dom_next_in_tree(root, n)) {
    size_t len = 0;
    const char *other;
    if (n == el || kind_of(n) != C_RADIO || form_of(n) != form ||
        (other = dom_attr(n, "name", &len)) == NULL || len != nlen ||
        memcmp(other, name, len) != 0)
      continue;
    set_checked_attr(n, 0);
  }
}

static int toggle(ui *u, dom_node *el) {
  kind k = kind_of(el);
  int on = ui__has_attr(el, "checked");
  if (k == C_CHECK)
    set_checked_attr(el, !on);
  else if (on)
    return 0; /* a checked radio stays checked */
  else
    check_radio(u, el);
  ui__fire(u, UI_EV_CHANGE, el);
  return 1;
}

/* The control a <label> stands for. */
static dom_node *labelled(ui *u, dom_node *label) {
  char id[256];
  if (attr(label, "for", id, sizeof id) != NULL)
    return dom_get_by_id(ui_document(u), id);
  for (dom_node *n = label; n != NULL; n = dom_next_in_tree(label, n))
    if (n != label && (kind_of(n) != C_NONE || ui__tag_is(n, "button")))
      return n;
  return NULL;
}

int forms_activate(ui *u, dom_node *target) {
  for (dom_node *n = target; ui__is_element(n); n = dom_parent(n)) {
    kind k = kind_of(n);
    if ((k == C_CHECK || k == C_RADIO) && !forms_disabled(n))
      return toggle(u, n);
    if (is_submit(n) && !forms_disabled(n)) {
      submit(u, n);
      return 1;
    }
    if (k != C_NONE || ui__tag_is(n, "button"))
      return 0;
    if (ui__tag_is(n, "label")) {
      dom_node *c = labelled(u, n);
      if (c == NULL || forms_disabled(c))
        return 0;
      frame f = {u->frames, &c, 1, NULL}; /* survives the handlers? */
      u->frames = &f;
      ui_focus(u, c);
      u->frames = f.outer;
      if (c != NULL && (forms_is_button(c) || ui__tag_is(c, "button")))
        ui__click(u, c);
      return 1;
    }
  }
  return 0;
}

void forms_mouse_down(ui *u, dom_node *target, unsigned mods) {
  if (pick_mouse_down(u, target))
    return;
  control *c = target ? get(u, target) : NULL;
  if (c == NULL || !is_text(c->kind) || u->focused != target)
    return;
  te_set_caret(&c->ed, position_at(u, c, u->mx, u->my),
               (mods & PLAT_MOD_SHIFT) != 0);
  reveal(u, c);
  u->selecting = target;
}

void forms_mouse_drag(ui *u) {
  control *c = u->selecting ? find(u, u->selecting) : NULL;
  if (c == NULL)
    return;
  te_set_caret(&c->ed, position_at(u, c, u->mx, u->my), 1);
  reveal(u, c);
}

static void copy(ui *u, control *c) {
  size_t a, b;
  if (masked(c) || !te_selection(&c->ed, &a, &b))
    return;
  if (u->has_clipboard) {
    u->clipboard.set(u->clipboard.userdata, c->ed.text + a, b - a);
    return;
  }
  char *s = dup_n(c->ed.text + a, b - a);
  if (s != NULL) {
    ui_mem_free(u->clip);
    u->clip = s;
  }
}

static char *clipboard_text(ui *u) {
  if (u->has_clipboard)
    return u->clipboard.get(u->clipboard.userdata);
  return u->clip ? dup_n(u->clip, strlen(u->clip)) : NULL;
}

/* Up / Down in a textarea: the same x on the next line. */
static void vertical(ui *u, control *c, int dir, int extend) {
  layout_rect r;
  form_metrics mt;
  line *ls = NULL;
  size_t n;
  if (!forms_content_box(u, c->el, &r) || !forms_metrics_of(u, c->el, &mt) ||
      (n = wrap(c, &mt, r.w, &ls)) == 0)
    return;
  size_t i = line_of(ls, n, c->ed.caret);
  size_t to;
  if (dir < 0 && i == 0) {
    to = 0;
  } else if (dir > 0 && i + 1 >= n) {
    to = c->ed.len;
  } else {
    float x = span(c, &mt, ls[i].start, c->ed.caret);
    size_t j = dir < 0 ? i - 1 : i + 1;
    to = nearest(c, &mt, ls[j].start, ls[j].end, x);
  }
  te_set_caret(&c->ed, to, extend);
  ui_mem_free(ls);
}

/* Home / End in a textarea: the visual line's start / end. */
static void line_edge(ui *u, control *c, int end, int extend) {
  layout_rect r;
  form_metrics mt;
  line *ls = NULL;
  size_t n;
  if (!forms_content_box(u, c->el, &r) || !forms_metrics_of(u, c->el, &mt) ||
      (n = wrap(c, &mt, r.w, &ls)) == 0)
    return;
  size_t i = line_of(ls, n, c->ed.caret);
  te_set_caret(&c->ed, end ? ls[i].end : ls[i].start, extend);
  ui_mem_free(ls);
}

int forms_key(ui *u, const plat_event *e) {
  if (pick_key(u, e))
    return 1;
  control *c = focused_text(u);
  if (c == NULL)
    return 0;
  int shift = (e->mods & PLAT_MOD_SHIFT) != 0;
  int ctrl = (e->mods & PLAT_MOD_CTRL) != 0;
  int can_edit = editable(c->el);
  textedit *ed = &c->ed;
  switch (e->key) {
  case PLAT_KEY_TAB:
  case PLAT_KEY_PAGE_UP:
  case PLAT_KEY_PAGE_DOWN:
  case PLAT_KEY_ESCAPE:
    return 0;
  case PLAT_KEY_LEFT:
  case PLAT_KEY_RIGHT:
    te_move(ed, e->key == PLAT_KEY_LEFT ? -1 : 1, ctrl, shift);
    break;
  case PLAT_KEY_HOME:
  case PLAT_KEY_END:
    if (c->kind == C_AREA && !ctrl)
      line_edge(u, c, e->key == PLAT_KEY_END, shift);
    else
      te_set_caret(ed, e->key == PLAT_KEY_END ? ed->len : 0, shift);
    break;
  case PLAT_KEY_UP:
  case PLAT_KEY_DOWN:
    if (c->kind == C_AREA)
      vertical(u, c, e->key == PLAT_KEY_UP ? -1 : 1, shift);
    break;
  case PLAT_KEY_BACKSPACE:
  case PLAT_KEY_DELETE:
    if (can_edit &&
        te_delete(ed, e->key == PLAT_KEY_BACKSPACE ? -1 : 1, ctrl)) {
      input_event(u, c);
      return 1;
    }
    break;
  case PLAT_KEY_ENTER:
    if (c->kind == C_AREA) {
      if (can_edit && te_insert(ed, "\n", 1)) {
        input_event(u, c);
        return 1;
      }
    } else {
      dom_node *el = c->el;
      commit(u, c);
      if (find(u, el) != NULL)
        submit(u, el);
      return 1;
    }
    break;
  case 'A':
    if (ctrl)
      te_select_all(ed);
    break;
  case 'C':
    if (ctrl)
      copy(u, c);
    break;
  case 'X':
    if (ctrl && can_edit && !masked(c)) {
      copy(u, c);
      if (te_delete(ed, 1, 0)) {
        input_event(u, c);
        return 1;
      }
    }
    break;
  case 'V':
    if (ctrl && can_edit) {
      dom_node *el = c->el;
      char *s = clipboard_text(u);
      c = find(u, el); /* the clipboard's code ran */
      if (s != NULL && c != NULL && te_insert(&c->ed, s, strlen(s))) {
        ui_mem_free(s);
        input_event(u, c);
        return 1;
      }
      ui_mem_free(s);
      return 1;
    }
    break;
  default:
    break;
  }
  reveal(u, c);
  return 1; /* keys in a text field do not scroll the page */
}

void forms_text(ui *u, uint32_t cp, unsigned mods) {
  if ((mods & PLAT_MOD_CTRL) == 0 && pick_text(u, cp))
    return;
  control *c = focused_text(u);
  if (c == NULL || !editable(c->el) || cp < 0x20 || cp == 0x7F ||
      cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
    return;
  /* Ctrl+letter is a shortcut; Ctrl+Alt (AltGr) types characters */
  if ((mods & PLAT_MOD_CTRL) && !(mods & PLAT_MOD_ALT))
    return;
  char s[4];
  size_t n;
  if (cp < 0x80) {
    s[0] = (char)cp;
    n = 1;
  } else if (cp < 0x800) {
    s[0] = (char)(0xC0 | cp >> 6);
    s[1] = (char)(0x80 | (cp & 0x3F));
    n = 2;
  } else if (cp < 0x10000) {
    s[0] = (char)(0xE0 | cp >> 12);
    s[1] = (char)(0x80 | (cp >> 6 & 0x3F));
    s[2] = (char)(0x80 | (cp & 0x3F));
    n = 3;
  } else {
    s[0] = (char)(0xF0 | cp >> 18);
    s[1] = (char)(0x80 | (cp >> 12 & 0x3F));
    s[2] = (char)(0x80 | (cp >> 6 & 0x3F));
    s[3] = (char)(0x80 | (cp & 0x3F));
    n = 4;
  }
  if (te_insert(&c->ed, s, n))
    input_event(u, c);
}

int forms_wheel(ui *u, dom_node *target, float dy) {
  control *c = target ? find(u, target) : NULL;
  if (c == NULL || c->kind != C_AREA || dy == 0)
    return 0;
  layout_rect r;
  form_metrics mt;
  line *ls = NULL;
  size_t n;
  if (!forms_content_box(u, c->el, &r) || !forms_metrics_of(u, c->el, &mt) ||
      (n = wrap(c, &mt, r.w, &ls)) == 0)
    return 0;
  ui_mem_free(ls);
  float max = (float)n * mt.lh - r.h;
  float to = c->sy - dy * WHEEL_STEP;
  if (to > max)
    to = max;
  if (to < 0)
    to = 0;
  if (to == c->sy)
    return 0; /* at its end: the page scrolls */
  c->sy = to;
  return 1;
}

/* --- public ---------------------------------------------------------------- */

const char *ui_value(ui *u, dom_node *el) {
  if (u == NULL || el == NULL)
    return NULL;
  control *c = get(u, el);
  if (c == NULL)
    return NULL;
  if (is_text(c->kind))
    return c->ed.text;
  if (c->kind == C_SELECT)
    return pick_value(el, &c->value);
  return c->value; /* NULL for buttons */
}

ui_status ui_set_value(ui *u, dom_node *el, const char *utf8) {
  if (u == NULL || el == NULL || utf8 == NULL)
    return UI_ERR_INVALID_ARG;
  control *c = get(u, el);
  if (c != NULL && c->kind == C_SELECT)
    return pick_set_value(u, el, utf8) ? UI_OK : UI_ERR_INVALID_ARG;
  if (c != NULL && c->kind == C_RANGE) {
    if (u->sliding == el || strcmp(c->value, utf8) == 0)
      return UI_OK; /* the hand on it knows better */
    char *copy = ui_mem_strdup(utf8);
    if (copy == NULL)
      return UI_ERR_NOMEM;
    ui_mem_free(c->value);
    c->value = copy;
    return UI_OK;
  }
  if (c == NULL || !is_text(c->kind))
    return UI_ERR_INVALID_ARG;
  if (!te_set(&c->ed, utf8, strlen(utf8)))
    return UI_ERR_NOMEM;
  reveal(u, c);
  return UI_OK;
}

int ui_checked(const ui *u, const dom_node *el) {
  kind k = u != NULL ? kind_of(el) : C_NONE;
  return (k == C_CHECK || k == C_RADIO) && ui__has_attr(el, "checked");
}

ui_status ui_set_checked(ui *u, dom_node *el, int on) {
  kind k = u != NULL ? kind_of(el) : C_NONE;
  if (k != C_CHECK && k != C_RADIO)
    return UI_ERR_INVALID_ARG;
  if (k == C_RADIO && on)
    check_radio(u, el);
  else
    set_checked_attr(el, on);
  return UI_OK;
}

void ui_set_clipboard(ui *u, const ui_clipboard *cb) {
  if (u == NULL)
    return;
  u->has_clipboard = cb != NULL && cb->get != NULL && cb->set != NULL;
  if (u->has_clipboard)
    u->clipboard = *cb;
}

/* --- sizes ------------------------------------------------------------------- */

static const char *button_label(const dom_node *el, char *buf, size_t size) {
  const char *v = attr(el, "value", buf, size);
  if (v != NULL)
    return v;
  if (forms_attr_is(el, "type", "submit"))
    return "Submit";
  if (forms_attr_is(el, "type", "reset"))
    return "Reset";
  return "";
}

static int size_cb(void *ud, const dom_node *el, float *w, float *h) {
  ui *u = ud;
  kind k = kind_of(el);
  form_metrics mt;
  if (k == C_RANGE || k == C_SELECT)
    return pick_size(u, el, w, h);
  if (k != C_NONE && forms_metrics_of(u, el, &mt)) {
    float zero = forms_adv(&mt, "0", 1);
    switch (k) {
    case C_TEXT:
      *w = (float)positive_attr(el, "size", DEFAULT_SIZE) * zero;
      *h = mt.lh;
      return LAYOUT_REPLACED_NO_RATIO;
    case C_AREA:
      *w = (float)positive_attr(el, "cols", DEFAULT_SIZE) * zero;
      *h = (float)positive_attr(el, "rows", DEFAULT_ROWS) * mt.lh;
      return LAYOUT_REPLACED_NO_RATIO;
    case C_CHECK:
    case C_RADIO:
      *w = *h = CHECK_SIZE;
      return LAYOUT_REPLACED_NO_RATIO;
    case C_BUTTON: {
      char buf[256];
      const char *label = button_label(el, buf, sizeof buf);
      *w = forms_adv(&mt, label, strlen(label));
      *h = mt.lh;
      return LAYOUT_REPLACED_NO_RATIO;
    }
    default:
      break;
    }
  }
  if (u->has_user_replaced)
    return u->user_replaced.size != NULL
               ? u->user_replaced.size(u->user_replaced.userdata, el, w, h)
               : LAYOUT_NOT_REPLACED;
  if (ui__tag_is(el, "img")) { /* layout's own default */
    *w = *h = 0;
    return LAYOUT_REPLACED;
  }
  return LAYOUT_NOT_REPLACED;
}

/* --- painting ---------------------------------------------------------------- */

dl_color forms_fade(style_color c, float opacity) {
  float a = c.a * opacity + 0.5f;
  dl_color d = {c.r, c.g, c.b, (uint8_t)(a > 255 ? 255 : a)};
  return d;
}

dl_color forms_rgba(uint8_t r, uint8_t g, uint8_t b, float a) {
  dl_color d = {r, g, b, (uint8_t)(a * 255 + 0.5f)};
  return d;
}

void forms_run(ui *u, dl_list *list, const form_metrics *mt, const char *s,
                     size_t len, float x, float baseline, dl_color color) {
  if (u->paint_text == NULL || len == 0 || color.a == 0)
    return;
  layout_text_run run;
  memset(&run, 0, sizeof run);
  run.style = mt->cs;
  run.text = s;
  run.len = len;
  run.x = x;
  run.baseline = baseline;
  run.width = forms_adv(mt, s, len) * u->scale;
  run.ascent = mt->ascent * u->scale;
  run.descent = mt->descent * u->scale;
  run.opacity = 1;
  u->paint_text(list, &run, color, u->paint_ud);
}

dl_color forms_accent(const style_computed *cs, float opacity) {
  return cs->accent_color.a > 0 ? forms_fade(cs->accent_color, opacity)
                                : forms_rgba(0x00, 0x75, 0xFF, opacity);
}

/* The text of [a, b) as drawn: itself, or a bullet per code point. */
static void draw_span(ui *u, dl_list *list, const control *c,
                      const form_metrics *mt, size_t a, size_t b, float x,
                      float baseline, dl_color color) {
  if (!masked(c)) {
    forms_run(u, list, mt, c->ed.text + a, b - a, x, baseline, color);
    return;
  }
  size_t n = 0;
  for (size_t i = a; i < b; ++i)
    n += ((unsigned char)c->ed.text[i] & 0xC0) != 0x80;
  char *s = ui_mem_malloc(n * 3 + 1);
  if (s == NULL)
    return;
  for (size_t i = 0; i < n; ++i)
    memcpy(s + i * 3, k_bullet, 3);
  forms_run(u, list, mt, s, n * 3, x, baseline, color);
  ui_mem_free(s);
}

static void paint_text_field(ui *u, control *c, dl_list *list, dl_rect r,
                             dl_radii radii, float opacity) {
  form_metrics mt;
  if (!forms_metrics_of(u, c->el, &mt))
    return;
  float s = u->scale;
  int focused = u->focused == c->el && !forms_disabled(c->el);
  dl_color ink = forms_fade(mt.cs->color, opacity);
  dl_color sel = forms_rgba(0x33, 0x90, 0xFF, 0.35f * opacity);
  size_t a = 0, b = 0;
  int has_sel = focused && te_selection(&c->ed, &a, &b);
  dl_push_clip(list, r, radii);
  if (c->kind == C_TEXT) {
    float top = (r.h / s - mt.lh) / 2;
    float x0 = r.x - c->sx * s;
    float base = r.y + (top + forms_baseline(&mt)) * s;
    if (has_sel) {
      float xa = span(c, &mt, 0, a), xb = span(c, &mt, 0, b);
      dl_fill_rect(list, dl_make_rect(x0 + xa * s, r.y + top * s,
                                      (xb - xa) * s, mt.lh * s),
                   sel);
    }
    if (c->ed.len > 0) {
      draw_span(u, list, c, &mt, 0, c->ed.len, x0, base, ink);
    } else {
      char buf[256];
      const char *ph = attr(c->el, "placeholder", buf, sizeof buf);
      if (ph != NULL)
        forms_run(u, list, &mt, ph, strlen(ph), x0, base,
                 forms_rgba(0x75, 0x75, 0x75, opacity));
    }
    if (focused && !has_sel) {
      float xc = span(c, &mt, 0, c->ed.caret);
      dl_fill_rect(list, dl_make_rect(x0 + xc * s, base - mt.ascent * s, s,
                                      (mt.ascent + mt.descent) * s),
                   ink);
    }
  } else {
    line *ls = NULL;
    size_t n = wrap(c, &mt, r.w / s, &ls);
    float bl = forms_baseline(&mt);
    for (size_t i = 0; i < n; ++i) {
      float top = (float)i * mt.lh - c->sy;
      if ((top + mt.lh) * s < 0 || top * s > r.h)
        continue;
      float y = r.y + top * s;
      if (has_sel && a < ls[i].next && b > ls[i].start) {
        size_t sa = a > ls[i].start ? a : ls[i].start;
        size_t sb = b < ls[i].end ? b : ls[i].end;
        float xa = span(c, &mt, ls[i].start, sa);
        float xb = sb > sa ? span(c, &mt, ls[i].start, sb) : xa;
        if (b > ls[i].end) /* the selection goes on: show the line end */
          xb += forms_adv(&mt, " ", 1);
        dl_fill_rect(list, dl_make_rect(r.x + xa * s, y, (xb - xa) * s,
                                        mt.lh * s),
                     sel);
      }
      draw_span(u, list, c, &mt, ls[i].start, ls[i].end, r.x, y + bl * s,
                ink);
    }
    if (n == 1 && c->ed.len == 0) {
      char buf[256];
      const char *ph = attr(c->el, "placeholder", buf, sizeof buf);
      if (ph != NULL)
        forms_run(u, list, &mt, ph, strlen(ph), r.x, r.y + bl * s,
                 forms_rgba(0x75, 0x75, 0x75, opacity));
    }
    if (focused && !has_sel && n > 0) {
      size_t i = line_of(ls, n, c->ed.caret);
      float xc = span(c, &mt, ls[i].start, c->ed.caret);
      float y = r.y + ((float)i * mt.lh - c->sy + bl - mt.ascent) * s;
      dl_fill_rect(list, dl_make_rect(r.x + xc * s, y, s,
                                      (mt.ascent + mt.descent) * s),
                   ink);
    }
    ui_mem_free(ls);
  }
  dl_pop_clip(list);
}

/* A checkbox or radio: a box (or circle), filled and marked when on. */
static void paint_check(const ui *u, const dom_node *el, kind k,
                        dl_list *list, dl_rect r, float opacity) {
  float s = r.w / CHECK_SIZE;
  int on = ui__has_attr(el, "checked");
  int off = forms_disabled(el);
  dl_color edge = off ? forms_rgba(0xA0, 0xA0, 0xA0, opacity)
                      : forms_rgba(0x76, 0x76, 0x76, opacity);
  dl_color accent = off ? forms_rgba(0xA0, 0xA0, 0xA0, opacity)
                        : forms_accent(style_get(ui__styles(u), el), opacity);
  dl_color white = forms_rgba(0xFF, 0xFF, 0xFF, opacity);
  dl_radii round = dl_uniform_radii(k == C_RADIO ? r.w / 2 : 2 * s);
  if (k == C_CHECK && on) {
    dl_fill_rounded_rect(list, r, round, accent);
    /* the tick: small squares along two strokes */
    static const float pts[][2] = {{3, 6.5f}, {5.5f, 9}, {10, 4}};
    for (int seg = 0; seg < 2; ++seg) {
      float x0 = pts[seg][0], y0 = pts[seg][1];
      float x1 = pts[seg + 1][0], y1 = pts[seg + 1][1];
      int steps = 8;
      for (int i = 0; i <= steps; ++i) {
        float t = (float)i / (float)steps;
        float x = x0 + (x1 - x0) * t, y = y0 + (y1 - y0) * t;
        dl_fill_rect(list, dl_make_rect(r.x + (x - 0.9f) * s,
                                        r.y + (y - 0.9f) * s, 1.8f * s,
                                        1.8f * s),
                     white);
      }
    }
    return;
  }
  dl_fill_rounded_rect(list, r, round, white);
  dl_border(list, r, dl_edges_init(s, s, s, s), round, on ? accent : edge);
  if (on) { /* a radio's dot */
    float d = 7 * s;
    dl_fill_rounded_rect(list,
                         dl_make_rect(r.x + (r.w - d) / 2, r.y + (r.h - d) / 2,
                                      d, d),
                         dl_uniform_radii(d / 2), accent);
  }
}

static void paint_button(ui *u, const dom_node *el, dl_list *list, dl_rect r,
                         float opacity) {
  form_metrics mt;
  if (!forms_metrics_of(u, el, &mt))
    return;
  char buf[256];
  const char *label = button_label(el, buf, sizeof buf);
  float s = u->scale;
  float w = forms_adv(&mt, label, strlen(label)) * s;
  float top = (r.h / s - mt.lh) / 2;
  forms_run(u, list, &mt, label, strlen(label), r.x + (r.w - w) / 2,
           r.y + (top + forms_baseline(&mt)) * s, forms_fade(mt.cs->color, opacity));
}

static void paint_cb(void *ud, const dom_node *el, dl_list *list, dl_rect r,
                     dl_radii radii, float opacity) {
  ui *u = ud;
  kind k = kind_of(el);
  switch (k) {
  case C_TEXT:
  case C_AREA: {
    control *c = get(u, (dom_node *)el);
    if (c != NULL)
      paint_text_field(u, c, list, r, radii, opacity);
    return;
  }
  case C_CHECK:
  case C_RADIO:
    paint_check(u, el, k, list, r, opacity);
    return;
  case C_RANGE:
  case C_SELECT:
    pick_paint(u, el, list, r, opacity);
    return;
  case C_BUTTON:
    paint_button(u, el, list, r, opacity);
    return;
  default:
    break;
  }
  if (u->has_user_replaced && u->user_replaced.paint != NULL)
    u->user_replaced.paint(u->user_replaced.userdata, el, list, r, radii,
                           opacity);
}

void forms_handler(ui *u, layout_replaced_handler *out) {
  out->size = size_cb;
  out->paint = paint_cb;
  out->userdata = u;
}
