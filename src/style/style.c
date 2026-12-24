/*
 * style.c - the style engine: sheet management, the rule index, the
 * cascade, computed values and incremental restyling.
 */
#include "ui_mem.h"
#include "style.h"
#include "css_calc.h"
#include "css_effects.h"
#include "css_grid.h"
#include "css_sheet.h"
#include "css_vars.h"
#include "strmap.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

extern const char style_ua_css[];
extern const size_t style_ua_css_len;

/* Cascade levels, lowest first. */
enum { LVL_UA, LVL_AUTHOR, LVL_INLINE, LVL_AUTHOR_IMP, LVL_INLINE_IMP,
       LVL_UA_IMP, LVL_COUNT };

/* --- per-element records ------------------------------------------------ */

/* What makes an element's style change as time goes by. */
typedef struct motion {
  css_anim *anim; /* transitions running */
  css_play *play; /* keyframe animations */
  int playing;    /* some of those go on */
  style_computed *plain; /* with animations: the style without them, which
                            is what transitions go by */
} motion;

/* ::before or ::after of an element that has it. */
typedef struct pseudo_rec {
  style_computed cs;
  motion motion;
} pseudo_rec;

typedef struct style_node {
  style_computed cs;
  unsigned state;
  void *layout;
  dom_node *node;
  uint32_t pass;       /* last compute pass that restyled this element */
  uint32_t child_change_pass; /* pass in which a child changed itself */
  uint32_t pos_pass;   /* pass in which pos_index/pos_last were filled */
  int32_t pos_index, pos_last; /* 1-based, among element siblings */
  uint8_t in_use;
  uint8_t self_change; /* restyled because of its own change this pass */
  char *inline_text;   /* style="" source the decls were parsed from */
  css_decl_list inline_decls;
  css_arena *inline_arena;
  css_env *env;        /* custom properties; NULL: none, here or above */
  motion motion;
  pseudo_rec *pseudo[STYLE_PSEUDO_COUNT];
  uint8_t animated;    /* in the engine's list of those with any */
  struct style_node *next_free;
} style_node;

#define NODE_BLOCK 128
typedef struct node_block {
  struct node_block *next;
  style_node items[NODE_BLOCK];
} node_block;

/* --- sheets and the rule index ------------------------------------------ */

typedef struct {
  const css_selector *sel;
  const css_decl *decls;
  size_t ndecl;
  uint32_t specificity;
  uint32_t order; /* global: UA, then <style>s, then API sheets */
  uint8_t ua;
} rule_ref;

/* The @keyframes in effect for a name. */
typedef struct {
  const char *name;
  const css_keyframe *frames;
  size_t n;
  const css_decl *decls; /* the sheet's */
} frames_ref;

typedef struct {
  int id;
  char *name;
  css_sheet sheet;
} api_sheet;

typedef struct {
  const char *where;
  style_engine *engine;
} log_ctx;

struct style_engine {
  dom_document *doc;
  style_log_fn log;
  void *log_userdata;

  css_sheet ua;
  css_sheet *doc_sheets; /* one per <style>, in document order */
  size_t doc_sheet_count;
  api_sheet *api;
  size_t api_count, api_cap;
  int next_id;

  /* index */
  rule_ref *refs;
  size_t ref_count;
  strmap by_id, by_class, by_type; /* key -> rule_ref* */
  rule_ref **universal;
  size_t universal_count;
  frames_ref *keyframes;
  size_t keyframes_count;
  uint8_t flags; /* union of selector flags */
  int index_dirty, doc_sheets_dirty, restyle_all;

  float vw, vh;
  dom_node *focused;
  style_release_fn release_fn;
  void *release_ud;
  uint32_t pass;
  uint32_t generation, layout_generation;

  /* transitions */
  double now;
  int has_time, time_moved;
  style_node **animated; /* elements with transitions running */
  size_t nanimated, animated_cap;
  int layout_touched;    /* in this pass: more than paint has changed */
  int inherits_oddly;    /* `inherit` was used where it is not the rule */

  node_block *blocks;
  style_node *free_nodes;
  strmap interned; /* font-family strings */
  /* What computed values point to (calc). Full restyles start a new pool,
   * and the old one goes when nothing points into it any more. */
  strmap pool, old_pool;
  size_t pool_base; /* its size after the last full restyle */
  int nomem; /* during a restyle: an allocation failed */

  /* scratch, reused across elements */
  style_computed *frames; /* the keyframes of an animation, computed */
  size_t frames_cap;
  rule_ref **matched;
  size_t matched_cap;
  const css_decl **customs; /* the winning custom properties */
  size_t ncustoms, customs_cap;
  /* the last value parsed after replacing var(), and what came out: a
   * shorthand is asked for once per longhand */
  const css_tokens_value *var_src;
  css_token_buf var_tokens;
  css_decl_list var_decls;
  css_arena *var_arena;
};

/* --- small helpers ------------------------------------------------------ */

static int tag_is(const dom_node *n, const char *tag) {
  size_t len;
  const char *t = dom_tag(n, &len);
  return t != NULL && len == strlen(tag) && memcmp(t, tag, len) == 0;
}

static void log_cb(unsigned line, unsigned col, const char *msg, void *ud) {
  log_ctx *c = ud;
  if (c->engine->log != NULL)
    c->engine->log(c->where, line, col, msg, c->engine->log_userdata);
}

static style_node *rec(const dom_node *n) { return dom_userdata(n); }

/* --- record pool -------------------------------------------------------- */

static void node_clear_inline(style_node *s) {
  ui_mem_free(s->inline_text);
  s->inline_text = NULL;
  css_decl_list_free(&s->inline_decls);
  css_arena_free(&s->inline_arena);
}

static void motion_clear(motion *m) {
  css_anim_free(m->anim);
  css_play_free(m->play);
  ui_mem_free(m->plain);
  memset(m, 0, sizeof *m);
}

static int motion_goes_on(const motion *m) {
  return m->anim != NULL || m->playing;
}

/* All an element's record owns. */
static void node_clear(style_node *s) {
  node_clear_inline(s);
  css_env_unref(s->env);
  s->env = NULL;
  motion_clear(&s->motion);
  for (int i = 0; i < STYLE_PSEUDO_COUNT; ++i) {
    if (s->pseudo[i] != NULL)
      motion_clear(&s->pseudo[i]->motion);
    ui_mem_free(s->pseudo[i]);
    s->pseudo[i] = NULL;
  }
}

static style_node *node_get(style_engine *e, dom_node *n) {
  style_node *s = rec(n);
  if (s != NULL)
    return s;
  if (e->free_nodes == NULL) {
    node_block *b = ui_mem_calloc(1, sizeof *b);
    if (b == NULL)
      return NULL;
    b->next = e->blocks;
    e->blocks = b;
    for (int i = NODE_BLOCK - 1; i >= 0; --i) {
      b->items[i].next_free = e->free_nodes;
      e->free_nodes = &b->items[i];
    }
  }
  s = e->free_nodes;
  e->free_nodes = s->next_free;
  memset(s, 0, sizeof *s);
  s->in_use = 1;
  s->node = n;
  dom_set_userdata(n, s);
  return s;
}

static void node_release(style_engine *e, style_node *s) {
  for (size_t i = 0; s->animated && i < e->nanimated; ++i)
    if (e->animated[i] == s) {
      e->animated[i] = e->animated[--e->nanimated];
      break;
    }
  node_clear(s);
  s->in_use = 0;
  s->node = NULL;
  s->next_free = e->free_nodes;
  e->free_nodes = s;
}

static void on_release(dom_node *node, void *node_userdata, void *userdata) {
  style_engine *e = userdata;
  if (node == e->focused)
    e->focused = NULL;
  if (e->release_fn != NULL && dom_type(node) == DOM_NODE_ELEMENT)
    e->release_fn(node, e->release_ud);
  if (tag_is(node, "style"))
    e->doc_sheets_dirty = 1;
  node_release(e, node_userdata);
}

/* --- interning ---------------------------------------------------------- */

static const char *intern(style_engine *e, const char *s) {
  size_t len = strlen(s), n;
  void *const *v = strmap_get(&e->interned, s, len, &n);
  if (n > 0)
    return v[0];
  char *copy = ui_mem_malloc(len + 1);
  if (copy == NULL)
    return NULL;
  memcpy(copy, s, len + 1);
  if (!strmap_add(&e->interned, s, len, copy)) {
    ui_mem_free(copy);
    return NULL;
  }
  return copy;
}

/* Frees a map whose values are blocks of their own. */
static void free_map(strmap *m) {
  for (size_t i = 0; i < m->capacity; ++i) {
    strmap_entry *en = &m->slots[i];
    if (en->key != NULL)
      for (size_t j = 0; j < en->count; ++j)
        ui_mem_free(en->values[j]);
  }
  strmap_free(m);
}

/* One lasting copy of a block, shared by all that are equal. NULL (and
 * e->nomem) when out of memory. */
static const void *pooled(style_engine *e, const void *data, size_t size) {
  size_t n;
  void *const *v = strmap_get(&e->pool, data, size, &n);
  if (n > 0)
    return v[0];
  void *copy = ui_mem_malloc(size);
  if (copy != NULL) {
    memcpy(copy, data, size);
    if (strmap_add(&e->pool, data, size, copy))
      return copy;
    ui_mem_free(copy);
  }
  e->nomem = 1;
  return NULL;
}

/* --- lifecycle ---------------------------------------------------------- */

style_status style_engine_create(dom_document *doc, style_engine **out) {
  if (out == NULL)
    return STYLE_ERR_INVALID_ARG;
  *out = NULL;
  if (doc == NULL)
    return STYLE_ERR_INVALID_ARG;
  style_engine *e = ui_mem_calloc(1, sizeof *e);
  if (e == NULL)
    return STYLE_ERR_NOMEM;
  e->doc = doc;
  e->vw = 800;
  e->vh = 600;
  e->next_id = 1;
  e->index_dirty = e->doc_sheets_dirty = e->restyle_all = 1;
  strmap_init(&e->by_id);
  strmap_init(&e->by_class);
  strmap_init(&e->by_type);
  strmap_init(&e->interned);
  strmap_init(&e->pool);
  strmap_init(&e->old_pool);
  log_ctx lc = {"user-agent", e};
  if (!css_sheet_parse(style_ua_css, style_ua_css_len, &e->ua, log_cb, &lc)) {
    ui_mem_free(e);
    return STYLE_ERR_NOMEM;
  }
  dom_set_release_hook(doc, on_release, e);
  *out = e;
  return STYLE_OK;
}

static void free_doc_sheets(style_engine *e) {
  for (size_t i = 0; i < e->doc_sheet_count; ++i)
    css_sheet_free(&e->doc_sheets[i]);
  ui_mem_free(e->doc_sheets);
  e->doc_sheets = NULL;
  e->doc_sheet_count = 0;
}

static void free_index(style_engine *e) {
  ui_mem_free(e->refs);
  e->refs = NULL;
  e->ref_count = 0;
  strmap_free(&e->by_id);
  strmap_free(&e->by_class);
  strmap_free(&e->by_type);
  ui_mem_free(e->universal);
  e->universal = NULL;
  e->universal_count = 0;
  ui_mem_free(e->keyframes);
  e->keyframes = NULL;
  e->keyframes_count = 0;
}

void style_engine_destroy(style_engine *e) {
  if (e == NULL)
    return;
  dom_set_release_hook(e->doc, NULL, NULL);
  for (node_block *b = e->blocks; b != NULL; b = b->next)
    for (int i = 0; i < NODE_BLOCK; ++i)
      if (b->items[i].in_use) {
        dom_set_userdata(b->items[i].node, NULL);
        node_clear(&b->items[i]);
      }
  while (e->blocks != NULL) {
    node_block *next = e->blocks->next;
    ui_mem_free(e->blocks);
    e->blocks = next;
  }
  css_sheet_free(&e->ua);
  free_doc_sheets(e);
  for (size_t i = 0; i < e->api_count; ++i) {
    css_sheet_free(&e->api[i].sheet);
    ui_mem_free(e->api[i].name);
  }
  ui_mem_free(e->api);
  free_index(e);
  free_map(&e->interned);
  free_map(&e->pool);
  free_map(&e->old_pool);
  ui_mem_free(e->matched);
  ui_mem_free(e->frames);
  ui_mem_free(e->customs);
  ui_mem_free(e->animated);
  ui_mem_free(e->var_tokens.items);
  css_decl_list_free(&e->var_decls);
  css_arena_free(&e->var_arena);
  ui_mem_free(e);
}

void style_set_log(style_engine *e, style_log_fn fn, void *userdata) {
  if (e == NULL)
    return;
  e->log = fn;
  e->log_userdata = userdata;
}

/* --- sheets ------------------------------------------------------------- */

