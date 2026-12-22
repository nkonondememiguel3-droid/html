/* The X11 window backend, driven by a second client: `peer` sends the events
 * the X server or a window manager would, and copies and pastes. */
#include "plat_native.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <string.h>

static Display *peer;

int native_available(void) {
  if (peer == NULL)
    peer = XOpenDisplay(NULL);
  return peer != NULL;
}

static Atom atom(const char *name) { return XInternAtom(peer, name, False); }

/* A property of 32-bit items: the first one, 0 if there is none. */
static long property(Window win, const char *name) {
  Atom type;
  int format;
  unsigned long n, left;
  unsigned char *data = NULL;
  long v = 0;
  if (XGetWindowProperty(peer, win, atom(name), 0, 1, False, AnyPropertyType,
                         &type, &format, &n, &left, &data) == Success &&
      n > 0 && format == 32)
    v = *(long *)(void *)data;
  if (data != NULL)
    XFree(data);
  return v;
}

int native_has_window_manager(void) {
  return property(DefaultRootWindow(peer), "_NET_SUPPORTING_WM_CHECK") != 0;
}

static Window xid(const plat_window *w) {
  return (Window)(uintptr_t)plat_window_native(w);
}

static int peer_error;
static int note_error(Display *d, XErrorEvent *e) {
  (void)d;
  peer_error = e->error_code;
  return 0;
}

static int exists(Window win) {
  XWindowAttributes a;
  peer_error = 0;
  XErrorHandler old = XSetErrorHandler(note_error);
  int ok = XGetWindowAttributes(peer, win, &a) != 0 && peer_error == 0;
  XSetErrorHandler(old);
  return ok;
}

/* Sends an event to the window and returns the first event it queued. */
static plat_event send(plat_window *w, XEvent *e, long mask) {
  plat_event ev, none = {PLAT_EV_NONE};
  plat_poll_events(w);
  while (plat_next_event(w, &ev)) {
  }
  e->xany.window = xid(w);
  XSendEvent(peer, xid(w), False, mask, e);
  XSync(peer, False);
  for (int i = 0; i < 20; ++i) {
    plat_poll_events(w);
    if (plat_next_event(w, &ev))
      return ev;
    os_sleep_ms(1);
  }
  return none;
}

static plat_event motion(plat_window *w, int x, int y, unsigned state) {
  XEvent e;
  memset(&e, 0, sizeof e);
  e.xmotion.type = MotionNotify;
  e.xmotion.x = x;
  e.xmotion.y = y;
  e.xmotion.state = state;
  return send(w, &e, PointerMotionMask);
}

static plat_event button(plat_window *w, int down, unsigned which, int x,
                         int y, unsigned state) {
  XEvent e;
  memset(&e, 0, sizeof e);
  e.xbutton.type = down ? ButtonPress : ButtonRelease;
  e.xbutton.button = which;
  e.xbutton.x = x;
  e.xbutton.y = y;
  e.xbutton.state = state;
  return send(w, &e, down ? ButtonPressMask : ButtonReleaseMask);
}

static plat_event key(plat_window *w, int down, KeySym sym, unsigned state) {
  XEvent e;
  memset(&e, 0, sizeof e);
  e.xkey.type = down ? KeyPress : KeyRelease;
  e.xkey.display = peer;
  e.xkey.root = DefaultRootWindow(peer);
  e.xkey.same_screen = True;
  e.xkey.keycode = XKeysymToKeycode(peer, sym);
  e.xkey.state = state;
  return send(w, &e, down ? KeyPressMask : KeyReleaseMask);
}

UT_TEST(close_message_does_not_destroy_window) {
  plat_window *w = make_window(100, 100);
  Window win = xid(w);
  UT_ASSERT(exists(win));
  XEvent e;
  memset(&e, 0, sizeof e);
  e.xclient.type = ClientMessage;
  e.xclient.message_type = atom("WM_PROTOCOLS");
  e.xclient.format = 32;
  e.xclient.data.l[0] = (long)atom("WM_DELETE_WINDOW");
  UT_ASSERT_EQ_INT(PLAT_EV_CLOSE, send(w, &e, NoEventMask).type);
  UT_ASSERT_EQ_INT(1, plat_should_close(w));
  UT_ASSERT(exists(win)); /* the app decides when to destroy */
  plat_window_destroy(w);
  UT_ASSERT(!exists(win));
}

