/*
 * X11 implementation of plat.h, for X.Org and, through Xwayland, for
 * Wayland desktops.
 *
 * Each window has its own connection to the X server. As on Windows, a
 * poll or a wait serves every window of the calling thread, so the thread
 * keeps a list of its windows (also how the process-wide X error handler
 * tells our connections from the application's).
 */
#include "plat_x11.h"
#include "plat_internal.h"
#include "ui_mem.h"
#include "ui_os.h"

#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>

#include <locale.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>

#define PLAT_DEFAULT_W 1024
#define PLAT_DEFAULT_H 768
#define MAP_TIMEOUT_MS 1000
#define MAP_RETRY_MS 100
#define WITHDRAW_TIMEOUT_MS 200
#define CLIPBOARD_TIMEOUT_MS 1000

enum {
  WM_PROTOCOLS,
  WM_DELETE_WINDOW,
  WM_STATE,
  NET_WM_PING,
  NET_WM_PID,
  NET_WM_NAME,
  NET_WM_STATE,
  NET_WM_STATE_FULLSCREEN,
  NET_WM_ICON,
  NET_WM_STATE_MAX_H,
  NET_WM_STATE_MAX_V,
  NET_ACTIVE_WINDOW,
  NET_SUPPORTING_WM_CHECK,
  UTF8_STRING,
  TEXT_PLAIN_UTF8,
  CLIPBOARD,
  TARGETS,
  INCR,
  HTMLUI_CLIPBOARD, /* the property clipboard text arrives in */
  ATOM_COUNT
};
static const char *const k_atoms[ATOM_COUNT] = {
    "WM_PROTOCOLS",
    "WM_DELETE_WINDOW",
    "WM_STATE",
    "_NET_WM_PING",
    "_NET_WM_PID",
    "_NET_WM_NAME",
    "_NET_WM_STATE",
    "_NET_WM_STATE_FULLSCREEN",
    "_NET_WM_ICON",
    "_NET_WM_STATE_MAXIMIZED_HORZ",
    "_NET_WM_STATE_MAXIMIZED_VERT",
    "_NET_ACTIVE_WINDOW",
    "_NET_SUPPORTING_WM_CHECK",
    "UTF8_STRING",
    "text/plain;charset=utf-8",
    "CLIPBOARD",
    "TARGETS",
    "INCR",
    "HTMLUI_CLIPBOARD"};

struct plat_window {
  plat_window *next; /* the thread's windows */
  Display *dpy, *vk_dpy;
  Window win, root;
  Atom atom[ATOM_COUNT];
  plat_event_queue queue;
  int32_t width, height; /* client size, kept while minimized */
  uint32_t dpi;
  int should_close;
  int shown;     /* we asked for it to be on screen */
  int mapped;    /* it is */
  int managed;   /* the window manager has put it in its normal state */
  int minimized; /* by the window manager's word */
  int fullscreen;
  int iconic;    /* its very word, also while it takes the window in */
  int maximized;
  int resizable;
  int exposed; /* lost pixels since the last pump */
  uint32_t last_error;
  plat_refresh_fn on_refresh;
  void *userdata;
  int wake_fd;
  volatile long wake_pending; /* the eventfd is raised */
  int buttons_down;
  int outside; /* the pointer left while a button was down */
  unsigned char keys_down[32]; /* a bit per keycode, to tell repeats */
  XIM im;
  XIC ic;
  Cursor cursors[PLAT_CURSOR_COUNT];
  int cursor;
  char *title;
  char *clipboard; /* the text we own the selection for */
  Time time; /* of the last input event */
};

static OS_THREAD_LOCAL plat_window *tls_windows;

/* --- errors ----------------------------------------------------------------- */

/* Xlib's default handler ends the process on any protocol error, such as
 * answering a clipboard request of a program that has just quit. Errors on
 * our connections are recorded instead; others go to the handler that was
 * there before. */
static XErrorHandler g_prev_handler;

static int on_x_error(Display *dpy, XErrorEvent *e) {
  for (plat_window *w = tls_windows; w != NULL; w = w->next)
    if (w->dpy == dpy || w->vk_dpy == dpy) {
      w->last_error = e->error_code;
      return 0;
    }
  return g_prev_handler != NULL ? g_prev_handler(dpy, e) : 0;
}

static void x11_init_once(void) {
  static os_lock lock; /* zeroed: ready */
  static int done;
  os_lock_acquire(&lock);
  if (!done) {
    XInitThreads();
    g_prev_handler = XSetErrorHandler(on_x_error);
    /* Input methods and dead keys need the user's locale. Only the
     * character type, and only if the application has chosen none. */
    const char *lc = setlocale(LC_CTYPE, NULL);
    if (lc == NULL || strcmp(lc, "C") == 0)
      setlocale(LC_CTYPE, "");
    done = 1;
  }
  os_lock_release(&lock);
}

/* --- helpers ---------------------------------------------------------------- */

static void push(plat_window *w, plat_event_type type, int32_t a, int32_t b,
                 int32_t value) {
  plat_event ev = {.type = type, .width = a, .height = b, .value = value};
  plat_queue_push(&w->queue, &ev);
}

static uint32_t mods_of(unsigned state) {
  return (state & ShiftMask ? (uint32_t)PLAT_MOD_SHIFT : 0) |
         (state & ControlMask ? (uint32_t)PLAT_MOD_CTRL : 0) |
         (state & Mod1Mask ? (uint32_t)PLAT_MOD_ALT : 0);
}

/* Reads a whole property; free with XFree. NULL if absent. */
static unsigned char *get_property(plat_window *w, Window win, Atom name,
                                   Atom type, int remove, Atom *actual,
                                   int *format, unsigned long *n) {
  unsigned char *data = NULL;
  unsigned long left;
  *n = 0;
  if (XGetWindowProperty(w->dpy, win, name, 0, 0x1FFFFFFF, remove, type,
                         actual, format, n, &left, &data) != Success)
    return NULL;
  if (*actual == None && data != NULL) {
    XFree(data);
    data = NULL;
  }
  return data;
}

/* Xft.dpi, which desktops set to 96 times their scale, as it is now (Xlib
 * itself only knows the value from when we connected). */
