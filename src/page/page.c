/*
 * page.c - files, reloading and bindings of a page.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "ui_mem.h"
#include "page.h"

#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct sheet {
  char *path; /* relative to the folder, as written */
  int id;     /* in the style engine */
} sheet;

typedef struct binding {
  char *selector;
  page_bind_fn fn;
  void *userdata;
} binding;

/* One generation of the page: replaced as a whole by an HTML reload. */
typedef struct gen {
  dom_document *doc;
  style_engine *styles;
  layout_engine *layout;
  sheet *links;
  size_t nlinks;
  int *extra_ids; /* one per page->extras entry */
} gen;

struct page {
  char *folder;    /* UTF-8, no trailing separator */
  char *html_name; /* relative to the folder */
  page_log_fn log;
  void *log_userdata;
  layout_text_measurer measurer;
  int has_measurer;
  layout_replaced_handler replaced;
  int has_replaced;
  int force_layout;
  page_reload_fn on_reload;
  void *reload_userdata;
  gen g;
  char **extras;
  size_t nextras;
  binding *binds;
  size_t nbinds;
  float vw, vh;
};

/* --- helpers ------------------------------------------------------------ */

static char *dup_n(const char *s, size_t n) {
  char *d = ui_mem_malloc(n + 1);
  if (d != NULL) {
    memcpy(d, s, n);
    d[n] = '\0';
  }
  return d;
}

static char *dup(const char *s) { return dup_n(s, strlen(s)); }

static void say(const page *p, const char *file, unsigned line, unsigned col,
                const char *msg) {
  if (p->log != NULL)
    p->log(file, line, col, msg, p->log_userdata);
  else
    fprintf(stderr, "%s:%u:%u: %s\n", file, line, col, msg);
}

/* Normalizes a relative path for comparison: '/' separators, no "./"
 * prefixes, lower-case ASCII (Windows file names ignore case). */
static void norm(const char *in, char *out, size_t cap) {
  size_t o = 0;
  while (in[0] == '.' && (in[1] == '/' || in[1] == '\\'))
    in += 2;
  for (; *in && o + 1 < cap; ++in) {
    char c = *in == '\\' ? '/' : *in;
    if (c >= 'A' && c <= 'Z')
      c = (char)(c - 'A' + 'a');
    out[o++] = c;
  }
  out[o] = '\0';
}

static int same_path(const char *a, const char *b) {
  char x[MAX_PATH * 3], y[MAX_PATH * 3];
  norm(a, x, sizeof x);
  norm(b, y, sizeof y);
  return strcmp(x, y) == 0;
}

/* Reads a file whole; retries briefly because an editor may still hold
 * it while saving. */
static char *read_file(const page *p, const char *rel, size_t *len) {
  char path[MAX_PATH * 3];
  snprintf(path, sizeof path, "%s/%s", p->folder, rel);
  wchar_t wpath[MAX_PATH * 2];
  if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath,
                          (int)(sizeof wpath / sizeof wpath[0])) <= 0)
    return NULL;
  for (int attempt = 0; attempt < 10; ++attempt) {
    if (attempt > 0)
      Sleep(10);
    HANDLE h = CreateFileW(wpath, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE |
                               FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
      DWORD e = GetLastError();
      if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
        return NULL;
      continue; /* sharing violation and the like: try again */
    }
    LARGE_INTEGER size;
    char *buf = NULL;
    DWORD got = 0;
    if (GetFileSizeEx(h, &size) && size.QuadPart < 256 * 1024 * 1024 &&
        (buf = ui_mem_malloc((size_t)size.QuadPart + 1)) != NULL &&
        ReadFile(h, buf, (DWORD)size.QuadPart, &got, NULL) &&
        got == (DWORD)size.QuadPart) {
      CloseHandle(h);
      buf[got] = '\0';
      *len = got;
      return buf;
    }
    ui_mem_free(buf);
    CloseHandle(h);
  }
  return NULL;
}

static void cant_read(const page *p, const char *rel) {
  say(p, rel, 0, 0, "cannot read the file; keeping the previous version");
}

static void on_style_log(const char *where, unsigned line, unsigned col,
                         const char *msg, void *ud) {
  page *p = ud;
  say(p, where, line, col, msg);
}

/* --- generations -------------------------------------------------------- */

