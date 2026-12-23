/*
 * plat.h - native windows, input events and the Vulkan surface hook.
 *
 * This is the only interface to the operating system. It does not include
 * <windows.h>, <X11/Xlib.h> or <vulkan/vulkan.h>. Two backends implement it:
 * win32/, and x11/ for Linux (Wayland desktops run it through Xwayland);
 * Wayland and Cocoa can be added behind the same header later. Every call
 * takes the window it acts on, so several windows can coexist.
 *
 * Threading: a window must be created, pumped and destroyed on one thread.
 *
 * On X11 the first window installs an X error handler, since Xlib's own
 * ends the process (errors of connections that are not ours still reach the
 * handler set before), and, if the program never called setlocale, sets
 * LC_CTYPE from the environment, which input methods need. Changes to a
 * window go through the window manager, so their events arrive a little
 * after the call.
 */
#ifndef PLAT_H
#define PLAT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum plat_status {
  PLAT_OK = 0,
  PLAT_ERR_INVALID_ARG,
  PLAT_ERR_NOMEM,
  PLAT_ERR_OS /* the OS call failed; see plat_last_os_error() */
} plat_status;

typedef enum plat_event_type {
  PLAT_EV_NONE = 0,
  PLAT_EV_CLOSE,    /* the user asked to close the window */
  PLAT_EV_RESIZE,   /* client area changed; width/height hold the new size */
  PLAT_EV_MINIMIZE, /* the window was minimized (client size is 0x0) */
  PLAT_EV_RESTORE,  /* the window came back from minimized */
  PLAT_EV_FOCUS,    /* keyboard focus gained (value = 1) or lost (value = 0) */
  PLAT_EV_DPI,      /* monitor DPI changed; value holds the new DPI */
  PLAT_EV_WAKE,     /* plat_wake was called (from any thread) */
  PLAT_EV_MOUSE_MOVE,  /* x, y, mods; consecutive moves are coalesced */
  PLAT_EV_MOUSE_DOWN,  /* x, y, button, mods; the window captures the mouse */
  PLAT_EV_MOUSE_UP,    /* x, y, button, mods */
  PLAT_EV_MOUSE_LEAVE, /* the pointer left the client area */
  PLAT_EV_WHEEL,       /* x, y, wheel_x/wheel_y in notches, mods */
  PLAT_EV_KEY_DOWN,    /* key, mods, repeat */
  PLAT_EV_KEY_UP,      /* key, mods */
  PLAT_EV_TEXT         /* codepoint: a character typed (after IME/layout) */
} plat_event_type;

enum { PLAT_MOD_SHIFT = 1, PLAT_MOD_CTRL = 2, PLAT_MOD_ALT = 4 };
enum { PLAT_BUTTON_LEFT = 0, PLAT_BUTTON_RIGHT, PLAT_BUTTON_MIDDLE };

/* Keys: 'A'..'Z' and '0'..'9' are their ASCII codes; the rest: */
enum {
  PLAT_KEY_UNKNOWN = 0,
  PLAT_KEY_BACKSPACE = 8,
  PLAT_KEY_TAB = 9,
  PLAT_KEY_ENTER = 13,
  PLAT_KEY_ESCAPE = 27,
  PLAT_KEY_SPACE = 32,
  PLAT_KEY_LEFT = 256,
  PLAT_KEY_RIGHT,
  PLAT_KEY_UP,
  PLAT_KEY_DOWN,
  PLAT_KEY_HOME,
  PLAT_KEY_END,
  PLAT_KEY_PAGE_UP,
  PLAT_KEY_PAGE_DOWN,
  PLAT_KEY_INSERT,
  PLAT_KEY_DELETE,
  PLAT_KEY_F1, /* .. PLAT_KEY_F1 + 11 = F12 */
  PLAT_KEY_SHIFT = PLAT_KEY_F1 + 12,
  PLAT_KEY_CTRL,
  PLAT_KEY_ALT
};

typedef struct plat_event {
  plat_event_type type;
  int32_t width, height; /* PLAT_EV_RESIZE */
  int32_t value;         /* PLAT_EV_FOCUS, PLAT_EV_DPI */
  int32_t x, y;          /* mouse and wheel: client area, physical px */
  int32_t button;        /* PLAT_BUTTON_* */
  int32_t key;           /* PLAT_KEY_* or ASCII letter/digit */
  uint32_t mods;         /* PLAT_MOD_* */
  uint32_t codepoint;    /* PLAT_EV_TEXT */
  float wheel_x, wheel_y; /* notches; y > 0 scrolls up, x > 0 right */
  int32_t repeat;        /* key held down: auto-repeat */
} plat_event;

typedef enum plat_cursor {
  PLAT_CURSOR_ARROW = 0,
  PLAT_CURSOR_HAND,
  PLAT_CURSOR_TEXT,
  PLAT_CURSOR_MOVE,
  PLAT_CURSOR_NOT_ALLOWED,
  PLAT_CURSOR_WAIT,
  PLAT_CURSOR_NONE, /* hidden */
  PLAT_CURSOR_COUNT
} plat_cursor;

typedef enum plat_window_state {
  PLAT_WINDOW_HIDDEN,
  PLAT_WINDOW_NORMAL,
  PLAT_WINDOW_MINIMIZED,
  PLAT_WINDOW_MAXIMIZED
} plat_window_state;

typedef struct plat_window plat_window;

/* Called when the window must be redrawn at once: on Windows while the OS
 * runs a modal loop (the user dragging the window border) and our event pump
 * is blocked; on X11, from the pump, when part of the window was uncovered
 * and lost its pixels. */
typedef void (*plat_refresh_fn)(plat_window *window, void *userdata);