style_status style_add_sheet(style_engine *e, const char *name,
                             const char *css, size_t len, int *id_out) {
  if (id_out != NULL)
    *id_out = 0;
  if (e == NULL || (css == NULL && len > 0))
    return STYLE_ERR_INVALID_ARG;
  if (e->api_count == e->api_cap) {
    size_t cap = e->api_cap ? e->api_cap * 2 : 4;
    api_sheet *a = ui_mem_realloc(e->api, cap * sizeof *a);
    if (a == NULL)
      return STYLE_ERR_NOMEM;
    e->api = a;
    e->api_cap = cap;
  }
  const char *nm = name ? name : "sheet";
  api_sheet *s = &e->api[e->api_count];
  memset(s, 0, sizeof *s);
  s->name = ui_mem_malloc(strlen(nm) + 1);
  if (s->name == NULL)
    return STYLE_ERR_NOMEM;
  strcpy(s->name, nm);
  log_ctx lc = {s->name, e};
  if (!css_sheet_parse(css ? css : "", len, &s->sheet, log_cb, &lc)) {
    ui_mem_free(s->name);
    return STYLE_ERR_NOMEM;
  }
  s->id = e->next_id++;
  ++e->api_count;
  e->index_dirty = 1;
  if (id_out != NULL)
    *id_out = s->id;
  return STYLE_OK;
}

static api_sheet *find_api(style_engine *e, int id) {
  for (size_t i = 0; i < e->api_count; ++i)
    if (e->api[i].id == id)
      return &e->api[i];
  return NULL;
}

style_status style_replace_sheet(style_engine *e, int id, const char *css,
                                 size_t len) {
  if (e == NULL || (css == NULL && len > 0))
    return STYLE_ERR_INVALID_ARG;
  api_sheet *s = find_api(e, id);
  if (s == NULL)
    return STYLE_ERR_NOT_FOUND;
  css_sheet fresh;
  log_ctx lc = {s->name, e};
  if (!css_sheet_parse(css ? css : "", len, &fresh, log_cb, &lc))
    return STYLE_ERR_NOMEM; /* the old sheet stays in effect */
  /* The index points into the old sheet: drop it before freeing. */
  free_index(e);
  css_sheet_free(&s->sheet);
  s->sheet = fresh;
  e->index_dirty = 1;
  return STYLE_OK;
}

style_status style_remove_sheet(style_engine *e, int id) {
  if (e == NULL)
    return STYLE_ERR_INVALID_ARG;
  api_sheet *s = find_api(e, id);
  if (s == NULL)
    return STYLE_ERR_NOT_FOUND;
  free_index(e);
  css_sheet_free(&s->sheet);
  ui_mem_free(s->name);
  size_t i = (size_t)(s - e->api);
  memmove(&e->api[i], &e->api[i + 1], (e->api_count - i - 1) * sizeof *s);
  --e->api_count;
  e->index_dirty = 1;
  return STYLE_OK;
}

/* Re-reads every <style> element in document order. */
static int collect_doc_sheets(style_engine *e) {
  free_index(e);
  free_doc_sheets(e);
  size_t cap = 0;
  dom_node *root = dom_root(e->doc);
  for (dom_node *n = root; n != NULL; n = dom_next_in_tree(root, n)) {
    if (!tag_is(n, "style"))
      continue;
    char *text = NULL;
    size_t len = 0;
    if (dom_text_content(n, &text, &len) != DOM_OK)
      return 0;
    if (e->doc_sheet_count == cap) {
      size_t c = cap ? cap * 2 : 4;
      css_sheet *s = ui_mem_realloc(e->doc_sheets, c * sizeof *s);
      if (s == NULL) {
        dom_free(text);
        return 0;
      }
      e->doc_sheets = s;
      cap = c;
    }
    log_ctx lc = {"<style>", e};
    int ok = css_sheet_parse(text, len, &e->doc_sheets[e->doc_sheet_count],
                             log_cb, &lc);
    dom_free(text);
    if (!ok)
      return 0;
    ++e->doc_sheet_count;
  }
  e->doc_sheets_dirty = 0;
  e->index_dirty = 1;
  return 1;
}

static int index_sheet(style_engine *e, css_sheet *s, int ua,
                       uint32_t *order) {
  const css_media_env env = {e->vw, e->vh};
  css_sheet_eval_media(s, &env);
  for (size_t i = 0; i < s->rule_count; ++i) {
    const css_rule *r = &s->rules[i];
    if (r->media >= 0 && !s->media[r->media].applies)
      continue;
    rule_ref *ref = &e->refs[e->ref_count++];
    ref->sel = &r->selector;
    ref->decls = s->decls.items + r->decl_begin;
    ref->ndecl = r->decl_count;
    ref->specificity = r->selector.specificity;
    ref->order = (*order)++;
    ref->ua = (uint8_t)ua;
    e->flags |= r->selector.flags;
  }
  for (size_t i = 0; i < s->keyframes_count; ++i) {
    const css_keyframes *k = &s->keyframes[i];
    if (k->media >= 0 && !s->media[k->media].applies)
      continue;
    frames_ref *f = e->keyframes;
    while (f < e->keyframes + e->keyframes_count &&
           strcmp(f->name, k->name) != 0)
      ++f; /* a later one replaces it */
    if (f == e->keyframes + e->keyframes_count)
      ++e->keyframes_count;
    f->name = k->name;
    f->frames = s->frames + k->begin;
    f->n = k->count;
    f->decls = s->decls.items;
  }
  return 1;
}

static int build_index(style_engine *e) {
  free_index(e);
  size_t total = e->ua.rule_count, nframes = e->ua.keyframes_count;
  for (size_t i = 0; i < e->doc_sheet_count; ++i)
    total += e->doc_sheets[i].rule_count,
        nframes += e->doc_sheets[i].keyframes_count;
  for (size_t i = 0; i < e->api_count; ++i)
    total += e->api[i].sheet.rule_count,
        nframes += e->api[i].sheet.keyframes_count;
  e->refs = ui_mem_malloc((total ? total : 1) * sizeof *e->refs);
  e->universal = ui_mem_malloc((total ? total : 1) * sizeof *e->universal);
  e->keyframes = ui_mem_malloc((nframes + 1) * sizeof *e->keyframes);
  if (e->refs == NULL || e->universal == NULL || e->keyframes == NULL) {
    free_index(e);
    return 0;
  }
  e->flags = 0;
  uint32_t order = 0;
  index_sheet(e, &e->ua, 1, &order);
  for (size_t i = 0; i < e->doc_sheet_count; ++i)
    index_sheet(e, &e->doc_sheets[i], 0, &order);
  for (size_t i = 0; i < e->api_count; ++i)
    index_sheet(e, &e->api[i].sheet, 0, &order);

  for (size_t i = 0; i < e->ref_count; ++i) {
    rule_ref *ref = &e->refs[i];
    const char *key;
    size_t len;
    int ok = 1;
    switch (css_selector_key(ref->sel, &key, &len)) {
    case CSS_KEY_ID:
      ok = strmap_add(&e->by_id, key, len, ref);
      break;
    case CSS_KEY_CLASS:
      ok = strmap_add(&e->by_class, key, len, ref);
      break;
    case CSS_KEY_TYPE:
      ok = strmap_add(&e->by_type, key, len, ref);
      break;
    case CSS_KEY_UNIVERSAL:
      e->universal[e->universal_count++] = ref;
      break;
    }
    if (!ok) {
      free_index(e);
      return 0;
    }
  }
  if (e->ref_count > e->matched_cap) {
    rule_ref **m = ui_mem_realloc(e->matched, e->ref_count * sizeof *m);
    if (m == NULL) {
      free_index(e);
      return 0;
    }
    e->matched = m;
    e->matched_cap = e->ref_count;
  }
  e->index_dirty = 0;
  return 1;
}

/* --- viewport and state ------------------------------------------------- */

void style_set_viewport(style_engine *e, float width, float height) {
  if (e == NULL || (e->vw == width && e->vh == height))
    return;
  e->vw = width > 0 ? width : 0;
  e->vh = height > 0 ? height : 0;
  e->restyle_all = 1;
  /* other @media blocks may apply now: index their rules */
  const css_media_env env = {e->vw, e->vh};
  for (size_t i = 0; i < e->doc_sheet_count; ++i)
    e->index_dirty |= css_sheet_eval_media(&e->doc_sheets[i], &env);
  for (size_t i = 0; i < e->api_count; ++i)
    e->index_dirty |= css_sheet_eval_media(&e->api[i].sheet, &env);
}

static void mark_focus_chain(style_engine *e, dom_node *n) {
  if (!(e->flags & CSS_SEL_F_FOCUS_WITHIN) && !e->index_dirty)
    return;
  for (; n != NULL && dom_type(n) == DOM_NODE_ELEMENT; n = dom_parent(n))
    dom_mark_dirty(n, DOM_DIRTY_STYLE);
}

void style_set_state(style_engine *e, dom_node *el, unsigned state) {
  if (e == NULL || el == NULL || dom_type(el) != DOM_NODE_ELEMENT)
    return;
  style_node *s = node_get(e, el);
  if (s == NULL || s->state == state)
    return;
  unsigned old = s->state;
  s->state = state;
  dom_mark_dirty(el, DOM_DIRTY_STYLE);
  if ((state & STYLE_STATE_FOCUS) && e->focused != el) {
    if (e->focused != NULL) {
      style_node *f = rec(e->focused);
      if (f != NULL)
        f->state &= ~(unsigned)STYLE_STATE_FOCUS;
      dom_mark_dirty(e->focused, DOM_DIRTY_STYLE);
      mark_focus_chain(e, e->focused);
    }
    e->focused = el;
    mark_focus_chain(e, el);
  } else if (!(state & STYLE_STATE_FOCUS) && (old & STYLE_STATE_FOCUS) &&
             e->focused == el) {
    mark_focus_chain(e, el);
    e->focused = NULL;
  }
}

dom_node *style_focused(const style_engine *e) {
  return e ? e->focused : NULL;
}

void style_set_release_listener(style_engine *e, style_release_fn fn,
                                void *userdata) {
  if (e == NULL)
    return;
  e->release_fn = fn;
  e->release_ud = fn ? userdata : NULL;
}

unsigned style_state(const style_engine *e, const dom_node *el) {
  (void)e;
  const style_node *s = el ? rec(el) : NULL;
  return s ? s->state : 0;
}

static unsigned state_cb(const dom_node *el, void *ud) {
  (void)ud;
  const style_node *s = rec(el);
  return s ? s->state : 0;
}

/* --- cascade ------------------------------------------------------------ */

static int cmp_rules(const void *a, const void *b) {
  const rule_ref *x = *(rule_ref *const *)a, *y = *(rule_ref *const *)b;
  if (x->ua != y->ua)
    return x->ua ? -1 : 1; /* UA first among normal rules */
  if (x->specificity != y->specificity)
    return x->specificity < y->specificity ? -1 : 1;
  return x->order < y->order ? -1 : x->order > y->order;
}

/* Fills sibling positions for all element children of el's parent, once
 * per pass; the tree does not change during a compute. */
static int position_cb(const dom_node *el, int from_end, void *ud) {
  style_engine *e = ud;
  style_node *s = rec(el);
  if (s == NULL)
    return 0;
  if (s->pos_pass != e->pass) {
    dom_node *parent = dom_parent(el);
    if (parent == NULL)
      return 0;
    int32_t i = 0;
    dom_node *c;
    for (c = dom_first_child(parent); c != NULL; c = dom_next_sibling(c)) {
      if (dom_type(c) != DOM_NODE_ELEMENT)
        continue;
      style_node *r = node_get(e, c);
      if (r == NULL)
        return 0;
      r->pos_pass = e->pass;
      r->pos_index = ++i;
    }
    for (c = dom_first_child(parent); c != NULL; c = dom_next_sibling(c))
      if (dom_type(c) == DOM_NODE_ELEMENT)
        rec(c)->pos_last = i - rec(c)->pos_index + 1;
  }
  return from_end ? s->pos_last : s->pos_index;
}

static size_t collect_bucket(style_engine *e, const strmap *m, const char *k,
                             size_t len, const dom_node *el,
                             const css_match_ctx *ctx, size_t n) {
  size_t count;
  void *const *v = strmap_get(m, k, len, &count);
  for (size_t i = 0; i < count; ++i) {
    rule_ref *r = v[i];
    if (css_selector_matches(r->sel, el, ctx))
      e->matched[n++] = r;
  }
  return n;
}

typedef struct {
  const char *start;
  size_t len;
} span;

/* Splits a class attribute; returns the number of distinct classes. */
static size_t class_tokens(const char *s, size_t len, span *out, size_t max) {
  size_t n = 0, i = 0;
  while (i < len && n < max) {
    while (i < len && strchr(" \t\n\r\f", s[i]))
      ++i;
    size_t b = i;
    while (i < len && !strchr(" \t\n\r\f", s[i]))
      ++i;
    if (i > b) {
      int dup = 0;
      for (size_t j = 0; j < n && !dup; ++j)
        dup = out[j].len == i - b && memcmp(out[j].start, s + b, i - b) == 0;
      if (!dup) {
        out[n].start = s + b;
        out[n].len = i - b;
        ++n;
      }
    }
  }
  return n;
}

