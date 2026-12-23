/*
 * css_grid.c - parsing track lists, areas and lines (see css_grid.h).
 *
 * These values can be long and nest brackets, so they are read straight
 * from the tokens instead of through css_props.c's components.
 */
#include "ui_mem.h"
#include "css_grid.h"

#include <string.h>

#define MAX_TRACKS 1000 /* like browsers, more are cut off */
#define MAX_LINE 1000

typedef struct gp {
  const css_token *t, *e;
  css_arena **arena;
  int nomem;
  /* the list being read, from ui_mem until done */
  css_tracks l;
  uint32_t cap, name_cap;
} gp;

static void ws(gp *p) {
  while (p->t < p->e && p->t->type == CSS_TOK_WHITESPACE)
    ++p->t;
}

static int at_end(gp *p) {
  ws(p);
  return p->t >= p->e;
}

static int at(gp *p, css_token_type type) {
  ws(p);
  return p->t < p->e && p->t->type == type;
}

static int take(gp *p, css_token_type type) {
  if (!at(p, type))
    return 0;
  ++p->t;
  return 1;
}

static int take_slash(gp *p) {
  if (!at(p, CSS_TOK_DELIM) || p->t->delim != '/')
    return 0;
  ++p->t;
  return 1;
}

static int is_ident(const css_token *t, const char *lower) {
  return t->type == CSS_TOK_IDENT && css_str_ieq(t->str, t->len, lower);
}

static int take_ident(gp *p, const char *lower) {
  ws(p);
  if (p->t >= p->e || !is_ident(p->t, lower))
    return 0;
  ++p->t;
  return 1;
}

static int take_function(gp *p, const char *lower) {
  if (!at(p, CSS_TOK_FUNCTION) || !css_str_ieq(p->t->str, p->t->len, lower))
    return 0;
  ++p->t;
  return 1;
}

/* An identifier the author made up. */
static int custom_ident(const css_token *t) {
  static const char *const reserved[] = {"auto",    "span",  "inherit",
                                         "initial", "unset", "revert",
                                         "default", NULL};
  if (t->type != CSS_TOK_IDENT)
    return 0;
  for (int i = 0; reserved[i]; ++i)
    if (is_ident(t, reserved[i]))
      return 0;
  return 1;
}

static const char *keep(gp *p, const css_token *t) {
  const char *s = css_arena_strdup(p->arena, t->str, t->len);
  if (s == NULL)
    p->nomem = 1;
  return s;
}

static int grow(gp *p, void **v, uint32_t *cap, uint32_t need, size_t size) {
  if (need <= *cap)
    return 1;
  uint32_t c = *cap ? *cap * 2 : 16;
  void *q = ui_mem_realloc(*v, c * size);
  if (q == NULL) {
    p->nomem = 1;
    return 0;
  }
  *v = q;
  *cap = c;
  return 1;
}

/* --- track lists ----------------------------------------------------------- */

/* "[a b]" before the next track; none is fine. */
static int read_names(gp *p, int in_repeat) {
  while (take(p, CSS_TOK_LBRACKET)) {
    while (!at(p, CSS_TOK_RBRACKET)) {
      if (p->t >= p->e || !custom_ident(p->t))
        return 0;
      if (!grow(p, (void **)&p->l.names, &p->name_cap, p->l.nnames + 1,
                sizeof *p->l.names))
        return 0;
      style_grid_name *n = &p->l.names[p->l.nnames++];
      memset(n, 0, sizeof *n);
      n->name = keep(p, p->t++);
      n->line = p->l.n;
      n->in_repeat = (uint8_t)in_repeat;
    }
    ++p->t;
  }
  return !p->nomem;
}