typedef struct plat_window_desc {
  const char *title;      /* UTF-8; NULL means "" */
  int32_t width, height;  /* client area in physical pixels; <= 0 = default */
  int visible;            /* 0 = created hidden */
  int resizable;          /* 0 = fixed-size frame */
  plat_refresh_fn on_refresh;
  void *userdata;
} plat_window_desc;

/* Opt the process into per-monitor DPI awareness (v2). Call once, before the
 * first window, from the application (it is process-wide). */
void plat_enable_dpi_awareness(void);

plat_status plat_window_create(const plat_window_desc *desc,
                               plat_window **out);
/* Accepts NULL. */
void plat_window_destroy(plat_window *window);

/* Processes pending OS messages without blocking and queues the results. */
void plat_poll_events(plat_window *window);
/* Blocks until at least one OS message arrives, then processes all. */
void plat_wait_events(plat_window *window);
/* Pops the oldest queued event into *ev. Returns 0 when the queue is empty. */
int plat_next_event(plat_window *window, plat_event *ev);

/* Current client-area size in physical pixels (0x0 while minimized). */
void plat_window_size(const plat_window *window, int32_t *width,
                      int32_t *height);
/* Resizes the client area. The PLAT_EV_RESIZE arrives with the next poll. */
plat_status plat_window_set_size(plat_window *window, int32_t width,
                                 int32_t height);
plat_status plat_window_set_state(plat_window *window,
                                  plat_window_state state);
plat_window_state plat_window_get_state(const plat_window *window);
/* Covers the whole monitor, without a frame, or goes back to what it was.
 * The PLAT_EV_RESIZE follows. On X11 the window manager does it. */
plat_status plat_window_set_fullscreen(plat_window *window, int on);
int plat_window_fullscreen(const plat_window *window);
uint32_t plat_window_dpi(const plat_window *window);

plat_status plat_window_set_title(plat_window *window, const char *title);
/* Copies the UTF-8 title into buf (always NUL-terminated when cap > 0) and
 * returns the full title length in bytes, excluding the terminator. */
size_t plat_window_title(const plat_window *window, char *buf, size_t cap);

/* The picture that stands for the window where the system lists them: RGBA,
 * straight alpha, up to 256 x 256. */
plat_status plat_window_set_icon(plat_window *window, const uint8_t *rgba,
                                 uint32_t width, uint32_t height);

int plat_should_close(const plat_window *window);

/* The mouse cursor shown over the client area. */
plat_status plat_set_cursor(plat_window *window, int cursor);

/* The system clipboard's text, UTF-8 with '\n' line breaks (CRLF on the
 * Windows clipboard). On X11 the text lives in the window that set it: it
 * goes with it unless a clipboard manager keeps a copy. Setting an empty text empties the clipboard. get returns a
 * copy to free with ui_mem_free, or NULL when the clipboard holds no
 * text. */
plat_status plat_clipboard_set_text(plat_window *window, const char *utf8,
                                    size_t len);
char *plat_clipboard_get_text(plat_window *window);

/* --- the system's file dialog ------------------------------------------------ */

typedef struct plat_file_filter {
  const char *name;     /* "Music" */
  const char *patterns; /* "*.mp3;*.flac"; "*" for every file */
} plat_file_filter;

typedef struct plat_pick_files_desc {
  void *parent;      /* plat_window_native of the window it is for, or NULL */
  const char *title; /* UTF-8; NULL: the system's own */
  const char *folder; /* where to start (absolute); NULL: where it was last */
  const plat_file_filter *filters; /* the first is chosen to begin with */
  int filter_count;
  int multiple;      /* more than one file can be chosen */
  volatile long *cancel; /* may be NULL; made nonzero by another thread, it
                            closes the dialog (not on Windows) */
} plat_pick_files_desc;

/* Shows the dialog and blocks until it is closed, so call it from a thread
 * that has nothing else to do (ui_app_pick_files does). *paths gets *count
 * absolute UTF-8 paths, none if the user cancelled; free it, one block with
 * the strings, with ui_mem_free. PLAT_ERR_OS if there is no dialog to show.
 * On Linux it is the desktop's, through its portal, or else zenity's or
 * kdialog's. */
plat_status plat_pick_files(const plat_pick_files_desc *desc, char ***paths,
                            size_t *count);

/* Thread-safe: makes plat_wait_events return and queues PLAT_EV_WAKE, so
 * a worker (a file watcher, a network task) can tell the UI thread that
 * there is work. Wakes that pile up before the UI thread looks may arrive
 * as fewer events. Accepts NULL. */
void plat_wake(plat_window *window);
void plat_request_close(plat_window *window);

/* The native handle (HWND on Windows, the Window id on X11), for embedding
 * and tests. */
void *plat_window_native(const plat_window *window);

/* Number of events dropped because the queue was full. */
uint64_t plat_dropped_events(const plat_window *window);

/* --- Vulkan hook -------------------------------------------------------- */

/* Instance extensions needed to present to a window of this platform. The
 * array is static and must not be freed. */
const char *const *plat_vk_instance_extensions(uint32_t *count);

/* Creates a VkSurfaceKHR for the window. `vk_instance` is a VkInstance and
 * `vk_surface_out` points to a VkSurfaceKHR; they are passed as void* so this
 * header stays free of <vulkan/vulkan.h>. Returns the VkResult (0 = success).
 */
int plat_vk_create_surface(plat_window *window, void *vk_instance,
                           void *vk_surface_out);

/* The last OS error code recorded by a failing call (GetLastError(), an X
 * error code). */
uint32_t plat_last_os_error(const plat_window *window);

#ifdef __cplusplus
}
#endif

#endif /* PLAT_H */