static size_t match_rules(style_engine *e, const dom_node *el) {
  css_match_ctx ctx = {state_cb, e, e->focused, position_cb};
  size_t n = 0, len;
  const char *id = dom_attr(el, "id", &len);
  if (id != NULL && len > 0)
    n = collect_bucket(e, &e->by_id, id, len, el, &ctx, n);
  const char *cls = dom_attr(el, "class", &len);
  if (cls != NULL) {
    span toks[64];
    size_t k = class_tokens(cls, len, toks, 64);
    for (size_t i = 0; i < k; ++i)
      n = collect_bucket(e, &e->by_class, toks[i].start, toks[i].len, el,
                         &ctx, n);
  }
  const char *tag = dom_tag(el, &len);
  if (tag != NULL)
    n = collect_bucket(e, &e->by_type, tag, len, el, &ctx, n);
  for (size_t i = 0; i < e->universal_count; ++i)
    if (css_selector_matches(e->universal[i]->sel, el, &ctx))
      e->matched[n++] = e->universal[i];
  /* A selector sits in exactly one bucket, but a class listed twice is
   * already deduplicated above; sorting gives cascade order. */
  qsort(e->matched, n, sizeof *e->matched, cmp_rules);
  return n;
}

static int decl_level(const css_decl *d, int ua, int is_inline) {
  if (is_inline)
    return d->important ? LVL_INLINE_IMP : LVL_INLINE;
  if (ua)
    return d->important ? LVL_UA_IMP : LVL_UA;
  return d->important ? LVL_AUTHOR_IMP : LVL_AUTHOR;
}

/* The later declaration of a custom property replaces the earlier. */
static void add_custom(style_engine *e, const css_decl *d) {
  const css_tokens_value *v = d->value.tokens;
  for (size_t i = 0; i < e->ncustoms; ++i) {
    const css_tokens_value *w = e->customs[i]->value.tokens;
    if (w->name_len == v->name_len &&
        memcmp(w->name, v->name, v->name_len) == 0) {
      e->customs[i] = d;
      return;
    }
  }
  if (e->ncustoms == e->customs_cap) {
    size_t cap = e->customs_cap ? e->customs_cap * 2 : 16;
    const css_decl **c = ui_mem_realloc(e->customs, cap * sizeof *c);
    if (c == NULL) {
      e->nomem = 1;
      return;
    }
    e->customs = c;
    e->customs_cap = cap;
  }
  e->customs[e->ncustoms++] = d;
}

static void put_decl(style_engine *e, const css_decl *slot[CSS_PROP_COUNT],
                     const css_decl *d) {
  if (d->prop == CSS_PROP_CUSTOM)
    add_custom(e, d);
  else
    slot[d->prop] = d;
}

/* Fills slot[] with the winning declaration per property, and e->customs
 * with those of custom properties: for the element, or (element =
 * style_pseudo + 1) for its ::before or ::after. */
static void cascade(style_engine *e, size_t nmatched, const style_node *s,
                    int element, const css_decl *slot[CSS_PROP_COUNT]) {
  memset(slot, 0, CSS_PROP_COUNT * sizeof *slot);
  e->ncustoms = 0;
  for (int level = 0; level < LVL_COUNT; ++level) {
    if (level == LVL_INLINE || level == LVL_INLINE_IMP) {
      for (size_t i = 0; !element && i < s->inline_decls.count; ++i) {
        const css_decl *d = &s->inline_decls.items[i];
        if (decl_level(d, 0, 1) == level)
          put_decl(e, slot, d);
      }
      continue;
    }
    for (size_t r = 0; r < nmatched; ++r) {
      const rule_ref *ref = e->matched[r];
      if (ref->sel->element != element)
        continue;
      for (size_t i = 0; i < ref->ndecl; ++i) {
        const css_decl *d = &ref->decls[i];
        if (decl_level(d, ref->ua, 0) == level)
          put_decl(e, slot, d);
      }
    }
  }
}

/* --- computed values ---------------------------------------------------- */

typedef struct {
  float font_size, root_font_size, vw, vh;
  float percent; /* what percentages in math are of, where known */
} units;

static float unit_px(float n, uint8_t unit, const units *u) {
  switch ((css_unit)unit) {
  case CSS_UNIT_PX:
    return n;
  case CSS_UNIT_EM:
    return n * u->font_size;
  case CSS_UNIT_REM:
    return n * u->root_font_size;
  case CSS_UNIT_EX:
  case CSS_UNIT_CH:
    return n * u->font_size * 0.5f;
  case CSS_UNIT_VW:
    return n * u->vw / 100.0f;
  case CSS_UNIT_VH:
    return n * u->vh / 100.0f;
  case CSS_UNIT_VMIN:
    return n * (u->vw < u->vh ? u->vw : u->vh) / 100.0f;
  case CSS_UNIT_VMAX:
    return n * (u->vw > u->vh ? u->vw : u->vh) / 100.0f;
  }
  return n;
}

/* Math as an expression in px and percentages, in the pool. */
static const style_calc *calc_node(style_engine *e, const style_calc *c,
                                   const units *u) {
  style_calc n;
  memset(&n, 0, sizeof n); /* padding too: the pool compares bytes */
  n.op = c->op;
  n.value = c->op == CALC_LENGTH ? css_px_limit(unit_px(c->value, c->unit, u))
                                 : c->value;
  if (c->a != NULL && (n.a = calc_node(e, c->a, u)) == NULL)
    return NULL;
  if (c->b != NULL && (n.b = calc_node(e, c->b, u)) == NULL)
    return NULL;
  return pooled(e, &n, sizeof n);
}

static float calc_px(const style_calc *c, const units *u) {
  float a, b;
  switch ((calc_op)c->op) {
  case CALC_LENGTH:
    return unit_px(c->value, c->unit, u);
  case CALC_PERCENT:
    return c->value * u->percent / 100.0f;
  case CALC_MUL:
    return calc_px(c->a, u) * c->value;
  default:
    a = calc_px(c->a, u);
    b = calc_px(c->b, u);
    return c->op == CALC_ADD   ? a + b
           : c->op == CALC_MIN ? (b < a ? b : a)
                               : (b > a ? b : a);
  }
}

static float to_px(const css_value *v, const units *u) {
  if (v->kind != CSS_V_CALC)
    return css_px_limit(unit_px(v->number, v->unit, u));
  float px = css_px_limit(calc_px(v->calc, u));
  return v->unit && px < 0 ? 0 : px;
}

static style_length length_of(style_engine *e, const css_value *v,
                              const units *u) {
  style_length l = {0, STYLE_UNIT_PX, NULL};
  switch ((css_value_kind)v->kind) {
  case CSS_V_LENGTH:
    l.value = to_px(v, u);
    break;
  case CSS_V_PERCENT:
    l.value = v->number;
    l.unit = STYLE_UNIT_PERCENT;
    break;
  case CSS_V_CALC:
    if (!css_calc_has_percent(v->calc)) {
      l.value = to_px(v, u);
      break;
    }
    l.calc = calc_node(e, v->calc, u);
    if (l.calc != NULL && v->unit) { /* never below 0 */
      style_calc zero, clamp;
      memset(&zero, 0, sizeof zero);
      memset(&clamp, 0, sizeof clamp);
      clamp.op = CALC_MAX;
      clamp.a = pooled(e, &zero, sizeof zero);
      clamp.b = l.calc;
      l.calc = clamp.a ? pooled(e, &clamp, sizeof clamp) : NULL;
    }
    if (l.calc != NULL)
      l.unit = STYLE_UNIT_CALC;
    break;
  case CSS_V_NUMBER:
    l.value = v->number;
    l.unit = STYLE_UNIT_NUMBER;
    break;
  case CSS_V_KEYWORD:
    l.unit = v->ident == CSS_KW_AUTO      ? STYLE_UNIT_AUTO
             : v->ident == CSS_KW_NONE    ? STYLE_UNIT_NONE
             : v->ident == CSS_KW_NORMAL  ? STYLE_UNIT_NORMAL
             : v->ident == CSS_KW_CONTENT ? STYLE_UNIT_CONTENT
             : v->ident == CSS_KW_FIT     ? STYLE_UNIT_FIT
                                      : STYLE_UNIT_PX;
    break;
  default:
    break;
  }
  return l;
}

static style_color color_of(uint32_t rgba) {
  style_color c = {(uint8_t)(rgba >> 24), (uint8_t)(rgba >> 16),
                   (uint8_t)(rgba >> 8), (uint8_t)rgba};
  return c;
}

static style_color color_value(const css_value *v, style_color current) {
  return v->kind == CSS_V_CURRENT_COLOR ? current : color_of(v->rgba);
}

static uint16_t bolder(uint16_t w) {
  return w < 350 ? 400 : w < 550 ? 700 : w < 900 ? 900 : w;
}

static uint16_t lighter(uint16_t w) {
  return w < 100 ? w : w < 550 ? 100 : w < 750 ? 400 : 700;
}

