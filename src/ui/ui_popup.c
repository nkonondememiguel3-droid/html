/*
 * ui_popup.c - what HTML opens and closes without any code: <details>,
 * popovers (popover, popovertarget) and dialogs (<dialog>, commandfor).
 *
 * Which are open is in the document, where the stylesheets see it: `open`
 * for <details> and <dialog>, data-ui-shown (:popover-open) and
 * data-ui-modal (:modal). The list in ui holds what the top layer needs
 * (layout_top.h): the order, and the button that opened each, for
 * position-area.
 *
 * Beyond the standard, as native menus do: a click on a button inside a
 * popover with role=menu closes it, and while a menu of a role=menubar is
 * open, the pointer opens the others.
 */
#include "ui_mem.h"
#include "ui_internal.h"

#include "layout_top.h"

#include <string.h>

static const char *attr(const dom_node *n, const char *name) {
  size_t len;
  return dom_attr(n, name, &len);
}

static dom_node *by_attr(const ui *u, const dom_node *n, const char *name) {
  const char *id = attr(n, name);
  return id != NULL && id[0] ? dom_get_by_id(ui_document(u), id) : NULL;
}

int popup_inside(const dom_node *el, const dom_node *root) {
  while (el != NULL && el != root)
    el = dom_parent(el);
  return el != NULL;
}

/* --- the list of what is open ------------------------------------------------ */

static popup *find(const ui *u, const dom_node *el) {
  for (size_t i = 0; i < u->npopups; ++i)
    if (u->popups[i].el == el)
      return &u->popups[i];
  return NULL;
}

static int top_cb(void *ud, const dom_node *el, layout_top *out) {
  const ui *u = ud;
  const popup *p = find(u, el);
  if (p == NULL)
    return 0;
  out->order = p->order;
  out->modal = p->modal;
  out->anchor = p->from;
  out->scroll_y = u->scroll_y;
  return 1;
}

void popup_attach(ui *u) { layout_set_top(ui__layout(u), top_cb, u); }
void popup_clear(ui *u) { u->npopups = 0; }

void popup_free(ui *u) {
  ui_mem_free(u->popups);
  u->popups = NULL;
  u->npopups = u->cappopups = 0;
}

static void drop(ui *u, popup *p) {
  size_t i = (size_t)(p - u->popups);
  memmove(p, p + 1, (--u->npopups - i) * sizeof *p);
}

void popup_forget(ui *u, const dom_node *el) {
  for (size_t i = u->npopups; i-- > 0;) {
    popup *p = &u->popups[i];
    if (p->from == el)
      p->from = NULL;
    if (p->focus == el)
      p->focus = NULL;
    if (p->el == el)
      drop(u, p);
  }
}

dom_node *popup_modal(const ui *u) {
  for (size_t i = u->npopups; i-- > 0;)
    if (u->popups[i].modal)
      return u->popups[i].el;
  return NULL;
}

/* --- opening and closing --------------------------------------------------------- */

/* popover=manual stays until it is told to close. */
static int is_auto(const dom_node *el) {
  const char *v = attr(el, "popover");
  return v != NULL && strcmp(v, "manual") != 0;
}

/* Is `el` in the popover, or was it opened from in there? */
static int belongs(const ui *u, const dom_node *el, const dom_node *root) {
  for (int depth = 0; el != NULL && depth < 16; ++depth) {
    if (popup_inside(el, root))
      return 1;
    const popup *p = NULL;
    for (size_t i = 0; i < u->npopups && p == NULL; ++i)
      if (popup_inside(el, u->popups[i].el))
        p = &u->popups[i];
    el = p != NULL ? p->from : NULL;
  }
  return 0;
}

/* Closes the popovers that `keep` has nothing to do with. */
static void close_others(ui *u, const dom_node *keep) {
  for (size_t i = u->npopups; i-- > 0;)
    if (i < u->npopups && !u->popups[i].modal && is_auto(u->popups[i].el) &&
        !belongs(u, keep, u->popups[i].el))
      popup_close(u, u->popups[i].el);
}

