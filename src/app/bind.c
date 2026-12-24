/*
 * bind.c - see bind.h. The page's attributes are read once into bindings
 * (scan); after anything that may have changed the data, each binding's
 * value is compared with what the page shows (sync), and what the user does
 * comes in through page_ops (on_event, on_key).
 */
#include "bind_internal.h"

#include "page_source.h"
#include "style.h"
#include "ui_mem.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DOUBLE_CLICK_MS 450
#define SPEC_MAX 512 /* of an attribute's value */
#define PROBLEMS_MAX 50
#define SYNC_ROUNDS 4 /* what is shown may set off actions, these again... */

/* --- elements ------------------------------------------------------------------- */

static const char *attr(const dom_node *el, const char *name) {
  size_t len;
  return dom_attr(el, name, &len);
}

static int is_type(const dom_node *el, const char *type) {
  const char *t = attr(el, "type");
  return ui__tag_is(el, "input") && t != NULL && strcmp(t, type) == 0;
}

static int is_text_control(const dom_node *el) {
  return ui__tag_is(el, "textarea") ||
         (ui__tag_is(el, "input") && !forms_is_button(el) &&
          !is_type(el, "range"));
}

/* Changed by the user: its data-do waits for that instead of a click. */
static int is_control(const dom_node *el) {
  return is_text_control(el) || is_type(el, "checkbox") ||
         is_type(el, "radio") || is_type(el, "range") ||
         ui__tag_is(el, "select");
}

static void set_class(dom_node *el, const char *name, int on) {
  if (dom_has_class(el, name) == on)
    return;
  if (on)
    dom_add_class(el, name);
  else
    dom_remove_class(el, name);
}

static void set_attr(dom_node *el, const char *name, const char *value) {
  const char *was = attr(el, name);
  if (value == NULL && was != NULL)
    dom_remove_attr(el, name);
  else if (value != NULL && (was == NULL || strcmp(was, value) != 0))
    dom_set_attr(el, name, value);
}

/* --- which scope an element is in ------------------------------------------------- */

static char k_gone; /* the address that marks a slot that was used */
#define GONE ((const dom_node *)(const void *)&k_gone)

static size_t slot_at(const el_slot *slots, size_t cap, const dom_node *el) {
  size_t i = ((size_t)el >> 4) * 0x9E3779B1u;
  for (i ^= i >> 16;; ++i) {
    i &= cap - 1;
    if (slots[i].el == el || slots[i].el == NULL)
      return i;
  }
}

static scope *scope_of(const binder *b, const dom_node *el) {
  return b->capslots ? b->slots[slot_at(b->slots, b->capslots, el)].in : NULL;
}

static int put_scope(binder *b, const dom_node *el, scope *s) {
  if ((b->nslots + 1) * 2 > b->capslots) {
    size_t live = 0, cap = 64;
    for (size_t i = 0; i < b->capslots; ++i)
      live += b->slots[i].in != NULL;
    while (cap < (live + 1) * 4)
      cap *= 2;
    el_slot *n = ui_mem_calloc(cap, sizeof *n);
    if (n == NULL)
      return 0;
    for (size_t i = 0; i < b->capslots; ++i)
      if (b->slots[i].in != NULL)
        n[slot_at(n, cap, b->slots[i].el)] = b->slots[i];
    ui_mem_free(b->slots);
    b->slots = n;
    b->capslots = cap;
    b->nslots = live;
  }
  size_t i = slot_at(b->slots, b->capslots, el);
  b->nslots += b->slots[i].el == NULL;
  b->slots[i].el = el;
  b->slots[i].in = s;
  return 1;
}

/* The item the element is in, or NULL. */
static scope *item_of(const binder *b, const dom_node *el) {
  for (; el != NULL; el = dom_parent(el)) {
    scope *s = scope_of(b, el);
    if (s != NULL && s->list != NULL)
      return s;
  }
  return NULL;
}

/* --- mistakes ---------------------------------------------------------------------- */

/* Where attr="value" is written in the HTML file. */
static int locate(const char *html, const char *name, const char *want,
                  unsigned *line, unsigned *col) {
  size_t n = strlen(name), w = strlen(want);
  unsigned l = 1;
  const char *start = html;
  for (const char *c = html; *c; ++c) {
    if (*c == '\n') {
      ++l;
      start = c + 1;
    }
    if (strncmp(c, name, n) != 0)
      continue;
    const char *v = c + n;
    while (*v == ' ' || *v == '=' || *v == '"' || *v == '\'')
      ++v;
    if (v == c + n || strncmp(v, want, w) != 0)
      continue;
    *line = l;
    *col = (unsigned)(c - start) + 1;
    return 1;
  }
  return 0;
}

void bind_say(binder *b, const char *name, const char *want,
              const char *format, ...) {
  char text[400];
  va_list ap;
  va_start(ap, format);
  vsnprintf(text, sizeof text, format, ap);
  va_end(ap);
  for (size_t i = 0; i < b->nsaid; ++i)
    if (strcmp(b->said[i], text) == 0)
      return;
  char *copy = b->nsaid < PROBLEMS_MAX ? ui_mem_strdup(text) : NULL;
  if (copy == NULL || !bind_grow((void **)&b->said, &b->capsaid, b->nsaid + 1,
                                 sizeof *b->said)) {
    ui_mem_free(copy);
    return;
  }
  b->said[b->nsaid++] = copy;
  unsigned line = 0, col = 0;
  const char *file;
  char *html = page__source(ui_page(b->ui), &file);
  if (html != NULL)
    locate(html, name, want, &line, &col);
  ui_mem_free(html);
  if (b->log != NULL)
    b->log(file, line, col, text, b->log_ud);
  else
    fprintf(stderr, "%s:%u:%u: %s\n", file, line, col, text);
}

/* Without any C code its names cannot be known yet: the page is shown as it
 * is written. */
static int has_code(const binder *b) {
  return b->module->states != NULL || b->module->lists != NULL ||
         b->module->actions != NULL;
}

static void say_unknown(binder *b, const char *in, const char *spec,
                        const char *name, const list_view *list) {
  if (!has_code(b) && strchr(name, '.') == NULL)
    return;
  const char *nearest = bind_nearest(b, name, list, 0);
  if (nearest != NULL)
    bind_say(b, in, spec, "%s: there is no \"%s\"; did you mean \"%s\"?", in,
             name, nearest);
  else
    bind_say(b, in, spec,
             "%s: there is no \"%s\": not in HTML_STATE, nor set by the page",
             in, name);
}

/* --- reading an attribute ------------------------------------------------------------- */

/* Takes the next part, up to a comma, off *spec: "key: value", or "value"
 * with *key NULL. 0 at the end. The parts are in `room`. */