static uint32_t read_dpi(plat_window *w) {
  Atom actual;
  int format;
  unsigned long n;
  uint32_t dpi = 96;
  unsigned char *res = get_property(w, w->root, XA_RESOURCE_MANAGER,
                                    XA_STRING, False, &actual, &format, &n);
  /* Xlib NUL-terminates what it returns */
  for (const char *line = (const char *)res; line != NULL && *line;) {
    if (strncmp(line, "Xft.dpi:", 8) == 0) {
      double v = strtod(line + 8, NULL);
      if (v >= 48 && v <= 960)
        dpi = (uint32_t)(v + 0.5);
    }
    line = strchr(line, '\n');
    if (line != NULL)
      ++line;
  }
  if (res != NULL)
    XFree(res);
  return dpi;
}

/* The window manager keeps the minimized and maximized states. While it
 * takes a new window in, some (GNOME's) call it minimized for a moment:
 * that is not reported. */
static void read_state(plat_window *w) {
  Atom actual;
  int format;
  unsigned long n;
  int minimized = 0, maximized = 0;
  w->iconic = w->fullscreen = 0;
  unsigned char *p = get_property(w, w->win, w->atom[WM_STATE],
                                  w->atom[WM_STATE], False, &actual, &format,
                                  &n);
  if (p != NULL && format == 32 && n >= 1) {
    long state = ((const long *)(void *)p)[0];
    w->managed = state == NormalState ? w->mapped || w->managed
                                      : w->managed && state == IconicState;
    minimized = w->managed && state == IconicState;
    w->iconic = state == IconicState;
  } else {
    w->managed = 0;
  }
  if (p != NULL)
    XFree(p);
  p = get_property(w, w->win, w->atom[NET_WM_STATE], XA_ATOM, False, &actual,
                   &format, &n);
  if (p != NULL && format == 32)
    for (unsigned long i = 0; i < n; ++i) {
      Atom a = ((const Atom *)(void *)p)[i];
      w->fullscreen |= a == w->atom[NET_WM_STATE_FULLSCREEN];
      maximized |= a == w->atom[NET_WM_STATE_MAX_H] ? 1 : 0;
      maximized |= a == w->atom[NET_WM_STATE_MAX_V] ? 2 : 0;
    }
  if (p != NULL)
    XFree(p);
  w->maximized = maximized == 3;
  if (minimized != w->minimized) {
    w->minimized = minimized;
    push(w, minimized ? PLAT_EV_MINIMIZE : PLAT_EV_RESTORE, 0, 0, 0);
  }
}

static void send_to_root(plat_window *w, Atom type, long a, long b, long c,
                         long d) {
  XEvent e;
  memset(&e, 0, sizeof e);
  e.xclient.type = ClientMessage;
  e.xclient.window = w->win;
  e.xclient.message_type = type;
  e.xclient.format = 32;
  e.xclient.data.l[0] = a;
  e.xclient.data.l[1] = b;
  e.xclient.data.l[2] = c;
  e.xclient.data.l[3] = d;
  XSendEvent(w->dpy, w->root, False,
             SubstructureNotifyMask | SubstructureRedirectMask, &e);
}

/* --- keyboard ---------------------------------------------------------------- */

static int32_t key_of_sym(KeySym s) {
  if (s >= XK_a && s <= XK_z)
    return (int32_t)(s - XK_a + 'A');
  if (s >= XK_A && s <= XK_Z)
    return (int32_t)(s - XK_A + 'A');
  if (s >= XK_0 && s <= XK_9)
    return (int32_t)(s - XK_0 + '0');
  if (s >= XK_F1 && s <= XK_F12)
    return PLAT_KEY_F1 + (int32_t)(s - XK_F1);
  switch (s) {
  case XK_BackSpace: return PLAT_KEY_BACKSPACE;
  case XK_Tab:
  case XK_ISO_Left_Tab: return PLAT_KEY_TAB;
  case XK_Return:
  case XK_KP_Enter: return PLAT_KEY_ENTER;
  case XK_Escape: return PLAT_KEY_ESCAPE;
  case XK_space: return PLAT_KEY_SPACE;
  case XK_Left:
  case XK_KP_Left: return PLAT_KEY_LEFT;
  case XK_Right:
  case XK_KP_Right: return PLAT_KEY_RIGHT;
  case XK_Up:
  case XK_KP_Up: return PLAT_KEY_UP;
  case XK_Down:
  case XK_KP_Down: return PLAT_KEY_DOWN;
  case XK_Home:
  case XK_KP_Home: return PLAT_KEY_HOME;
  case XK_End:
  case XK_KP_End: return PLAT_KEY_END;
  case XK_Prior:
  case XK_KP_Prior: return PLAT_KEY_PAGE_UP;
  case XK_Next:
  case XK_KP_Next: return PLAT_KEY_PAGE_DOWN;
  case XK_Insert:
  case XK_KP_Insert: return PLAT_KEY_INSERT;
  case XK_Delete:
  case XK_KP_Delete: return PLAT_KEY_DELETE;
  case XK_Shift_L:
  case XK_Shift_R: return PLAT_KEY_SHIFT;
  case XK_Control_L:
  case XK_Control_R: return PLAT_KEY_CTRL;
  case XK_Alt_L:
  case XK_Alt_R: return PLAT_KEY_ALT;
  default: return PLAT_KEY_UNKNOWN;
  }
}

/* The key, whatever modifiers are down, with the letters where the layout
 * has them. As on Windows, the digit row counts as digits even where they
 * need Shift (French), and a layout without Latin letters (Arabic,
 * Russian) falls back to the next one the user has set up. */
static int32_t key_of(plat_window *w, XKeyEvent *e) {
  KeyCode kc = (KeyCode)e->keycode;
  /* the keypad: digits or arrows, by Num Lock */
  KeySym s = XkbKeycodeToKeysym(w->dpy, kc, 0, 0);
  if (IsKeypadKey(s)) {
    KeySym now = NoSymbol;
    char buf[8];
    XLookupString(e, buf, sizeof buf, &now, NULL);
    return key_of_sym(now);
  }
  unsigned first = (unsigned)XkbGroupForCoreState(e->state);
  for (unsigned i = 0; i < XkbNumKbdGroups; ++i) {
    unsigned group = (first + i) % XkbNumKbdGroups;
    for (unsigned level = 0; level < 2; ++level) {
      s = XkbKeycodeToKeysym(w->dpy, kc, (int)group, (int)level);
      int32_t key = key_of_sym(s);
      /* Shift may only turn a key into a digit */
      if (key != PLAT_KEY_UNKNOWN &&
          (level == 0 || (key >= '0' && key <= '9')))
        return key;
    }
  }
  return PLAT_KEY_UNKNOWN;
}

