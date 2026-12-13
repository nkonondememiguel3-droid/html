/*
 * plat.h - native windows, input events and the Vulkan surface hook.
 *
 * This is the only interface to the operating system. It does not include
 * <windows.h> or <vulkan/vulkan.h>; the Win32 backend is the only
 * implementation for now, and X11, Wayland and Cocoa can be added behind the
 * same header later. There is no global state: every call takes the window it
 * acts on, so several windows can coexist.
 *
 * Threading: a window must be created, pumped and destroyed on one thread.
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
  PLAT_EV_WAKE      /* plat_wake was called (from any thread) */
} plat_event_type;

typedef struct plat_event {
  plat_event_type type;
  int32_t width, height; /* PLAT_EV_RESIZE */
  int32_t value;         /* PLAT_EV_FOCUS, PLAT_EV_DPI */
} plat_event;

typedef enum plat_window_state {
  PLAT_WINDOW_HIDDEN,
  PLAT_WINDOW_NORMAL,
  PLAT_WINDOW_MINIMIZED,
  PLAT_WINDOW_MAXIMIZED
} plat_window_state;

typedef struct plat_window plat_window;

/* Called while the OS runs a modal loop (the user dragging the window border)
 * and our event pump is blocked, so the app can redraw at the new size. */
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
uint32_t plat_window_dpi(const plat_window *window);

plat_status plat_window_set_title(plat_window *window, const char *title);
/* Copies the UTF-8 title into buf (always NUL-terminated when cap > 0) and
 * returns the full title length in bytes, excluding the terminator. */
size_t plat_window_title(const plat_window *window, char *buf, size_t cap);

int plat_should_close(const plat_window *window);

/* Thread-safe: makes plat_wait_events return and queues PLAT_EV_WAKE, so
 * a worker (a file watcher, a network task) can tell the UI thread that
 * there is work. Wakes that pile up before the UI thread looks may arrive
 * as fewer events. Accepts NULL. */
void plat_wake(plat_window *window);
void plat_request_close(plat_window *window);

/* The native handle (HWND on Windows), for embedding and tests. */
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

/* The last OS error code recorded by a failing call (GetLastError()). */
uint32_t plat_last_os_error(const plat_window *window);

#ifdef __cplusplus
}
#endif

#endif /* PLAT_H */