UT_TEST(mouse_events_carry_position_button_and_modifiers) {
  plat_window *w = make_window(200, 150);
  plat_event ev = motion(w, 12, 34, ShiftMask);
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_MOVE, ev.type);
  UT_ASSERT_EQ_INT(12, ev.x);
  UT_ASSERT_EQ_INT(34, ev.y);
  UT_ASSERT_EQ_UINT(PLAT_MOD_SHIFT, ev.mods);
  ev = button(w, 1, Button1, 5, 6, ControlMask);
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_DOWN, ev.type);
  UT_ASSERT_EQ_INT(PLAT_BUTTON_LEFT, ev.button);
  UT_ASSERT_EQ_INT(5, ev.x);
  UT_ASSERT_EQ_UINT(PLAT_MOD_CTRL, ev.mods);
  ev = motion(w, -5, -7, Button1Mask); /* a drag that left the window */
  UT_ASSERT_EQ_INT(-5, ev.x);
  UT_ASSERT_EQ_INT(-7, ev.y);
  ev = button(w, 0, Button1, 7, 8, Mod1Mask);
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_UP, ev.type);
  UT_ASSERT_EQ_INT(PLAT_BUTTON_LEFT, ev.button);
  UT_ASSERT_EQ_UINT(PLAT_MOD_ALT, ev.mods);
  UT_ASSERT_EQ_INT(PLAT_BUTTON_RIGHT, button(w, 1, Button3, 1, 1, 0).button);
  button(w, 0, Button3, 1, 1, 0);
  UT_ASSERT_EQ_INT(PLAT_BUTTON_MIDDLE, button(w, 1, Button2, 1, 1, 0).button);
  button(w, 0, Button2, 1, 1, 0);
  plat_window_destroy(w);
}

static plat_event leave(plat_window *w, int mode) {
  XEvent e;
  memset(&e, 0, sizeof e);
  e.xcrossing.type = LeaveNotify;
  e.xcrossing.mode = mode;
  return send(w, &e, LeaveWindowMask);
}

UT_TEST(leaving_is_reported_after_a_drag) {
  plat_window *w = make_window(200, 150);
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_LEAVE, leave(w, NotifyNormal).type);
  UT_ASSERT_EQ_INT(PLAT_EV_NONE, leave(w, NotifyGrab).type);
  button(w, 1, Button1, 5, 5, 0);
  UT_ASSERT_EQ_INT(PLAT_EV_NONE, leave(w, NotifyNormal).type);
  plat_event ev = button(w, 0, Button1, -9, 5, Button1Mask);
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_UP, ev.type);
  UT_ASSERT(plat_next_event(w, &ev));
  UT_ASSERT_EQ_INT(PLAT_EV_MOUSE_LEAVE, ev.type);
  plat_window_destroy(w);
}

UT_TEST(wheel_buttons_are_notches) {
  plat_window *w = make_window(200, 150);
  plat_event ev = button(w, 1, Button5, 20, 30, 0);
  UT_ASSERT_EQ_INT(PLAT_EV_WHEEL, ev.type);
  UT_ASSERT(ev.wheel_y == -1.0f && ev.wheel_x == 0.0f); /* towards the user */
  UT_ASSERT_EQ_INT(20, ev.x);
  UT_ASSERT_EQ_INT(30, ev.y);
  UT_ASSERT_EQ_INT(PLAT_EV_NONE, button(w, 0, Button5, 20, 30, 0).type);
  UT_ASSERT(button(w, 1, Button4, 1, 1, 0).wheel_y == 1.0f);
  UT_ASSERT(button(w, 1, 7, 1, 1, 0).wheel_x == 1.0f);
  plat_window_destroy(w);
}

UT_TEST(keys_are_translated) {
  plat_window *w = make_window(100, 100);
  plat_event ev = key(w, 1, XK_Tab, 0);
  UT_ASSERT_EQ_INT(PLAT_EV_KEY_DOWN, ev.type);
  UT_ASSERT_EQ_INT(PLAT_KEY_TAB, ev.key);
  UT_ASSERT_EQ_INT(0, ev.repeat);
  UT_ASSERT_EQ_INT(1, key(w, 1, XK_Tab, 0).repeat); /* no release between */
  ev = key(w, 0, XK_Tab, 0);
  UT_ASSERT_EQ_INT(PLAT_EV_KEY_UP, ev.type);
  UT_ASSERT_EQ_INT(0, key(w, 1, XK_Tab, 0).repeat);
  UT_ASSERT_EQ_INT(PLAT_KEY_PAGE_DOWN, key(w, 1, XK_Next, 0).key);
  UT_ASSERT_EQ_INT(PLAT_KEY_ENTER, key(w, 1, XK_Return, 0).key);
  UT_ASSERT_EQ_INT(PLAT_KEY_F1, key(w, 1, XK_F1, 0).key);
  /* letters and digits, wherever the layout has them, with any modifier */
  UT_ASSERT_EQ_INT('A', key(w, 1, XK_a, ControlMask).key);
  UT_ASSERT_EQ_INT('Z', key(w, 1, XK_z, ShiftMask).key);
  UT_ASSERT_EQ_INT('1', key(w, 1, XK_1, 0).key);
  /* a modifier counts itself */
  UT_ASSERT_EQ_UINT(PLAT_MOD_SHIFT, key(w, 1, XK_Shift_L, 0).mods);
  UT_ASSERT_EQ_UINT(0, key(w, 0, XK_Shift_L, ShiftMask).mods);
  plat_window_destroy(w);
}