static int next_part(const char **spec, char room[SPEC_MAX], char **key,
                     char **val) {
  const char *s = *spec;
  while (*s == ' ' || *s == ',' || *s == '\n' || *s == '\t' || *s == '\r')
    ++s;
  if (*s == '\0')
    return 0;
  size_t n = strcspn(s, ",");
  *spec = s + n;
  while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\t' ||
                   s[n - 1] == '\r'))
    --n;
  if (n >= SPEC_MAX)
    n = SPEC_MAX - 1;
  memcpy(room, s, n);
  room[n] = '\0';
  *key = NULL;
  *val = room;
  char *colon = strchr(room, ':');
  if (colon != NULL) {
    *key = room;
    *val = colon + 1 + strspn(colon + 1, " \t\n\r");
    while (colon > room && colon[-1] == ' ')
      --colon;
    *colon = '\0';
  }
  return 1;
}

/* "player.playing" -> "playing" */
static const char *last_name(const char *name) {
  const char *dot = strrchr(name, '.');
  return dot != NULL ? dot + 1 : name;
}

/* --- bindings ------------------------------------------------------------------------------ */

static void free_scope(scope *s) {
  for (size_t i = 0; i < s->n; ++i) {
    ui_mem_free(s->b[i].target);
    ui_mem_free(s->b[i].equals);
  }
  ui_mem_free(s->b);
  s->b = NULL;
  s->n = s->cap = 0;
}

/* NULL if there is no such name (it is told), or no memory. */
static bind *add(binder *b, scope *s, dom_node *el, bind_kind kind,
                 const char *target, const char *name, const char *in,
                 const char *spec) {
  ref r = bind_resolve(b, name, s->list);
  if (r.kind == REF_NONE) {
    say_unknown(b, in, spec, name, s->list);
    return NULL;
  }
  if (!bind_grow((void **)&s->b, &s->cap, s->n + 1, sizeof *s->b) ||
      !put_scope(b, el, s))
    return NULL;
  bind *x = &s->b[s->n];
  memset(x, 0, sizeof *x);
  x->el = el;
  x->kind = kind;
  x->ref = r;
  if (target != NULL && (x->target = ui_mem_strdup(target)) == NULL)
    return NULL;
  ++s->n;
  return x;
}

static void read_as(binder *b, const dom_node *el, bind *x) {
  static const char *const names[] = {"plain", "clock", "percent", "size"};
  const char *as = attr(el, "data-as");
  if (as == NULL)
    return;
  if (strncmp(as, "fixed", 5) == 0 && as[5] >= '0' && as[5] <= '9' &&
      as[6] == '\0') {
    x->as = AS_FIXED;
    x->digits = as[5] - '0';
    return;
  }
  for (int i = 0; i < 4; ++i)
    if (strcmp(as, names[i]) == 0) {
      x->as = (bind_as)i;
      return;
    }
  bind_say(b, "data-as", as,
           "data-as: \"%s\" is none of clock, percent, size and fixed0 to "
           "fixed9",
           as);
}

/* data-show="a", or "a: value". */
static void add_shown(binder *b, scope *s, dom_node *el, bind_kind kind,
                      const char *in, const char *spec) {
  char room[SPEC_MAX], *key, *val;
  const char *at = spec;
  if (!next_part(&at, room, &key, &val))
    return;
  bind *x = add(b, s, el, kind, NULL, key ? key : val, in, spec);
  if (x != NULL && key != NULL)
    x->equals = ui_mem_strdup(val);
}

static int has_class_binding(const scope *s, const dom_node *el,
                             const char *name) {
  for (size_t i = s->n; i > 0 && s->b[i - 1].el == el; --i)
    if (s->b[i - 1].kind == B_CLASS && strcmp(s->b[i - 1].target, name) == 0)
      return 1;
  return 0;
}

static const char *const k_events[UI_EV_COUNT] = {
    [UI_EV_MOUSE_DOWN] = "down",    [UI_EV_MOUSE_UP] = "up",
    [UI_EV_CLICK] = "click",        [UI_EV_MOUSE_MOVE] = "move",
    [UI_EV_MOUSE_ENTER] = "enter",  [UI_EV_MOUSE_LEAVE] = "leave",
    [UI_EV_WHEEL] = "wheel",        [UI_EV_SCROLL] = "scroll",
    [UI_EV_FOCUS] = "focus",        [UI_EV_BLUR] = "blur",
    [UI_EV_INPUT] = "input",        [UI_EV_CHANGE] = "change",
    [UI_EV_SUBMIT] = "submit",      [UI_EV_MEDIA_LOADED] = "loaded",
    [UI_EV_MEDIA_ERROR] = "error",  [UI_EV_MEDIA_PLAY] = "play",
    [UI_EV_MEDIA_PAUSE] = "pause",  [UI_EV_MEDIA_ENDED] = "ended",
    [UI_EV_MEDIA_TIME] = "time"};

/* "player.toggle", "window.close": what the library does itself. */
static const char *const k_window_does[] = {"close", "fullscreen", "minimize",
                                            "maximize"};
static const char *const k_media_does[] = {"toggle", "play", "pause",
                                           "stop",   "jump", "mute"};

static int one_of(const char *const *names, size_t n, const char *name) {
  for (size_t i = 0; i < n; ++i)
    if (strcmp(names[i], name) == 0)
      return 1;
  return 0;
}

static void split_action(const char *spec, char name[128], const char **arg) {
  spec += strspn(spec, " \t\n\r");
  size_t n = strcspn(spec, " \t\n\r");
  *arg = spec + n + strspn(spec + n, " \t\n\r");
  n = n < 127 ? n : 127;
  memcpy(name, spec, n);
  name[n] = '\0';
}

static void check_action(binder *b, const char *in, const char *spec,
                         const char *action) {
  char name[128], id[64];
  const char *arg;
  split_action(action, name, &arg);
  const char *dot = strchr(name, '.');
  if (dot != NULL) {
    size_t n = (size_t)(dot - name) < 63 ? (size_t)(dot - name) : 63;
    memcpy(id, name, n);
    id[n] = '\0';
    if (strcmp(id, "window") == 0 ? one_of(k_window_does, 4, dot + 1)
                                  : bind_media_element(b, id) != NULL &&
                                        one_of(k_media_does, 6, dot + 1))
      return;
    bind_say(b, in, spec, "%s: there is no action \"%s\"", in, name);
    return;
  }
  if (!has_code(b) || bind_action(b, name) != NULL)
    return;
  const char *nearest = bind_nearest(b, name, NULL, 1);
  if (nearest != NULL)
    bind_say(b, in, spec,
             "%s: there is no action \"%s\"; did you mean \"%s\"?", in, name,
             nearest);
  else
    bind_say(b, in, spec, "%s: there is no HTML_ACTION(%s)", in, name);
}

static const struct {
  const char *name;
  int key;
} k_key_names[] = {
    {"space", PLAT_KEY_SPACE},      {"enter", PLAT_KEY_ENTER},
    {"escape", PLAT_KEY_ESCAPE},    {"esc", PLAT_KEY_ESCAPE},
    {"tab", PLAT_KEY_TAB},          {"backspace", PLAT_KEY_BACKSPACE},
    {"left", PLAT_KEY_LEFT},        {"right", PLAT_KEY_RIGHT},
    {"up", PLAT_KEY_UP},            {"down", PLAT_KEY_DOWN},
    {"home", PLAT_KEY_HOME},        {"end", PLAT_KEY_END},
    {"pageup", PLAT_KEY_PAGE_UP},   {"pagedown", PLAT_KEY_PAGE_DOWN},
    {"insert", PLAT_KEY_INSERT},    {"delete", PLAT_KEY_DELETE}};