static void push_text(plat_window *w, const char *s, size_t n, uint32_t mods) {
  for (size_t i = 0; i < n;) {
    unsigned char c = (unsigned char)s[i++];
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t cp = more == 3 ? c & 7u : more == 2 ? c & 15u : more ? c & 31u : c;
    for (; more > 0 && i < n; --more)
      cp = cp << 6 | ((unsigned char)s[i++] & 0x3Fu);
    if (cp < 0x20 || cp == 0x7F)
      continue; /* Enter, Tab, Backspace...: handled as keys */
    plat_event ev = {.type = PLAT_EV_TEXT, .codepoint = cp, .mods = mods};
    plat_queue_push(&w->queue, &ev);
  }
}

static void on_key(plat_window *w, XKeyEvent *e) {
  int down = e->type == KeyPress;
  uint32_t mods = mods_of(e->state);
  w->time = e->time;
  if (e->keycode != 0) { /* 0: text an input method commits */
    plat_event ev = {.type = down ? PLAT_EV_KEY_DOWN : PLAT_EV_KEY_UP};
    ev.key = key_of(w, e);
    /* the state is from before the event: count the key itself */
    uint32_t self = ev.key == PLAT_KEY_SHIFT  ? PLAT_MOD_SHIFT
                    : ev.key == PLAT_KEY_CTRL ? PLAT_MOD_CTRL
                    : ev.key == PLAT_KEY_ALT  ? PLAT_MOD_ALT
                                              : 0;
    ev.mods = down ? mods | self : mods & ~self;
    unsigned char *byte = &w->keys_down[(e->keycode & 255) / 8];
    unsigned char bit = (unsigned char)(1u << (e->keycode & 7));
    ev.repeat = down && (*byte & bit) != 0;
    *byte = (unsigned char)(down ? *byte | bit : *byte & ~bit);
    plat_queue_push(&w->queue, &ev);
  }
  /* Ctrl and Alt combinations are commands, not text (AltGr is neither) */
  if (!down || (mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT)))
    return;
  char small[64], *text = small;
  int n;
  if (w->ic != NULL) {
    Status st;
    n = Xutf8LookupString(w->ic, e, small, sizeof small, NULL, &st);
    if (st == XBufferOverflow) {
      text = ui_mem_malloc((size_t)n);
      if (text == NULL)
        return;
      n = Xutf8LookupString(w->ic, e, text, n, NULL, &st);
    }
    if (st == XLookupChars || st == XLookupBoth)
      push_text(w, text, (size_t)n, mods);
    if (text != small)
      ui_mem_free(text);
    return;
  }
  /* no input method: what the key itself says */
  KeySym s = NoSymbol;
  XLookupString(e, small, sizeof small, &s, NULL);
  uint32_t cp = (s >= 0x20 && s <= 0x7E) || (s >= 0xA0 && s <= 0xFF) ? (uint32_t)s
                : (s & 0xFF000000) == 0x01000000 ? (uint32_t)(s & 0xFFFFFF)
                                                 : 0;
  if (cp != 0) {
    plat_event ev = {.type = PLAT_EV_TEXT, .codepoint = cp, .mods = mods};
    plat_queue_push(&w->queue, &ev);
  }
}

/* --- mouse -------------------------------------------------------------------- */

static void on_button(plat_window *w, const XButtonEvent *e) {
  int down = e->type == ButtonPress;
  plat_event ev = {.x = e->x, .y = e->y, .mods = mods_of(e->state)};
  w->time = e->time;
  switch (e->button) {
  case Button1: ev.button = PLAT_BUTTON_LEFT; break;
  case Button2: ev.button = PLAT_BUTTON_MIDDLE; break;
  case Button3: ev.button = PLAT_BUTTON_RIGHT; break;
  case Button4: /* the wheel: one press and release per notch */
  case Button5:
  case 6:
  case 7:
    if (!down)
      return;
    ev.type = PLAT_EV_WHEEL;
    ev.wheel_y = e->button == Button4 ? 1.0f : e->button == Button5 ? -1.0f : 0;
    ev.wheel_x = e->button == 7 ? 1.0f : e->button == 6 ? -1.0f : 0;
    plat_queue_push(&w->queue, &ev);
    return;
  default: return; /* back, forward */
  }
  /* X keeps sending us the mouse while a button is down */
  ev.type = down ? PLAT_EV_MOUSE_DOWN : PLAT_EV_MOUSE_UP;
  plat_queue_push(&w->queue, &ev);
  if (down) {
    ++w->buttons_down;
  } else if (w->buttons_down > 0 && --w->buttons_down == 0 && w->outside) {
    w->outside = 0;
    push(w, PLAT_EV_MOUSE_LEAVE, 0, 0, 0);
  }
}

static void on_crossing(plat_window *w, const XCrossingEvent *e) {
  if (e->mode != NotifyNormal)
    return; /* a grab began or ended; the pointer did not move */
  if (e->type == EnterNotify) {
    w->outside = 0;
    plat_event ev = {.type = PLAT_EV_MOUSE_MOVE, .x = e->x, .y = e->y,
                     .mods = mods_of(e->state)};
    plat_queue_push(&w->queue, &ev);
  } else if (w->buttons_down > 0) {
    w->outside = 1; /* told once the drag ends */
  } else {
    push(w, PLAT_EV_MOUSE_LEAVE, 0, 0, 0);
  }
}

/* --- clipboard: owning the selection ------------------------------------------ */