/* Copies one property's computed value from `from` (inheritance). */
static void copy_prop(style_computed *to, const style_computed *from,
                      css_prop p) {
  switch (p) {
  case CSS_PROP_DISPLAY: to->display = from->display; break;
  case CSS_PROP_POSITION: to->position = from->position; break;
  case CSS_PROP_BOX_SIZING: to->box_sizing = from->box_sizing; break;
  case CSS_PROP_VISIBILITY: to->visibility = from->visibility; break;
  case CSS_PROP_OVERFLOW_X: to->overflow_x = from->overflow_x; break;
  case CSS_PROP_OVERFLOW_Y: to->overflow_y = from->overflow_y; break;
  case CSS_PROP_WIDTH: to->width = from->width; break;
  case CSS_PROP_HEIGHT: to->height = from->height; break;
  case CSS_PROP_MIN_WIDTH: to->min_width = from->min_width; break;
  case CSS_PROP_MIN_HEIGHT: to->min_height = from->min_height; break;
  case CSS_PROP_MAX_WIDTH: to->max_width = from->max_width; break;
  case CSS_PROP_MAX_HEIGHT: to->max_height = from->max_height; break;
  case CSS_PROP_MARGIN_TOP:
  case CSS_PROP_MARGIN_RIGHT:
  case CSS_PROP_MARGIN_BOTTOM:
  case CSS_PROP_MARGIN_LEFT:
    to->margin[p - CSS_PROP_MARGIN_TOP] = from->margin[p - CSS_PROP_MARGIN_TOP];
    break;
  case CSS_PROP_PADDING_TOP:
  case CSS_PROP_PADDING_RIGHT:
  case CSS_PROP_PADDING_BOTTOM:
  case CSS_PROP_PADDING_LEFT:
    to->padding[p - CSS_PROP_PADDING_TOP] =
        from->padding[p - CSS_PROP_PADDING_TOP];
    break;
  case CSS_PROP_TOP:
  case CSS_PROP_RIGHT:
  case CSS_PROP_BOTTOM:
  case CSS_PROP_LEFT:
    to->inset[p - CSS_PROP_TOP] = from->inset[p - CSS_PROP_TOP];
    break;
  case CSS_PROP_BORDER_TOP_WIDTH:
  case CSS_PROP_BORDER_RIGHT_WIDTH:
  case CSS_PROP_BORDER_BOTTOM_WIDTH:
  case CSS_PROP_BORDER_LEFT_WIDTH:
    to->border_width[p - CSS_PROP_BORDER_TOP_WIDTH] =
        from->border_width[p - CSS_PROP_BORDER_TOP_WIDTH];
    break;
  case CSS_PROP_BORDER_TOP_STYLE:
  case CSS_PROP_BORDER_RIGHT_STYLE:
  case CSS_PROP_BORDER_BOTTOM_STYLE:
  case CSS_PROP_BORDER_LEFT_STYLE:
    to->border_style[p - CSS_PROP_BORDER_TOP_STYLE] =
        from->border_style[p - CSS_PROP_BORDER_TOP_STYLE];
    break;
  case CSS_PROP_BORDER_TOP_COLOR:
  case CSS_PROP_BORDER_RIGHT_COLOR:
  case CSS_PROP_BORDER_BOTTOM_COLOR:
  case CSS_PROP_BORDER_LEFT_COLOR:
    to->border_color[p - CSS_PROP_BORDER_TOP_COLOR] =
        from->border_color[p - CSS_PROP_BORDER_TOP_COLOR];
    break;
  case CSS_PROP_BORDER_TOP_LEFT_RADIUS:
  case CSS_PROP_BORDER_TOP_RIGHT_RADIUS:
  case CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS:
  case CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS:
    to->border_radius[p - CSS_PROP_BORDER_TOP_LEFT_RADIUS] =
        from->border_radius[p - CSS_PROP_BORDER_TOP_LEFT_RADIUS];
    to->border_radius_y[p - CSS_PROP_BORDER_TOP_LEFT_RADIUS] =
        from->border_radius_y[p - CSS_PROP_BORDER_TOP_LEFT_RADIUS];
    break;
  case CSS_PROP_Z_INDEX:
    to->z_index = from->z_index;
    to->z_index_auto = from->z_index_auto;
    break;
  case CSS_PROP_FLEX_DIRECTION: to->flex_direction = from->flex_direction; break;
  case CSS_PROP_FLEX_WRAP: to->flex_wrap = from->flex_wrap; break;
  case CSS_PROP_JUSTIFY_CONTENT: to->justify_content = from->justify_content; break;
  case CSS_PROP_ALIGN_ITEMS: to->align_items = from->align_items; break;
  case CSS_PROP_ALIGN_SELF: to->align_self = from->align_self; break;
  case CSS_PROP_ALIGN_CONTENT: to->align_content = from->align_content; break;
  case CSS_PROP_FLEX_GROW: to->flex_grow = from->flex_grow; break;
  case CSS_PROP_FLEX_SHRINK: to->flex_shrink = from->flex_shrink; break;
  case CSS_PROP_FLEX_BASIS: to->flex_basis = from->flex_basis; break;
  case CSS_PROP_ROW_GAP: to->row_gap = from->row_gap; break;
  case CSS_PROP_COLUMN_GAP: to->column_gap = from->column_gap; break;
  case CSS_PROP_ORDER: to->order = from->order; break;
  case CSS_PROP_BOX_SHADOW: to->box_shadow = from->box_shadow; break;
  case CSS_PROP_CONTENT: to->content = from->content; break;
  case CSS_PROP_TRANSITION_PROPERTY: to->transition_property = from->transition_property; break;
  case CSS_PROP_TRANSITION_DURATION: to->transition_duration = from->transition_duration; break;
  case CSS_PROP_TRANSITION_TIMING_FUNCTION: to->transition_timing = from->transition_timing; break;
  case CSS_PROP_TRANSITION_DELAY: to->transition_delay = from->transition_delay; break;
  case CSS_PROP_ANIMATION_NAME:
  case CSS_PROP_ANIMATION_DURATION:
  case CSS_PROP_ANIMATION_TIMING_FUNCTION:
  case CSS_PROP_ANIMATION_DELAY:
  case CSS_PROP_ANIMATION_ITERATION_COUNT:
  case CSS_PROP_ANIMATION_DIRECTION:
  case CSS_PROP_ANIMATION_FILL_MODE:
  case CSS_PROP_ANIMATION_PLAY_STATE:
    to->animation[p - CSS_PROP_ANIMATION_NAME] =
        from->animation[p - CSS_PROP_ANIMATION_NAME];
    break;
  case CSS_PROP_TRANSFORM: to->transform = from->transform; break;
  case CSS_PROP_TRANSFORM_ORIGIN:
    memcpy(to->transform_origin, from->transform_origin,
           sizeof to->transform_origin);
    break;
  case CSS_PROP_JUSTIFY_ITEMS: to->justify_items = from->justify_items; break;
  case CSS_PROP_JUSTIFY_SELF: to->justify_self = from->justify_self; break;
  case CSS_PROP_GRID_TEMPLATE_ROWS: to->grid_template_rows = from->grid_template_rows; break;
  case CSS_PROP_GRID_TEMPLATE_COLUMNS: to->grid_template_columns = from->grid_template_columns; break;
  case CSS_PROP_GRID_TEMPLATE_AREAS: to->grid_template_areas = from->grid_template_areas; break;
  case CSS_PROP_GRID_AUTO_ROWS: to->grid_auto_rows = from->grid_auto_rows; break;
  case CSS_PROP_GRID_AUTO_COLUMNS: to->grid_auto_columns = from->grid_auto_columns; break;
  case CSS_PROP_GRID_AUTO_FLOW: to->grid_auto_flow = from->grid_auto_flow; break;
  case CSS_PROP_GRID_ROW_START:
  case CSS_PROP_GRID_COLUMN_START:
  case CSS_PROP_GRID_ROW_END:
  case CSS_PROP_GRID_COLUMN_END:
    to->grid_line[p - CSS_PROP_GRID_ROW_START] =
        from->grid_line[p - CSS_PROP_GRID_ROW_START];
    break;
  case CSS_PROP_COLOR: to->color = from->color; break;
  case CSS_PROP_ACCENT_COLOR: to->accent_color = from->accent_color; break;
  case CSS_PROP_BACKGROUND_COLOR: to->background_color = from->background_color; break;
  case CSS_PROP_OPACITY: to->opacity = from->opacity; break;
  case CSS_PROP_CURSOR: to->cursor = from->cursor; break;
  case CSS_PROP_POSITION_AREA: to->position_area = from->position_area; break;
  case CSS_PROP_OBJECT_FIT: to->object_fit = from->object_fit; break;
  case CSS_PROP_FONT_FAMILY: to->font_family = from->font_family; break;
  case CSS_PROP_FONT_SIZE: to->font_size = from->font_size; break;
  case CSS_PROP_FONT_WEIGHT: to->font_weight = from->font_weight; break;
  case CSS_PROP_FONT_STYLE: to->font_style = from->font_style; break;
  case CSS_PROP_TEXT_ALIGN: to->text_align = from->text_align; break;
  case CSS_PROP_WHITE_SPACE: to->white_space = from->white_space; break;
  case CSS_PROP_DIRECTION: to->direction = from->direction; break;
  case CSS_PROP_TEXT_DECORATION_LINE: to->text_decoration = from->text_decoration; break;
  case CSS_PROP_LINE_HEIGHT: to->line_height = from->line_height; break;
  case CSS_PROP_LETTER_SPACING: to->letter_spacing = from->letter_spacing; break;
  case CSS_PROP_LIST_STYLE_TYPE: to->list_style_type = from->list_style_type; break;
  case CSS_PROP_LIST_STYLE_POSITION:
    to->list_style_position = from->list_style_position;
    break;
  case CSS_PROP_COUNT: break;
  }
}

static int same_length(const style_length *a, const style_length *b) {
  return a->value == b->value && a->unit == b->unit && a->calc == b->calc;
}

static int same_color(const style_color *a, const style_color *b) {
  return a->r == b->r && a->g == b->g && a->b == b->b && a->a == b->a;
}

/* Is a property the same in two styles? By its values: the padding between
 * the fields of a struct holds anything, so memcmp would find differences
 * that are none. */
static int same_prop(const style_computed *a, const style_computed *b,
                     css_prop p) {
  int i;
  switch (p) {
  case CSS_PROP_DISPLAY: return a->display == b->display;
  case CSS_PROP_POSITION: return a->position == b->position;
  case CSS_PROP_BOX_SIZING: return a->box_sizing == b->box_sizing;
  case CSS_PROP_VISIBILITY: return a->visibility == b->visibility;
  case CSS_PROP_OVERFLOW_X: return a->overflow_x == b->overflow_x;
  case CSS_PROP_OVERFLOW_Y: return a->overflow_y == b->overflow_y;
  case CSS_PROP_WIDTH: return same_length(&a->width, &b->width);
  case CSS_PROP_HEIGHT: return same_length(&a->height, &b->height);
  case CSS_PROP_MIN_WIDTH: return same_length(&a->min_width, &b->min_width);
  case CSS_PROP_MIN_HEIGHT: return same_length(&a->min_height, &b->min_height);
  case CSS_PROP_MAX_WIDTH: return same_length(&a->max_width, &b->max_width);
  case CSS_PROP_MAX_HEIGHT: return same_length(&a->max_height, &b->max_height);
  case CSS_PROP_MARGIN_TOP:
  case CSS_PROP_MARGIN_RIGHT:
  case CSS_PROP_MARGIN_BOTTOM:
  case CSS_PROP_MARGIN_LEFT:
    i = p - CSS_PROP_MARGIN_TOP;
    return same_length(&a->margin[i], &b->margin[i]);
  case CSS_PROP_PADDING_TOP:
  case CSS_PROP_PADDING_RIGHT:
  case CSS_PROP_PADDING_BOTTOM:
  case CSS_PROP_PADDING_LEFT:
    i = p - CSS_PROP_PADDING_TOP;
    return same_length(&a->padding[i], &b->padding[i]);
  case CSS_PROP_TOP:
  case CSS_PROP_RIGHT:
  case CSS_PROP_BOTTOM:
  case CSS_PROP_LEFT:
    i = p - CSS_PROP_TOP;
    return same_length(&a->inset[i], &b->inset[i]);
  case CSS_PROP_BORDER_TOP_WIDTH:
  case CSS_PROP_BORDER_RIGHT_WIDTH:
  case CSS_PROP_BORDER_BOTTOM_WIDTH:
  case CSS_PROP_BORDER_LEFT_WIDTH:
    i = p - CSS_PROP_BORDER_TOP_WIDTH;
    return a->border_width[i] == b->border_width[i];
  case CSS_PROP_BORDER_TOP_STYLE:
  case CSS_PROP_BORDER_RIGHT_STYLE:
  case CSS_PROP_BORDER_BOTTOM_STYLE:
  case CSS_PROP_BORDER_LEFT_STYLE:
    i = p - CSS_PROP_BORDER_TOP_STYLE;
    return a->border_style[i] == b->border_style[i];
  case CSS_PROP_BORDER_TOP_COLOR:
  case CSS_PROP_BORDER_RIGHT_COLOR:
  case CSS_PROP_BORDER_BOTTOM_COLOR:
  case CSS_PROP_BORDER_LEFT_COLOR:
    i = p - CSS_PROP_BORDER_TOP_COLOR;
    return same_color(&a->border_color[i], &b->border_color[i]);
  case CSS_PROP_BORDER_TOP_LEFT_RADIUS:
  case CSS_PROP_BORDER_TOP_RIGHT_RADIUS:
  case CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS:
  case CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS:
    i = p - CSS_PROP_BORDER_TOP_LEFT_RADIUS;
    return same_length(&a->border_radius[i], &b->border_radius[i]) &&
           same_length(&a->border_radius_y[i], &b->border_radius_y[i]);
  case CSS_PROP_Z_INDEX:
    return a->z_index == b->z_index && a->z_index_auto == b->z_index_auto;
  case CSS_PROP_FLEX_DIRECTION: return a->flex_direction == b->flex_direction;
  case CSS_PROP_FLEX_WRAP: return a->flex_wrap == b->flex_wrap;
  case CSS_PROP_JUSTIFY_CONTENT:
    return a->justify_content == b->justify_content;
  case CSS_PROP_ALIGN_ITEMS: return a->align_items == b->align_items;
  case CSS_PROP_ALIGN_SELF: return a->align_self == b->align_self;
  case CSS_PROP_ALIGN_CONTENT: return a->align_content == b->align_content;
  case CSS_PROP_FLEX_GROW: return a->flex_grow == b->flex_grow;
  case CSS_PROP_FLEX_SHRINK: return a->flex_shrink == b->flex_shrink;
  case CSS_PROP_FLEX_BASIS: return same_length(&a->flex_basis, &b->flex_basis);
  case CSS_PROP_ROW_GAP: return same_length(&a->row_gap, &b->row_gap);
  case CSS_PROP_COLUMN_GAP: return same_length(&a->column_gap, &b->column_gap);
  case CSS_PROP_ORDER: return a->order == b->order;
  case CSS_PROP_BOX_SHADOW: return a->box_shadow == b->box_shadow;
  case CSS_PROP_CONTENT: return a->content == b->content;
  case CSS_PROP_TRANSITION_PROPERTY:
    return a->transition_property == b->transition_property;
  case CSS_PROP_TRANSITION_DURATION:
    return a->transition_duration == b->transition_duration;
  case CSS_PROP_TRANSITION_TIMING_FUNCTION:
    return a->transition_timing == b->transition_timing;
  case CSS_PROP_TRANSITION_DELAY:
    return a->transition_delay == b->transition_delay;
  case CSS_PROP_ANIMATION_NAME:
  case CSS_PROP_ANIMATION_DURATION:
  case CSS_PROP_ANIMATION_TIMING_FUNCTION:
  case CSS_PROP_ANIMATION_DELAY:
  case CSS_PROP_ANIMATION_ITERATION_COUNT:
  case CSS_PROP_ANIMATION_DIRECTION:
  case CSS_PROP_ANIMATION_FILL_MODE:
  case CSS_PROP_ANIMATION_PLAY_STATE:
    i = p - CSS_PROP_ANIMATION_NAME;
    return a->animation[i] == b->animation[i];
  case CSS_PROP_TRANSFORM: return a->transform == b->transform;
  case CSS_PROP_TRANSFORM_ORIGIN:
    return same_length(&a->transform_origin[0], &b->transform_origin[0]) &&
           same_length(&a->transform_origin[1], &b->transform_origin[1]);
  case CSS_PROP_JUSTIFY_ITEMS: return a->justify_items == b->justify_items;
  case CSS_PROP_JUSTIFY_SELF: return a->justify_self == b->justify_self;
  case CSS_PROP_GRID_TEMPLATE_ROWS:
    return a->grid_template_rows == b->grid_template_rows;
  case CSS_PROP_GRID_TEMPLATE_COLUMNS:
    return a->grid_template_columns == b->grid_template_columns;
  case CSS_PROP_GRID_TEMPLATE_AREAS:
    return a->grid_template_areas == b->grid_template_areas;
  case CSS_PROP_GRID_AUTO_ROWS: return a->grid_auto_rows == b->grid_auto_rows;
  case CSS_PROP_GRID_AUTO_COLUMNS:
    return a->grid_auto_columns == b->grid_auto_columns;
  case CSS_PROP_GRID_AUTO_FLOW: return a->grid_auto_flow == b->grid_auto_flow;
  case CSS_PROP_GRID_ROW_START:
  case CSS_PROP_GRID_COLUMN_START:
  case CSS_PROP_GRID_ROW_END:
  case CSS_PROP_GRID_COLUMN_END:
    i = p - CSS_PROP_GRID_ROW_START;
    return a->grid_line[i].name == b->grid_line[i].name &&
           a->grid_line[i].number == b->grid_line[i].number &&
           a->grid_line[i].span == b->grid_line[i].span;
  case CSS_PROP_COLOR: return same_color(&a->color, &b->color);
  case CSS_PROP_ACCENT_COLOR:
    return same_color(&a->accent_color, &b->accent_color);
  case CSS_PROP_BACKGROUND_COLOR:
    return same_color(&a->background_color, &b->background_color);
  case CSS_PROP_OPACITY: return a->opacity == b->opacity;
  case CSS_PROP_CURSOR: return a->cursor == b->cursor;
  case CSS_PROP_POSITION_AREA: return a->position_area == b->position_area;
  case CSS_PROP_OBJECT_FIT: return a->object_fit == b->object_fit;
  case CSS_PROP_FONT_FAMILY: return a->font_family == b->font_family;
  case CSS_PROP_FONT_SIZE: return a->font_size == b->font_size;
  case CSS_PROP_FONT_WEIGHT: return a->font_weight == b->font_weight;
  case CSS_PROP_FONT_STYLE: return a->font_style == b->font_style;
  case CSS_PROP_TEXT_ALIGN: return a->text_align == b->text_align;
  case CSS_PROP_WHITE_SPACE: return a->white_space == b->white_space;
  case CSS_PROP_DIRECTION: return a->direction == b->direction;
  case CSS_PROP_TEXT_DECORATION_LINE:
    return a->text_decoration == b->text_decoration;
  case CSS_PROP_LINE_HEIGHT:
    return same_length(&a->line_height, &b->line_height);
  case CSS_PROP_LETTER_SPACING: return a->letter_spacing == b->letter_spacing;
  case CSS_PROP_LIST_STYLE_TYPE:
    return a->list_style_type == b->list_style_type;
  case CSS_PROP_LIST_STYLE_POSITION:
    return a->list_style_position == b->list_style_position;
  case CSS_PROP_COUNT: break;
  }
  return 1;
}