static int same(const char *a, const char *b) {
  size_t n = strlen(a);
  return n == strlen(b) && os_strnicmp(a, b, n) == 0;
}

/* "Ctrl+O", "K", "Shift+Left", "F11", "+", "?" */
static int parse_key(const char *s, shortcut *k) {
  char part[24];
  for (;;) {
    const char *plus = s[0] != '\0' ? strchr(s + 1, '+') : NULL;
    size_t n = plus != NULL ? (size_t)(plus - s) : strlen(s);
    if (n == 0 || n >= sizeof part)
      return 0;
    memcpy(part, s, n);
    part[n] = '\0';
    if (plus == NULL)
      break;
    if (same(part, "ctrl"))
      k->mods |= PLAT_MOD_CTRL;
    else if (same(part, "shift"))
      k->mods |= PLAT_MOD_SHIFT;
    else if (same(part, "alt"))
      k->mods |= PLAT_MOD_ALT;
    else
      return 0;
    s = plus + 1;
  }
  char c = part[0];
  if (part[1] == '\0') {
    if (c >= 'a' && c <= 'z')
      k->key = c - 'a' + 'A';
    else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
      k->key = c;
    else if (c > ' ' && k->mods == 0)
      k->text = (uint32_t)c;
    return k->key != 0 || k->text != 0;
  }
  if ((c == 'F' || c == 'f') && part[1] >= '1' && part[1] <= '9') {
    int n = atoi(part + 1);
    k->key = n <= 12 ? PLAT_KEY_F1 + n - 1 : 0;
    return k->key != 0;
  }
  for (size_t i = 0; i < sizeof k_key_names / sizeof k_key_names[0]; ++i)
    if (same(part, k_key_names[i].name)) {
      k->key = k_key_names[i].key;
      return 1;
    }
  return 0;
}

static void add_keys(binder *b, scope *s, dom_node *el, const char *spec) {
  const char *at = spec;
  char room[SPEC_MAX], *key, *val;
  while (next_part(&at, room, &key, &val)) {
    shortcut k = {el, 0, 0, 0};
    if (!parse_key(room, &k)) {
      bind_say(b, "data-key", spec,
               "data-key: \"%s\" is no key; \"Ctrl+O\", \"K\", \"F11\", "
               "\"Shift+Left\" and \"+\" are",
               room);
      continue;
    }
    if (bind_grow((void **)&b->keys, &b->capkeys, b->nkeys + 1,
                  sizeof *b->keys) &&
        put_scope(b, el, s))
      b->keys[b->nkeys++] = k;
  }
}

static void scan(binder *b, scope *s, dom_node *el);

/* The page's attributes of one element. */
static void scan_element(binder *b, scope *s, dom_node *el) {
  char room[SPEC_MAX], *key, *val;
  const char *v, *at, *name, *value;
  int any = 0;
  for (size_t i = 0; dom_attr_at(el, i, &name, &value); ++i)
    any |= strncmp(name, "data-", 5) == 0;
  if (!any)
    return;
  /* attributes first: a value may depend on them (max=, src=) */
  if ((v = at = attr(el, "data-bind")) != NULL)
    while (next_part(&at, room, &key, &val)) {
      if (key == NULL) {
        bind_say(b, "data-bind", v,
                 "data-bind: \"%s\" must be \"attribute: name\"", val);
        continue;
      }
      int media = (ui__tag_is(el, "audio") || ui__tag_is(el, "video")) &&
                  (strcmp(key, "volume") == 0 || strcmp(key, "speed") == 0 ||
                   strcmp(key, "muted") == 0);
      add(b, s, el,
          media                      ? B_MEDIA
          : strncmp(key, "--", 2) == 0 ? B_CSS_VAR
                                       : B_ATTR,
          key, val, "data-bind", v);
    }
  if ((v = attr(el, "data-text")) != NULL) {
    for (dom_node *c = dom_first_child(el); c != NULL; c = dom_next_sibling(c))
      if (ui__is_element(c)) {
        bind_say(b, "data-text", v,
                 "data-text: the elements inside this one would be lost; put "
                 "it on a <span> of its own");
        v = NULL;
        break;
      }
    char *sample = NULL;
    size_t len;
    if (v != NULL && dom_text_content(el, &sample, &len) == DOM_OK) {
      bind *x = add(b, s, el, B_TEXT, sample, v, "data-text", v);
      if (x != NULL)
        read_as(b, el, x);
    }
    dom_free(sample);
  }
  if ((v = attr(el, "data-show")) != NULL)
    add_shown(b, s, el, B_SHOW, "data-show", v);
  if ((v = attr(el, "data-hide")) != NULL)
    add_shown(b, s, el, B_HIDE, "data-hide", v);
  if ((v = at = attr(el, "data-class")) != NULL)
    while (next_part(&at, room, &key, &val))
      add(b, s, el, B_CLASS, key ? key : last_name(val), val, "data-class", v);
  if ((v = attr(el, "data-value")) != NULL) {
    if (is_control(el))
      add(b, s, el, B_VALUE, NULL, v, "data-value", v);
    else
      bind_say(b, "data-value", v,
               "data-value: only an input, a select or a textarea has a "
               "value; data-text shows one");
  }
  /* a button that sets something shows it: it has the class "on" */
  if ((v = attr(el, "data-toggle")) != NULL && !has_class_binding(s, el, "on"))
    add(b, s, el, B_CLASS, "on", v, "data-toggle", v);
  if ((v = at = attr(el, "data-set")) != NULL &&
      next_part(&at, room, &key, &val)) {
    if (key == NULL) {
      bind_say(b, "data-set", v, "data-set: \"%s\" must be \"name: value\"",
               val);
    } else if (!has_class_binding(s, el, "on")) {
      bind *x = add(b, s, el, B_CLASS, "on", key, "data-set", v);
      if (x != NULL)
        x->equals = ui_mem_strdup(val);
    }
  }
  if ((v = attr(el, "data-do")) != NULL)
    check_action(b, "data-do", v, v);
  if ((v = at = attr(el, "data-on")) != NULL)
    while (next_part(&at, room, &key, &val)) {
      int known = key != NULL && strcmp(key, "dblclick") == 0;
      for (int i = 0; key != NULL && i < UI_EV_COUNT; ++i)
        known |= k_events[i] != NULL && strcmp(k_events[i], key) == 0;
      if (known)
        check_action(b, "data-on", v, val);
      else
        bind_say(b, "data-on", v,
                 key != NULL ? "data-on: there is no event \"%s\""
                             : "data-on: \"%s\" must be \"event: action\"",
                 key != NULL ? key : val);
    }
  if ((v = attr(el, "data-key")) != NULL)
    add_keys(b, s, el, v);
}

/* --- lists: a model, and an element like it for each item ------------------------------------ */

