/*
 * ui_internal.h - what ui.c and ui_forms.c share.
 */
#ifndef UI_INTERNAL_H
#define UI_INTERNAL_H

#include "style.h"
#include "textedit.h"
#include "ui.h"

#include <stddef.h>

typedef struct handler {
  style_selector *sel;
  ui_event_type type;
  ui_handler_fn fn;
  void *ud;
} handler;

typedef struct node_list {
  dom_node **n;
  size_t len, cap;
} node_list;

/* Element pointers that handlers might free while they are in use. */
typedef struct frame {
  struct frame *outer;
  dom_node **nodes;
  size_t len;
  ui_event *ev;
} frame;

/* What plays the media of a ui: ui_media.c, in a ui_app. Points are in the
 * coordinates of layout_box. */
typedef struct media_ops {
  ui_status (*get)(void *ud, dom_node *el, ui_media_state *out);
  ui_status (*play)(void *ud, dom_node *el, int on);
  ui_status (*seek)(void *ud, dom_node *el, double seconds);
  ui_status (*volume)(void *ud, dom_node *el, float volume, int muted);
  ui_status (*speed)(void *ud, dom_node *el, double speed);
  /* On the controls: 1 if it took the press, which it then follows. */
  int (*mouse_down)(void *ud, dom_node *el, float x, float y);
  void (*mouse_drag)(void *ud, dom_node *el, float x, float y);
  void (*mouse_up)(void *ud, dom_node *el);
  void (*click)(void *ud, dom_node *el); /* beside the controls */
  int (*key)(void *ud, dom_node *el, const plat_event *e);
  void (*forget)(void *ud, const dom_node *el); /* the element is freed */
  void (*clear)(void *ud);                      /* the document is gone */
} media_ops;

/* What the attributes of the page itself do (data-do and the others, see
 * src/app/html_bind.c). */
typedef struct page_ops {
  /* An event has reached `el`, after the handlers of ui_on. */
  void (*event)(void *ud, ui_event *ev, dom_node *el);
  /* A key or a character nobody wanted yet; 1 if it was one of the page's. */
  int (*key)(void *ud, const plat_event *e);
  void (*settle)(void *ud); /* the event is over: show what changed */
  void (*reload)(void *ud); /* another document */
  void (*forget)(void *ud, const dom_node *el);
} page_ops;

/* A font as the controls use it. */
typedef struct form_metrics {
  layout_text_measurer m;
  const style_computed *cs;
  float ascent, descent, lh;
} form_metrics;

/* An open popover or dialog, the last one opened last. */
typedef struct popup {
  dom_node *el;
  dom_node *from; /* the button that opened it, or NULL */
  dom_node *focus; /* what had the focus before a modal dialog */
  int modal, order;
} popup;

struct ui {
  page *page;
  page_reload_fn user_reload;
  void *user_reload_ud;

  handler *h;
  size_t nh, caph;

  float scale, vw, vh, scroll_y;
  int has_size;
  float mx, my; /* last pointer position, viewport CSS px */
  int mouse_in;

  node_list hover;  /* innermost first */
  node_list active; /* innermost first */
  dom_node *pressed;     /* left button went down here */
  dom_node *last_down;   /* any button: where keys scroll without focus */
  dom_node *focused;
  frame *frames;
  int dispatching;
  int handlers_ran;

  /* forms (ui_forms.c) */
  struct control *controls;
  size_t ncontrols, capcontrols;
  dom_node *selecting; /* a text field being drag-selected */
  ui_clipboard clipboard;
  int has_clipboard;
  char *clip; /* the built-in clipboard */
  layout_replaced_handler user_replaced;
  int has_user_replaced;
  const media_ops *media; /* NULL: none */
  void *media_ud;
  /* popovers, dialogs (ui_popup.c) */
  popup *popups;
  size_t npopups, cappopups;
  int popup_order;
  /* the list of a <select> (ui_pick.c) */
  dom_node *choosing; /* NULL: it is closed */
  int choice;         /* the option under the pointer or the arrow keys */
  float choice_y;     /* how far the list is scrolled */
  int choice_pressed; /* the button has not been up since it opened */
  dom_node *sliding;  /* a range that follows the pointer */
  const page_ops *ops; /* NULL: none */
  void *ops_ud;
  dom_node *media_drag; /* its controls follow the pointer */
  layout_text_paint_fn paint_text; /* during ui_paint */
  void *paint_ud;
};

/* ui.c */
style_engine *ui__styles(const ui *u);
layout_engine *ui__layout(const ui *u);
int ui__is_element(const dom_node *n);
int ui__tag_is(const dom_node *n, const char *tag);
int ui__has_attr(const dom_node *n, const char *name);
/* Dispatches `type` at `target`; returns 1 unless a handler prevented
 * the default. */
