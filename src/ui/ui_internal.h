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
void forms_focus_moved(ui *u, dom_node *from, dom_node *to);
int forms_wheel(ui *u, dom_node *target, float dy);
/* Checkboxes, radios and submit buttons: Space clicks them. */
int forms_is_button(const dom_node *n);

#endif /* UI_INTERNAL_H */