static void free_piece(piece *p) {
  while (p != NULL) {
    piece *next = p->next;
    free_piece(p->child);
    for (size_t i = 0; i < p->nattrs * 2; ++i)
      ui_mem_free(p->attrs[i]);
    ui_mem_free(p->attrs);
    ui_mem_free(p->tag);
    ui_mem_free(p->text);
    ui_mem_free(p);
    p = next;
  }
}

static char *copy_n(const char *s, size_t n) {
  char *c = ui_mem_malloc(n + 1);
  if (c != NULL) {
    memcpy(c, s, n);
    c[n] = '\0';
  }
  return c;
}

/* A copy of a node with all it holds; NULL for a comment. */
static piece *copy_node(const dom_node *n) {
  size_t len = 0, count = 0;
  const char *name, *value, *tag = dom_tag(n, &len);
  if (tag == NULL && dom_type(n) != DOM_NODE_TEXT)
    return NULL;
  piece *p = ui_mem_calloc(1, sizeof *p);
  if (p == NULL)
    return NULL;
  if (tag == NULL) {
    const char *text = dom_data(n, &len);
    p->text = copy_n(text ? text : "", text ? len : 0);
    return p;
  }
  p->tag = copy_n(tag, len);
  while (dom_attr_at(n, count, &name, &value))
    ++count;
  p->attrs = ui_mem_calloc(count * 2 + 1, sizeof *p->attrs);
  for (size_t i = 0; p->attrs != NULL && i < count; ++i) {
    dom_attr_at(n, i, &name, &value);
    p->attrs[p->nattrs * 2] = ui_mem_strdup(name);
    p->attrs[p->nattrs * 2 + 1] = ui_mem_strdup(value ? value : "");
    ++p->nattrs;
  }
  piece **end = &p->child;
  for (const dom_node *c = dom_first_child(n); c; c = dom_next_sibling(c))
    if ((*end = copy_node(c)) != NULL)
      end = &(*end)->next;
  return p;
}

static dom_node *build(dom_document *doc, const piece *p) {
  dom_node *n = NULL;
  if (p->tag == NULL) {
    dom_create_text(doc, p->text ? p->text : "", p->text ? strlen(p->text) : 0,
                    &n);
    return n;
  }
  if (dom_create_element(doc, p->tag, &n) != DOM_OK)
    return NULL;
  for (size_t i = 0; i < p->nattrs; ++i)
    if (p->attrs[i * 2] != NULL && p->attrs[i * 2 + 1] != NULL)
      dom_set_attr(n, p->attrs[i * 2], p->attrs[i * 2 + 1]);
  for (const piece *c = p->child; c != NULL; c = c->next) {
    dom_node *child = build(doc, c);
    if (child != NULL)
      dom_append(n, child);
  }
  return n;
}

static void free_list(list_view *l) {
  for (size_t i = 0; i < l->n; ++i) {
    free_scope(l->items[i]);
    ui_mem_free(l->items[i]);
  }
  ui_mem_free(l->items);
  free_piece(l->model);
  ui_mem_free(l);
}

static const html_table *find_list(const binder *b, const char *name) {
  const html_table *t = b->module->lists;
  while (t != NULL && strcmp(t->name, name) != 0)
    t = t->next;
  return t;
}

static void add_list(binder *b, scope *s, dom_node *host, const char *name) {
  const char *v;
  if (s->list != NULL) {
    bind_say(b, "data-each", name, "data-each: a list inside a list's item "
                                   "is not possible yet");
    return;
  }
  const html_table *t = find_list(b, name);
  if (t == NULL) {
    if (has_code(b)) {
      const html_table *nearest = b->module->lists;
      bind_say(b, "data-each", name,
               nearest ? "data-each: there is no HTML_LIST(%s, ...); did you "
                      "mean \"%s\"?"
                    : "data-each: there is no HTML_LIST(%s, ...)%s",
               name, nearest ? nearest->name : "");
    }
    return; /* the samples stay */
  }
  dom_node *first = dom_first_child(host);
  while (first != NULL && !ui__is_element(first))
    first = dom_next_sibling(first);
  if (first == NULL) {
    bind_say(b, "data-each", name,
             "data-each: write one item inside, to copy for each");
    return;
  }
  list_view *l = ui_mem_calloc(1, sizeof *l);
  if (l == NULL || !bind_grow((void **)&b->lists, &b->caplists, b->nlists + 1,
                              sizeof *b->lists)) {
    ui_mem_free(l);
    return;
  }
  l->host = host;
  l->table = t;
  l->model = copy_node(first);
  b->lists[b->nlists++] = l;
  put_scope(b, host, s);
  if ((v = attr(host, "data-select")) != NULL) {
    l->chosen = bind_resolve(b, v, NULL);
    l->has_chosen = l->chosen.kind != REF_NONE;
    if (!l->has_chosen)
      say_unknown(b, "data-select", v, v, NULL);
  }
  while ((first = dom_first_child(host)) != NULL)
    if (dom_remove(first) != DOM_OK)
      break;
}

static void scan(binder *b, scope *s, dom_node *el) {
  scan_element(b, s, el);
  const char *each = attr(el, "data-each");
  if (each != NULL)
    add_list(b, s, el, each);
  if (each != NULL && (s->list != NULL || find_list(b, each) != NULL))
    return;
  if (each != NULL && has_code(b))
    return; /* the names in the samples are not known either */
  for (dom_node *c = dom_first_child(el), *next; c != NULL; c = next) {
    next = dom_next_sibling(c);
    if (ui__is_element(c))
      scan(b, s, c);
  }
}

static int add_item(binder *b, list_view *l) {
  scope *s = ui_mem_calloc(1, sizeof *s);
  if (s == NULL || l->model == NULL ||
      !bind_grow((void **)&l->items, &l->cap, l->n + 1, sizeof *l->items) ||
      (s->root = build(ui_document(b->ui), l->model)) == NULL) {
    ui_mem_free(s);
    return 0;
  }
  s->list = l;
  s->row = (int)l->n;
  l->items[l->n++] = s;
  put_scope(b, s->root, s);
  dom_append(l->host, s->root);
  scan(b, s, s->root);
  return 1;
}

static void drop_items(list_view *l, size_t keep) {
  while (l->n > keep) {
    scope *s = l->items[l->n - 1];
    if (s->root != NULL)
      dom_remove(s->root); /* (bind_forget is called for all in it) */
    free_scope(s);
    ui_mem_free(s);
    --l->n;
  }
}

/* --- the values that only the page has --------------------------------------------------------- */

/* A value of this name, if C has none. *fresh: it did not exist. */
static var *own_var(binder *b, const char *name, const html_table *list,
                    int *fresh) {
  list_view at = {0};
  at.table = list;
  *fresh = 0;
  if (strchr(name, '.') != NULL ||
      bind_resolve(b, name, list ? &at : NULL).kind != REF_NONE)
    return NULL;
  int i = bind_var(b, name, 1);
  *fresh = i >= 0;
  return i >= 0 ? &b->vars[i] : NULL;
}

static void start_with(var *v, const char *text) {
  char *copy = ui_mem_strdup(text);
  if (copy != NULL) {
    ui_mem_free(v->text);
    v->text = copy;
  }
}