/* One sizing function. */
static int read_size(gp *p, css_track_size *s, int allow_fr) {
  memset(s, 0, sizeof *s);
  ws(p);
  if (p->t >= p->e)
    return 0;
  const css_token *t = p->t;
  if (t->type == CSS_TOK_IDENT) {
    ++p->t;
    if (is_ident(t, "auto"))
      s->kind = STYLE_TRACK_AUTO;
    else if (is_ident(t, "min-content"))
      s->kind = STYLE_TRACK_MIN_CONTENT;
    else if (is_ident(t, "max-content"))
      s->kind = STYLE_TRACK_MAX_CONTENT;
    else
      return 0;
    return 1;
  }
  if (t->type == CSS_TOK_DIMENSION && css_str_ieq(t->str, t->len, "fr")) {
    if (!allow_fr || t->number < 0)
      return 0;
    ++p->t;
    s->kind = STYLE_TRACK_FR;
    s->size.kind = CSS_V_NUMBER;
    s->size.number = (float)t->number;
    return 1;
  }
  s->kind = STYLE_TRACK_LENGTH;
  if (!css_parse_length_percent(t, &s->size))
    return 0;
  ++p->t;
  return 1;
}

static int read_track(gp *p, css_track *t) {
  memset(t, 0, sizeof *t);
  if (take_function(p, "minmax"))
    return read_size(p, &t->min, 0) && take(p, CSS_TOK_COMMA) &&
           read_size(p, &t->max, 1) && take(p, CSS_TOK_RPAREN);
  if (take_function(p, "fit-content")) {
    t->min.kind = STYLE_TRACK_AUTO;
    t->fit = 1;
    return read_size(p, &t->max, 0) && t->max.kind == STYLE_TRACK_LENGTH &&
           take(p, CSS_TOK_RPAREN);
  }
  if (!read_size(p, &t->max, 1))
    return 0;
  t->min = t->max;
  if (t->max.kind == STYLE_TRACK_FR) /* 1fr is minmax(auto, 1fr) */
    memset(&t->min, 0, sizeof t->min), t->min.kind = STYLE_TRACK_AUTO;
  return 1;
}

static int push_track(gp *p, const css_track *t) {
  if (p->l.n >= MAX_TRACKS)
    return 1;
  if (!grow(p, (void **)&p->l.t, &p->cap, p->l.n + 1, sizeof *p->l.t))
    return 0;
  p->l.t[p->l.n++] = *t;
  return 1;
}

/* repeat(N | auto-fill | auto-fit, tracks), past "repeat(". */
static int read_repeat(gp *p) {
  int count = 0, automatic = 0;
  if (take_ident(p, "auto-fill")) {
    automatic = 1;
  } else if (take_ident(p, "auto-fit")) {
    automatic = 1;
    p->l.rep_fit = 1;
  } else {
    if (!at(p, CSS_TOK_NUMBER) || !p->t->is_integer || p->t->number < 1)
      return 0;
    count = p->t->number > MAX_TRACKS ? MAX_TRACKS : (int)p->t->number;
    ++p->t;
  }
  if (!take(p, CSS_TOK_COMMA) || (automatic && p->l.rep_end > 0))
    return 0;
  const css_token *body = p->t;
  if (automatic)
    p->l.rep_begin = p->l.n;
  for (int i = 0; i < (automatic ? 1 : count); ++i) {
    p->t = body;
    int any = 0;
    for (;;) {
      if (!read_names(p, automatic))
        return 0;
      if (at(p, CSS_TOK_RPAREN))
        break;
      css_track t;
      if (!read_track(p, &t) || !push_track(p, &t))
        return 0;
      any = 1;
    }
    if (!any)
      return 0;
  }
  if (automatic) {
    if (p->l.n == p->l.rep_begin)
      return 0; /* no room for even one: MAX_TRACKS came before */
    p->l.rep_end = p->l.n;
  }
  ++p->t;
  return 1;
}

static int fixed_track(const css_track *t) {
  return !t->fit && (t->min.kind == STYLE_TRACK_LENGTH ||
                     t->max.kind == STYLE_TRACK_LENGTH);
}