UT_TEST(typing_gives_text_but_shortcuts_do_not) {
  plat_window *w = make_window(100, 100);
  plat_event ev = key(w, 1, XK_a, 0);
  UT_ASSERT_EQ_INT(PLAT_EV_KEY_DOWN, ev.type);
  UT_ASSERT(plat_next_event(w, &ev));
  UT_ASSERT_EQ_INT(PLAT_EV_TEXT, ev.type);
  UT_ASSERT_EQ_UINT('a', ev.codepoint);
  key(w, 1, XK_a, ControlMask);
  UT_ASSERT(!plat_next_event(w, &ev));
  key(w, 1, XK_a, Mod1Mask);
  UT_ASSERT(!plat_next_event(w, &ev));
  key(w, 1, XK_BackSpace, 0); /* a key, not text */
  UT_ASSERT(!plat_next_event(w, &ev));
  plat_window_destroy(w);
}

/* --- clipboard --------------------------------------------------------------- */

typedef struct paste {
  const char *target;
  char *got; /* into a static buffer; NULL: refused */
} paste;

/* Another program pasting: runs on its own thread and connection, since the
 * window must answer meanwhile. */
static char pasted[4096];
static volatile long paste_done;
static OS_THREAD_FN(paste_thread, arg) {
  paste *p = arg;
  Display *d = XOpenDisplay(NULL);
  Window win = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
  Atom prop = XInternAtom(d, "PASTE", False);
  XConvertSelection(d, XInternAtom(d, "CLIPBOARD", False),
                    XInternAtom(d, p->target, False), prop, win, CurrentTime);
  XEvent e;
  do
    XNextEvent(d, &e);
  while (e.type != SelectionNotify);
  p->got = NULL;
  Atom type;
  int format;
  unsigned long n, left;
  unsigned char *data = NULL;
  if (e.xselection.property != None &&
      XGetWindowProperty(d, win, prop, 0, sizeof pasted / 4 - 1, True,
                         AnyPropertyType, &type, &format, &n, &left,
                         &data) == Success &&
      format == 8) {
    memcpy(pasted, data, n);
    pasted[n] = '\0';
    p->got = pasted;
  }
  if (data != NULL)
    XFree(data);
  XCloseDisplay(d);
  os_atomic_swap(&paste_done, 1);
  return 0;
}

static char *paste_from(plat_window *w, const char *target) {
  paste p = {target, NULL};
  os_thread t;
  paste_done = 0;
  UT_ASSERT(os_thread_start(&t, paste_thread, &p));
  while (!os_atomic_load(&paste_done)) {
    plat_poll_events(w);
    os_sleep_ms(1);
  }
  os_thread_join(t);
  return p.got;
}

UT_TEST(clipboard_text_round_trips) {
  plat_window *w = make_window(100, 100);
  /* Only when the clipboard holds text or nothing: it is put back after. */
  char *saved = plat_clipboard_get_text(w);
  if (saved == NULL &&
      XGetSelectionOwner(peer, atom("CLIPBOARD")) != None) {
    plat_window_destroy(w);
    UT_SKIP("the clipboard holds something other than text");
  }
  const char *text = "h\xC3\xA9llo \xE2\x9C\x93 \xF0\x9F\x98\x80\nline 2";
  UT_ASSERT_EQ_INT(PLAT_OK, plat_clipboard_set_text(w, text, strlen(text)));
  char *got = plat_clipboard_get_text(w);
  int same = got != NULL && strcmp(got, text) == 0;
  ui_mem_free(got);
  /* another window of ours */
  plat_window *w2 = make_window(100, 100);
  got = plat_clipboard_get_text(w2);
  int same2 = got != NULL && strcmp(got, text) == 0;
  ui_mem_free(got);
  plat_window_destroy(w2);
  /* another program */
  char *theirs = paste_from(w, "UTF8_STRING");
  int same3 = theirs != NULL && strcmp(theirs, text) == 0;
  int refused = paste_from(w, "image/png") == NULL;
  UT_ASSERT_EQ_INT(PLAT_OK, plat_clipboard_set_text(w, "", 0));
  char *empty = plat_clipboard_get_text(w);
  if (saved != NULL)
    plat_clipboard_set_text(w, saved, strlen(saved));
  ui_mem_free(saved);
  UT_ASSERT(same);
  UT_ASSERT(same2);
  UT_ASSERT(same3);
  UT_ASSERT(refused);
  UT_ASSERT(empty == NULL);
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_clipboard_set_text(NULL, "x", 1));
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_clipboard_set_text(w, "\xC3", 1));
  UT_ASSERT(plat_clipboard_get_text(NULL) == NULL);
  plat_window_destroy(w);
}

