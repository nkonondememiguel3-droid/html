/* Win32 implementation of plat.h. This file and plat_win32_vk.c are the only
 * places in the project that include <windows.h> for windowing. */
#include "ui_mem.h"
#include "plat.h"
#include "plat_internal.h"

#include <windows.h>

#include <stdlib.h>
#include <string.h>

#define PLAT_CLASS_NAME L"HtmlUiWindowClass"
#define PLAT_DEFAULT_W 1024
#define PLAT_DEFAULT_H 768
#define PLAT_WM_WAKE (WM_APP + 1)

struct plat_window {
  HWND hwnd;
  HINSTANCE hinstance;
  plat_event_queue queue;
  int32_t width, height; /* client size, 0x0 while minimized */
  uint32_t dpi;
  int should_close;
  int minimized;
  int in_size_move;
  DWORD style, ex_style;
  DWORD last_error;
  plat_refresh_fn on_refresh;
  void *userdata;
  volatile LONG wake_pending; /* a wake message is in the queue */
  int tracking_leave;         /* TrackMouseEvent is armed */
  int buttons_down;           /* mouse captured while > 0 */
  WCHAR high_surrogate;       /* first half of a WM_CHAR pair */
  int cursor;                 /* PLAT_CURSOR_* */
  int fullscreen;
  WINDOWPLACEMENT before;     /* it was full screen */
  HICON icon;
};

static uint32_t mods_now(void) {
  uint32_t m = 0;
  if (GetKeyState(VK_SHIFT) < 0)
    m |= PLAT_MOD_SHIFT;
  if (GetKeyState(VK_CONTROL) < 0)
    m |= PLAT_MOD_CTRL;
  if (GetKeyState(VK_MENU) < 0)
    m |= PLAT_MOD_ALT;
  return m;
}

/* Mouse messages carry Shift/Ctrl in wParam; Alt is read from the state. */
static uint32_t mods_of(WPARAM wp) {
  uint32_t m = 0;
  if (wp & MK_SHIFT)
    m |= PLAT_MOD_SHIFT;
  if (wp & MK_CONTROL)
    m |= PLAT_MOD_CTRL;
  if (GetKeyState(VK_MENU) < 0)
    m |= PLAT_MOD_ALT;
  return m;
}

static int32_t key_of(WPARAM vk) {
  if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
    return (int32_t)vk;
  if (vk >= VK_F1 && vk <= VK_F12)
    return PLAT_KEY_F1 + (int32_t)(vk - VK_F1);
  switch (vk) {
  case VK_BACK: return PLAT_KEY_BACKSPACE;
  case VK_TAB: return PLAT_KEY_TAB;
  case VK_RETURN: return PLAT_KEY_ENTER;
  case VK_ESCAPE: return PLAT_KEY_ESCAPE;
  case VK_SPACE: return PLAT_KEY_SPACE;
  case VK_LEFT: return PLAT_KEY_LEFT;
  case VK_RIGHT: return PLAT_KEY_RIGHT;
  case VK_UP: return PLAT_KEY_UP;
  case VK_DOWN: return PLAT_KEY_DOWN;
  case VK_HOME: return PLAT_KEY_HOME;
  case VK_END: return PLAT_KEY_END;
  case VK_PRIOR: return PLAT_KEY_PAGE_UP;
  case VK_NEXT: return PLAT_KEY_PAGE_DOWN;
  case VK_INSERT: return PLAT_KEY_INSERT;
  case VK_DELETE: return PLAT_KEY_DELETE;
  case VK_SHIFT: return PLAT_KEY_SHIFT;
  case VK_CONTROL: return PLAT_KEY_CTRL;
  case VK_MENU: return PLAT_KEY_ALT;
  default: return PLAT_KEY_UNKNOWN;
  }
}

static void push_mouse(plat_window *w, plat_event_type type, LPARAM lp,
                       WPARAM wp, int button) {
  plat_event ev = {type};
  ev.x = (int32_t)(short)LOWORD(lp);
  ev.y = (int32_t)(short)HIWORD(lp);
  ev.button = button;
  ev.mods = mods_of(wp);
  plat_queue_push(&w->queue, &ev);
}