/* Moves the list read so far into the arena as a value. */
static int finish_tracks(gp *p, css_value *v) {
  css_tracks *l = css_arena_alloc(p->arena, sizeof *l);
  size_t tb = p->l.n * sizeof *l->t, nb = p->l.nnames * sizeof *l->names;
  if (l != NULL) {
    *l = p->l;
    l->t = css_arena_alloc(p->arena, tb ? tb : 1);
    l->names = css_arena_alloc(p->arena, nb ? nb : 1);
  }
  if (l == NULL || l->t == NULL || l->names == NULL) {
    p->nomem = 1;
    return 0;
  }
  if (tb)
    memcpy(l->t, p->l.t, tb);
  if (nb)
    memcpy(l->names, p->l.names, nb);
  memset(v, 0, sizeof *v);
  v->kind = CSS_V_TRACKS;
  v->tracks = l;
  return 1;
}

static void reset_list(gp *p) {
  ui_mem_free(p->l.t);
  ui_mem_free(p->l.names);
  memset(&p->l, 0, sizeof p->l);
  p->cap = p->name_cap = 0;
}

static css_value keyword(uint16_t ident) {
  css_value v;
  memset(&v, 0, sizeof v);
  v.kind = CSS_V_KEYWORD;
  v.ident = ident;
  return v;
}

/* A track list up to the end or a '/'. `template`: names, repeat() and
 * none are allowed. */
static int read_tracks(gp *p, int template, css_value *v) {
  reset_list(p);
  if (template && take_ident(p, "none")) {
    *v = keyword(CSS_KW_NONE);
    return 1;
  }
  int all_fixed = 1;
  for (;;) {
    if (template && !read_names(p, 0))
      return 0;
    if (at_end(p) || (at(p, CSS_TOK_DELIM) && p->t->delim == '/'))
      break;
    if (template && take_function(p, "repeat")) {
      if (!read_repeat(p))
        return 0;
      continue;
    }
    css_track t;
    if (!read_track(p, &t) || !push_track(p, &t))
      return 0;
  }
  if (p->l.n == 0)
    return 0;
  /* how many copies fit must be known before any content is measured */
  for (uint32_t i = 0; i < p->l.n; ++i)
    all_fixed &= fixed_track(&p->l.t[i]);
  if (p->l.rep_end > 0 && !all_fixed)
    return 0;
  return finish_tracks(p, v);
}

/* --- areas ------------------------------------------------------------------ */

typedef struct area_buf {
  style_grid_area a[256];
  uint32_t n, rows, cols;
} area_buf;

static int cell_char(char c) {
  return c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f';
}

/* One row of names: "head head side". Each area must stay a rectangle. */
static int add_area_row(gp *p, area_buf *b, const css_token *t) {
  uint32_t col = 0;
  for (size_t i = 0; i < t->len;) {
    if (!cell_char(t->str[i])) {
      ++i;
      continue;
    }
    size_t from = i;
    int dots = t->str[i] == '.';
    while (i < t->len && cell_char(t->str[i]) && (t->str[i] == '.') == dots)
      ++i;
    if (col >= MAX_LINE)
      return 0;
    uint32_t c = col++;
    if (dots)
      continue;
    style_grid_area *a = NULL;
    for (uint32_t k = 0; k < b->n && a == NULL; ++k)
      if (strlen(b->a[k].name) == i - from &&
          memcmp(b->a[k].name, t->str + from, i - from) == 0)
        a = &b->a[k];
    if (a == NULL) {
      if (b->n == sizeof b->a / sizeof b->a[0])
        return 0;
      a = &b->a[b->n++];
      memset(a, 0, sizeof *a);
      a->name = css_arena_strdup(p->arena, t->str + from, i - from);
      if (a->name == NULL) {
        p->nomem = 1;
        return 0;
      }
      a->row = b->rows;
      a->row_end = b->rows + 1;
      a->col = c;
      a->col_end = c + 1;
    } else if (a->row == b->rows) { /* the first row makes it wider */
      if (c != a->col_end)
        return 0;
      ++a->col_end;
    } else if (a->row_end == b->rows && c == a->col) {
      ++a->row_end; /* another row begins: it must match all of it */
    } else if (a->row_end != b->rows + 1 || c <= a->col || c >= a->col_end) {
      return 0;
    }
  }
  if (col == 0 || (b->rows > 0 && col != b->cols))
    return 0;
  b->cols = col;
  ++b->rows;
  return b->rows <= MAX_LINE;
}