int ui__fire(ui *u, ui_event_type type, dom_node *target);
void ui__set_ops(ui *u, const page_ops *ops, void *ud);
/* May a shortcut click it? Not when a dialog is open that it is not in. */
int ui__reachable(const ui *u, const dom_node *el);
void ui__set_media(ui *u, const media_ops *ops, void *ud);
/* Is it an <audio> or <video> with controls? */
int ui__has_controls(const dom_node *n);
/* A click on `target` and, unless prevented, its default action. */
void ui__click(ui *u, dom_node *target);

/* ui_forms.c */
void forms_free(ui *u);
void forms_forget(ui *u, const dom_node *el); /* the element is freed */
void forms_clear(ui *u);                      /* the document is gone */
void forms_handler(ui *u, layout_replaced_handler *out);
/* Default actions; each returns 1 when it handled the input. */
void forms_mouse_down(ui *u, dom_node *target, unsigned mods);
void forms_mouse_drag(ui *u);
int forms_key(ui *u, const plat_event *e);
void forms_text(ui *u, uint32_t codepoint, unsigned mods);
int forms_activate(ui *u, dom_node *target); /* after a click */
/* The focus leaves, and has come to, a control. */
void forms_focus_left(ui *u, dom_node *from); /* its handlers may free it */
void forms_focus_came(ui *u, dom_node *to);
int forms_wheel(ui *u, dom_node *target, float dy);
/* Checkboxes, radios and submit buttons: Space clicks them. */
int forms_is_button(const dom_node *n);

int forms_attr_is(const dom_node *n, const char *name, const char *value);
int forms_disabled(const dom_node *n);
int forms_content_box(const ui *u, const dom_node *el, layout_rect *out);
/* A point of the viewport in the element's own coordinates. */
void forms_local(const ui *u, const dom_node *el, float *x, float *y);
int forms_metrics_of(const ui *u, const dom_node *el, form_metrics *out);
float forms_adv(const form_metrics *mt, const char *s, size_t len);
/* Baseline below the top of a line box. */
float forms_baseline(const form_metrics *mt);
dl_color forms_fade(style_color c, float opacity);
dl_color forms_rgba(uint8_t r, uint8_t g, uint8_t b, float a);
/* The author's accent-color, or the usual blue. */
dl_color forms_accent(const style_computed *cs, float opacity);
/* Text at x, baseline in list coordinates (scaled). */
void forms_run(ui *u, dl_list *list, const form_metrics *mt, const char *s,
               size_t len, float x, float baseline, dl_color color);

/* ui_pick.c: <input type=range> and <select>. */
int pick_is_range(const dom_node *n);
int pick_is_select(const dom_node *n);
int pick_size(ui *u, const dom_node *el, float *w, float *h);
void pick_paint(ui *u, const dom_node *el, dl_list *list, dl_rect r,
                float opacity);
/* The value as text; `kept` is where it was put before (freed or reused). */
const char *pick_value(const dom_node *el, char **kept);
int pick_set_value(ui *u, dom_node *el, const char *text);
/* Each returns 1 when it took the input. */
int pick_mouse_down(ui *u, dom_node *target);
int pick_mouse_drag(ui *u);
int pick_mouse_up(ui *u);
int pick_key(ui *u, const plat_event *e);
int pick_text(ui *u, uint32_t codepoint);
/* While the list of a <select> is open it has the mouse and the keys. */
int pick_list_event(ui *u, const plat_event *e);
void pick_list_paint(ui *u, dl_list *list);
void pick_forget(ui *u, const dom_node *el);

/* ui_popup.c: <details>, popovers and <dialog>. */
void popup_attach(ui *u); /* to the layout of a new document */
void popup_clear(ui *u);
void popup_free(ui *u);
void popup_forget(ui *u, const dom_node *el);
/* A click's default action; 1 when it had one. */
int popup_activate(ui *u, dom_node *target);
/* A press outside a popover closes it. */
void popup_mouse_down(ui *u, dom_node *target);
/* The pointer went to `target`: an open menu bar follows. */
void popup_hover(ui *u, dom_node *target);
int popup_escape(ui *u);
/* The submit of a <form method=dialog>. */
int popup_submit(ui *u, dom_node *form);
/* The dialog that nothing outside can be used of, or NULL. */
dom_node *popup_modal(const ui *u);
int popup_inside(const dom_node *el, const dom_node *root);
int popup_open(ui *u, dom_node *el, dom_node *from, int modal);
int popup_close(ui *u, dom_node *el);

#endif /* UI_INTERNAL_H */