static void mouse_button(plat_window *w, int down, int button, WPARAM wp,
                         LPARAM lp) {
  /* capture while a button is down, so the release arrives even outside */
  if (down) {
    if (w->buttons_down++ == 0)
      SetCapture(w->hwnd);
  } else if (w->buttons_down > 0 && --w->buttons_down == 0) {
    ReleaseCapture();
  }
  push_mouse(w, down ? PLAT_EV_MOUSE_DOWN : PLAT_EV_MOUSE_UP, lp, wp, button);
}

static const LPCWSTR k_cursors[PLAT_CURSOR_COUNT] = {
    (LPCWSTR)IDC_ARROW, (LPCWSTR)IDC_HAND, (LPCWSTR)IDC_IBEAM,
    (LPCWSTR)IDC_SIZEALL, (LPCWSTR)IDC_NO, (LPCWSTR)IDC_WAIT};

static HCURSOR cursor_of(int cursor) {
  return cursor == PLAT_CURSOR_NONE ? NULL
                                    : LoadCursorW(NULL, k_cursors[cursor]);
}

plat_status plat_set_cursor(plat_window *w, int cursor) {
  if (w == NULL || cursor < 0 || cursor >= PLAT_CURSOR_COUNT)
    return PLAT_ERR_INVALID_ARG;
  if (w->cursor != cursor) {
    w->cursor = cursor;
    /* show it now if the pointer is over the client area */
    POINT p;
    RECT r;
    if (GetCursorPos(&p) && ScreenToClient(w->hwnd, &p) &&
        GetClientRect(w->hwnd, &r) && PtInRect(&r, p))
      SetCursor(cursor_of(cursor));
  }
  return PLAT_OK;
}

/* The clipboard may be held by another program for a moment. */
static int open_clipboard(HWND hwnd) {
  for (int i = 0; i < 20; ++i) {
    if (OpenClipboard(hwnd))
      return 1;
    Sleep(5);
  }
  return 0;
}

plat_status plat_clipboard_set_text(plat_window *w, const char *utf8,
                                    size_t len) {
  if (w == NULL || (utf8 == NULL && len > 0))
    return PLAT_ERR_INVALID_ARG;
  /* '\n' -> "\r\n", NUL-terminated for the conversion */
  size_t extra = 0;
  for (size_t i = 0; i < len; ++i)
    extra += utf8[i] == '\n' && (i == 0 || utf8[i - 1] != '\r');
  char *crlf = ui_mem_malloc(len + extra + 1);
  if (crlf == NULL)
    return PLAT_ERR_NOMEM;
  size_t o = 0;
  for (size_t i = 0; i < len; ++i) {
    if (utf8[i] == '\0')
      break;
    if (utf8[i] == '\n' && (i == 0 || utf8[i - 1] != '\r'))
      crlf[o++] = '\r';
    crlf[o++] = utf8[i];
  }
  crlf[o] = '\0';
  size_t n = plat_utf8_to_utf16(crlf, NULL, 0);
  if (n == (size_t)-1) {
    ui_mem_free(crlf);
    return PLAT_ERR_INVALID_ARG;
  }
  HGLOBAL mem = NULL;
  if (o > 0) {
    mem = GlobalAlloc(GMEM_MOVEABLE, (n + 1) * sizeof(WCHAR));
    uint16_t *dst = mem ? GlobalLock(mem) : NULL;
    if (dst == NULL) {
      if (mem != NULL)
        GlobalFree(mem);
      ui_mem_free(crlf);
      return PLAT_ERR_NOMEM;
    }
    plat_utf8_to_utf16(crlf, dst, n + 1);
    GlobalUnlock(mem);
  }
  ui_mem_free(crlf);
  if (!open_clipboard(w->hwnd)) {
    if (mem != NULL)
      GlobalFree(mem);
    return PLAT_ERR_OS;
  }
  EmptyClipboard();
  int ok = mem == NULL || SetClipboardData(CF_UNICODETEXT, mem) != NULL;
  CloseClipboard();
  if (!ok) {
    GlobalFree(mem); /* not taken by the clipboard */
    return PLAT_ERR_OS;
  }
  return PLAT_OK;
}