/* Every row of an area covers its whole width. */
static int areas_whole(const area_buf *b, const css_token *const *rows) {
  for (uint32_t k = 0; k < b->n; ++k) {
    const style_grid_area *a = &b->a[k];
    size_t len = strlen(a->name);
    uint32_t cells = 0;
    for (uint32_t r = a->row; r < a->row_end; ++r) {
      const css_token *t = rows[r];
      for (size_t i = 0; i < t->len;) {
        size_t from = i;
        if (!cell_char(t->str[i])) {
          ++i;
          continue;
        }
        int dots = t->str[i] == '.';
        while (i < t->len && cell_char(t->str[i]) &&
               (t->str[i] == '.') == dots)
          ++i;
        cells += i - from == len && memcmp(t->str + from, a->name, len) == 0;
      }
    }
    if (cells != (a->row_end - a->row) * (a->col_end - a->col))
      return 0;
  }
  return 1;
}

static int finish_areas(gp *p, const area_buf *b, css_value *v) {
  style_grid_areas *out = css_arena_alloc(p->arena, sizeof *out);
  style_grid_area *a =
      css_arena_alloc(p->arena, (b->n ? b->n : 1) * sizeof *a);
  if (out == NULL || a == NULL) {
    p->nomem = 1;
    return 0;
  }
  memset(out, 0, sizeof *out);
  memcpy(a, b->a, b->n * sizeof *a);
  out->areas = a;
  out->n = b->n;
  out->rows = b->rows;
  out->cols = b->cols;
  memset(v, 0, sizeof *v);
  v->kind = CSS_V_AREAS;
  v->areas = out;
  return 1;
}

#define MAX_AREA_ROWS 128

static int read_areas(gp *p, css_value *v) {
  if (take_ident(p, "none")) {
    *v = keyword(CSS_KW_NONE);
    return 1;
  }
  area_buf b;
  const css_token *rows[MAX_AREA_ROWS];
  b.n = b.rows = b.cols = 0;
  while (at(p, CSS_TOK_STRING)) {
    if (b.rows == MAX_AREA_ROWS)
      return 0;
    rows[b.rows] = p->t;
    if (!add_area_row(p, &b, p->t++))
      return 0;
  }
  return b.rows > 0 && areas_whole(&b, rows) && finish_areas(p, &b, v);
}

/* --- lines ------------------------------------------------------------------- */

/* auto | <name> | [<integer> && <name>?] | [span && [<integer> || <name>]] */
static int read_line(gp *p, css_value *v) {
  if (take_ident(p, "auto")) {
    *v = keyword(CSS_KW_AUTO);
    return 1;
  }
  style_grid_line *l = css_arena_alloc(p->arena, sizeof *l);
  if (l == NULL) {
    p->nomem = 1;
    return 0;
  }
  memset(l, 0, sizeof *l);
  int have_n = 0;
  for (;;) {
    ws(p);
    if (p->t >= p->e)
      break;
    const css_token *t = p->t;
    if (t->type == CSS_TOK_NUMBER && !have_n &&
        (t->is_integer || t->calc) && t->number != 0) {
      double n = t->number;
      l->number = n > MAX_LINE    ? MAX_LINE
                  : n < -MAX_LINE ? -MAX_LINE
                                  : (int)(n < 0 ? n - 0.5 : n + 0.5);
      if (l->number == 0)
        return 0; /* there is no line 0 */
      have_n = 1;
    } else if (is_ident(t, "span") && !l->span) {
      l->span = 1;
    } else if (custom_ident(t) && l->name == NULL) {
      if ((l->name = keep(p, t)) == NULL)
        return 0;
    } else {
      break;
    }
    ++p->t;
  }
  if (!have_n && l->name == NULL)
    return 0; /* nothing, or "span" alone */
  if (l->span && l->number < 0)
    return 0;
  if (l->span && !have_n)
    l->number = 1;
  memset(v, 0, sizeof *v);
  v->kind = CSS_V_LINE;
  v->line = l;
  return 1;
}