/* A program copying: answers one request, whole or (incr) in pieces. */
typedef struct copy {
  int incr;
  volatile long ready;
} copy;
static OS_THREAD_FN(copy_thread, arg) {
  static const char *const pieces[] = {"one\r\n", "two ", "\xC3\xA9", ""};
  copy *c = arg;
  Display *d = XOpenDisplay(NULL);
  Window win = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
  Atom clip = XInternAtom(d, "CLIPBOARD", False);
  Atom utf8 = XInternAtom(d, "UTF8_STRING", False);
  XSetSelectionOwner(d, clip, win, CurrentTime);
  XSync(d, False);
  os_atomic_swap(&c->ready, 1);
  XEvent e;
  do
    XNextEvent(d, &e);
  while (e.type != SelectionRequest || e.xselectionrequest.target != utf8);
  Window to = e.xselectionrequest.requestor;
  Atom prop = e.xselectionrequest.property;
  XEvent r;
  memset(&r, 0, sizeof r);
  r.xselection.type = SelectionNotify;
  r.xselection.requestor = to;
  r.xselection.selection = clip;
  r.xselection.target = utf8;
  r.xselection.property = prop;
  if (c->incr) {
    XSelectInput(d, to, PropertyChangeMask);
    long size = 1;
    XChangeProperty(d, to, prop, XInternAtom(d, "INCR", False), 32,
                    PropModeReplace, (unsigned char *)&size, 1);
  } else {
    XChangeProperty(d, to, prop, utf8, 8, PropModeReplace,
                    (const unsigned char *)"whole", 5);
  }
  XSendEvent(d, to, False, NoEventMask, &r);
  for (int i = 0; c->incr && i < 4; ++i) {
    do
      XNextEvent(d, &e);
    while (e.type != PropertyNotify || e.xproperty.atom != prop ||
           e.xproperty.state != PropertyDelete);
    XChangeProperty(d, to, prop, utf8, 8, PropModeReplace,
                    (const unsigned char *)pieces[i], (int)strlen(pieces[i]));
  }
  XSync(d, False);
  XCloseDisplay(d);
  return 0;
}

static void copy_elsewhere(int incr, const char *want) {
  plat_window *w = make_window(100, 100);
  copy c = {incr, 0};
  os_thread t;
  UT_ASSERT(os_thread_start(&t, copy_thread, &c));
  while (!os_atomic_load(&c.ready))
    os_sleep_ms(1);
  char *got = plat_clipboard_get_text(w);
  os_thread_join(t);
  int same = got != NULL && strcmp(got, want) == 0;
  ui_mem_free(got);
  plat_window_destroy(w);
  UT_ASSERT(same);
}

UT_TEST(text_copied_by_another_program) {
  if (XGetSelectionOwner(peer, atom("CLIPBOARD")) != None)
    UT_SKIP("the clipboard is in use");
  copy_elsewhere(0, "whole");
  if (XGetSelectionOwner(peer, atom("CLIPBOARD")) != None)
    UT_SKIP("a clipboard manager took over");
  copy_elsewhere(1, "one\ntwo \xC3\xA9");
}

UT_TEST(vk_instance_extensions_include_surface) {
  uint32_t n = 0;
  const char *const *ext = plat_vk_instance_extensions(&n);
  int has_surface = 0, has_xlib = 0;
  UT_ASSERT_NOT_NULL(ext);
  for (uint32_t i = 0; i < n; ++i) {
    has_surface |= strcmp(ext[i], "VK_KHR_surface") == 0;
    has_xlib |= strcmp(ext[i], "VK_KHR_xlib_surface") == 0;
  }
  UT_ASSERT(has_surface && has_xlib);
}

int native_run(void) {
  static const ut_case cases[] = {
      UT_CASE(close_message_does_not_destroy_window),
      UT_CASE(mouse_events_carry_position_button_and_modifiers),
      UT_CASE(leaving_is_reported_after_a_drag),
      UT_CASE(wheel_buttons_are_notches),
      UT_CASE(keys_are_translated),
      UT_CASE(typing_gives_text_but_shortcuts_do_not),
      UT_CASE(clipboard_text_round_trips),
      UT_CASE(text_copied_by_another_program),
      UT_CASE(vk_instance_extensions_include_surface),
  };
  int rc = ut_run("plat_x11", cases, UT_COUNT(cases));
  XCloseDisplay(peer);
  return rc;
}