char *plat_clipboard_get_text(plat_window *w) {
  if (w == NULL || !IsClipboardFormatAvailable(CF_UNICODETEXT) ||
      !open_clipboard(w->hwnd))
    return NULL;
  char *out = NULL;
  HANDLE h = GetClipboardData(CF_UNICODETEXT);
  const uint16_t *src = h ? GlobalLock(h) : NULL;
  if (src != NULL) {
    size_t n = plat_utf16_to_utf8(src, NULL, 0);
    if (n != (size_t)-1 && (out = ui_mem_malloc(n + 1)) != NULL) {
      plat_utf16_to_utf8(src, out, n + 1);
      size_t o = 0; /* "\r\n" -> "\n" */
      for (size_t i = 0; out[i]; ++i)
        if (!(out[i] == '\r' && out[i + 1] == '\n'))
          out[o++] = out[i];
      out[o] = '\0';
    }
    GlobalUnlock(h);
  }
  CloseClipboard();
  return out;
}

void plat_wake(plat_window *w) {
  if (w == NULL || w->hwnd == NULL)
    return;
  if (InterlockedCompareExchange(&w->wake_pending, 1, 0) == 0 &&
      !PostMessageW(w->hwnd, PLAT_WM_WAKE, 0, 0))
    InterlockedExchange(&w->wake_pending, 0);
}

static void push(plat_window *w, plat_event_type type, int32_t a, int32_t b,
                 int32_t value) {
  plat_event ev = {type, a, b, value};
  plat_queue_push(&w->queue, &ev);
}