static void on_selection_request(plat_window *w,
                                 const XSelectionRequestEvent *r) {
  XEvent e;
  memset(&e, 0, sizeof e);
  e.xselection.type = SelectionNotify;
  e.xselection.requestor = r->requestor;
  e.xselection.selection = r->selection;
  e.xselection.target = r->target;
  e.xselection.time = r->time;
  Atom prop = r->property != None ? r->property : r->target; /* old clients */
  size_t len = w->clipboard != NULL ? strlen(w->clipboard) : 0;
  long max = XExtendedMaxRequestSize(w->dpy);
  if (max == 0)
    max = XMaxRequestSize(w->dpy);
  if (w->clipboard != NULL && r->target == w->atom[TARGETS]) {
    Atom list[] = {w->atom[TARGETS], w->atom[UTF8_STRING],
                   w->atom[TEXT_PLAIN_UTF8]};
    XChangeProperty(w->dpy, r->requestor, prop, XA_ATOM, 32, PropModeReplace,
                    (const unsigned char *)list,
                    (int)(sizeof list / sizeof list[0]));
    e.xselection.property = prop;
  } else if (w->clipboard != NULL &&
             (r->target == w->atom[UTF8_STRING] ||
              r->target == w->atom[TEXT_PLAIN_UTF8]) &&
             len < (size_t)max * 4 - 100) { /* the size is in words */
    XChangeProperty(w->dpy, r->requestor, prop, r->target, 8, PropModeReplace,
                    (const unsigned char *)w->clipboard, (int)len);
    e.xselection.property = prop;
  }
  XSendEvent(w->dpy, r->requestor, False, NoEventMask, &e);
}

/* --- events ------------------------------------------------------------------- */

static void on_message(plat_window *w, XClientMessageEvent *e) {
  if (e->message_type != w->atom[WM_PROTOCOLS])
    return;
  if ((Atom)e->data.l[0] == w->atom[WM_DELETE_WINDOW]) {
    /* Never destroy here: the application owns the window's lifetime. */
    w->should_close = 1;
    push(w, PLAT_EV_CLOSE, 0, 0, 0);
  } else if ((Atom)e->data.l[0] == w->atom[NET_WM_PING]) {
    e->window = w->root; /* we are not frozen */
    XSendEvent(w->dpy, w->root, False,
               SubstructureNotifyMask | SubstructureRedirectMask,
               (XEvent *)e);
  }
}

static void dispatch(plat_window *w, XEvent *e) {
  if (e->type == MappingNotify) {
    XRefreshKeyboardMapping(&e->xmapping);
    return;
  }
  if (e->xany.window == w->root) {
    if (e->type == PropertyNotify &&
        e->xproperty.atom == XA_RESOURCE_MANAGER) {
      uint32_t dpi = read_dpi(w);
      if (dpi != w->dpi) {
        w->dpi = dpi;
        push(w, PLAT_EV_DPI, 0, 0, (int32_t)dpi);
      }
    }
    return;
  }
  if (e->xany.window != w->win)
    return;
  switch (e->type) {
  case KeyPress:
  case KeyRelease: on_key(w, &e->xkey); break;
  case ButtonPress:
  case ButtonRelease: on_button(w, &e->xbutton); break;
  case MotionNotify: {
    plat_event ev = {.type = PLAT_EV_MOUSE_MOVE, .x = e->xmotion.x,
                     .y = e->xmotion.y, .mods = mods_of(e->xmotion.state)};
    plat_queue_push(&w->queue, &ev);
    break;
  }
  case EnterNotify:
  case LeaveNotify: on_crossing(w, &e->xcrossing); break;
  case FocusIn:
  case FocusOut:
    if (e->xfocus.mode == NotifyGrab || e->xfocus.mode == NotifyUngrab ||
        e->xfocus.detail == NotifyPointer)
      break;
    memset(w->keys_down, 0, sizeof w->keys_down);
    if (w->ic != NULL)
      (e->type == FocusIn ? XSetICFocus : XUnsetICFocus)(w->ic);
    push(w, PLAT_EV_FOCUS, 0, 0, e->type == FocusIn);
    break;
  case ConfigureNotify:
    if (e->xconfigure.width != w->width || e->xconfigure.height != w->height) {
      w->width = e->xconfigure.width;
      w->height = e->xconfigure.height;
      push(w, PLAT_EV_RESIZE, w->width, w->height, 0);
      w->exposed = 0; /* the application redraws for the new size */
    }
    break;
  case Expose:
    if (e->xexpose.count == 0)
      w->exposed = 1;
    break;
  case MapNotify:
    w->mapped = 1;
    read_state(w);
    break;
  case UnmapNotify: w->mapped = 0; break;
  case PropertyNotify:
    if (e->xproperty.atom == w->atom[WM_STATE] ||
        e->xproperty.atom == w->atom[NET_WM_STATE])
      read_state(w);
    break;
  case ClientMessage: on_message(w, &e->xclient); break;
  case DestroyNotify: /* another program killed it: nothing is left to show */
    w->win = None;
    w->shown = w->managed = w->mapped = 0;
    w->should_close = 1;
    push(w, PLAT_EV_CLOSE, 0, 0, 0);
    break;
  case SelectionRequest:
    on_selection_request(w, &e->xselectionrequest);
    break;
  case SelectionClear:
    if (e->xselectionclear.selection == w->atom[CLIPBOARD]) {
      ui_mem_free(w->clipboard); /* another program copied something */
      w->clipboard = NULL;
    }
    break;
  }
}

/* Handles everything that has arrived for one window. */
static void pump_window(plat_window *w) {
  /* XPending also sends what we have queued for the server */
  while (XPending(w->dpy) > 0) {
    XEvent e;
    XNextEvent(w->dpy, &e);
    if (!XFilterEvent(&e, None)) /* else an input method took it */
      dispatch(w, &e);
  }
  if (os_atomic_load(&w->wake_pending)) {
    uint64_t n;
    /* clear the eventfd before the flag, so that a wake in between raises
     * it again or is part of this one */
    if (read(w->wake_fd, &n, sizeof n) == (ssize_t)sizeof n) {
      os_atomic_swap(&w->wake_pending, 0);
      push(w, PLAT_EV_WAKE, 0, 0, 0); /* one event for a burst of wakes */
    }
  }
}

static void pump(void) {
  for (plat_window *w = tls_windows; w != NULL; w = w->next)
    pump_window(w);
  /* what was uncovered is drawn again (not while a handler could still
   * change the list of windows above) */
  for (plat_window *w = tls_windows, *next; w != NULL; w = next) {
    next = w->next;
    if (w->exposed) {
      w->exposed = 0;
      if (w->on_refresh != NULL)
        w->on_refresh(w, w->userdata);
    }
  }
}

