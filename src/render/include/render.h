/*
 * render.h - the GPU renderer.
 *
 * The renderer is independent of both the platform layer and Vulkan's
 * headers: it receives a surface factory and a size query as callbacks, so it
 * can be driven by any window system, and nothing outside src/render/vk/
 * includes <vulkan/vulkan.h>.
 *
 * Frame loop:
 *   if (render_begin_frame(r, clear) == RENDER_OK) {
 *     render_submit(r, display_list);   (any number of times)
 *     render_end_frame(r);
 *   }
 *
 * Headless mode (create_surface == NULL) renders into an offscreen
 * headless_width x headless_height image instead of a window; each
 * render_end_frame finishes the frame on the GPU and render_read_pixels
 * returns the result. It is used by tests and for screenshots.
 * render_begin_frame returns RENDER_SKIP while the window is minimized
 * (0x0), and recreates the swapchain by itself when the size changes or the
 * surface reports it out of date.
 *
 * Threading: one renderer is driven from one thread.
 */
#ifndef RENDER_H
#define RENDER_H

#include "display_list.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum render_status {
  RENDER_OK = 0,
  RENDER_SKIP,             /* nothing to draw this frame (minimized) */
  RENDER_ERR_INVALID_ARG,
  RENDER_ERR_STATE,        /* begin/end called out of order */
  RENDER_ERR_NOMEM,
  RENDER_ERR_NO_VULKAN,    /* no loader, or Vulkan 1.3 is not available */
  RENDER_ERR_NO_DEVICE,    /* no GPU meets the requirements */
  RENDER_ERR_SURFACE,      /* the surface callback failed */
  RENDER_ERR_DEVICE_LOST,
  RENDER_ERR_VULKAN        /* another Vulkan error; see render_stats */
} render_status;

typedef enum render_log_level {
  RENDER_LOG_INFO,
  RENDER_LOG_WARNING,
  RENDER_LOG_ERROR
} render_log_level;

typedef void (*render_log_fn)(void *userdata, render_log_level level,
                              const char *message);

/* Creates a VkSurfaceKHR: `vk_instance` is a VkInstance, `vk_surface_out` a
 * VkSurfaceKHR*. Return 0 (VK_SUCCESS) on success. */
typedef int (*render_surface_fn)(void *userdata, void *vk_instance,
                                 void *vk_surface_out);

/* Current drawable size in physical pixels (0x0 when minimized). */
typedef void (*render_size_fn)(void *userdata, uint32_t *width,
                               uint32_t *height);

typedef struct render_desc {
  /* Instance extensions the window system needs (e.g. from
   * plat_vk_instance_extensions). */
  const char *const *instance_extensions;
  uint32_t instance_extension_count;

  /* Window mode: both callbacks set. Headless mode: create_surface NULL
   * and a non-zero headless size; get_size is then ignored. */
  render_surface_fn create_surface;
  render_size_fn get_size;
  void *window_userdata; /* passed to create_surface and get_size */
  uint32_t headless_width, headless_height;

  int enable_validation; /* use VK_LAYER_KHRONOS_validation if installed */
  int vsync;             /* 1 = FIFO; 0 = MAILBOX/IMMEDIATE when available */

  render_log_fn log; /* NULL: errors and validation messages to stderr */
  void *log_userdata;
} render_desc;

typedef struct render_color {
  float r, g, b, a; /* sRGB-encoded like CSS colours, 0..1 */
} render_color;

typedef struct render_stats {
  uint64_t frames_presented;
  uint64_t frames_skipped;
  uint64_t swapchain_recreations;
  uint64_t instances_drawn; /* boxes drawn in the last frame */
  uint32_t validation_errors;   /* 0 when validation is off */
  uint32_t validation_warnings;
  uint32_t width, height;       /* current swapchain extent */
  int validation_enabled;
  int last_vk_result;           /* last failing VkResult, 0 if none */
  char device_name[256];
} render_stats;

typedef struct render render;

render_status render_create(const render_desc *desc, render **out);
/* Waits for the GPU and frees everything. Accepts NULL. */
void render_destroy(render *r);

render_status render_begin_frame(render *r, render_color clear);
/* Draws `list` into the current frame, after anything submitted before.
 * The list must be valid (dl_error(list) == DL_OK); it is not retained. */
render_status render_submit(render *r, const dl_list *list);
render_status render_end_frame(render *r);

/* Glyph atlas for DL_CMD_GLYPH: 8-bit coverage, width x height, tightly
 * packed rows. Copies rows [y0, y1) of `pixels`; a new size replaces the
 * atlas and takes every row. Call outside a frame; frames begun later
 * draw with it. Until called, glyphs sample an empty 1x1 atlas. */
render_status render_update_atlas(render *r, const uint8_t *pixels,
                                  uint32_t width, uint32_t height,
                                  uint32_t y0, uint32_t y1);

/* Image atlas for DL_CMD_IMAGE: RGBA8 (straight alpha), 4 bytes per
 * texel, otherwise like render_update_atlas. Until called, images sample
 * an empty 1x1 atlas. */
render_status render_update_image_atlas(render *r, const uint8_t *rgba,
                                        uint32_t width, uint32_t height,
                                        uint32_t y0, uint32_t y1);

/* The image that dl_texture calls `texture` (1 to DL_TEXTURES), whole, for
 * pictures that change often, such as videos: RGBA8, otherwise like
 * render_update_image_atlas. */
render_status render_update_texture(render *r, int texture,
                                    const uint8_t *rgba, uint32_t width,
                                    uint32_t height);

/* Headless mode only: copies the last finished frame as tightly packed
 * RGBA8 rows (width * height * 4 bytes) into `rgba`. */
render_status render_read_pixels(render *r, uint8_t *rgba, size_t size);

/* Hint that the window changed size; the next frame recreates the swapchain
 * even if the driver has not reported it out of date yet. */
void render_notify_resize(render *r);

void render_get_stats(const render *r, render_stats *out);
const char *render_status_str(render_status status);

#ifdef __cplusplus
}
#endif

#endif /* RENDER_H */