/* What the focus goes to in a dialog: autofocus, else the first control. */
static void focus_into(ui *u, dom_node *root) {
  for (int any = 0; any < 2; ++any)
    for (dom_node *n = root; n != NULL; n = dom_next_in_tree(root, n))
      if (ui__is_element(n) && n != root &&
          (any || attr(n, "autofocus") != NULL) && ui_focus(u, n))
        return;
  ui_focus(u, NULL);
}

int popup_open(ui *u, dom_node *el, dom_node *from, int modal) {
  int dialog = ui__tag_is(el, "dialog");
  if (find(u, el) != NULL || (dialog && attr(el, "open") != NULL) ||
      (!dialog && attr(el, "popover") == NULL))
    return 0;
  if (!dialog)
    modal = 0;
  if (modal || !dialog)
    close_others(u, from != NULL ? from : el);
  if (dialog)
    dom_set_attr(el, "open", "");
  if (dialog && !modal)
    return 1; /* in its place in the page */
  if (u->npopups == u->cappopups) {
    size_t cap = u->cappopups ? u->cappopups * 2 : 4;
    popup *p = ui_mem_realloc(u->popups, cap * sizeof *p);
    if (p == NULL)
      return 0;
    u->popups = p;
    u->cappopups = cap;
  }
  popup p = {el, from, modal ? u->focused : NULL, modal, ++u->popup_order};
  u->popups[u->npopups++] = p;
  dom_set_attr(el, modal ? "data-ui-modal" : "data-ui-shown", "");
  if (u->has_size) /* the focus goes to what can be seen */
    page_update(u->page, u->vw, u->vh, NULL);
  frame f = {u->frames, &el, 1, NULL};
  u->frames = &f;
  if (modal || attr(el, "autofocus") != NULL)
    focus_into(u, el);
  u->frames = f.outer;
  return 1;
}

int popup_close(ui *u, dom_node *el) {
  popup *p = find(u, el);
  if (p == NULL && attr(el, "open") == NULL)
    return 0;
  dom_node *focus = p != NULL ? p->focus : NULL;
  int modal = p != NULL && p->modal;
  if (p != NULL)
    drop(u, p);
  dom_remove_attr(el, "data-ui-modal");
  dom_remove_attr(el, "data-ui-shown");
  if (ui__tag_is(el, "dialog"))
    dom_remove_attr(el, "open");
  if (modal) {
    if (u->has_size)
      page_update(u->page, u->vw, u->vh, NULL);
    ui_focus(u, focus);
  } else if (u->focused != NULL && popup_inside(u->focused, el)) {
    ui_focus(u, NULL);
  }
  return 1;
}

static void toggle(ui *u, dom_node *el, dom_node *from) {
  if (find(u, el) != NULL)
    popup_close(u, el);
  else
    popup_open(u, el, from, 0);
}

/* --- <details> ---------------------------------------------------------------------- */

static void toggle_details(ui *u, dom_node *details) {
  const char *name = attr(details, "name");
  if (attr(details, "open") != NULL) {
    dom_remove_attr(details, "open");
    return;
  }
  dom_node *root = dom_root(ui_document(u));
  /* of those with one name, one is open */
  for (dom_node *n = root; name != NULL && name[0] && n != NULL;
       n = dom_next_in_tree(root, n)) {
    const char *other = ui__is_element(n) && ui__tag_is(n, "details")
                            ? attr(n, "name")
                            : NULL;
    if (other != NULL && n != details && strcmp(other, name) == 0)
      dom_remove_attr(n, "open");
  }
  dom_set_attr(details, "open", "");
}

/* --- what a click does ------------------------------------------------------------------ */