/* Sleeps until one of the thread's windows has something to handle, or
 * `ms` pass (-1: no limit). */
static void wait_ready(int ms) {
  for (;;) {
    struct pollfd small[16], *fds = small;
    size_t n = 0, i = 0;
    int ready = 0;
    for (plat_window *w = tls_windows; w != NULL; w = w->next) {
      ready |= XPending(w->dpy) > 0; /* already read, not yet handled */
      n += 2;
    }
    if (ready || n == 0)
      return;
    if (n > sizeof small / sizeof small[0]) {
      fds = ui_mem_malloc(n * sizeof *fds);
      if (fds == NULL) { /* serve the first windows, look at all soon */
        fds = small;
        n = sizeof small / sizeof small[0];
        ms = ms < 0 || ms > 10 ? 10 : ms;
      }
    }
    for (plat_window *w = tls_windows; w != NULL && i + 1 < n; w = w->next) {
      fds[i++] = (struct pollfd){ConnectionNumber(w->dpy), POLLIN, 0};
      fds[i++] = (struct pollfd){w->wake_fd, POLLIN, 0};
    }
    int r = poll(fds, (nfds_t)n, ms);
    if (fds != small)
      ui_mem_free(fds);
    if (r >= 0 || errno != EINTR)
      return;
  }
}

/* --- windows ------------------------------------------------------------------ */

void plat_enable_dpi_awareness(void) { /* X11 never scales for us */ }

static void set_size_hints(plat_window *w, int32_t width, int32_t height) {
  XSizeHints *h = XAllocSizeHints();
  if (h == NULL)
    return;
  if (!w->resizable) {
    h->flags = PMinSize | PMaxSize;
    h->min_width = h->max_width = width;
    h->min_height = h->max_height = height;
  }
  XSetWMNormalHints(w->dpy, w->win, h);
  XFree(h);
}

static int utf8_ok(const char *s) {
  return plat_utf8_to_utf16(s, NULL, 0) != (size_t)-1;
}

static plat_status set_title(plat_window *w, const char *title) {
  char *copy = ui_mem_strdup(title);
  if (copy == NULL)
    return PLAT_ERR_NOMEM;
  ui_mem_free(w->title);
  w->title = copy;
  XChangeProperty(w->dpy, w->win, w->atom[NET_WM_NAME], w->atom[UTF8_STRING],
                  8, PropModeReplace, (const unsigned char *)copy,
                  (int)strlen(copy));
  /* and for window managers that predate UTF-8 */
  Xutf8SetWMProperties(w->dpy, w->win, copy, copy, NULL, 0, NULL, NULL, NULL);
  return PLAT_OK;
}

static void open_input_method(plat_window *w) {
  XSetLocaleModifiers(""); /* XMODIFIERS names the user's input method */
  w->im = XOpenIM(w->dpy, NULL, NULL, NULL);
  if (w->im == NULL) {
    XSetLocaleModifiers("@im=none"); /* it is not running: dead keys only */
    w->im = XOpenIM(w->dpy, NULL, NULL, NULL);
  }
  if (w->im != NULL)
    w->ic = XCreateIC(w->im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                      XNClientWindow, w->win, XNFocusWindow, w->win,
                      (char *)NULL);
}

static int has_window_manager(plat_window *w) {
  Atom actual;
  int format;
  unsigned long n;
  unsigned char *p =
      get_property(w, w->root, w->atom[NET_SUPPORTING_WM_CHECK], XA_WINDOW,
                   False, &actual, &format, &n);
  if (p != NULL)
    XFree(p);
  return n > 0;
}

static void wait_input(plat_window *w, uint64_t until) {
  uint64_t now = os_ticks_ms();
  struct pollfd fd = {ConnectionNumber(w->dpy), POLLIN, 0};
  if (now < until)
    poll(&fd, 1, (int)(until - now));
}

static Bool is_our_mark(Display *d, XEvent *e, XPointer arg) {
  const plat_window *w = (const void *)arg;
  (void)d;
  return e->type == PropertyNotify && e->xproperty.window == w->win &&
         e->xproperty.atom == w->atom[NET_WM_PID];
}

/* The server's clock now, as it stamps a change of a property (here by
 * nothing). */
static Time server_time(plat_window *w) {
  XEvent e;
  XChangeProperty(w->dpy, w->win, w->atom[NET_WM_PID], XA_CARDINAL, 32,
                  PropModeAppend, NULL, 0);
  XSync(w->dpy, False); /* it is here now, if the window still is */
  return XCheckIfEvent(w->dpy, &e, is_our_mark, (XPointer)w)
             ? e.xproperty.time
             : CurrentTime;
}

/* Puts the window on screen and handles events until it is there, or gives
 * up: a window manager ignores what is asked of a window it does not show
 * yet. (And, now and then, the request itself while it is busy minimizing
 * the window: ask again.) A minimized window comes back by a request to
 * activate it, which GNOME refuses, marking the window as wanting attention,
 * if the user has pressed a key anywhere since the time it gives: that must
 * be now, not the last input this window had. */
static void map_window(plat_window *w) {
  int managed = has_window_manager(w);
  uint64_t deadline = os_ticks_ms() + MAP_TIMEOUT_MS;
  uint64_t retry = 0;
  for (;;) {
    uint64_t now = os_ticks_ms();
    if (now >= retry) {
      XMapRaised(w->dpy, w->win); /* also ends a minimized state */
      if (w->iconic)
        send_to_root(w, w->atom[NET_ACTIVE_WINDOW], 1, (long)server_time(w), 0,
                     0);
      retry = now + MAP_RETRY_MS;
    }
    pump_window(w);
    if ((w->mapped && !w->minimized && (w->managed || !managed)) ||
        now >= deadline)
      return;
    wait_input(w, retry);
  }
}

/* Takes the window off the screen and waits for the window manager to let
 * go of it. The server gives the id of a destroyed window to the next one
 * of a new connection, which would get what was meant for the old. */