/* What the page sets, it owns, unless C does. It starts as the page is
 * written: the button with the class "on", the box that is checked. */
static void declare(binder *b, dom_node *el, const html_table *list,
                    size_t old) {
  char room[SPEC_MAX], *key, *val;
  const char *v, *at;
  int fresh, on = dom_has_class(el, "on");
  var *x;
  if ((v = attr(el, "data-toggle")) != NULL) {
    x = own_var(b, v, list, &fresh);
    if (fresh && on)
      start_with(x, "1");
  }
  if ((v = at = attr(el, "data-set")) != NULL)
    while (next_part(&at, room, &key, &val))
      if (key != NULL) {
        own_var(b, key, list, &fresh);
        int i = bind_var(b, key, 0);
        if (on && i >= 0 && (size_t)i >= old)
          start_with(&b->vars[i], val);
      }
  if ((v = attr(el, "data-select")) != NULL) {
    x = own_var(b, v, NULL, &fresh);
    if (fresh)
      start_with(x, "-1");
  }
  if ((v = attr(el, "data-value")) != NULL && is_control(el)) {
    own_var(b, v, list, &fresh);
    int i = bind_var(b, v, 0);
    const char *now = ui_value(b->ui, el);
    if (i >= 0 && (size_t)i >= old) {
      if (is_type(el, "checkbox"))
        start_with(&b->vars[i], ui_checked(b->ui, el) ? "1" : "0");
      else if (!is_type(el, "radio") || ui_checked(b->ui, el))
        start_with(&b->vars[i], now ? now : "");
    }
  }
  if ((v = attr(el, "data-each")) != NULL && list == NULL)
    list = find_list(b, v);
  for (dom_node *c = dom_first_child(el); c != NULL; c = dom_next_sibling(c))
    if (ui__is_element(c))
      declare(b, c, list, old);
}

/* The rest of how it is written: <body data-class="wide" class="wide">,
 * <body data-bind="data-tab: tab" data-tab="work">. */
static void start_values(binder *b, dom_node *root, size_t old) {
  char room[SPEC_MAX], *key, *val;
  for (dom_node *el = root; el != NULL; el = dom_next_in_tree(root, el)) {
    if (!ui__is_element(el))
      continue;
    const char *at = attr(el, "data-class");
    while (at != NULL && next_part(&at, room, &key, &val)) {
      int i = bind_var(b, val, 0);
      if (i >= 0 && (size_t)i >= old && b->vars[i].text[0] == '\0' &&
          dom_has_class(el, key ? key : val))
        start_with(&b->vars[i], "1");
    }
    at = attr(el, "data-bind");
    while (at != NULL && next_part(&at, room, &key, &val)) {
      int i = bind_var(b, val, 0);
      const char *now = key ? attr(el, key) : NULL;
      if (i >= 0 && (size_t)i >= old && b->vars[i].text[0] == '\0' &&
          now != NULL)
        start_with(&b->vars[i], now[0] ? now : "1");
    }
  }
}

/* --- showing ---------------------------------------------------------------------------------- */

static uint64_t hash_bytes(uint64_t h, const void *p, size_t n) {
  const unsigned char *c = p;
  for (size_t i = 0; i < n; ++i)
    h = (h ^ c[i]) * 0x100000001B3u;
  return h;
}

static uint64_t hash_value(const datum *v) {
  uint64_t h = 0xCBF29CE484222325u ^ (unsigned char)v->type;
  if (v->type == 's')
    h = hash_bytes(h, v->s, strlen(v->s));
  else
    h = hash_bytes(hash_bytes(h, &v->i, sizeof v->i), &v->f, sizeof v->f);
  return h ? h : 1;
}

static int is_on(const bind *x, const datum *v) {
  char room[64];
  return x->equals != NULL ? strcmp(bind_text(v, room, sizeof room),
                                    x->equals) == 0
                           : bind_true(v);
}

/* Attributes that are there or not. */
static int is_switch(const char *name) {
  static const char *const names[] = {
      "disabled", "checked", "hidden", "readonly", "required", "open",
      "multiple", "selected", "muted", "loop",     "controls", "autoplay"};
  return one_of(names, sizeof names / sizeof names[0], name);
}

/* Puts --name: text into the element's own style. */
static void set_css_var(dom_node *el, const char *name, const char *text) {
  char out[2048];
  const char *was = attr(el, "style");
  size_t n = strlen(name), o = 0;
  if (was == NULL)
    was = "";
  while (*was) { /* what else is in it */
    size_t len = strcspn(was, ";");
    const char *d = was + strspn(was, " \n\t");
    if (len > 0 && !(strncmp(d, name, n) == 0 && (d[n] == ':' || d[n] == ' ')) &&
        o + len + 1 < sizeof out) {
      memcpy(out + o, was, len);
      o += len;
      out[o++] = ';';
    }
    was += len + (was[len] == ';');
  }
  snprintf(out + o, sizeof out - o, "%s:%s", name, text);
  set_attr(el, "style", out);
}

static void show(binder *b, bind *x, int row) {
  char room[64];
  datum v = bind_get(b, &x->ref, row);
  uint64_t h;
  const char *text;
  if (x->kind == B_TEXT) {
    /* as it is written: the seconds of a clock change less often */
    text = v.type == 0 ? x->target
                       : bind_format(&v, x->as, x->digits, room, sizeof room);
    datum t = {'s', 0, 0, text};
    h = hash_value(&t);
    if (h == x->shown)
      return;
    x->shown = h;
    char *was = NULL;
    size_t len;
    if (dom_text_content(x->el, &was, &len) == DOM_OK &&
        strcmp(was, text) != 0)
      dom_set_text(x->el, text, strlen(text));
    dom_free(was);
    return;
  }
  h = hash_value(&v);
  if (x->kind == B_MEDIA) { /* a new file: tell it again */
    const char *src = attr(x->el, "src");
    if (src == NULL)
      return;
    h = hash_bytes(h, src, strlen(src));
  }
  if (h == x->shown)
    return;
  x->shown = h;
  if (v.type == 0 && x->kind != B_SHOW && x->kind != B_HIDE &&
      x->kind != B_CLASS)
    return; /* as written in the page */
  text = bind_text(&v, room, sizeof room);
  switch (x->kind) {
  case B_SHOW: set_attr(x->el, "data-off", is_on(x, &v) ? NULL : ""); break;
  case B_HIDE: set_attr(x->el, "data-off", is_on(x, &v) ? "" : NULL); break;
  case B_CLASS: set_class(x->el, x->target, is_on(x, &v)); break;
  case B_ATTR:
    if (is_switch(x->target))
      set_attr(x->el, x->target, bind_true(&v) ? "" : NULL);
    else
      set_attr(x->el, x->target, text[0] ? text : NULL);
    break;
  case B_CSS_VAR: set_css_var(x->el, x->target, text); break;
  case B_VALUE:
    if (is_type(x->el, "checkbox")) {
      ui_set_checked(b->ui, x->el, bind_true(&v));
    } else if (is_type(x->el, "radio")) {
      const char *mine = ui_value(b->ui, x->el);
      int on = mine != NULL && strcmp(mine, text) == 0;
      if (on != ui_checked(b->ui, x->el))
        ui_set_checked(b->ui, x->el, on);
    } else {
      const char *was = ui_value(b->ui, x->el);
      if (was == NULL || strcmp(was, text) != 0)
        ui_set_value(b->ui, x->el, text);
    }
    break;
  case B_MEDIA: {
    ui_media_state s;
    if (ui_media_get(b->ui, x->el, &s) != UI_OK)
      break;
    if (strcmp(x->target, "speed") == 0)
      ui_media_set_speed(b->ui, x->el, bind_number(&v));
    else if (strcmp(x->target, "volume") == 0)
      ui_media_set_volume(b->ui, x->el, (float)bind_number(&v), s.muted);
    else
      ui_media_set_volume(b->ui, x->el, s.volume, bind_true(&v));
    break;
  }
  default: break;
  }
}