static int run_command(ui *u, dom_node *button, dom_node *el) {
  const char *c = attr(button, "command");
  if (c == NULL)
    return 0;
  if (strcmp(c, "show-modal") == 0)
    popup_open(u, el, button, 1);
  else if (strcmp(c, "close") == 0 || strcmp(c, "request-close") == 0 ||
           strcmp(c, "hide-popover") == 0)
    popup_close(u, el);
  else if (strcmp(c, "show-popover") == 0)
    popup_open(u, el, button, 0);
  else if (strcmp(c, "toggle-popover") == 0)
    toggle(u, el, button);
  else
    return 0;
  return 1;
}

int popup_activate(ui *u, dom_node *target) {
  int did = 0;
  for (dom_node *n = target; ui__is_element(n); n = dom_parent(n)) {
    dom_node *p = dom_parent(n), *el;
    if (ui__tag_is(n, "summary") && p != NULL && ui__is_element(p) &&
        ui__tag_is(p, "details")) {
      toggle_details(u, p);
      return 1;
    }
    if (!ui__tag_is(n, "button") || forms_disabled(n))
      continue;
    if ((el = by_attr(u, n, "popovertarget")) != NULL &&
        attr(el, "popover") != NULL) {
      const char *how = attr(n, "popovertargetaction");
      if (how != NULL && strcmp(how, "hide") == 0)
        popup_close(u, el);
      else if (how != NULL && strcmp(how, "show") == 0)
        popup_open(u, el, n, 0);
      else
        toggle(u, el, n);
      return 1;
    }
    if ((el = by_attr(u, n, "commandfor")) != NULL)
      did = run_command(u, n, el);
    /* an item of a menu was chosen: the menu goes, and those around it */
    for (dom_node *menu = p; !did && ui__is_element(menu);
         menu = dom_parent(menu))
      if (find(u, menu) != NULL && forms_attr_is(menu, "role", "menu")) {
        close_others(u, NULL);
        break;
      }
    return did;
  }
  return 0;
}

void popup_mouse_down(ui *u, dom_node *target) {
  if (u->npopups == 0)
    return;
  /* on the button that opened it, the click will close it */
  for (dom_node *n = target; ui__is_element(n); n = dom_parent(n))
    for (size_t i = 0; i < u->npopups; ++i)
      if (u->popups[i].from == n)
        return;
  popup *last = &u->popups[u->npopups - 1];
  if (last->modal) {
    /* the dialog is what a press on its ::backdrop is on */
    layout_rect r;
    if (last->el == target && forms_attr_is(target, "closedby", "any") &&
        layout_bounding_box(ui__layout(u), target, &r) &&
        (u->mx < r.x || u->my < r.y || u->mx >= r.x + r.w ||
         u->my >= r.y + r.h))
      popup_close(u, target);
    return;
  }
  close_others(u, target);
}

void popup_hover(ui *u, dom_node *target) {
  if (u->npopups == 0)
    return;
  dom_node *button = target;
  while (ui__is_element(button) && attr(button, "popovertarget") == NULL)
    button = dom_parent(button);
  if (!ui__is_element(button))
    return;
  dom_node *bar = dom_parent(button);
  while (ui__is_element(bar) && !forms_attr_is(bar, "role", "menubar"))
    bar = dom_parent(bar);
  dom_node *el = by_attr(u, button, "popovertarget");
  dom_node *from = u->popups[u->npopups - 1].from;
  if (!ui__is_element(bar) || el == NULL || from == NULL || from == button ||
      !popup_inside(from, bar))
    return;
  popup_open(u, el, button, 0);
}

int popup_escape(ui *u) {
  if (u->npopups == 0)
    return 0;
  popup *p = &u->popups[u->npopups - 1];
  if ((!p->modal && !is_auto(p->el)) || forms_attr_is(p->el, "closedby", "none"))
    return 0;
  return popup_close(u, p->el);
}

int popup_submit(ui *u, dom_node *form) {
  if (!forms_attr_is(form, "method", "dialog"))
    return 0;
  dom_node *el = form;
  while (ui__is_element(el) && !ui__tag_is(el, "dialog"))
    el = dom_parent(el);
  return ui__is_element(el) && popup_close(u, el);
}