/* --- grid values: everything they point to goes to the pool -------------- */

static const char *grid_string(style_engine *e, const char *s) {
  const char *t = intern(e, s);
  if (t == NULL)
    e->nomem = 1;
  return t;
}

static void track_size(style_engine *e, style_track_size *out,
                       const css_track_size *in, const units *u) {
  out->kind = in->kind;
  if (in->kind == STYLE_TRACK_FR) {
    out->fr = in->size.number;
  } else if (in->kind == STYLE_TRACK_LENGTH) {
    style_length l = length_of(e, &in->size, u);
    out->length.value = l.value; /* by field: the padding stays zero */
    out->length.unit = l.unit;
    out->length.calc = l.calc;
  }
}

static const style_grid_tracks *grid_tracks(style_engine *e,
                                            const css_value *v,
                                            const units *u) {
  if (v->kind != CSS_V_TRACKS)
    return NULL; /* none, auto */
  const css_tracks *in = v->tracks;
  const style_grid_tracks *out = NULL;
  size_t tsize = in->n * sizeof(style_track);
  size_t nsize = in->nnames * sizeof(style_grid_name);
  style_track *t = ui_mem_calloc(1, tsize + 1);
  style_grid_name *names = ui_mem_calloc(1, nsize + 1);
  if (t != NULL && names != NULL) {
    for (uint32_t i = 0; i < in->n; ++i) {
      track_size(e, &t[i].min, &in->t[i].min, u);
      track_size(e, &t[i].max, &in->t[i].max, u);
      t[i].fit = in->t[i].fit;
    }
    for (uint32_t i = 0; i < in->nnames; ++i) {
      names[i].name = grid_string(e, in->names[i].name);
      names[i].line = in->names[i].line;
      names[i].in_repeat = in->names[i].in_repeat;
    }
    style_grid_tracks g;
    memset(&g, 0, sizeof g);
    g.n = in->n;
    g.nnames = in->nnames;
    g.rep_begin = in->rep_begin;
    g.rep_end = in->rep_end;
    g.rep_fit = in->rep_fit;
    g.tracks = pooled(e, t, tsize);
    g.names = in->nnames ? pooled(e, names, nsize) : NULL;
    if (!e->nomem)
      out = pooled(e, &g, sizeof g);
  } else {
    e->nomem = 1;
  }
  ui_mem_free(t);
  ui_mem_free(names);
  return out;
}

static const style_grid_areas *grid_areas(style_engine *e,
                                          const css_value *v) {
  if (v->kind != CSS_V_AREAS)
    return NULL;
  const style_grid_areas *in = v->areas;
  const style_grid_areas *out = NULL;
  size_t size = in->n * sizeof *in->areas;
  style_grid_area *a = ui_mem_calloc(1, size + 1);
  if (a == NULL) {
    e->nomem = 1;
    return NULL;
  }
  for (uint32_t i = 0; i < in->n; ++i) {
    a[i].name = grid_string(e, in->areas[i].name);
    a[i].row = in->areas[i].row;
    a[i].row_end = in->areas[i].row_end;
    a[i].col = in->areas[i].col;
    a[i].col_end = in->areas[i].col_end;
  }
  style_grid_areas g;
  memset(&g, 0, sizeof g);
  g.n = in->n;
  g.rows = in->rows;
  g.cols = in->cols;
  g.areas = in->n ? pooled(e, a, size) : NULL;
  if (!e->nomem)
    out = pooled(e, &g, sizeof g);
  ui_mem_free(a);
  return out;
}

static style_grid_line grid_line(style_engine *e, const css_value *v) {
  style_grid_line l = {NULL, 0, 0};
  if (v->kind == CSS_V_LINE) {
    l = *v->line;
    if (l.name != NULL)
      l.name = grid_string(e, l.name);
  }
  return l;
}

/* --- effects ------------------------------------------------------------- */

static const void *keep_cb(void *ud, const void *data, size_t size) {
  return pooled(ud, data, size);
}

static const style_shadows *shadows(style_engine *e, const css_value *v,
                                    const units *u, style_color current) {
  if (v->kind != CSS_V_ITEMS)
    return NULL;
  style_shadow s[16];
  const css_shadow *in = v->items->items;
  memset(s, 0, sizeof s);
  for (uint32_t i = 0; i < v->items->n; ++i) {
    s[i].x = to_px(&in[i].len[0], u);
    s[i].y = to_px(&in[i].len[1], u);
    s[i].blur = to_px(&in[i].len[2], u);
    s[i].spread = to_px(&in[i].len[3], u);
    s[i].color = color_value(&in[i].color, current);
    s[i].inset = in[i].inset;
  }
  style_shadows out;
  memset(&out, 0, sizeof out);
  out.n = v->items->n;
  out.items = pooled(e, s, out.n * sizeof *s);
  return out.items != NULL ? pooled(e, &out, sizeof out) : NULL;
}

/* The text of `content`, attr() looked up on the element. */
static const char *content_text(style_engine *e, const css_value *v,
                                const dom_node *el) {
  if (v->kind != CSS_V_ITEMS)
    return NULL;
  const css_content_part *part = v->items->items;
  size_t total = 0;
  char *buf = NULL;
  for (int pass = 0; pass < 2; ++pass) {
    total = 0;
    for (uint32_t i = 0; i < v->items->n; ++i) {
      size_t len = 0;
      const char *s = part[i].attr ? dom_attr(el, part[i].str, &len)
                                   : part[i].str;
      if (s == NULL)
        continue;
      if (!part[i].attr)
        len = strlen(s);
      if (buf != NULL)
        memcpy(buf + total, s, len);
      total += len;
    }
    if (pass == 0 && (buf = ui_mem_malloc(total + 1)) == NULL) {
      e->nomem = 1;
      return NULL;
    }
  }
  buf[total] = '\0';
  const char *kept = pooled(e, buf, total + 1);
  ui_mem_free(buf);
  return kept;
}

static const style_transition_list *transition_list(style_engine *e,
                                                    const css_value *v) {
  if (v->kind != CSS_V_TRANSITION)
    return NULL;
  const style_transition_list *l = v->transition;
  return pooled(e, l, sizeof *l + l->n * sizeof l->item[0]);
}

/* animation-name: like the others, with the names interned. */
static const style_transition_list *name_list(style_engine *e,
                                              const css_value *v) {
  if (v->kind != CSS_V_TRANSITION)
    return NULL;
  const style_transition_list *l = v->transition, *out = NULL;
  size_t size = sizeof *l + l->n * sizeof l->item[0];
  style_transition_list *copy = ui_mem_malloc(size);
  if (copy == NULL) {
    e->nomem = 1;
    return NULL;
  }
  memcpy(copy, l, size);
  for (uint32_t i = 0; i < l->n; ++i)
    if (l->item[i].name != NULL)
      copy->item[i].name = grid_string(e, l->item[i].name);
  if (!e->nomem)
    out = pooled(e, copy, size);
  ui_mem_free(copy);
  return out;
}

static const style_transform *transform_of(style_engine *e,
                                           const css_value *v,
                                           const units *u) {
  if (v->kind != CSS_V_ITEMS)
    return NULL;
  style_transform_fn f[16];
  const css_transform_fn *in = v->items->items;
  memset(f, 0, sizeof f);
  for (uint32_t i = 0; i < v->items->n; ++i) {
    f[i].kind = in[i].kind;
    memcpy(f[i].v, in[i].v, sizeof f[i].v);
    for (int k = 0; k < 2 && in[i].kind == STYLE_TRANSFORM_TRANSLATE; ++k) {
      const css_value *len = &in[i].len[k];
      if (len->kind == CSS_V_PERCENT) {
        f[i].v[2 + k] = len->number;
      } else {
        /* math: so much, and so much more per percent */
        units none = *u, all = *u;
        none.percent = 0;
        all.percent = 100;
        f[i].v[k] = to_px(len, &none);
        f[i].v[2 + k] = to_px(len, &all) - f[i].v[k];
      }
    }
  }
  style_transform t;
  memset(&t, 0, sizeof t);
  t.n = v->items->n;
  t.items = pooled(e, f, t.n * sizeof *f);
  return t.items != NULL ? pooled(e, &t, sizeof t) : NULL;
}

#define MAX_FONT_SIZE 10000.0f /* as in browsers */