static void withdraw_window(plat_window *w) {
  XWithdrawWindow(w->dpy, w->win, DefaultScreen(w->dpy));
  uint64_t deadline = os_ticks_ms() + WITHDRAW_TIMEOUT_MS;
  while (w->managed && os_ticks_ms() < deadline) {
    pump_window(w);
    if (w->managed)
      wait_input(w, deadline);
  }
  w->shown = w->managed = w->minimized = 0;
}

plat_status plat_window_create(const plat_window_desc *desc,
                               plat_window **out) {
  if (out == NULL)
    return PLAT_ERR_INVALID_ARG;
  *out = NULL;
  if (desc == NULL)
    return PLAT_ERR_INVALID_ARG;
  const char *title = desc->title ? desc->title : "";
  if (!utf8_ok(title))
    return PLAT_ERR_INVALID_ARG;

  x11_init_once();
  plat_window *w = ui_mem_calloc(1, sizeof *w);
  if (w == NULL)
    return PLAT_ERR_NOMEM;
  plat_queue_init(&w->queue);
  w->on_refresh = desc->on_refresh;
  w->userdata = desc->userdata;
  w->resizable = desc->resizable;
  w->width = desc->width > 0 ? desc->width : PLAT_DEFAULT_W;
  w->height = desc->height > 0 ? desc->height : PLAT_DEFAULT_H;
  w->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  w->dpy = XOpenDisplay(NULL);
  w->next = tls_windows;
  tls_windows = w;
  if (w->dpy == NULL || w->wake_fd < 0) {
    plat_window_destroy(w);
    return PLAT_ERR_OS;
  }
  w->root = DefaultRootWindow(w->dpy);
  /* A new connection gets the ids of one that has just closed. While the
   * window manager is still busy with that one's window, a new window by the
   * same id gets what was meant for it, up to being taken for minimized: so
   * start somewhere else. (Xlib has the next id ready after a request.) */
  for (unsigned skip = (unsigned)os_ticks_ms() % 1024; skip > 0; --skip) {
    XAllocID(w->dpy);
    XNoOp(w->dpy);
  }
  XInternAtoms(w->dpy, (char **)(uintptr_t)k_atoms, ATOM_COUNT, False,
               w->atom);
  XSelectInput(w->dpy, w->root, PropertyChangeMask); /* Xft.dpi */
  XkbSetDetectableAutoRepeat(w->dpy, True, NULL);

  XSetWindowAttributes a;
  memset(&a, 0, sizeof a);
  a.event_mask = KeyPressMask | KeyReleaseMask | ButtonPressMask |
                 ButtonReleaseMask | PointerMotionMask | EnterWindowMask |
                 LeaveWindowMask | FocusChangeMask | StructureNotifyMask |
                 ExposureMask | PropertyChangeMask;
  a.bit_gravity = NorthWestGravity; /* and no background: avoids flicker */
  w->win = XCreateWindow(w->dpy, w->root, 0, 0, (unsigned)w->width,
                         (unsigned)w->height, 0, CopyFromParent, InputOutput,
                         CopyFromParent, CWEventMask | CWBitGravity, &a);
  XSync(w->dpy, False);
  if (w->last_error != 0 || w->win == None) {
    plat_window_destroy(w);
    return PLAT_ERR_OS;
  }
  Atom protocols[] = {w->atom[WM_DELETE_WINDOW], w->atom[NET_WM_PING]};
  XSetWMProtocols(w->dpy, w->win, protocols, 2);
  long pid = (long)getpid();
  XChangeProperty(w->dpy, w->win, w->atom[NET_WM_PID], XA_CARDINAL, 32,
                  PropModeReplace, (const unsigned char *)&pid, 1);
  XClassHint cls = {(char *)(uintptr_t) "htmlui", (char *)(uintptr_t) "htmlui"};
  XSetClassHint(w->dpy, w->win, &cls);
  XWMHints wm = {.flags = InputHint | StateHint, .input = True,
                 .initial_state = NormalState};
  XSetWMHints(w->dpy, w->win, &wm);
  set_size_hints(w, w->width, w->height);
  if (set_title(w, title) != PLAT_OK) {
    plat_window_destroy(w);
    return PLAT_ERR_NOMEM;
  }
  open_input_method(w);
  w->dpi = read_dpi(w);
  if (desc->visible)
    plat_window_set_state(w, PLAT_WINDOW_NORMAL);
  /* Start with an empty queue: creation-time events describe the initial
   * state, which the caller already knows from the descriptor. */
  XSync(w->dpy, False);
  pump_window(w);
  plat_queue_init(&w->queue);
  w->exposed = 0;
  *out = w;
  return PLAT_OK;
}

void plat_window_destroy(plat_window *w) {
  if (w == NULL)
    return;
  if (w->vk_dpy != NULL)
    XCloseDisplay(w->vk_dpy);
  if (w->shown)
    withdraw_window(w);
  if (w->dpy != NULL) {
    if (w->ic != NULL)
      XDestroyIC(w->ic);
    if (w->im != NULL)
      XCloseIM(w->im);
    if (w->win != None)
      XDestroyWindow(w->dpy, w->win);
    XCloseDisplay(w->dpy); /* frees the cursors too */
  }
  if (w->wake_fd >= 0)
    close(w->wake_fd);
  for (plat_window **p = &tls_windows; *p != NULL; p = &(*p)->next)
    if (*p == w) {
      *p = w->next;
      break;
    }
  ui_mem_free(w->title);
  ui_mem_free(w->clipboard);
  ui_mem_free(w);
}

Display *plat_x11_vk_display(plat_window *w) {
  if (w->vk_dpy == NULL) {
    XSync(w->dpy, False); /* the window must exist for the other one */
    w->vk_dpy = XOpenDisplay(DisplayString(w->dpy));
  }
  return w->vk_dpy;
}

void plat_poll_events(plat_window *w) {
  (void)w; /* events for every window on this thread are handled */
  pump();
}

void plat_wait_events(plat_window *w) {
  if (w != NULL && w->queue.count > 0)
    return;
  wait_ready(-1);
  pump();
}

int plat_next_event(plat_window *w, plat_event *ev) {
  if (w == NULL || ev == NULL)
    return 0;
  return plat_queue_pop(&w->queue, ev);
}

void plat_window_size(const plat_window *w, int32_t *width, int32_t *height) {
  if (width)
    *width = w && !w->minimized ? w->width : 0;
  if (height)
    *height = w && !w->minimized ? w->height : 0;
}