/* A line left out: the same name if the one it mirrors is just a name. */
static css_value mirror(const css_value *v) {
  if (v->kind == CSS_V_LINE && v->line->name != NULL && !v->line->span &&
      v->line->number == 0)
    return *v;
  return keyword(CSS_KW_AUTO);
}

/* --- auto-flow ----------------------------------------------------------------- */

/* [row | column] || dense */
static int read_flow(gp *p, css_value *v) {
  int dir = 0, dense = 0, column = 0;
  for (;;) {
    if (!dir && take_ident(p, "row"))
      dir = 1;
    else if (!dir && take_ident(p, "column"))
      dir = column = 1;
    else if (!dense && take_ident(p, "dense"))
      dense = 1;
    else
      break;
  }
  if (!dir && !dense)
    return 0;
  *v = keyword((uint16_t)((column ? STYLE_GRID_FLOW_COLUMN : 0) |
                          (dense ? STYLE_GRID_FLOW_DENSE : 0)));
  return 1;
}

/* --- entry points ---------------------------------------------------------------- */

int css_grid_prop(css_prop prop) {
  return prop >= CSS_PROP_GRID_TEMPLATE_ROWS &&
         prop <= CSS_PROP_GRID_COLUMN_END;
}

static css_grid_result done(gp *p, int ok) {
  reset_list(p);
  return p->nomem                 ? CSS_GRID_NOMEM
         : ok && at_end(p) ? CSS_GRID_OK
                                  : CSS_GRID_INVALID;
}

css_grid_result css_grid_parse(css_prop prop, const css_token *b,
                               const css_token *e, css_value *v,
                               css_arena **arena) {
  gp p;
  memset(&p, 0, sizeof p);
  p.t = b;
  p.e = e;
  p.arena = arena;
  switch (prop) {
  case CSS_PROP_GRID_TEMPLATE_ROWS:
  case CSS_PROP_GRID_TEMPLATE_COLUMNS:
    return done(&p, read_tracks(&p, 1, v));
  case CSS_PROP_GRID_AUTO_ROWS:
  case CSS_PROP_GRID_AUTO_COLUMNS:
    return done(&p, read_tracks(&p, 0, v));
  case CSS_PROP_GRID_TEMPLATE_AREAS:
    return done(&p, read_areas(&p, v));
  case CSS_PROP_GRID_AUTO_FLOW:
    return done(&p, read_flow(&p, v));
  default:
    return done(&p, read_line(&p, v));
  }
}

/* [names? string size? names?]+ [/ columns]? */
static int read_area_template(gp *p, css_value v[6]) {
  area_buf b;
  const css_token *rows[MAX_AREA_ROWS];
  b.n = b.rows = b.cols = 0;
  reset_list(p);
  for (;;) {
    if (!read_names(p, 0))
      return 0;
    if (!at(p, CSS_TOK_STRING))
      break;
    if (b.rows == MAX_AREA_ROWS)
      return 0;
    rows[b.rows] = p->t;
    if (!add_area_row(p, &b, p->t++))
      return 0;
    css_track t;
    memset(&t, 0, sizeof t);
    t.min.kind = t.max.kind = STYLE_TRACK_AUTO;
    if (!at_end(p) && !at(p, CSS_TOK_STRING) && !at(p, CSS_TOK_LBRACKET) &&
        p->t->type != CSS_TOK_DELIM && !read_track(p, &t))
      return 0;
    if (!push_track(p, &t))
      return 0;
  }
  if (b.rows == 0 || !areas_whole(&b, rows) || !finish_areas(p, &b, &v[2]) ||
      !finish_tracks(p, &v[0]))
    return 0;
  v[1] = keyword(CSS_KW_NONE);
  return !take_slash(p) || read_tracks(p, 1, &v[1]);
}