static void show_scope(binder *b, scope *s, int values) {
  for (size_t i = 0; i < s->n; ++i)
    if (s->b[i].el != NULL && (s->b[i].kind == B_VALUE) == values)
      show(b, &s->b[i], s->row);
}

static void show_list(binder *b, list_view *l) {
  long long n;
  bind_data(l->table, &n);
  for (size_t i = 0; i < l->n; ++i)
    if (l->items[i]->root == NULL) { /* removed by other code: all again */
      drop_items(l, 0);
      break;
    }
  drop_items(l, (size_t)n);
  while (l->n < (size_t)n && add_item(b, l)) {
  }
  int chosen = -1;
  char name[64] = "";
  if (l->has_chosen) {
    const char *spec = attr(l->host, "data-select");
    bind_copy_text(name, sizeof name, spec ? last_name(spec) : "");
    datum v = bind_get(b, &l->chosen, -1);
    chosen = v.type == 0 ? -1 : (int)bind_number(&v);
  }
  for (size_t i = 0; i < l->n; ++i) {
    scope *s = l->items[i];
    show_scope(b, s, 0);
    show_scope(b, s, 1);
    if (name[0])
      set_class(s->root, name, (int)i == chosen);
  }
}

/* The window is called what <title> says. */
static void show_title(binder *b) {
  plat_window *w = ui_app_window(b->app);
  dom_node *head = dom_head(ui_document(b->ui));
  if (w == NULL || head == NULL)
    return;
  for (dom_node *n = dom_first_child(head); n != NULL; n = dom_next_sibling(n)) {
    char *text = NULL;
    size_t len;
    if (!ui__is_element(n) || !ui__tag_is(n, "title") ||
        dom_text_content(n, &text, &len) != DOM_OK)
      continue;
    datum v = {'s', 0, 0, text};
    uint64_t h = hash_value(&v);
    if (h != b->title_shown && len > 0)
      plat_window_set_title(w, text);
    b->title_shown = h;
    dom_free(text);
    return;
  }
}

static void run_media_commands(binder *b) {
  for (size_t i = 0; i < b->ncommands; ++i) {
    media_command c = b->commands[i];
    dom_node *el = bind_media_element(b, c.id);
    if (el == NULL)
      continue;
    if (c.seek)
      ui_media_seek(b->ui, el, c.at);
    else if (c.on)
      ui_media_play(b->ui, el);
    else
      ui_media_pause(b->ui, el);
  }
  b->ncommands = 0;
}

static void show_page(binder *b) {
  if (b->running || b->syncing)
    return;
  b->syncing = 1;
  for (int round = 0; round < SYNC_ROUNDS; ++round) {
    b->stale = 0;
    for (size_t i = 0; i < b->nlists; ++i)
      if (b->lists[i]->host != NULL)
        show_list(b, b->lists[i]);
    show_scope(b, &b->outside, 0);
    show_scope(b, &b->outside, 1);
    run_media_commands(b);
    if (!b->stale)
      break;
  }
  b->syncing = 0;
  show_title(b);
  if (dom_dirty(dom_root(ui_document(b->ui))) != 0)
    ui_app_invalidate(b->app);
}

/* --- actions ------------------------------------------------------------------------------------- */

static void window_does(binder *b, const char *what) {
  plat_window *w = ui_app_window(b->app);
  if (strcmp(what, "fullscreen") == 0) {
    ui_app_set_fullscreen(b->app, !ui_app_fullscreen(b->app));
  } else if (strcmp(what, "close") == 0) {
    b->closed = 1;
    plat_request_close(w);
  } else if (w != NULL) {
    int max = strcmp(what, "maximize") == 0;
    plat_window_set_state(
        w, !max ? PLAT_WINDOW_MINIMIZED
           : plat_window_get_state(w) == PLAT_WINDOW_MAXIMIZED
               ? PLAT_WINDOW_NORMAL
               : PLAT_WINDOW_MAXIMIZED);
  }
}

static void media_does(binder *b, const char *id, const char *what,
                       double arg) {
  dom_node *el = bind_media_element(b, id);
  ui_media_state s;
  if (el == NULL || ui_media_get(b->ui, el, &s) != UI_OK)
    return;
  if (strcmp(what, "play") == 0 ||
      (strcmp(what, "toggle") == 0 && !s.playing)) {
    ui_media_play(b->ui, el);
  } else if (strcmp(what, "jump") == 0) {
    double t = s.time + arg;
    t = t < 0 ? 0 : s.duration > 0 && t > s.duration ? s.duration : t;
    ui_media_seek(b->ui, el, t);
  } else if (strcmp(what, "mute") == 0) {
    ui_media_set_volume(b->ui, el, s.volume, !s.muted);
  } else {
    ui_media_pause(b->ui, el);
    if (strcmp(what, "stop") == 0)
      ui_media_seek(b->ui, el, 0);
  }
}

void bind_run(binder *b, const char *name, const char *arg, double times,
              int row) {
  double old_arg = b->arg;
  const char *old_text = b->arg_text;
  int old_row = b->row;
  char id[64];
  const char *dot = strchr(name, '.');
  html_entry *a = dot == NULL ? bind_action(b, name) : NULL;
  b->arg = times == 0 ? strtod(arg, NULL)
                      : (arg[0] ? strtod(arg, NULL) : 1) * times;
  b->arg_text = arg;
  b->row = row;
  b->stale = 1;
  ++b->running;
  if (a != NULL) {
    a->fn();
  } else if (dot != NULL && (size_t)(dot - name) < sizeof id) {
    memcpy(id, name, (size_t)(dot - name));
    id[dot - name] = '\0';
    if (strcmp(id, "window") == 0)
      window_does(b, dot + 1);
    else
      media_does(b, id, dot + 1, b->arg);
  }
  --b->running;
  b->arg = old_arg;
  b->arg_text = old_text;
  b->row = old_row;
}

/* Runs "name argument". The text may go with its element meanwhile. */
static void run_spec(binder *b, const char *spec, double times, int row) {
  char copy[SPEC_MAX], name[128];
  const char *arg;
  bind_copy_text(copy, sizeof copy, spec);
  split_action(copy, name, &arg);
  bind_run(b, name, arg, times, row);
}