/* Sets one property from a specified (non-global) value. */
static void apply_value(style_engine *e, const dom_node *el, style_computed *c,
                        const style_computed *parent, css_prop p,
                        const css_value *v, const units *u) {
  switch (p) {
  case CSS_PROP_DISPLAY: c->display = (uint8_t)v->ident; break;
  case CSS_PROP_POSITION: c->position = (uint8_t)v->ident; break;
  case CSS_PROP_BOX_SIZING: c->box_sizing = (uint8_t)v->ident; break;
  case CSS_PROP_VISIBILITY: c->visibility = (uint8_t)v->ident; break;
  case CSS_PROP_OVERFLOW_X: c->overflow_x = (uint8_t)v->ident; break;
  case CSS_PROP_OVERFLOW_Y: c->overflow_y = (uint8_t)v->ident; break;
  case CSS_PROP_WIDTH: c->width = length_of(e, v, u); break;
  case CSS_PROP_HEIGHT: c->height = length_of(e, v, u); break;
  case CSS_PROP_MIN_WIDTH: c->min_width = length_of(e, v, u); break;
  case CSS_PROP_MIN_HEIGHT: c->min_height = length_of(e, v, u); break;
  case CSS_PROP_MAX_WIDTH: c->max_width = length_of(e, v, u); break;
  case CSS_PROP_MAX_HEIGHT: c->max_height = length_of(e, v, u); break;
  case CSS_PROP_MARGIN_TOP:
  case CSS_PROP_MARGIN_RIGHT:
  case CSS_PROP_MARGIN_BOTTOM:
  case CSS_PROP_MARGIN_LEFT:
    c->margin[p - CSS_PROP_MARGIN_TOP] = length_of(e, v, u);
    break;
  case CSS_PROP_PADDING_TOP:
  case CSS_PROP_PADDING_RIGHT:
  case CSS_PROP_PADDING_BOTTOM:
  case CSS_PROP_PADDING_LEFT:
    c->padding[p - CSS_PROP_PADDING_TOP] = length_of(e, v, u);
    break;
  case CSS_PROP_TOP:
  case CSS_PROP_RIGHT:
  case CSS_PROP_BOTTOM:
  case CSS_PROP_LEFT:
    c->inset[p - CSS_PROP_TOP] = length_of(e, v, u);
    break;
  case CSS_PROP_BORDER_TOP_WIDTH:
  case CSS_PROP_BORDER_RIGHT_WIDTH:
  case CSS_PROP_BORDER_BOTTOM_WIDTH:
  case CSS_PROP_BORDER_LEFT_WIDTH:
    c->border_width[p - CSS_PROP_BORDER_TOP_WIDTH] = to_px(v, u);
    break;
  case CSS_PROP_BORDER_TOP_STYLE:
  case CSS_PROP_BORDER_RIGHT_STYLE:
  case CSS_PROP_BORDER_BOTTOM_STYLE:
  case CSS_PROP_BORDER_LEFT_STYLE:
    c->border_style[p - CSS_PROP_BORDER_TOP_STYLE] = (uint8_t)v->ident;
    break;
  case CSS_PROP_BORDER_TOP_COLOR:
  case CSS_PROP_BORDER_RIGHT_COLOR:
  case CSS_PROP_BORDER_BOTTOM_COLOR:
  case CSS_PROP_BORDER_LEFT_COLOR:
    c->border_color[p - CSS_PROP_BORDER_TOP_COLOR] = color_value(v, c->color);
    break;
  case CSS_PROP_BORDER_TOP_LEFT_RADIUS:
  case CSS_PROP_BORDER_TOP_RIGHT_RADIUS:
  case CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS:
  case CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS:
    c->border_radius[p - CSS_PROP_BORDER_TOP_LEFT_RADIUS] =
        length_of(e, v->kind == CSS_V_PAIR ? &v->pair[0] : v, u);
    c->border_radius_y[p - CSS_PROP_BORDER_TOP_LEFT_RADIUS] =
        length_of(e, v->kind == CSS_V_PAIR ? &v->pair[1] : v, u);
    break;
  case CSS_PROP_Z_INDEX:
    c->z_index_auto = v->kind == CSS_V_KEYWORD;
    c->z_index = c->z_index_auto ? 0 : (int32_t)v->rgba;
    break;
  case CSS_PROP_FLEX_DIRECTION: c->flex_direction = (uint8_t)v->ident; break;
  case CSS_PROP_FLEX_WRAP: c->flex_wrap = (uint8_t)v->ident; break;
  case CSS_PROP_JUSTIFY_CONTENT: c->justify_content = (uint8_t)v->ident; break;
  case CSS_PROP_ALIGN_ITEMS: c->align_items = (uint8_t)v->ident; break;
  case CSS_PROP_ALIGN_SELF: c->align_self = (uint8_t)v->ident; break;
  case CSS_PROP_ALIGN_CONTENT: c->align_content = (uint8_t)v->ident; break;
  case CSS_PROP_FLEX_GROW: c->flex_grow = v->number; break;
  case CSS_PROP_FLEX_SHRINK: c->flex_shrink = v->number; break;
  case CSS_PROP_FLEX_BASIS: c->flex_basis = length_of(e, v, u); break;
  case CSS_PROP_ROW_GAP:
  case CSS_PROP_COLUMN_GAP: {
    style_length l = length_of(e, v, u);
    if (l.unit == STYLE_UNIT_NORMAL) /* normal = 0 in flex layout */
      l.unit = STYLE_UNIT_PX;
    if (p == CSS_PROP_ROW_GAP)
      c->row_gap = l;
    else
      c->column_gap = l;
    break;
  }
  case CSS_PROP_ORDER: c->order = (int32_t)v->rgba; break;
  case CSS_PROP_BOX_SHADOW: c->box_shadow = shadows(e, v, u, c->color); break;
  case CSS_PROP_CONTENT: c->content = content_text(e, v, el); break;
  case CSS_PROP_TRANSITION_PROPERTY: c->transition_property = transition_list(e, v); break;
  case CSS_PROP_TRANSITION_DURATION: c->transition_duration = transition_list(e, v); break;
  case CSS_PROP_TRANSITION_TIMING_FUNCTION: c->transition_timing = transition_list(e, v); break;
  case CSS_PROP_TRANSITION_DELAY: c->transition_delay = transition_list(e, v); break;
  case CSS_PROP_ANIMATION_NAME: c->animation[0] = name_list(e, v); break;
  case CSS_PROP_ANIMATION_DURATION:
  case CSS_PROP_ANIMATION_TIMING_FUNCTION:
  case CSS_PROP_ANIMATION_DELAY:
  case CSS_PROP_ANIMATION_ITERATION_COUNT:
  case CSS_PROP_ANIMATION_DIRECTION:
  case CSS_PROP_ANIMATION_FILL_MODE:
  case CSS_PROP_ANIMATION_PLAY_STATE:
    c->animation[p - CSS_PROP_ANIMATION_NAME] = transition_list(e, v);
    break;
  case CSS_PROP_TRANSFORM: c->transform = transform_of(e, v, u); break;
  case CSS_PROP_TRANSFORM_ORIGIN:
    for (int i = 0; i < 2; ++i) {
      style_length half = {50, STYLE_UNIT_PERCENT, NULL};
      c->transform_origin[i] =
          v->kind == CSS_V_PAIR ? length_of(e, &v->pair[i], u) : half;
    }
    break;
  case CSS_PROP_JUSTIFY_ITEMS: c->justify_items = (uint8_t)v->ident; break;
  case CSS_PROP_JUSTIFY_SELF: c->justify_self = (uint8_t)v->ident; break;
  case CSS_PROP_GRID_TEMPLATE_ROWS: c->grid_template_rows = grid_tracks(e, v, u); break;
  case CSS_PROP_GRID_TEMPLATE_COLUMNS: c->grid_template_columns = grid_tracks(e, v, u); break;
  case CSS_PROP_GRID_TEMPLATE_AREAS: c->grid_template_areas = grid_areas(e, v); break;
  case CSS_PROP_GRID_AUTO_ROWS: c->grid_auto_rows = grid_tracks(e, v, u); break;
  case CSS_PROP_GRID_AUTO_COLUMNS: c->grid_auto_columns = grid_tracks(e, v, u); break;
  case CSS_PROP_GRID_AUTO_FLOW: c->grid_auto_flow = (uint8_t)v->ident; break;
  case CSS_PROP_GRID_ROW_START:
  case CSS_PROP_GRID_COLUMN_START:
  case CSS_PROP_GRID_ROW_END:
  case CSS_PROP_GRID_COLUMN_END:
    c->grid_line[p - CSS_PROP_GRID_ROW_START] = grid_line(e, v);
    break;
  case CSS_PROP_COLOR:
    c->color = color_value(v, parent ? parent->color : c->color);
    break;
  case CSS_PROP_ACCENT_COLOR:
    c->accent_color = color_value(v, c->color);
    break;
  case CSS_PROP_BACKGROUND_COLOR:
    c->background_color = color_value(v, c->color);
    break;
  case CSS_PROP_OPACITY: c->opacity = v->number; break;
  case CSS_PROP_CURSOR: c->cursor = (uint8_t)v->ident; break;
  case CSS_PROP_POSITION_AREA:
    c->position_area = (uint8_t)v->ident;
    break;
  case CSS_PROP_OBJECT_FIT: c->object_fit = (uint8_t)v->ident; break;
  case CSS_PROP_FONT_FAMILY: {
    const char *f = intern(e, v->str ? v->str : "sans-serif");
    c->font_family = f ? f : "sans-serif";
    break;
  }
  case CSS_PROP_FONT_SIZE: {
    float pfs = parent ? parent->font_size : 16.0f;
    if (v->kind == CSS_V_LARGER)
      c->font_size = pfs * 1.2f;
    else if (v->kind == CSS_V_SMALLER)
      c->font_size = pfs / 1.2f;
    else if (v->kind == CSS_V_PERCENT)
      c->font_size = pfs * v->number / 100.0f;
    else {
      /* em and ex in font-size refer to the parent's font size */
      units pu = *u;
      pu.font_size = pfs;
      pu.percent = pfs;
      c->font_size = to_px(v, &pu);
    }
    if (c->font_size > MAX_FONT_SIZE) /* 200% in 200% in 200% ... */
      c->font_size = MAX_FONT_SIZE;
    break;
  }
  case CSS_PROP_FONT_WEIGHT: {
    uint16_t pw = parent ? parent->font_weight : 400;
    if (v->kind == CSS_V_BOLDER)
      c->font_weight = bolder(pw);
    else if (v->kind == CSS_V_LIGHTER)
      c->font_weight = lighter(pw);
    else
      c->font_weight = (uint16_t)v->number;
    break;
  }
  case CSS_PROP_FONT_STYLE: c->font_style = (uint8_t)v->ident; break;
  case CSS_PROP_TEXT_ALIGN: c->text_align = (uint8_t)v->ident; break;
  case CSS_PROP_WHITE_SPACE: c->white_space = (uint8_t)v->ident; break;
  case CSS_PROP_DIRECTION: c->direction = (uint8_t)v->ident; break;
  case CSS_PROP_TEXT_DECORATION_LINE:
    c->text_decoration = (uint8_t)v->ident;
    break;
  case CSS_PROP_LINE_HEIGHT: {
    style_length l = length_of(e, v, u);
    if (l.unit == STYLE_UNIT_PERCENT || l.unit == STYLE_UNIT_CALC) {
      /* percent of the font size */
      l.value = style_length_px(l, c->font_size);
      l.unit = STYLE_UNIT_PX;
      l.calc = NULL;
    }
    c->line_height = l;
    break;
  }
  case CSS_PROP_LETTER_SPACING: c->letter_spacing = to_px(v, u); break;
  case CSS_PROP_LIST_STYLE_TYPE: c->list_style_type = (uint8_t)v->ident; break;
  case CSS_PROP_LIST_STYLE_POSITION:
    c->list_style_position = (uint8_t)v->ident;
    break;
  case CSS_PROP_COUNT: break;
  }
}

/* Font size first (em depends on it), then color (currentColor), then the
 * rest in table order. */
static const css_prop k_order_first[] = {CSS_PROP_FONT_SIZE, CSS_PROP_COLOR};

/* The value of longhand p once var() is replaced; NULL: it did not come out
 * as a valid value. Good until the next call. */
static const css_value *value_after_var(style_engine *e, const css_env *env,
                                        const css_tokens_value *src,
                                        css_prop p) {
  if (e->var_src != src) {
    e->var_src = src;
    e->var_tokens.count = 0;
    e->var_decls.count = 0;
    css_arena_free(&e->var_arena);
    css_subst st = css_substitute(env, src->t, src->t + src->n,
                                  &e->var_tokens);
    const css_token *t = e->var_tokens.items;
    if (st == CSS_SUBST_NOMEM ||
        (st == CSS_SUBST_OK && e->var_tokens.count > 0 &&
         css_parse_declaration(src->name, src->name_len, t,
                               t + e->var_tokens.count, 0, &e->var_decls,
                               &e->var_arena) == CSS_DECL_NOMEM))
      e->nomem = 1;
  }
  for (size_t i = 0; i < e->var_decls.count; ++i)
    if (e->var_decls.items[i].prop == p)
      return &e->var_decls.items[i].value;
  return NULL;
}

static void compute_prop(style_engine *e, const dom_node *el,
                         const css_env *env, style_computed *c,
                         const style_computed *parent,
                         const css_decl *const slot[CSS_PROP_COUNT],
                         css_prop p, const units *u) {
  const css_value *v = slot[p] ? &slot[p]->value : NULL;
  if (v != NULL && v->kind == CSS_V_TOKENS)
    v = value_after_var(e, env, v->tokens, p); /* invalid: as if unset */
  int inherit = 0;
  if (v == NULL || v->kind == CSS_V_UNSET)
    inherit = css_prop_inherited(p);
  else if (v->kind == CSS_V_INHERIT) {
    inherit = 1;
    e->inherits_oddly |= !css_prop_inherited(p);
  }
  if (inherit && parent != NULL) {
    copy_prop(c, parent, p);
    return;
  }
  css_value init;
  if (v == NULL || inherit || v->kind == CSS_V_UNSET ||
      v->kind == CSS_V_INITIAL) {
    init = css_prop_initial(p);
    v = &init;
  }
  apply_value(e, el, c, parent, p, v, u);
}

static uint8_t blockify(uint8_t d) {
  switch (d) {
  case STYLE_DISPLAY_INLINE:
  case STYLE_DISPLAY_INLINE_BLOCK:
    return STYLE_DISPLAY_BLOCK;
  case STYLE_DISPLAY_INLINE_FLEX:
    return STYLE_DISPLAY_FLEX;
  case STYLE_DISPLAY_INLINE_GRID:
    return STYLE_DISPLAY_GRID;
  default:
    return d;
  }
}

static void update_inline(style_engine *e, style_node *s) {
  size_t len;
  const char *text = dom_attr(s->node, "style", &len);
  if (text == NULL) {
    node_clear_inline(s);
    return;
  }
  if (s->inline_text != NULL && strlen(s->inline_text) == len &&
      memcmp(s->inline_text, text, len) == 0)
    return; /* unchanged: keep the parsed declarations */
  node_clear_inline(s);
  s->inline_text = ui_mem_malloc(len + 1);
  if (s->inline_text == NULL)
    return;
  memcpy(s->inline_text, text, len);
  s->inline_text[len] = '\0';
  log_ctx lc = {"inline", e};
  if (!css_parse_inline(text, len, &s->inline_decls, &s->inline_arena, log_cb,
                        &lc))
    node_clear_inline(s); /* out of memory: no inline style */
}

/* What lengths are of, for an element with this parent and font size. */
static units units_for(const style_engine *e, float font_size, int is_root) {
  units u;
  u.vw = e->vw;
  u.vh = e->vh;
  u.percent = 0;
  u.font_size = font_size;
  const style_node *root = is_root ? NULL : rec(dom_html(e->doc));
  u.root_font_size =
      root != NULL && root->pass != 0 ? root->cs.font_size : 16.0f;
  return u;
}