static void gen_free(gen *g) {
  layout_destroy(g->layout);
  style_engine_destroy(g->styles);
  dom_destroy(g->doc);
  for (size_t i = 0; i < g->nlinks; ++i)
    ui_mem_free(g->links[i].path);
  ui_mem_free(g->links);
  ui_mem_free(g->extra_ids);
  memset(g, 0, sizeof *g);
}

static int has_token(const char *s, size_t len, const char *word) {
  size_t wl = strlen(word);
  for (size_t i = 0; i < len;) {
    while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n'))
      ++i;
    size_t b = i;
    while (i < len && s[i] != ' ' && s[i] != '\t' && s[i] != '\n')
      ++i;
    if (i - b == wl && _strnicmp(s + b, word, wl) == 0)
      return 1;
  }
  return 0;
}

/* Adds a sheet file to the generation's style engine; -1 if unreadable. */
static int load_sheet(page *p, gen *g, const char *rel) {
  size_t len = 0;
  char *css = read_file(p, rel, &len);
  if (css == NULL) {
    cant_read(p, rel);
    return -1;
  }
  int id = -1;
  style_status st = style_add_sheet(g->styles, rel, css, len, &id);
  ui_mem_free(css);
  return st == STYLE_OK ? id : -1;
}

/* Builds a generation from the HTML text. */
static page_status gen_build(page *p, gen *g, const char *html, size_t len) {
  memset(g, 0, sizeof *g);
  if (dom_parse(html, len, &g->doc) != DOM_OK ||
      style_engine_create(g->doc, &g->styles) != STYLE_OK ||
      layout_create(g->doc, g->styles, &g->layout) != LAYOUT_OK)
    goto nomem;
  style_set_log(g->styles, on_style_log, p);
  if (p->has_measurer)
    layout_set_measurer(g->layout, &p->measurer);
  if (p->has_replaced)
    layout_set_replaced(g->layout, &p->replaced);

  /* <link rel=stylesheet href=...> in document order */
  dom_node *root = dom_root(g->doc);
  for (dom_node *n = root; n != NULL; n = dom_next_in_tree(root, n)) {
    size_t tl = 0, rl = 0, hl = 0;
    const char *tag = dom_type(n) == DOM_NODE_ELEMENT ? dom_tag(n, &tl) : NULL;
    if (tag == NULL || tl != 4 || _strnicmp(tag, "link", 4) != 0)
      continue;
    const char *rel = dom_attr(n, "rel", &rl);
    const char *href = dom_attr(n, "href", &hl);
    if (rel == NULL || href == NULL || hl == 0 ||
        !has_token(rel, rl, "stylesheet") || has_token(rel, rl, "alternate"))
      continue;
    if (memchr(href, ':', hl) != NULL) {
      say(p, p->html_name, 0, 0, "only local stylesheets are loaded");
      continue;
    }
    sheet *v = ui_mem_realloc(g->links, (g->nlinks + 1) * sizeof *v);
    if (v == NULL)
      goto nomem;
    g->links = v;
    sheet *s = &g->links[g->nlinks];
    s->path = dup_n(href, hl);
    if (s->path == NULL)
      goto nomem;
    ++g->nlinks;
    s->id = load_sheet(p, g, s->path);
  }
  if (p->nextras > 0) {
    g->extra_ids = ui_mem_malloc(p->nextras * sizeof *g->extra_ids);
    if (g->extra_ids == NULL)
      goto nomem;
    for (size_t i = 0; i < p->nextras; ++i)
      g->extra_ids[i] = load_sheet(p, g, p->extras[i]);
  }
  style_set_viewport(g->styles, p->vw, p->vh);
  return PAGE_OK;
nomem:
  gen_free(g);
  return PAGE_ERR_NOMEM;
}

static void run_binding(page *p, const binding *b) {
  size_t n = 0;
  if (style_query(p->g.styles, NULL, b->selector, NULL, 0, &n) != STYLE_OK ||
      n == 0)
    return;
  dom_node **els = ui_mem_malloc(n * sizeof *els);
  if (els == NULL)
    return;
  if (style_query(p->g.styles, NULL, b->selector, els, n, &n) == STYLE_OK)
    for (size_t i = 0; i < n; ++i)
      b->fn(p, els[i], b->userdata);
  ui_mem_free(els);
}

