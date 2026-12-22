/*
 * plat_x11.h - shared by the X11 backend's files and its tests.
 */
#ifndef PLAT_X11_H
#define PLAT_X11_H

#include "plat.h"

#include <X11/Xlib.h>

/* A second connection to the window's display, for the Vulkan driver. The
 * driver reads its connection from threads of its own; on ours it could
 * swallow the wake-up of an event plat_wait_events is waiting for. Opened
 * on first use, closed with the window. NULL on failure. */
Display *plat_x11_vk_display(plat_window *w);

#endif /* PLAT_X11_H */