/* What the used values of some properties depend on others for. */
static void settle(style_computed *c, int item, int is_root) {
  /* Border widths are 0 when the style is none or hidden. */
  for (int i = 0; i < 4; ++i)
    if (c->border_style[i] == STYLE_BORDER_NONE ||
        c->border_style[i] == STYLE_BORDER_HIDDEN)
      c->border_width[i] = 0;

  /* Blockification: the root, absolutely positioned boxes, and flex and
   * grid items. */
  if (is_root || c->position == STYLE_POSITION_ABSOLUTE ||
      c->position == STYLE_POSITION_FIXED || item)
    c->display = blockify(c->display);
}

/* Computes a style from slot[]. `item`: a child of a flex or grid
 * container. */
static void compute_all(style_engine *e, const dom_node *el,
                        const css_env *env, const css_decl *const slot[],
                        const style_computed *parent, int item, int is_root,
                        style_computed *c) {
  memset(c, 0, sizeof *c);
  c->font_family = "sans-serif";
  units u = units_for(e, parent ? parent->font_size : 16.0f, is_root);
  e->var_src = NULL;

  for (size_t i = 0; i < sizeof k_order_first / sizeof k_order_first[0]; ++i)
    compute_prop(e, el, env, c, parent, slot, k_order_first[i], &u);
  u.font_size = c->font_size;
  if (is_root)
    u.root_font_size = c->font_size; /* rem on the root = its own size */
  for (int p = 0; p < CSS_PROP_COUNT; ++p)
    if (p != CSS_PROP_FONT_SIZE && p != CSS_PROP_COLOR)
      compute_prop(e, el, env, c, parent, slot, (css_prop)p, &u);
  settle(c, item, is_root);
}

static int holds_items(const style_computed *c) {
  return c != NULL && (c->display == STYLE_DISPLAY_FLEX ||
                       c->display == STYLE_DISPLAY_INLINE_FLEX ||
                       c->display == STYLE_DISPLAY_GRID ||
                       c->display == STYLE_DISPLAY_INLINE_GRID);
}

/* Does it matter to the painter alone? */
static int only_painted(css_prop p) {
  switch (p) {
  case CSS_PROP_COLOR:
  case CSS_PROP_BACKGROUND_COLOR:
  case CSS_PROP_ACCENT_COLOR:
  case CSS_PROP_BORDER_TOP_COLOR:
  case CSS_PROP_BORDER_RIGHT_COLOR:
  case CSS_PROP_BORDER_BOTTOM_COLOR:
  case CSS_PROP_BORDER_LEFT_COLOR:
  case CSS_PROP_BORDER_TOP_LEFT_RADIUS:
  case CSS_PROP_BORDER_TOP_RIGHT_RADIUS:
  case CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS:
  case CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS:
  case CSS_PROP_OPACITY:
  case CSS_PROP_BOX_SHADOW:
  case CSS_PROP_CURSOR:
  case CSS_PROP_OBJECT_FIT:
  case CSS_PROP_TRANSFORM_ORIGIN: return 1;
  default:
    /* nor do the ways to change matter, only what they change */
    return p >= CSS_PROP_TRANSITION_PROPERTY &&
           p <= CSS_PROP_ANIMATION_PLAY_STATE;
  }
}

/* Do two styles put everything in the same place? What only the painter
 * looks at may differ. */
static int same_layout(const style_computed *a, const style_computed *b) {
  /* having one or not makes a difference: boxes inside may hang on it */
  if ((a->transform != NULL) != (b->transform != NULL))
    return 0;
  for (int p = 0; p < CSS_PROP_COUNT; ++p)
    if (p != CSS_PROP_TRANSFORM && !only_painted((css_prop)p) &&
        !same_prop(a, b, (css_prop)p))
      return 0;
  return 1;
}

/* --- keyframe animations -------------------------------------------------- */

/* Whose style is being computed. */
typedef struct subject {
  const dom_node *el;
  const css_env *env;
  const css_decl *const *slot; /* the cascade's winners */
  const style_computed *parent;
  int item, is_root;
} subject;

static int has_prop(const uint32_t *mask, int p) {
  return mask[p / 32] >> (p % 32) & 1;
}

/* A keyframe's style: `base` with its declarations on top. mask: those. */
static void compute_frame(style_engine *e, const subject *s,
                          const frames_ref *k, size_t i,
                          const style_computed *base, uint32_t *mask,
                          style_computed *out) {
  const css_decl *slot[CSS_PROP_COUNT] = {0};
  const css_keyframe *f = &k->frames[i];
  memset(mask, 0, CSS_MASK_WORDS * sizeof *mask);
  *out = *base;
  for (size_t d = 0; d < f->decl_count; ++d) {
    const css_decl *decl = &k->decls[f->decl_begin + d];
    if (decl->prop == CSS_PROP_CUSTOM)
      continue;
    slot[decl->prop] = decl;
    mask[decl->prop / 32] |= 1u << (decl->prop % 32);
  }
  units u = units_for(e, s->parent ? s->parent->font_size : 16.0f, s->is_root);
  e->var_src = NULL;
  for (size_t j = 0; j < sizeof k_order_first / sizeof k_order_first[0]; ++j)
    if (slot[k_order_first[j]] != NULL)
      compute_prop(e, s->el, s->env, out, s->parent, slot, k_order_first[j],
                   &u);
  u.font_size = out->font_size;
  for (int p = 0; p < CSS_PROP_COUNT; ++p)
    if (slot[p] != NULL && p != CSS_PROP_FONT_SIZE && p != CSS_PROP_COLOR)
      compute_prop(e, s->el, s->env, out, s->parent, slot, (css_prop)p, &u);
  settle(out, s->item, s->is_root);
}

/* Puts into `c` what animation i of it says at the point `at`. */
static void apply_keyframes(style_engine *e, const subject *s,
                            const frames_ref *k, uint32_t i, float at,
                            style_computed *c) {
  if (k->n == 0)
    return;
  if (k->n + 1 > e->frames_cap) {
    style_computed *f = ui_mem_realloc(e->frames, (k->n + 1) * sizeof *f);
    if (f == NULL) {
      e->nomem = 1;
      return;
    }
    e->frames = f;
    e->frames_cap = k->n + 1;
  }
  uint32_t(*mask)[CSS_MASK_WORDS] = ui_mem_calloc(k->n, sizeof *mask);
  if (mask == NULL) {
    e->nomem = 1;
    return;
  }
  uint32_t any[CSS_MASK_WORDS] = {0};
  style_computed *base = &e->frames[k->n];
  *base = *c;
  for (size_t f = 0; f < k->n && !e->nomem; ++f) {
    compute_frame(e, s, k, f, base, mask[f], &e->frames[f]);
    for (int w = 0; w < CSS_MASK_WORDS; ++w)
      any[w] |= mask[f][w];
  }
  const css_transition_item *timing = css_list_item(c->animation[2], i);
  for (int p = 0; p < CSS_PROP_COUNT && !e->nomem; ++p) {
    if (!has_prop(any, p) ||
        (p >= CSS_PROP_TRANSITION_PROPERTY &&
         p <= CSS_PROP_ANIMATION_PLAY_STATE) ||
        (s->slot[p] != NULL && s->slot[p]->important))
      continue;
    /* the steps on either side; where there is none, the plain style */
    const style_computed *from = base, *to = base;
    float t0 = 0, t1 = 1;
    size_t f = 0;
    for (; f < k->n && k->frames[f].offset <= at; ++f)
      if (has_prop(mask[f], p)) {
        from = &e->frames[f];
        t0 = k->frames[f].offset;
      }
    for (; f < k->n && to == base; ++f)
      if (has_prop(mask[f], p)) {
        to = &e->frames[f];
        t1 = k->frames[f].offset;
      }
    float t = t1 > t0 ? (at - t0) / (t1 - t0) : 0;
    const css_transition_item *own =
        from != base && has_prop(mask[from - e->frames],
                                 CSS_PROP_ANIMATION_TIMING_FUNCTION)
            ? css_list_item(from->animation[2], 0)
            : timing;
    static const css_transition_item ease = {
        .x1 = 0.25f, .y1 = 0.1f, .x2 = 0.25f, .y2 = 1};
    t = t > 0 ? css_ease(own != NULL ? own : &ease, t) : 0;
    int mixed = css_mix_prop((css_prop)p, from, to, t, c, keep_cb, e);
    if (mixed < 0)
      e->nomem = 1;
    else if (mixed == 0) /* no steps in between: halfway it changes */
      copy_prop(c, t < 0.5f ? from : to, (css_prop)p);
  }
  ui_mem_free(mask);
}

static const frames_ref *find_frames(const style_engine *e,
                                     const char *name) {
  for (size_t i = 0; name != NULL && i < e->keyframes_count; ++i)
    if (strcmp(e->keyframes[i].name, name) == 0)
      return &e->keyframes[i];
  return NULL;
}

/* Lets a new style take over from the one shown so far, gradually where it
 * says so, and plays its animations. */
static void take_over(style_engine *e, motion *m, const subject *s,
                      const style_computed *shown, style_computed *c) {
  m->playing = 0;
  if (!e->has_time || c->display == STYLE_DISPLAY_NONE) {
    motion_clear(m);
    return;
  }
  if (m->plain != NULL)
    shown = m->plain;
  if (shown == NULL || shown->display == STYLE_DISPLAY_NONE) {
    css_anim_free(m->anim); /* nothing to go from */
    m->anim = NULL;
  } else if (!css_anim_update(&m->anim, shown, c, e->now, keep_cb, e)) {
    e->nomem = 1;
  }
  const style_transition_list *names = c->animation[0];
  if (names == NULL) {
    css_play_free(m->play);
    ui_mem_free(m->plain);
    m->play = NULL;
    m->plain = NULL;
    return;
  }
  if (m->plain == NULL)
    m->plain = ui_mem_malloc(sizeof *m->plain);
  if (m->plain == NULL || !css_play_update(&m->play, c, e->now)) {
    e->nomem = 1;
    return;
  }
  *m->plain = *c;
  for (uint32_t i = 0; i < names->n && !e->nomem; ++i) {
    const frames_ref *k = find_frames(e, names->item[i].name);
    float at;
    if (k != NULL &&
        css_play_progress(m->play, m->plain, i, e->now, &at, &m->playing))
      apply_keyframes(e, s, k, i, at, c);
  }
}

/* ::before or ::after of s, whose own style is done. */
static void restyle_pseudo(style_engine *e, style_node *s, size_t nmatched,
                           int which) {
  const css_decl *slot[CSS_PROP_COUNT];
  pseudo_rec *p = s->pseudo[which];
  int any = 0;
  for (size_t i = 0; i < nmatched && !any; ++i)
    any = e->matched[i]->sel->element == which + 1;
  if (!any && p == NULL)
    return;
  style_computed c;
  css_env *env = NULL;
  subject subj = {s->node, NULL, slot, &s->cs, holds_items(&s->cs), 0};
  memset(&c, 0, sizeof c);
  if (any && s->cs.display != STYLE_DISPLAY_NONE) {
    cascade(e, nmatched, s, which + 1, slot);
    env = e->ncustoms > 0 && !e->nomem
              ? css_env_create(s->env, e->customs, e->ncustoms)
              : css_env_ref(s->env);
    if (env == NULL && e->ncustoms > 0)
      e->nomem = 1;
    subj.env = env;
    if (!e->nomem)
      compute_all(e, s->node, env, slot, &s->cs, subj.item, 0, &c);
  }
  if (e->nomem) {
  } else if (c.content == NULL || c.display == STYLE_DISPLAY_NONE) {
    if (p != NULL) {
      motion_clear(&p->motion);
      ui_mem_free(p);
      s->pseudo[which] = NULL;
      e->layout_touched = 1;
    }
  } else {
    int fresh = p == NULL;
    if (fresh)
      p = s->pseudo[which] = ui_mem_calloc(1, sizeof *p);
    if (p == NULL)
      e->nomem = 1;
    else
      take_over(e, &p->motion, &subj, fresh ? NULL : &p->cs, &c);
    if (!e->nomem) {
      if (!e->layout_touched)
        e->layout_touched = fresh || !same_layout(&p->cs, &c);
      p->cs = c;
    } else if (fresh && p != NULL) {
      motion_clear(&p->motion);
      ui_mem_free(p);
      s->pseudo[which] = NULL;
    }
  }
  css_env_unref(env);
}

static int in_motion(const style_node *s) {
  int any = motion_goes_on(&s->motion);
  for (int i = 0; i < STYLE_PSEUDO_COUNT; ++i)
    any |= s->pseudo[i] != NULL && motion_goes_on(&s->pseudo[i]->motion);
  return any;
}

/* Puts s on the list of elements to look at again as time goes by. */
static void note_animated(style_engine *e, style_node *s) {
  if (!in_motion(s) || s->animated)
    return;
  if (e->nanimated == e->animated_cap) {
    size_t cap = e->animated_cap ? e->animated_cap * 2 : 16;
    style_node **v = ui_mem_realloc(e->animated, cap * sizeof *v);
    if (v == NULL) {
      e->nomem = 1;
      return;
    }
    e->animated = v;
    e->animated_cap = cap;
  }
  e->animated[e->nanimated++] = s;
  s->animated = 1;
}

