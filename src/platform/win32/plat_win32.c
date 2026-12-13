/* Win32 implementation of plat.h. This file and plat_win32_vk.c are the only
 * places in the project that include <windows.h> for windowing. */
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
};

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
  wchar_t *buf = malloc((n + 1) * sizeof *buf);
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

  plat_window *w = calloc(1, sizeof *w);
  if (w == NULL) {
    free(title);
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
    free(title);
    free(w);
    return PLAT_ERR_OS;
  }

  HWND hwnd = CreateWindowExW(w->ex_style, PLAT_CLASS_NAME, title, w->style,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                              CW_USEDEFAULT, NULL, NULL, w->hinstance, w);
  free(title);
  if (hwnd == NULL) {
    free(w);
    return PLAT_ERR_OS;
  }

  int32_t width = desc->width > 0 ? desc->width : PLAT_DEFAULT_W;
  int32_t height = desc->height > 0 ? desc->height : PLAT_DEFAULT_H;
  w->dpi = GetDpiForWindow(hwnd);
  if (!set_client_size(w, width, height)) {
    DestroyWindow(hwnd);
    free(w);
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
  /* Fails with ERROR_CLASS_HAS_WINDOWS while other windows exist; the last
   * window to go unregisters it. */
  UnregisterClassW(PLAT_CLASS_NAME, w->hinstance);
  free(w);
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
  free(wide);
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
  wchar_t *wide = malloc(((size_t)len + 1) * sizeof *wide);
  if (wide == NULL)
    return 0;
  GetWindowTextW(w->hwnd, wide, len + 1);
  size_t n = plat_utf16_to_utf8((const uint16_t *)wide, buf, cap);
  free(wide);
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