/* --- what the user does ----------------------------------------------------------------------------- */

/* The user has changed a control: the data follows. */
static void take_value(binder *b, dom_node *el, ui_event_type type) {
  scope *s = scope_of(b, el);
  for (size_t i = 0; s != NULL && i < s->n; ++i) {
    bind *x = &s->b[i];
    if (x->el != el || x->kind != B_VALUE)
      continue;
    const char *now = ui_value(b->ui, el);
    int ok;
    if (is_type(el, "checkbox"))
      ok = bind_set_number(b, &x->ref, s->row, ui_checked(b->ui, el));
    else if (is_type(el, "radio") && !ui_checked(b->ui, el))
      return;
    else
      ok = bind_set_text(b, &x->ref, s->row, now ? now : "");
    /* What is typed is left alone ("1." on the way to "1.5"), until the
     * field is left, or if the data had no room for it. */
    datum v = bind_get(b, &x->ref, s->row);
    int cut = v.type == 's' && now != NULL && !is_type(el, "checkbox") &&
              strcmp(v.s, now) != 0;
    x->shown = !ok || cut || (type == UI_EV_CHANGE && v.type != 's')
                   ? 0
                   : hash_value(&v);
  }
}

static int row_of(const binder *b, const dom_node *el) {
  scope *s = item_of(b, el);
  return s != NULL ? s->row : -1;
}

static void click_sets(binder *b, dom_node *el, int row) {
  char room[SPEC_MAX], *key, *val;
  scope *s = item_of(b, el);
  const list_view *list = s != NULL ? s->list : NULL;
  const char *v = attr(el, "data-toggle"), *at = attr(el, "data-set");
  if (v != NULL) {
    ref r = bind_resolve(b, v, list);
    datum now = bind_get(b, &r, row);
    if (r.kind != REF_NONE)
      bind_set_number(b, &r, row, !bind_true(&now));
  }
  while (at != NULL && next_part(&at, room, &key, &val))
    if (key != NULL) {
      ref r = bind_resolve(b, key, list);
      if (r.kind != REF_NONE)
        bind_set_text(b, &r, row, val);
    }
}

/* Its data-on for this event. */
static int run_on(binder *b, const dom_node *el, const char *event,
                  double times, int row) {
  char copy[SPEC_MAX], room[SPEC_MAX], *key, *val;
  const char *spec = attr(el, "data-on"), *at = copy;
  int ran = 0;
  if (spec == NULL || event == NULL)
    return 0;
  bind_copy_text(copy, sizeof copy, spec);
  while (next_part(&at, room, &key, &val))
    if (key != NULL && strcmp(key, event) == 0) {
      run_spec(b, val, times, row);
      ran = 1;
    }
  return ran;
}

static void on_click(binder *b, ui_event *ev, dom_node *el) {
  if (ev->button != PLAT_BUTTON_LEFT || ui__has_attr(el, "disabled"))
    return;
  uint64_t now = os_ticks_ms();
  int row = row_of(b, el);
  scope *item = scope_of(b, el);
  const char *what = attr(el, "data-do");
  int is_item = item != NULL && item->list != NULL && item->root == el &&
                item->list->has_chosen;
  int sets = ui__has_attr(el, "data-toggle") || ui__has_attr(el, "data-set");
  int runs = what != NULL && !is_control(el) && !ui__tag_is(el, "form");
  const char *on = attr(el, "data-on");
  /* (looked at first: the actions may take the element away) */
  int twice = on != NULL && strstr(on, "dblclick") != NULL &&
              b->handled_twice != ev;
  int second = 0;
  if (twice) {
    b->handled_twice = ev;
    second = b->clicked == el && now - b->clicked_at < DOUBLE_CLICK_MS;
    b->clicked = second ? NULL : el;
    b->clicked_at = now;
  }
  /* the innermost element that has something to do does it */
  if ((is_item || sets || runs) && b->handled != ev) {
    b->handled = ev;
    if (is_item)
      bind_set_number(b, &item->list->chosen, -1, item->row);
    if (sets)
      click_sets(b, el, row);
    if (runs)
      run_spec(b, what, 0, row);
  }
  if (second && ev->current != NULL)
    run_on(b, el, "dblclick", 0, row);
}

static void on_event(void *ud, ui_event *ev, dom_node *el) {
  binder *b = ud;
  if (el == ev->target && b->handled == ev)
    b->handled = NULL; /* another event at the same address */
  if (el == ev->target && b->handled_twice == ev)
    b->handled_twice = NULL;
  switch (ev->type) {
  case UI_EV_MOUSE_MOVE:
    b->moved_at = os_ticks_ms();
    if (b->idle) {
      b->idle = 0;
      b->stale = 1;
      api_wake_in(b, BIND_IDLE_MS);
    }
    break;
  case UI_EV_MOUSE_ENTER:
  case UI_EV_MOUSE_LEAVE:
  case UI_EV_SCROLL: break;
  case UI_EV_MEDIA_LOADED:
  case UI_EV_MEDIA_ERROR:
    b->stale = 1;
    if (api_probe_event(b, ev))
      return;
    break;
  default: b->stale = 1; break;
  }
  if (ev->type == UI_EV_CLICK) {
    on_click(b, ev, el);
    if (ev->current == NULL)
      return;
  }
  if ((ev->type == UI_EV_INPUT || ev->type == UI_EV_CHANGE) &&
      el == ev->target) {
    take_value(b, el, ev->type);
    const char *what = attr(el, "data-do");
    int now = is_text_control(el) || is_type(el, "range") ? UI_EV_INPUT
                                                          : UI_EV_CHANGE;
    if (is_type(el, "checkbox") || is_type(el, "radio"))
      now = UI_EV_CHANGE;
    if (what != NULL && is_control(el) && (int)ev->type == now)
      run_spec(b, what, 0, row_of(b, el));
  }
  const char *what;
  if (ev->type == UI_EV_SUBMIT && ui__tag_is(el, "form") &&
      (what = attr(el, "data-do")) != NULL)
    run_spec(b, what, 0, row_of(b, el));
  if (ev->current == NULL || !ui__has_attr(el, "data-on"))
    return;
  if (ev->type == UI_EV_WHEEL) {
    if (ev->wheel_y == 0 || b->handled == ev)
      return;
    b->passed = 0;
    if (run_on(b, el, "wheel", (double)ev->wheel_y, row_of(b, el)) &&
        !b->passed) {
      b->handled = ev;
      ui_prevent_default(ev);
    }
    return;
  }
  run_on(b, el, k_events[ev->type], 0, row_of(b, el));
}