static int has_string(const gp *p) {
  for (const css_token *t = p->t; t < p->e; ++t)
    if (t->type == CSS_TOK_STRING)
      return 1;
  return 0;
}

static int read_template(gp *p, css_value v[6]) {
  v[0] = v[1] = v[2] = keyword(CSS_KW_NONE);
  const css_token *start = p->t;
  if (take_ident(p, "none") && at_end(p))
    return 1;
  p->t = start;
  if (has_string(p))
    return read_area_template(p, v);
  return read_tracks(p, 1, &v[0]) && take_slash(p) && read_tracks(p, 1, &v[1]);
}

/* auto-flow && dense?, then the sizes of the tracks it makes. */
static int read_auto_flow(gp *p, int column, css_value *flow,
                          css_value *sizes) {
  int dense = take_ident(p, "dense");
  if (!take_ident(p, "auto-flow"))
    return 0;
  dense |= take_ident(p, "dense");
  *flow = keyword((uint16_t)((column ? STYLE_GRID_FLOW_COLUMN : 0) |
                             (dense ? STYLE_GRID_FLOW_DENSE : 0)));
  if (!at_end(p) && !(p->t->type == CSS_TOK_DELIM && p->t->delim == '/'))
    return read_tracks(p, 0, sizes);
  return 1;
}

css_grid_result css_grid_expand(css_grid_shorthand sh, const css_token *b,
                                const css_token *e, css_value v[6],
                                css_arena **arena) {
  gp p;
  memset(&p, 0, sizeof p);
  p.t = b;
  p.e = e;
  p.arena = arena;
  switch (sh) {
  case CSS_GRID_LINES2:
    if (!read_line(&p, &v[0]))
      return done(&p, 0);
    v[1] = mirror(&v[0]);
    return done(&p, !take_slash(&p) || read_line(&p, &v[1]));
  case CSS_GRID_AREA: {
    int n = 0;
    do {
      if (n == 4 || !read_line(&p, &v[n]))
        return done(&p, 0);
      ++n;
    } while (take_slash(&p));
    if (n < 2)
      v[1] = mirror(&v[0]);
    if (n < 3)
      v[2] = mirror(&v[0]);
    if (n < 4)
      v[3] = mirror(&v[1]);
    return done(&p, 1);
  }
  case CSS_GRID_TEMPLATE:
    return done(&p, read_template(&p, v));
  case CSS_GRID_ALL:
    break;
  }
  v[0] = v[1] = v[2] = keyword(CSS_KW_NONE);
  v[3] = v[4] = keyword(CSS_KW_AUTO);
  v[5] = keyword(0);
  /* rows / auto-flow ... | auto-flow ... / columns | <grid-template> */
  const css_token *slash = NULL;
  int depth = 0;
  for (const css_token *t = b; t < e && slash == NULL; ++t) {
    depth += t->type == CSS_TOK_FUNCTION || t->type == CSS_TOK_LPAREN;
    depth -= t->type == CSS_TOK_RPAREN;
    if (depth == 0 && t->type == CSS_TOK_DELIM && t->delim == '/')
      slash = t;
  }
  int before = 0, after = 0;
  for (const css_token *t = b; slash != NULL && t < e; ++t)
    if (is_ident(t, "auto-flow"))
      *(t < slash ? &before : &after) = 1;
  if (before)
    return done(&p, read_auto_flow(&p, 0, &v[5], &v[3]) && take_slash(&p) &&
                        read_tracks(&p, 1, &v[1]));
  if (after)
    return done(&p, read_tracks(&p, 1, &v[0]) && take_slash(&p) &&
                        read_auto_flow(&p, 1, &v[5], &v[4]));
  return done(&p, read_template(&p, v));
}
