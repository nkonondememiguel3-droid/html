/*
 * bind_internal.h - what bind.c (the page's attributes), bind_names.c (the
 * names in them) and html_api.c (the functions of html.h) share.
 */
#ifndef BIND_INTERNAL_H
#define BIND_INTERNAL_H

#include "bind.h"
#include "ui_internal.h"
#include "ui_os.h"

/* window.idle: the pointer has not moved for this long. */
#define BIND_IDLE_MS 2000

/* --- names and values ------------------------------------------------------- */

typedef enum ref_kind {
  REF_NONE,
  REF_FIELD, /* of HTML_STATE */
  REF_CELL,  /* a field of the list item it is in */
  REF_COUNT, /* tracks.count */
  REF_ROW,   /* tracks.row: the item's number, from 1 */
  REF_VAR,   /* a value that only the page has */
  REF_MEDIA, /* player.time */
  REF_WINDOW /* window.fullscreen */
} ref_kind;

/* What a name in the page stands for. */
typedef struct ref {
  ref_kind kind;
  const html_table *table;
  const html_field *field;
  int index;    /* REF_VAR: which; REF_MEDIA and REF_WINDOW: property */
  char id[64];  /* REF_MEDIA: the element's */
} ref;

typedef struct datum {
  char type; /* i, f: numbers; s: text; 0: nothing yet (then the page keeps
                what is written in it) */
  long long i;
  double f;
  const char *s; /* good until the data changes */
} datum;

typedef struct var {
  char *name, *text;
} var;

/* --- the page --------------------------------------------------------------- */

typedef enum bind_kind {
  B_TEXT,
  B_SHOW,
  B_HIDE,
  B_CLASS,
  B_ATTR,
  B_CSS_VAR,
  B_VALUE,
  B_MEDIA /* volume, speed or muted of an <audio> or <video> */
} bind_kind;

typedef enum bind_as { AS_PLAIN, AS_CLOCK, AS_PERCENT, AS_SIZE, AS_FIXED } bind_as;

typedef struct bind {
  dom_node *el; /* NULL: freed */
  bind_kind kind;
  bind_as as;
  int digits;   /* AS_FIXED */
  char *target; /* class, attribute or variable; or the sample text */
  char *equals; /* B_SHOW, B_HIDE, B_CLASS: on when the value is this; or NULL */
  ref ref;
  uint64_t shown; /* the hash of what the page shows; 0: nothing yet */
} bind;

/* The bindings outside any list, or those of one item. */
typedef struct scope {
  struct list_view *list; /* NULL: outside */
  int row;
  dom_node *root; /* the item's element */
  bind *b;
  size_t n, cap;
} scope;

/* A copy of an element, for making others like it. */
typedef struct piece {
  char *tag;  /* NULL: text */
  char *text;
  char **attrs; /* name, value, name, value... */
  size_t nattrs;
  struct piece *child, *next;
} piece;

typedef struct list_view {
  dom_node *host; /* NULL: freed */
  const html_table *table;
  piece *model;
  scope **items;
  size_t n, cap;
  ref chosen; /* data-select */
  int has_chosen;
} list_view;

typedef struct shortcut {
  dom_node *el;
  int key;       /* PLAT_KEY_* or an ASCII letter or digit, or 0 */
  uint32_t text; /* a character instead */
  unsigned mods;
} shortcut;

typedef struct media_command {
  char id[64];
  int seek; /* else play or pause */
  int on;
  double at;
} media_command;

/* Which scope an element is in: a hash table by address. */
typedef struct el_slot {
  const dom_node *el;
  scope *in;
} el_slot;

struct binder {
  ui_app *app;
  ui *ui;
  html_module *module;
  bind_log_fn log;
  void *log_ud;

  var *vars;
  size_t nvars, capvars;
  scope outside;
  list_view **lists;
  size_t nlists, caplists;
  shortcut *keys;
  size_t nkeys, capkeys;
  el_slot *slots;
  size_t nslots, capslots; /* used (freed ones too), and their number */
  char **said; /* problems, each told once */
  size_t nsaid, capsaid;

  int running;  /* actions, one in another */
  int stale;    /* something may have changed since the last bind_sync */
  int syncing;
  const ui_event *handled;       /* the click, or the like, that has found
                                    its element */
  const ui_event *handled_twice; /* and a double click */
  int passed;   /* html_pass */
  int row;      /* html_row */
  double arg;
  const char *arg_text;
  dom_node *clicked; /* and when, for double clicks */
  uint64_t clicked_at;
  int uses_idle, idle;
  uint64_t moved_at;
  uint64_t title_shown;
  media_command *commands;
  size_t ncommands, capcommands;
  int closed; /* headless */

  struct api_state *api; /* html_api.c */
};

/* bind_names.c */
int bind_grow(void **p, size_t *cap, size_t need, size_t size);
void *bind_data(const html_table *t, long long *count);
/* What `name` is, in an item of `list` (may be NULL). REF_NONE: nothing. */
ref bind_resolve(binder *b, const char *name, const list_view *list);
datum bind_get(binder *b, const ref *r, int row);
/* 0 if it cannot be changed, or not to this. */
int bind_set_text(binder *b, const ref *r, int row, const char *text);
int bind_set_number(binder *b, const ref *r, int row, double x);
int bind_true(const datum *v);
double bind_number(const datum *v);
const char *bind_text(const datum *v, char *room, size_t size);
/* The value as data-as says. */
const char *bind_format(const datum *v, bind_as as, int digits, char *room,
                        size_t size);
int bind_var(binder *b, const char *name, int create);
/* The known name that is nearest to a wrong one, or NULL. */
const char *bind_nearest(binder *b, const char *name, const list_view *list,
                         int actions);
void bind_copy_text(char *out, size_t size, const char *text);
html_entry *bind_action(const binder *b, const char *name);
dom_node *bind_media_element(const binder *b, const char *id);
int bind_media_property(const char *name);
int bind_window_property(const char *name);
const char *bind_file_name(const char *path, char *out, size_t size);
void bind_clock(double seconds, char *out, size_t size);

/* bind.c */
/* Runs an action. times: 0, or what its argument (1 without one) is
 * multiplied by. */
void bind_run(binder *b, const char *name, const char *arg, double times,
              int row);
void bind_say(binder *b, const char *attr, const char *value,
              const char *format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 4, 5)))
#endif
    ;
void bind_renew(binder *b, dom_node *el, const char *text);

/* html_api.c */
int api_create(binder *b);
void api_destroy(binder *b);
void api_page_gone(binder *b);
/* An event of a file that html_probe has asked for; 0: it is not. */
int api_probe_event(binder *b, const ui_event *ev);
void api_forget(binder *b, const dom_node *el);
/* bind_turn is called in ms milliseconds or a bit later. */
void api_wake_in(binder *b, int ms);
void api_turn(binder *b);
int api_busy(const binder *b);

#endif /* BIND_INTERNAL_H */