/* Keys that move or edit in a field stay with it. */
static int field_wants(const dom_node *field, const plat_event *e) {
  if (field == NULL || !is_control(field) || is_type(field, "checkbox") ||
      is_type(field, "radio"))
    return 0;
  int key = e->key;
  if (is_type(field, "range"))
    return e->type != PLAT_EV_TEXT && e->mods == 0 && key >= PLAT_KEY_LEFT &&
           key <= PLAT_KEY_PAGE_DOWN;
  if (e->type == PLAT_EV_TEXT)
    return 1;
  if (key == PLAT_KEY_ESCAPE ||
      (key >= PLAT_KEY_F1 && key < PLAT_KEY_F1 + 12))
    return 0;
  if ((e->mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT)) == 0)
    return 1;
  return key == PLAT_KEY_BACKSPACE ||
         (key >= PLAT_KEY_LEFT && key <= PLAT_KEY_DELETE) ||
         ((e->mods & PLAT_MOD_CTRL) != 0 && key > 0 && key < 128 &&
          strchr("ACVXYZ", key) != NULL);
}

static int on_key(void *ud, const plat_event *e) {
  binder *b = ud;
  int text = e->type == PLAT_EV_TEXT;
  if (b->nkeys == 0 || field_wants(ui_focused(b->ui), e))
    return 0;
  for (size_t i = 0; i < b->nkeys; ++i) {
    const shortcut *k = &b->keys[i];
    if (k->el == NULL || ui__has_attr(k->el, "disabled") ||
        (text ? k->text == 0 || k->text != e->codepoint
              : k->key == 0 || k->key != e->key || k->mods != e->mods) ||
        !ui__reachable(b->ui, k->el))
      continue;
    /* held down, only what moves goes on */
    if (!text && e->repeat && !(e->key >= PLAT_KEY_LEFT &&
                                e->key <= PLAT_KEY_PAGE_DOWN))
      return 1;
    b->passed = 0;
    if (is_control(k->el) && !is_type(k->el, "checkbox") &&
        !is_type(k->el, "radio"))
      ui_focus(b->ui, k->el);
    else
      ui__click(b->ui, k->el);
    if (!b->passed)
      return 1;
  }
  return 0;
}

static void on_settle(void *ud) {
  binder *b = ud;
  if (b->stale)
    show_page(b);
}

static void on_forget(void *ud, const dom_node *el) {
  binder *b = ud;
  if (b->clicked == el)
    b->clicked = NULL;
  api_forget(b, el);
  scope *s = scope_of(b, el);
  if (s == NULL)
    return;
  el_slot *slot = &b->slots[slot_at(b->slots, b->capslots, el)];
  slot->el = GONE;
  slot->in = NULL;
  if (s->root == el)
    s->root = NULL;
  for (size_t i = 0; i < s->n; ++i)
    if (s->b[i].el == el)
      s->b[i].el = NULL;
  for (size_t i = 0; i < b->nkeys; ++i)
    if (b->keys[i].el == el)
      b->keys[i].el = NULL;
  for (size_t i = 0; s == &b->outside && i < b->nlists; ++i)
    if (b->lists[i]->host == el)
      b->lists[i]->host = NULL;
}

/* An element of the page anew: its CSS animation starts again. */
void bind_renew(binder *b, dom_node *el, const char *text) {
  scope *s = scope_of(b, el);
  piece *p = copy_node(el);
  dom_node *n = p != NULL ? build(ui_document(b->ui), p) : NULL;
  free_piece(p);
  if (n == NULL)
    return;
  dom_set_text(n, text, strlen(text));
  dom_insert_before(el, n);
  dom_remove(el);
  if (s != NULL)
    scan(b, s, n);
}

/* --- the whole page ------------------------------------------------------------------------------------ */

static void drop_page(binder *b) {
  for (size_t i = 0; i < b->nlists; ++i)
    free_list(b->lists[i]);
  b->nlists = b->nkeys = 0;
  free_scope(&b->outside);
  if (b->capslots)
    memset(b->slots, 0, b->capslots * sizeof *b->slots);
  b->nslots = 0;
  for (size_t i = 0; i < b->nsaid; ++i)
    ui_mem_free(b->said[i]);
  b->nsaid = 0;
  b->uses_idle = b->idle = 0;
  b->ncommands = 0;
  b->clicked = NULL;
}

static void read_page(binder *b) {
  dom_node *html = dom_html(ui_document(b->ui));
  size_t old = b->nvars;
  drop_page(b);
  b->outside.row = -1;
  if (html == NULL)
    return;
  declare(b, html, NULL, old);
  start_values(b, html, old);
  scan(b, &b->outside, html);
}

static void on_page_reload(void *ud) {
  binder *b = ud;
  api_page_gone(b);
  read_page(b);
  show_page(b);
}

static const page_ops k_ops = {on_event, on_key, on_settle, on_page_reload,
                               on_forget};
static html_module k_no_code;

/* The page as it was written, for other code to read. */
static void restore_page(binder *b) {
  for (size_t i = 0; i < b->outside.n; ++i) {
    const bind *x = &b->outside.b[i];
    if (x->el != NULL && x->kind == B_TEXT)
      dom_set_text(x->el, x->target, strlen(x->target));
  }
  for (size_t i = 0; i < b->nlists; ++i) {
    list_view *l = b->lists[i];
    if (l->host == NULL || l->model == NULL)
      continue;
    drop_items(l, 0);
    dom_node *n = build(ui_document(b->ui), l->model);
    if (n != NULL)
      dom_append(l->host, n);
  }
}

binder *bind_create(ui_app *app, html_module *module, bind_log_fn log,
                    void *ud) {
  binder *b = ui_mem_calloc(1, sizeof *b);
  if (b == NULL)
    return NULL;
  b->app = app;
  b->ui = ui_app_ui(app);
  b->module = module ? module : &k_no_code;
  b->log = log;
  b->log_ud = ud;
  b->arg_text = "";
  b->row = -1;
  if (!api_create(b)) {
    ui_mem_free(b);
    return NULL;
  }
  read_page(b);
  ui__set_ops(b->ui, &k_ops, b);
  return b;
}

void bind_destroy(binder *b) {
  if (b == NULL)
    return;
  ui__set_ops(b->ui, NULL, NULL);
  api_destroy(b);
  drop_page(b);
  for (size_t i = 0; i < b->nvars; ++i) {
    ui_mem_free(b->vars[i].name);
    ui_mem_free(b->vars[i].text);
  }
  ui_mem_free(b->vars);
  ui_mem_free(b->lists);
  ui_mem_free(b->keys);
  ui_mem_free(b->slots);
  ui_mem_free(b->said);
  ui_mem_free(b->commands);
  ui_mem_free(b);
}

void bind_set_module(binder *b, html_module *module) {
  restore_page(b);
  b->module = module ? module : &k_no_code;
  read_page(b);
  show_page(b);
}

void bind_start(binder *b) {
  if (b->module->start != NULL) {
    ++b->running;
    b->module->start();
    --b->running;
  }
  show_page(b);
}

void bind_turn(binder *b) {
  uint64_t still = os_ticks_ms() - b->moved_at;
  if (b->uses_idle && !b->idle) {
    if (still >= BIND_IDLE_MS)
      b->idle = 1;
    else
      api_wake_in(b, (int)(BIND_IDLE_MS - still));
  }
  api_turn(b);
  show_page(b);
}

int bind_can_swap(const binder *b) { return !b->running && !api_busy(b); }
int bind_problems(const binder *b) { return (int)b->nsaid; }
int bind_closed(const binder *b) { return b->closed; }