/* Interaction states of elements with an id, onto the new document. */
static void carry_states(const gen *from, gen *to) {
  dom_node *root = dom_root(from->doc);
  for (dom_node *n = root; n != NULL; n = dom_next_in_tree(root, n)) {
    if (dom_type(n) != DOM_NODE_ELEMENT)
      continue;
    unsigned st = style_state(from->styles, n);
    size_t len;
    const char *id = dom_attr(n, "id", &len);
    if (st == 0 || id == NULL || len == 0 || len >= 256)
      continue;
    char key[256];
    memcpy(key, id, len);
    key[len] = '\0';
    dom_node *m = dom_get_by_id(to->doc, key);
    if (m != NULL)
      style_set_state(to->styles, m, st);
  }
}

static int reload_html(page *p) {
  size_t len = 0;
  char *html = read_file(p, p->html_name, &len);
  if (html == NULL) {
    cant_read(p, p->html_name);
    return 0;
  }
  gen g;
  page_status st = gen_build(p, &g, html, len);
  ui_mem_free(html);
  if (st != PAGE_OK) {
    say(p, p->html_name, 0, 0, "out of memory; keeping the previous page");
    return 0;
  }
  carry_states(&p->g, &g);
  gen_free(&p->g);
  p->g = g;
  if (p->on_reload != NULL)
    p->on_reload(p, p->reload_userdata);
  for (size_t i = 0; i < p->nbinds; ++i)
    run_binding(p, &p->binds[i]);
  return 1;
}

static int reload_sheet(page *p, const char *rel, int id) {
  size_t len = 0;
  char *css = read_file(p, rel, &len);
  if (css == NULL) {
    cant_read(p, rel);
    return 0;
  }
  style_status st = id >= 0 ? style_replace_sheet(p->g.styles, id, css, len)
                            : STYLE_ERR_NOT_FOUND;
  ui_mem_free(css);
  return st == STYLE_OK;
}

/* --- API ---------------------------------------------------------------- */

page_status page_open(const char *html_path, const page_options *o,
                      page **out) {
  if (out != NULL)
    *out = NULL;
  if (html_path == NULL || out == NULL || html_path[0] == '\0')
    return PAGE_ERR_INVALID_ARG;
  page *p = ui_mem_calloc(1, sizeof *p);
  if (p == NULL)
    return PAGE_ERR_NOMEM;
  if (o != NULL) {
    p->log = o->log;
    p->log_userdata = o->log_userdata;
    p->on_reload = o->on_reload;
    p->reload_userdata = o->reload_userdata;
    if (o->measurer != NULL) {
      p->measurer = *o->measurer;
      p->has_measurer = 1;
    }
    if (o->replaced != NULL) {
      p->replaced = *o->replaced;
      p->has_replaced = 1;
    }
  }
  p->vw = 800;
  p->vh = 600;
  /* split into folder and file name */
  const char *slash = NULL;
  for (const char *c = html_path; *c; ++c)
    if (*c == '/' || *c == '\\')
      slash = c;
  p->folder = slash ? dup_n(html_path, (size_t)(slash - html_path)) : dup(".");
  p->html_name = dup(slash ? slash + 1 : html_path);
  if (p->folder == NULL || p->html_name == NULL) {
    page_close(p);
    return PAGE_ERR_NOMEM;
  }
  size_t len = 0;
  char *html = read_file(p, p->html_name, &len);
  if (html == NULL) {
    page_close(p);
    return PAGE_ERR_IO;
  }
  page_status st = gen_build(p, &p->g, html, len);
  ui_mem_free(html);
  if (st != PAGE_OK) {
    page_close(p);
    return st;
  }
  *out = p;
  return PAGE_OK;
}

void page_close(page *p) {
  if (p == NULL)
    return;
  gen_free(&p->g);
  for (size_t i = 0; i < p->nextras; ++i)
    ui_mem_free(p->extras[i]);
  ui_mem_free(p->extras);
  for (size_t i = 0; i < p->nbinds; ++i)
    ui_mem_free(p->binds[i].selector);
  ui_mem_free(p->binds);
  ui_mem_free(p->folder);
  ui_mem_free(p->html_name);
  ui_mem_free(p);
}

dom_document *page_document(const page *p) { return p ? p->g.doc : NULL; }
style_engine *page_styles(const page *p) { return p ? p->g.styles : NULL; }
layout_engine *page_layout(const page *p) { return p ? p->g.layout : NULL; }
const char *page_folder(const page *p) { return p ? p->folder : NULL; }