plat_status plat_window_set_size(plat_window *w, int32_t width,
                                 int32_t height) {
  if (w == NULL || width <= 0 || height <= 0)
    return PLAT_ERR_INVALID_ARG;
  w->last_error = 0;
  set_size_hints(w, width, height);
  XResizeWindow(w->dpy, w->win, (unsigned)width, (unsigned)height);
  XSync(w->dpy, False);
  return w->last_error == 0 ? PLAT_OK : PLAT_ERR_OS;
}

static void set_maximized(plat_window *w, int on) {
  send_to_root(w, w->atom[NET_WM_STATE], on ? 1 : 0,
               (long)w->atom[NET_WM_STATE_MAX_H],
               (long)w->atom[NET_WM_STATE_MAX_V], 1);
}

plat_status plat_window_set_state(plat_window *w, plat_window_state state) {
  if (w == NULL)
    return PLAT_ERR_INVALID_ARG;
  switch (state) {
  case PLAT_WINDOW_HIDDEN:
    withdraw_window(w);
    break;
  case PLAT_WINDOW_NORMAL:
  case PLAT_WINDOW_MINIMIZED:
  case PLAT_WINDOW_MAXIMIZED:
    if (!w->shown || (w->minimized && state != PLAT_WINDOW_MINIMIZED)) {
      w->shown = 1;
      map_window(w);
    }
    if (state == PLAT_WINDOW_MINIMIZED)
      XIconifyWindow(w->dpy, w->win, DefaultScreen(w->dpy));
    else if (state == PLAT_WINDOW_MAXIMIZED || w->maximized)
      set_maximized(w, state == PLAT_WINDOW_MAXIMIZED);
    break;
  default: return PLAT_ERR_INVALID_ARG;
  }
  XFlush(w->dpy);
  return PLAT_OK;
}

plat_status plat_window_set_fullscreen(plat_window *w, int on) {
  if (w == NULL)
    return PLAT_ERR_INVALID_ARG;
  send_to_root(w, w->atom[NET_WM_STATE], on ? 1 : 0,
               (long)w->atom[NET_WM_STATE_FULLSCREEN], 0, 1);
  XFlush(w->dpy);
  return PLAT_OK;
}

int plat_window_fullscreen(const plat_window *w) {
  return w != NULL && w->fullscreen;
}

plat_status plat_window_set_icon(plat_window *w, const uint8_t *rgba,
                                 uint32_t width, uint32_t height) {
  if (w == NULL || rgba == NULL || width == 0 || height == 0 ||
      width > 256 || height > 256)
    return PLAT_ERR_INVALID_ARG;
  size_t n = (size_t)width * height;
  unsigned long *v = ui_mem_malloc((n + 2) * sizeof *v); /* 32 bits in each */
  if (v == NULL)
    return PLAT_ERR_NOMEM;
  v[0] = width;
  v[1] = height;
  for (size_t i = 0; i < n; ++i, rgba += 4)
    v[i + 2] = (unsigned long)rgba[3] << 24 | (unsigned long)rgba[0] << 16 |
               (unsigned long)rgba[1] << 8 | rgba[2];
  XChangeProperty(w->dpy, w->win, w->atom[NET_WM_ICON], XA_CARDINAL, 32,
                  PropModeReplace, (const unsigned char *)v, (int)n + 2);
  XFlush(w->dpy);
  ui_mem_free(v);
  return PLAT_OK;
}

plat_window_state plat_window_get_state(const plat_window *w) {
  if (w == NULL || !w->shown)
    return PLAT_WINDOW_HIDDEN;
  if (w->minimized)
    return PLAT_WINDOW_MINIMIZED;
  return w->maximized ? PLAT_WINDOW_MAXIMIZED : PLAT_WINDOW_NORMAL;
}

uint32_t plat_window_dpi(const plat_window *w) { return w ? w->dpi : 0; }

plat_status plat_window_set_title(plat_window *w, const char *title) {
  if (w == NULL || title == NULL || !utf8_ok(title))
    return PLAT_ERR_INVALID_ARG;
  plat_status st = set_title(w, title);
  XFlush(w->dpy);
  return st;
}

size_t plat_window_title(const plat_window *w, char *buf, size_t cap) {
  if (buf != NULL && cap > 0)
    buf[0] = '\0';
  if (w == NULL)
    return 0;
  size_t len = strlen(w->title);
  if (buf != NULL && cap > 0) {
    size_t n = len < cap ? len : cap - 1;
    while (n < len && n > 0 && ((unsigned char)w->title[n] & 0xC0) == 0x80)
      --n; /* never cut a character */
    memcpy(buf, w->title, n);
    buf[n] = '\0';
  }
  return len;
}

int plat_should_close(const plat_window *w) { return w ? w->should_close : 1; }

void plat_request_close(plat_window *w) {
  if (w == NULL)
    return;
  w->should_close = 1;
  push(w, PLAT_EV_CLOSE, 0, 0, 0);
}

void plat_wake(plat_window *w) {
  if (w == NULL || os_atomic_swap(&w->wake_pending, 1) != 0)
    return;
  uint64_t one = 1;
  if (write(w->wake_fd, &one, sizeof one) < 0)
    os_atomic_swap(&w->wake_pending, 0);
}

plat_status plat_set_cursor(plat_window *w, int cursor) {
  /* names from the cursor font, which themes replace with their own */
  static const unsigned shapes[PLAT_CURSOR_COUNT] = {
      XC_left_ptr, XC_hand2, XC_xterm, XC_fleur, XC_circle, XC_watch};
  if (w == NULL || cursor < 0 || cursor >= PLAT_CURSOR_COUNT)
    return PLAT_ERR_INVALID_ARG;
  if (w->cursor != cursor || w->cursors[cursor] == None) {
    if (w->cursors[cursor] == None && cursor == PLAT_CURSOR_NONE) {
      static const char nothing[1] = {0};
      XColor black;
      memset(&black, 0, sizeof black);
      Pixmap p = XCreateBitmapFromData(w->dpy, w->win, nothing, 1, 1);
      w->cursors[cursor] =
          XCreatePixmapCursor(w->dpy, p, p, &black, &black, 0, 0);
      XFreePixmap(w->dpy, p);
    }
    if (w->cursors[cursor] == None)
      w->cursors[cursor] = XCreateFontCursor(w->dpy, shapes[cursor]);
    w->cursor = cursor;
    XDefineCursor(w->dpy, w->win, w->cursors[cursor]);
    XFlush(w->dpy);
  }
  return PLAT_OK;
}