/* Returns 0 when out of memory (the element keeps its old style). */
static int restyle(style_engine *e, style_node *s, const style_node *ps) {
  const style_computed *parent = ps ? &ps->cs : NULL;
  e->nomem = 0;
  update_inline(e, s);
  size_t nmatched = match_rules(e, s->node);
  const css_decl *slot[CSS_PROP_COUNT];
  cascade(e, nmatched, s, 0, slot);
  if (e->nomem)
    return 0;
  css_env *env = e->ncustoms > 0
                     ? css_env_create(ps ? ps->env : NULL, e->customs,
                                      e->ncustoms)
                     : css_env_ref(ps ? ps->env : NULL);
  if (env == NULL && e->ncustoms > 0)
    return 0;
  css_env_unref(s->env);
  s->env = env;

  style_computed c;
  subject subj = {s->node, env, slot, parent, holds_items(parent),
                  s->node == dom_html(e->doc)};
  compute_all(e, s->node, env, slot, parent, subj.item, subj.is_root, &c);
  c.content = NULL; /* only for ::before and ::after */
  if (!e->nomem)
    take_over(e, &s->motion, &subj, s->pass != 0 ? &s->cs : NULL, &c);
  if (e->nomem)
    return 0;
  if (!e->layout_touched)
    e->layout_touched = s->pass == 0 || !same_layout(&s->cs, &c);
  s->cs = c;
  s->pass = e->pass;
  for (int i = 0; i < STYLE_PSEUDO_COUNT && !e->nomem; ++i)
    if (s->pseudo[i] != NULL || (e->flags & CSS_SEL_F_ELEMENT))
      restyle_pseudo(e, s, nmatched, i);
  if (!e->nomem)
    note_animated(e, s);
  return !e->nomem;
}

/* --- the incremental walk ----------------------------------------------- */

/* Finds changed <style> elements along dirty paths. */
static void scan_style_changes(style_engine *e) {
  dom_node *root = dom_root(e->doc);
  for (dom_node *n = root; n != NULL;) {
    unsigned d = dom_dirty(n);
    if (tag_is(n, "style") && (d & (DOM_DIRTY_CHILDREN | DOM_DIRTY_STYLE |
                                    DOM_DIRTY_DESCENDANT)))
      e->doc_sheets_dirty = 1;
    if (d & (DOM_DIRTY_DESCENDANT | DOM_DIRTY_CHILDREN))
      n = dom_next_in_tree(root, n);
    else
      n = dom_next_skip_children(root, n);
  }
}


void style_set_time(style_engine *e, double ms) {
  if (e == NULL)
    return;
  e->time_moved |= !e->has_time || ms != e->now;
  e->has_time = 1;
  e->now = ms;
}

int style_animating(const style_engine *e) {
  return e != NULL && e->nanimated > 0;
}

/* Are the inherited properties of two styles the same? */
static int passes_on_the_same(const style_computed *a,
                              const style_computed *b) {
  for (int p = 0; p < CSS_PROP_COUNT; ++p)
    if (css_prop_inherited((css_prop)p) && !same_prop(a, b, (css_prop)p))
      return 0;
  return 1;
}

/* Only time has passed: restyles the elements in transition, and what is
 * inside those that pass something on. */
static style_status advance(style_engine *e, size_t *count) {
  for (size_t i = 0; i < e->nanimated; ++i) {
    style_node *s = e->animated[i];
    if (s->pass == e->pass)
      continue; /* done with one it is in */
    dom_node *top = s->node, *pn = dom_parent(top);
    style_computed old = s->cs;
    if (!restyle(e, s, dom_type(pn) == DOM_NODE_ELEMENT ? rec(pn) : NULL))
      return STYLE_ERR_NOMEM;
    ++*count;
    if (!e->inherits_oddly && passes_on_the_same(&old, &s->cs) &&
        holds_items(&old) == holds_items(&s->cs))
      continue;
    for (dom_node *n = dom_next_in_tree(top, top); n != NULL;
         n = dom_next_in_tree(top, n)) {
      if (dom_type(n) != DOM_NODE_ELEMENT || rec(n) == NULL)
        continue;
      if (!restyle(e, rec(n), rec(dom_parent(n))))
        return STYLE_ERR_NOMEM;
      ++*count;
    }
  }
  return STYLE_OK;
}

/* Drops the elements whose transitions are over from the list. */
static void prune_animated(style_engine *e) {
  size_t keep = 0;
  for (size_t i = 0; i < e->nanimated; ++i) {
    style_node *s = e->animated[i];
    s->animated = (uint8_t)in_motion(s);
    if (s->animated)
      e->animated[keep++] = s;
  }
  e->nanimated = keep;
}

style_status style_compute(style_engine *e, size_t *restyled) {
  if (restyled != NULL)
    *restyled = 0;
  if (e == NULL)
    return STYLE_ERR_INVALID_ARG;

  scan_style_changes(e);
  if (e->doc_sheets_dirty) {
    if (!collect_doc_sheets(e))
      return STYLE_ERR_NOMEM;
    e->restyle_all = 1;
  }
  if (e->index_dirty) {
    if (!build_index(e))
      return STYLE_ERR_NOMEM;
    e->restyle_all = 1;
  }
  /* values that come and go (shadows in transition) fill the pool */
  if (e->pool.size > e->pool_base * 2 + 4096)
    e->restyle_all = 1;

  if (++e->pass == 0)
    e->pass = 1; /* 0 means "never styled" */
  int all = e->restyle_all;
  /* (if the last full pass was cut short, both pools are in use) */
  if (all && e->old_pool.size == 0) {
    strmap fresh = e->old_pool;
    e->old_pool = e->pool;
    e->pool = fresh;
  }
  int sibling_comb = (e->flags & CSS_SEL_F_SIBLING) != 0;
  int structural = (e->flags & (CSS_SEL_F_STRUCTURAL | CSS_SEL_F_SIBLING)) != 0;
  size_t count = 0;

  dom_node *root = dom_root(e->doc);
  int tick = e->time_moved && e->nanimated > 0;
  int only_time = tick && !all && dom_dirty(root) == 0;
  e->layout_touched = !only_time; /* else find out */
  if (only_time) {
    style_status st = advance(e, &count);
    if (st != STYLE_OK)
      return st;
    e->time_moved = 0;
    prune_animated(e);
    ++e->generation;
    if (e->layout_touched)
      ++e->layout_generation;
    if (restyled != NULL)
      *restyled = count;
    return STYLE_OK;
  }
  for (size_t i = 0; tick && i < e->nanimated; ++i)
    dom_mark_dirty(e->animated[i]->node, DOM_DIRTY_STYLE);
  for (dom_node *n = dom_first_child(root); n != NULL;) {
    if (dom_type(n) != DOM_NODE_ELEMENT) {
      n = dom_next_skip_children(root, n);
      continue;
    }
    unsigned d = dom_dirty(n);
    style_node *s = rec(n);
    dom_node *pn = dom_parent(n);
    const style_node *ps = dom_type(pn) == DOM_NODE_ELEMENT ? rec(pn) : NULL;
    int parent_restyled = ps != NULL && ps->pass == e->pass;
    int self = (d & DOM_DIRTY_STYLE) != 0;
    int need = all || self || s == NULL || s->pass == 0 || parent_restyled ||
               (structural && ps != NULL && (dom_dirty(pn) & DOM_DIRTY_CHILDREN)) ||
               (structural && (d & DOM_DIRTY_CHILDREN)) ||
               /* "+"/"~": an earlier sibling changed itself this pass */
               (sibling_comb && ps != NULL && ps->child_change_pass == e->pass);
    if (need) {
      if (s == NULL && (s = node_get(e, n)) == NULL)
        return STYLE_ERR_NOMEM;
      /* (its children count for :empty + x) */
      s->self_change =
          (uint8_t)(self || s->pass == 0 || (d & DOM_DIRTY_CHILDREN) != 0);
      if (!restyle(e, s, ps))
        return STYLE_ERR_NOMEM;
      if (s->self_change && ps != NULL)
        ((style_node *)ps)->child_change_pass = e->pass;
      ++count;
      n = dom_next_in_tree(root, n);
    } else if (d & (DOM_DIRTY_DESCENDANT | DOM_DIRTY_CHILDREN)) {
      n = dom_next_in_tree(root, n);
    } else {
      n = dom_next_skip_children(root, n);
    }
  }
  if (all) {
    free_map(&e->old_pool); /* and leaves it empty */
    e->pool_base = e->pool.size;
  }
  e->time_moved = 0;
  prune_animated(e);
  e->restyle_all = 0;
  if (count > 0) {
    ++e->generation;
    ++e->layout_generation;
  }
  if (restyled != NULL)
    *restyled = count;
  return STYLE_OK;
}

/* --- queries ------------------------------------------------------------ */

const style_computed *style_get(const style_engine *e, const dom_node *el) {
  if (e == NULL || el == NULL || dom_type(el) != DOM_NODE_ELEMENT)
    return NULL;
  const style_node *s = rec(el);
  return s != NULL && s->pass != 0 ? &s->cs : NULL;
}

const style_computed *style_get_pseudo(const style_engine *e,
                                       const dom_node *el,
                                       style_pseudo which) {
  if (style_get(e, el) == NULL || (unsigned)which >= STYLE_PSEUDO_COUNT)
    return NULL;
  const pseudo_rec *p = rec(el)->pseudo[which];
  return p != NULL ? &p->cs : NULL;
}

void **style_layout_slot(const style_engine *e, const dom_node *el) {
  if (e == NULL || el == NULL || dom_type(el) != DOM_NODE_ELEMENT)
    return NULL;
  style_node *s = rec(el);
  return s != NULL && s->pass != 0 ? &s->layout : NULL;
}

uint32_t style_generation(const style_engine *e) {
  return e != NULL ? e->generation : 0;
}

uint32_t style_layout_generation(const style_engine *e) {
  return e != NULL ? e->layout_generation : 0;
}

const char *style_status_str(style_status status) {
  switch (status) {
  case STYLE_OK:
    return "ok";
  case STYLE_ERR_INVALID_ARG:
    return "invalid argument";
  case STYLE_ERR_NOMEM:
    return "out of memory";
  case STYLE_ERR_NOT_FOUND:
    return "not found";
  }
  return "unknown error";
}

struct style_selector {
  css_arena *arena;
  css_selector_list list;
};

style_status style_selector_parse(const char *selector, style_selector **out) {
  if (out == NULL)
    return STYLE_ERR_INVALID_ARG;
  *out = NULL;
  if (selector == NULL)
    return STYLE_ERR_INVALID_ARG;
  style_selector *s = ui_mem_calloc(1, sizeof *s);
  css_tokens toks;
  if (s == NULL)
    return STYLE_ERR_NOMEM;
  if (!css_tokenize(selector, strlen(selector), &toks)) {
    ui_mem_free(s);
    return STYLE_ERR_NOMEM;
  }
  /* trim whitespace around the list */
  const css_token *b = toks.items, *end = toks.items + toks.count - 1;
  while (b < end && b->type == CSS_TOK_WHITESPACE)
    ++b;
  while (end > b && end[-1].type == CSS_TOK_WHITESPACE)
    --end;
  css_sel_result r = b < end ? css_parse_selectors(b, end, &s->arena, &s->list)
                             : CSS_SEL_INVALID;
  css_tokens_free(&toks);
  for (size_t i = 0; r == CSS_SEL_OK && i < s->list.count; ++i)
    if (s->list.items[i].element)
      r = CSS_SEL_INVALID; /* ::before is no element to find */
  if (r != CSS_SEL_OK) {
    style_selector_free(s);
    return r == CSS_SEL_NOMEM ? STYLE_ERR_NOMEM : STYLE_ERR_INVALID_ARG;
  }
  *out = s;
  return STYLE_OK;
}

void style_selector_free(style_selector *s) {
  if (s == NULL)
    return;
  css_arena_free(&s->arena);
  ui_mem_free(s);
}

static int sel_matches(const style_engine *e, const style_selector *s,
                       const dom_node *el) {
  css_match_ctx ctx = {state_cb, (void *)e, e->focused, NULL};
  for (size_t i = 0; i < s->list.count; ++i)
    if (css_selector_matches(&s->list.items[i], el, &ctx))
      return 1;
  return 0;
}

int style_selector_matches(const style_engine *e, const style_selector *s,
                           const dom_node *el) {
  if (e == NULL || s == NULL || el == NULL ||
      dom_type(el) != DOM_NODE_ELEMENT)
    return 0;
  return sel_matches(e, s, el);
}

style_status style_query(const style_engine *e, const dom_node *root,
                         const char *selector, dom_node **out, size_t cap,
                         size_t *count) {
  if (count != NULL)
    *count = 0;
  if (e == NULL || selector == NULL || count == NULL || (out == NULL && cap))
    return STYLE_ERR_INVALID_ARG;
  style_selector *s = NULL;
  style_status st = style_selector_parse(selector, &s);
  if (st != STYLE_OK)
    return st;
  const dom_node *top = root != NULL ? root : dom_root(e->doc);
  size_t n = 0;
  for (dom_node *el = (dom_node *)top; el != NULL;
       el = dom_next_in_tree(top, el)) {
    if (dom_type(el) == DOM_NODE_ELEMENT && sel_matches(e, s, el)) {
      if (n < cap)
        out[n] = el;
      ++n;
    }
  }
  *count = n;
  style_selector_free(s);
  return STYLE_OK;
}