page_status page_add_stylesheet(page *p, const char *path) {
  if (p == NULL || path == NULL || path[0] == '\0')
    return PAGE_ERR_INVALID_ARG;
  char **v = ui_mem_realloc(p->extras, (p->nextras + 1) * sizeof *v);
  if (v == NULL)
    return PAGE_ERR_NOMEM;
  p->extras = v;
  int *ids = ui_mem_realloc(p->g.extra_ids, (p->nextras + 1) * sizeof *ids);
  if (ids == NULL)
    return PAGE_ERR_NOMEM;
  p->g.extra_ids = ids;
  char *copy = dup(path);
  if (copy == NULL)
    return PAGE_ERR_NOMEM;
  int id = load_sheet(p, &p->g, copy);
  if (id < 0) {
    ui_mem_free(copy);
    return PAGE_ERR_IO;
  }
  p->extras[p->nextras] = copy;
  p->g.extra_ids[p->nextras] = id;
  ++p->nextras;
  return PAGE_OK;
}

page_status page_bind(page *p, const char *selector, page_bind_fn fn,
                      void *userdata) {
  if (p == NULL || selector == NULL || fn == NULL)
    return PAGE_ERR_INVALID_ARG;
  size_t n = 0;
  style_status qs = style_query(p->g.styles, NULL, selector, NULL, 0, &n);
  if (qs != STYLE_OK)
    return qs == STYLE_ERR_NOMEM ? PAGE_ERR_NOMEM : PAGE_ERR_INVALID_ARG;
  binding *v = ui_mem_realloc(p->binds, (p->nbinds + 1) * sizeof *v);
  if (v == NULL)
    return PAGE_ERR_NOMEM;
  p->binds = v;
  binding *b = &p->binds[p->nbinds];
  b->selector = dup(selector);
  if (b->selector == NULL)
    return PAGE_ERR_NOMEM;
  b->fn = fn;
  b->userdata = userdata;
  ++p->nbinds;
  run_binding(p, b);
  return PAGE_OK;
}

unsigned page_file_changed(page *p, const char *path) {
  if (p == NULL || path == NULL)
    return 0;
  if (strcmp(path, "*") == 0 || same_path(path, p->html_name))
    return reload_html(p) ? PAGE_RELOAD_HTML : 0;
  unsigned done = 0;
  for (size_t i = 0; i < p->g.nlinks; ++i)
    if (same_path(path, p->g.links[i].path)) {
      sheet *s = &p->g.links[i];
      if (s->id < 0) { /* was unreadable: add it now */
        s->id = load_sheet(p, &p->g, s->path);
        done |= s->id >= 0 ? PAGE_RELOAD_CSS : 0;
      } else if (reload_sheet(p, s->path, s->id)) {
        done |= PAGE_RELOAD_CSS;
      }
    }
  for (size_t i = 0; i < p->nextras; ++i)
    if (same_path(path, p->extras[i])) {
      int *id = &p->g.extra_ids[i];
      if (*id < 0) {
        *id = load_sheet(p, &p->g, p->extras[i]);
        done |= *id >= 0 ? PAGE_RELOAD_CSS : 0;
      } else if (reload_sheet(p, p->extras[i], *id)) {
        done |= PAGE_RELOAD_CSS;
      }
    }
  return done;
}

void page_invalidate_layout(page *p) {
  if (p != NULL)
    p->force_layout = 1;
}

page_status page_update(page *p, float w, float h, int *changed) {
  if (changed != NULL)
    *changed = 0;
  if (p == NULL)
    return PAGE_ERR_INVALID_ARG;
  p->vw = w;
  p->vh = h;
  style_set_viewport(p->g.styles, w, h);
  style_status ss = style_compute(p->g.styles, NULL);
  if (ss != STYLE_OK)
    return ss == STYLE_ERR_NOMEM ? PAGE_ERR_NOMEM : PAGE_ERR_INVALID_ARG;
  layout_status ls = layout_run(p->g.layout, w, h, p->force_layout, changed);
  if (ls == LAYOUT_OK)
    p->force_layout = 0;
  dom_clear_dirty_subtree(dom_root(p->g.doc));
  return ls == LAYOUT_OK ? PAGE_OK
         : ls == LAYOUT_ERR_NOMEM ? PAGE_ERR_NOMEM
                                  : PAGE_ERR_INVALID_ARG;
}

const char *page_status_str(page_status s) {
  switch (s) {
  case PAGE_OK:
    return "ok";
  case PAGE_ERR_INVALID_ARG:
    return "invalid argument";
  case PAGE_ERR_NOMEM:
    return "out of memory";
  case PAGE_ERR_IO:
    return "I/O error";
  }
  return "unknown status";
}