/* --- clipboard ---------------------------------------------------------------- */

plat_status plat_clipboard_set_text(plat_window *w, const char *utf8,
                                    size_t len) {
  if (w == NULL || (utf8 == NULL && len > 0))
    return PLAT_ERR_INVALID_ARG;
  char *copy = NULL;
  if (len > 0) {
    copy = ui_mem_malloc(len + 1);
    if (copy == NULL)
      return PLAT_ERR_NOMEM;
    memcpy(copy, utf8, len);
    copy[len] = '\0'; /* a NUL inside ends the text early */
    if (!utf8_ok(copy)) {
      ui_mem_free(copy);
      return PLAT_ERR_INVALID_ARG;
    }
    if (copy[0] == '\0') {
      ui_mem_free(copy);
      copy = NULL;
    }
  }
  Time when = w->time != 0 ? w->time : CurrentTime;
  if (copy == NULL)
    when = CurrentTime; /* whoever owns it */
  XSetSelectionOwner(w->dpy, w->atom[CLIPBOARD], copy ? w->win : None, when);
  int ok = copy == NULL ||
           XGetSelectionOwner(w->dpy, w->atom[CLIPBOARD]) == w->win;
  XFlush(w->dpy);
  if (!ok) {
    ui_mem_free(copy);
    return PLAT_ERR_OS;
  }
  ui_mem_free(w->clipboard);
  w->clipboard = copy;
  return PLAT_OK;
}

typedef struct wanted {
  int type;
  Window win;
  Atom atom; /* PropertyNotify: the property, newly set */
} wanted;

static Bool is_wanted(Display *dpy, XEvent *e, XPointer arg) {
  const wanted *want = (const wanted *)(void *)arg;
  (void)dpy;
  return e->type == want->type && e->xany.window == want->win &&
         (e->type != PropertyNotify ||
          (e->xproperty.atom == want->atom &&
           e->xproperty.state == PropertyNewValue));
}

/* Waits for one event, leaving the others queued. */
static int wait_event(plat_window *w, wanted want, XEvent *e) {
  uint64_t deadline = os_ticks_ms() + CLIPBOARD_TIMEOUT_MS;
  while (!XCheckIfEvent(w->dpy, e, is_wanted, (XPointer)&want)) {
    uint64_t now = os_ticks_ms();
    if (now >= deadline)
      return 0;
    struct pollfd fd = {ConnectionNumber(w->dpy), POLLIN, 0};
    poll(&fd, 1, (int)(deadline - now));
  }
  return 1;
}

/* The text sent for `target`, or NULL. */
static char *fetch_selection(plat_window *w, Atom target) {
  Atom prop = w->atom[HTMLUI_CLIPBOARD], actual;
  XEvent e;
  XDeleteProperty(w->dpy, w->win, prop);
  XConvertSelection(w->dpy, w->atom[CLIPBOARD], target, prop, w->win,
                    CurrentTime);
  if (!wait_event(w, (wanted){SelectionNotify, w->win, None}, &e) ||
      e.xselection.property == None)
    return NULL;
  int format;
  unsigned long n;
  /* the property's own arrival, so that INCR below waits for the next */
  while (XCheckIfEvent(w->dpy, &e, is_wanted,
                       (XPointer) & (wanted){PropertyNotify, w->win, prop})) {
  }
  unsigned char *data = get_property(w, w->win, prop, AnyPropertyType, True,
                                     &actual, &format, &n);
  if (data == NULL)
    return NULL;
  char *out = NULL;
  if (actual != w->atom[INCR]) {
    if (format == 8 && (out = ui_mem_malloc(n + 1)) != NULL) {
      memcpy(out, data, n);
      out[n] = '\0';
    }
    XFree(data);
    return out;
  }
  /* a long text comes in pieces, each set once we delete the last; an
   * empty one ends it */
  XFree(data);
  size_t len = 0;
  int done = 0;
  while (!done &&
         wait_event(w, (wanted){PropertyNotify, w->win, prop}, &e)) {
    data = get_property(w, w->win, prop, AnyPropertyType, True, &actual,
                        &format, &n);
    char *bigger = ui_mem_realloc(out, len + n + 1);
    if (bigger != NULL) {
      out = bigger;
      if (data != NULL && format == 8)
        memcpy(out + len, data, n);
      len += n;
      out[len] = '\0';
    }
    done = n == 0 || bigger == NULL;
    if (data != NULL)
      XFree(data);
  }
  if (!done) { /* the other program stopped halfway */
    ui_mem_free(out);
    out = NULL;
  }
  return out;
}

char *plat_clipboard_get_text(plat_window *w) {
  if (w == NULL)
    return NULL;
  Window owner = XGetSelectionOwner(w->dpy, w->atom[CLIPBOARD]);
  if (owner == None)
    return NULL;
  /* one of ours could not answer while we wait here */
  for (plat_window *o = tls_windows; o != NULL; o = o->next)
    if (o->win == owner)
      return ui_mem_strdup(o->clipboard);
  char *out = fetch_selection(w, w->atom[UTF8_STRING]);
  if (out == NULL)
    out = fetch_selection(w, w->atom[TEXT_PLAIN_UTF8]);
  if (out == NULL)
    return NULL;
  size_t o = 0; /* "\r\n" -> "\n" */
  for (size_t i = 0; out[i]; ++i)
    if (!(out[i] == '\r' && out[i + 1] == '\n'))
      out[o++] = out[i];
  out[o] = '\0';
  if (o == 0 || !utf8_ok(out)) {
    ui_mem_free(out);
    return NULL;
  }
  return out;
}

/* --- the rest ----------------------------------------------------------------- */

void *plat_window_native(const plat_window *w) {
  return w ? (void *)(uintptr_t)w->win : NULL;
}

uint64_t plat_dropped_events(const plat_window *w) {
  return w ? w->queue.dropped : 0;
}

uint32_t plat_last_os_error(const plat_window *w) {
  return w ? w->last_error : 0;
}