static void refresh(plat_window *w) {
  if (w->in_size_move && w->on_refresh != NULL)
    w->on_refresh(w, w->userdata);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  plat_window *w;
  if (msg == WM_NCCREATE) {
    const CREATESTRUCTW *cs = (const CREATESTRUCTW *)lp;
    w = cs->lpCreateParams;
    w->hwnd = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
    return DefWindowProcW(hwnd, msg, wp, lp);
  }
  w = (plat_window *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if (w == NULL)
    return DefWindowProcW(hwnd, msg, wp, lp);

  switch (msg) {
  case PLAT_WM_WAKE:
    /* one event for a burst of wakes */
    InterlockedExchange(&w->wake_pending, 0);
    push(w, PLAT_EV_WAKE, 0, 0, 0);
    return 0;
  case WM_MOUSEMOVE:
    if (!w->tracking_leave) {
      TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, hwnd, 0};
      w->tracking_leave = TrackMouseEvent(&t) != 0;
    }
    push_mouse(w, PLAT_EV_MOUSE_MOVE, lp, wp, 0);
    return 0;
  case WM_MOUSELEAVE:
    w->tracking_leave = 0;
    push(w, PLAT_EV_MOUSE_LEAVE, 0, 0, 0);
    return 0;
  case WM_LBUTTONDOWN:
  case WM_LBUTTONUP:
    mouse_button(w, msg == WM_LBUTTONDOWN, PLAT_BUTTON_LEFT, wp, lp);
    return 0;
  case WM_RBUTTONDOWN:
  case WM_RBUTTONUP:
    mouse_button(w, msg == WM_RBUTTONDOWN, PLAT_BUTTON_RIGHT, wp, lp);
    return 0;
  case WM_MBUTTONDOWN:
  case WM_MBUTTONUP:
    mouse_button(w, msg == WM_MBUTTONDOWN, PLAT_BUTTON_MIDDLE, wp, lp);
    return 0;
  case WM_CAPTURECHANGED:
    w->buttons_down = 0;
    return 0;
  case WM_MOUSEWHEEL:
  case WM_MOUSEHWHEEL: {
    POINT p = {(short)LOWORD(lp), (short)HIWORD(lp)}; /* screen coords */
    ScreenToClient(hwnd, &p);
    plat_event ev = {PLAT_EV_WHEEL};
    ev.x = p.x;
    ev.y = p.y;
    float notches = (float)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
    if (msg == WM_MOUSEWHEEL)
      ev.wheel_y = notches;
    else
      ev.wheel_x = notches;
    ev.mods = mods_of(GET_KEYSTATE_WPARAM(wp));
    plat_queue_push(&w->queue, &ev);
    return 0;
  }
  case WM_KEYDOWN:
  case WM_KEYUP:
  case WM_SYSKEYDOWN:
  case WM_SYSKEYUP: {
    int down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    plat_event ev = {down ? PLAT_EV_KEY_DOWN : PLAT_EV_KEY_UP};
    ev.key = key_of(wp);
    ev.mods = mods_now();
    ev.repeat = down && (lp & (1 << 30)) != 0;
    plat_queue_push(&w->queue, &ev);
    /* let the system keep Alt+F4 and the window menu */
    if (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)
      break;
    return 0;
  }
  case WM_CHAR: {
    WCHAR c = (WCHAR)wp;
    uint32_t cp;
    if (c >= 0xD800 && c <= 0xDBFF) {
      w->high_surrogate = c;
      return 0;
    }
    if (c >= 0xDC00 && c <= 0xDFFF) {
      if (w->high_surrogate == 0)
        return 0;
      cp = 0x10000 + (((uint32_t)w->high_surrogate - 0xD800) << 10) +
           ((uint32_t)c - 0xDC00);
    } else {
      cp = c;
    }
    w->high_surrogate = 0;
    if (cp < 0x20 || cp == 0x7F)
      return 0; /* Enter, Tab, Backspace...: handled as keys */
    plat_event ev = {PLAT_EV_TEXT};
    ev.codepoint = cp;
    ev.mods = mods_now();
    plat_queue_push(&w->queue, &ev);
    return 0;
  }
  case WM_SETCURSOR:
    if (LOWORD(lp) == HTCLIENT) {
      SetCursor(cursor_of(w->cursor));
      return TRUE;
    }
    break;
  case WM_CLOSE:
    /* Never destroy here: the application owns the window's lifetime. */
    w->should_close = 1;
    push(w, PLAT_EV_CLOSE, 0, 0, 0);
    return 0;

  case WM_SIZE:
    if (wp == SIZE_MINIMIZED) {
      w->minimized = 1;
      w->width = w->height = 0;
      push(w, PLAT_EV_MINIMIZE, 0, 0, 0);
    } else {
      if (w->minimized) {
        w->minimized = 0;
        push(w, PLAT_EV_RESTORE, 0, 0, 0);
      }
      w->width = (int32_t)LOWORD(lp);
      w->height = (int32_t)HIWORD(lp);
      push(w, PLAT_EV_RESIZE, w->width, w->height, 0);
      refresh(w);
    }
    return 0;

  case WM_ENTERSIZEMOVE:
    w->in_size_move = 1;
    return 0;
  case WM_EXITSIZEMOVE:
    w->in_size_move = 0;
    return 0;

  case WM_PAINT:
    refresh(w);
    ValidateRect(hwnd, NULL);
    return 0;
  case WM_ERASEBKGND:
    return 1; /* the renderer paints every pixel; avoid flicker */

  case WM_SETFOCUS:
    push(w, PLAT_EV_FOCUS, 0, 0, 1);
    return 0;
  case WM_KILLFOCUS:
    push(w, PLAT_EV_FOCUS, 0, 0, 0);
    return 0;

  case WM_DPICHANGED: {
    const RECT *r = (const RECT *)lp;
    w->dpi = HIWORD(wp);
    SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left,
                 r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
    push(w, PLAT_EV_DPI, 0, 0, (int32_t)w->dpi);
    return 0;
  }

  case WM_NCDESTROY:
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

void plat_enable_dpi_awareness(void) {
  /* Fails harmlessly if already set (e.g. by a manifest). */
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

static int register_class(HINSTANCE hinstance) {
  WNDCLASSEXW wc;
  memset(&wc, 0, sizeof wc);
  wc.cbSize = sizeof wc;
  wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
  wc.lpfnWndProc = wnd_proc;
  wc.hInstance = hinstance;
  wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
  wc.lpszClassName = PLAT_CLASS_NAME;
  if (RegisterClassExW(&wc) != 0)
    return 1;
  /* Another window (or another instance of this library) registered it. */
  return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

static wchar_t *to_wide(const char *utf8) {
  size_t n = plat_utf8_to_utf16(utf8, NULL, 0);
  if (n == (size_t)-1)
    return NULL;
  wchar_t *buf = ui_mem_malloc((n + 1) * sizeof *buf);
  if (buf != NULL)
    plat_utf8_to_utf16(utf8, (uint16_t *)buf, n + 1);
  return buf;
}

/* Sets the outer window size so the client area is exactly w x h pixels at
 * the window's current DPI. */
static BOOL set_client_size(plat_window *w, int32_t width, int32_t height) {
  RECT r = {0, 0, width, height};
  if (!AdjustWindowRectExForDpi(&r, w->style, FALSE, w->ex_style,
                                GetDpiForWindow(w->hwnd)))
    return FALSE;
  return SetWindowPos(w->hwnd, NULL, 0, 0, r.right - r.left,
                      r.bottom - r.top,
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

plat_status plat_window_create(const plat_window_desc *desc,
                               plat_window **out) {
  if (out == NULL)
    return PLAT_ERR_INVALID_ARG;
  *out = NULL;
  if (desc == NULL)
    return PLAT_ERR_INVALID_ARG;

  const char *title_utf8 = desc->title ? desc->title : "";
  if (plat_utf8_to_utf16(title_utf8, NULL, 0) == (size_t)-1)
    return PLAT_ERR_INVALID_ARG;
  wchar_t *title = to_wide(title_utf8);
  if (title == NULL)
    return PLAT_ERR_NOMEM;

  plat_window *w = ui_mem_calloc(1, sizeof *w);
  if (w == NULL) {
    ui_mem_free(title);
    return PLAT_ERR_NOMEM;
  }
  plat_queue_init(&w->queue);
  w->hinstance = GetModuleHandleW(NULL);
  w->on_refresh = desc->on_refresh;
  w->userdata = desc->userdata;
  w->style = WS_OVERLAPPEDWINDOW;
  if (!desc->resizable)
    w->style &= ~(DWORD)(WS_THICKFRAME | WS_MAXIMIZEBOX);
  w->ex_style = WS_EX_APPWINDOW;

  if (!register_class(w->hinstance)) {
    ui_mem_free(title);
    ui_mem_free(w);
    return PLAT_ERR_OS;
  }

  HWND hwnd = CreateWindowExW(w->ex_style, PLAT_CLASS_NAME, title, w->style,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                              CW_USEDEFAULT, NULL, NULL, w->hinstance, w);
  ui_mem_free(title);
  if (hwnd == NULL) {
    ui_mem_free(w);
    return PLAT_ERR_OS;
  }

  int32_t width = desc->width > 0 ? desc->width : PLAT_DEFAULT_W;
  int32_t height = desc->height > 0 ? desc->height : PLAT_DEFAULT_H;
  w->dpi = GetDpiForWindow(hwnd);
  if (!set_client_size(w, width, height)) {
    DestroyWindow(hwnd);
    ui_mem_free(w);
    return PLAT_ERR_OS;
  }
  RECT rc;
  GetClientRect(hwnd, &rc);
  w->width = rc.right - rc.left;
  w->height = rc.bottom - rc.top;

  if (desc->visible) {
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);
  }
  /* Start with an empty queue: creation-time messages describe the initial
   * state, which the caller already knows from the descriptor. */
  plat_queue_init(&w->queue);
  *out = w;
  return PLAT_OK;
}

void plat_window_destroy(plat_window *w) {
  if (w == NULL)
    return;
  if (w->hwnd != NULL)
    DestroyWindow(w->hwnd);
  if (w->icon != NULL)
    DestroyIcon(w->icon);
  /* Fails with ERROR_CLASS_HAS_WINDOWS while other windows exist; the last
   * window to go unregisters it. */
  UnregisterClassW(PLAT_CLASS_NAME, w->hinstance);
  ui_mem_free(w);
}

static void pump(void) {
  MSG msg;
  while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
    if (msg.message == WM_QUIT) {
      /* Re-post so an outer loop owned by the host application sees it. */
      PostQuitMessage((int)msg.wParam);
      break;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}

void plat_poll_events(plat_window *w) {
  (void)w; /* messages for every window on this thread are dispatched */
  pump();
}

void plat_wait_events(plat_window *w) {
  if (w != NULL && w->queue.count > 0)
    return;
  WaitMessage();
  pump();
}

int plat_next_event(plat_window *w, plat_event *ev) {
  if (w == NULL || ev == NULL)
    return 0;
  return plat_queue_pop(&w->queue, ev);
}

void plat_window_size(const plat_window *w, int32_t *width, int32_t *height) {
  if (width)
    *width = w ? w->width : 0;
  if (height)
    *height = w ? w->height : 0;
}

plat_status plat_window_set_size(plat_window *w, int32_t width,
                                 int32_t height) {
  if (w == NULL || width <= 0 || height <= 0)
    return PLAT_ERR_INVALID_ARG;
  if (!set_client_size(w, width, height)) {
    w->last_error = GetLastError();
    return PLAT_ERR_OS;
  }
  return PLAT_OK;
}

plat_status plat_window_set_state(plat_window *w, plat_window_state state) {
  if (w == NULL)
    return PLAT_ERR_INVALID_ARG;
  int cmd;
  switch (state) {
  case PLAT_WINDOW_HIDDEN:
    cmd = SW_HIDE;
    break;
  case PLAT_WINDOW_NORMAL:
    cmd = IsIconic(w->hwnd) || IsZoomed(w->hwnd) ? SW_RESTORE : SW_SHOWNORMAL;
    break;
  case PLAT_WINDOW_MINIMIZED:
    cmd = SW_MINIMIZE;
    break;
  case PLAT_WINDOW_MAXIMIZED:
    cmd = SW_MAXIMIZE;
    break;
  default:
    return PLAT_ERR_INVALID_ARG;
  }
  ShowWindow(w->hwnd, cmd);
  return PLAT_OK;
}

plat_status plat_window_set_fullscreen(plat_window *w, int on) {
  if (w == NULL)
    return PLAT_ERR_INVALID_ARG;
  on = on != 0;
  if (on == w->fullscreen)
    return PLAT_OK;
  LONG_PTR style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
  if (on) {
    MONITORINFO mi = {sizeof mi};
    w->before.length = sizeof w->before;
    if (!GetWindowPlacement(w->hwnd, &w->before) ||
        !GetMonitorInfoW(MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST),
                         &mi)) {
      w->last_error = GetLastError();
      return PLAT_ERR_OS;
    }
    w->fullscreen = 1;
    SetWindowLongPtrW(w->hwnd, GWL_STYLE,
                      style & ~(LONG_PTR)WS_OVERLAPPEDWINDOW);
    SetWindowPos(w->hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                 mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top,
                 SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
  } else {
    w->fullscreen = 0;
    SetWindowLongPtrW(w->hwnd, GWL_STYLE,
                      style | (LONG_PTR)(w->style & WS_OVERLAPPEDWINDOW));
    SetWindowPlacement(w->hwnd, &w->before);
    SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER |
                     SWP_FRAMECHANGED);
  }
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
  BITMAPV5HEADER h = {0};
  h.bV5Size = sizeof h;
  h.bV5Width = (LONG)width;
  h.bV5Height = -(LONG)height; /* rows from the top */
  h.bV5Planes = 1;
  h.bV5BitCount = 32;
  h.bV5Compression = BI_BITFIELDS;
  h.bV5RedMask = 0x000000FF;
  h.bV5GreenMask = 0x0000FF00;
  h.bV5BlueMask = 0x00FF0000;
  h.bV5AlphaMask = 0xFF000000;
  void *bits = NULL;
  HDC dc = GetDC(NULL);
  ICONINFO info = {0};
  info.fIcon = TRUE;
  info.hbmColor = CreateDIBSection(dc, (const BITMAPINFO *)&h, DIB_RGB_COLORS,
                                   &bits, NULL, 0);
  ReleaseDC(NULL, dc);
  info.hbmMask = CreateBitmap((int)width, (int)height, 1, 1, NULL);
  HICON icon = NULL;
  if (info.hbmColor != NULL && info.hbmMask != NULL) {
    memcpy(bits, rgba, (size_t)width * height * 4);
    icon = CreateIconIndirect(&info);
  }
  w->last_error = icon == NULL ? GetLastError() : w->last_error;
  if (info.hbmColor != NULL)
    DeleteObject(info.hbmColor);
  if (info.hbmMask != NULL)
    DeleteObject(info.hbmMask);
  if (icon == NULL)
    return PLAT_ERR_OS;
  SendMessageW(w->hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
  SendMessageW(w->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
  if (w->icon != NULL)
    DestroyIcon(w->icon);
  w->icon = icon;
  return PLAT_OK;
}

plat_window_state plat_window_get_state(const plat_window *w) {
  if (w == NULL || !IsWindowVisible(w->hwnd))
    return PLAT_WINDOW_HIDDEN;
  if (IsIconic(w->hwnd))
    return PLAT_WINDOW_MINIMIZED;
  if (IsZoomed(w->hwnd))
    return PLAT_WINDOW_MAXIMIZED;
  return PLAT_WINDOW_NORMAL;
}

uint32_t plat_window_dpi(const plat_window *w) {
  return w ? GetDpiForWindow(w->hwnd) : 0;
}

plat_status plat_window_set_title(plat_window *w, const char *title) {
  if (w == NULL || title == NULL)
    return PLAT_ERR_INVALID_ARG;
  if (plat_utf8_to_utf16(title, NULL, 0) == (size_t)-1)
    return PLAT_ERR_INVALID_ARG;
  wchar_t *wide = to_wide(title);
  if (wide == NULL)
    return PLAT_ERR_NOMEM;
  BOOL ok = SetWindowTextW(w->hwnd, wide);
  ui_mem_free(wide);
  if (!ok) {
    w->last_error = GetLastError();
    return PLAT_ERR_OS;
  }
  return PLAT_OK;
}

size_t plat_window_title(const plat_window *w, char *buf, size_t cap) {
  if (buf != NULL && cap > 0)
    buf[0] = '\0';
  if (w == NULL)
    return 0;
  int len = GetWindowTextLengthW(w->hwnd);
  if (len <= 0)
    return 0;
  wchar_t *wide = ui_mem_malloc(((size_t)len + 1) * sizeof *wide);
  if (wide == NULL)
    return 0;
  GetWindowTextW(w->hwnd, wide, len + 1);
  size_t n = plat_utf16_to_utf8((const uint16_t *)wide, buf, cap);
  ui_mem_free(wide);
  return n == (size_t)-1 ? 0 : n;
}

int plat_should_close(const plat_window *w) { return w ? w->should_close : 1; }

void plat_request_close(plat_window *w) {
  if (w == NULL)
    return;
  w->should_close = 1;
  push(w, PLAT_EV_CLOSE, 0, 0, 0);
}

void *plat_window_native(const plat_window *w) { return w ? w->hwnd : NULL; }

uint64_t plat_dropped_events(const plat_window *w) {
  return w ? w->queue.dropped : 0;
}

uint32_t plat_last_os_error(const plat_window *w) {
  return w ? (uint32_t)w->last_error : 0;
}

/* Used by plat_win32_vk.c. */
HINSTANCE plat_win32_hinstance(const plat_window *w);
HINSTANCE plat_win32_hinstance(const plat_window *w) { return w->hinstance; }
