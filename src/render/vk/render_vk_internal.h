/* Shared state and helpers of the Vulkan renderer. Private to src/render. */
#ifndef RENDER_VK_INTERNAL_H
#define RENDER_VK_INTERNAL_H

#include "dl_encode.h"
#include "render.h"

#include <vulkan/vulkan.h>

#define FRAMES_IN_FLIGHT 2

/* A host-visible, persistently mapped buffer. */
typedef struct vk_buffer {
  VkBuffer buffer;
  VkDeviceMemory memory;
  void *mapped;
  VkDeviceSize size;
} vk_buffer;

typedef struct frame_slot {
  VkCommandPool pool;
  VkCommandBuffer cmd;
  VkSemaphore image_acquired; /* window mode only */
  VkFence in_flight;
  vk_buffer instances; /* this frame's instance data */
} frame_slot;

struct render {
  /* configuration */
  render_surface_fn create_surface;
  render_size_fn get_size;
  void *window_userdata;
  render_log_fn log;
  void *log_userdata;
  int vsync;
  int headless;

  /* instance and device */
  VkInstance instance;
  VkDebugUtilsMessengerEXT messenger;
  PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger;
  VkSurfaceKHR surface;
  VkPhysicalDevice gpu;
  VkPhysicalDeviceMemoryProperties mem_props;
  VkDevice device;
  uint32_t graphics_family, present_family;
  VkQueue graphics_queue, present_queue;

  /* render target: the swapchain, or one offscreen image when headless */
  VkSwapchainKHR swapchain;
  VkFormat format;
  VkExtent2D extent;
  uint32_t image_count;
  VkImage *images;
  VkImageView *views;
  VkSemaphore *render_done; /* one per swapchain image */
  VkDeviceMemory offscreen_memory;
  vk_buffer readback;
  int readback_valid;

  /* drawing */
  VkPipelineLayout pipeline_layout;
  VkPipeline pipeline;
  VkFormat pipeline_format;
  dl_instances pending; /* instances submitted this frame */

  /* frame state */
  frame_slot frames[FRAMES_IN_FLIGHT];
  uint32_t frame_index;
  uint32_t image_index;
  int in_frame;
  int needs_recreate;

  render_stats stats;
};

/* render_vk.c */
void rvk_log(render *r, render_log_level level, const char *fmt, ...);
render_status rvk_fail(render *r, VkResult res, const char *what);

#define RVK_TRY(r, call)                                                       \
  do {                                                                         \
    VkResult rvk_res_ = (call);                                                \
    if (rvk_res_ != VK_SUCCESS)                                                \
      return rvk_fail((r), rvk_res_, #call);                                   \
  } while (0)

/* vk_target.c */
render_status rvk_buffer_create(render *r, VkDeviceSize size,
                                VkBufferUsageFlags usage, vk_buffer *out);
void rvk_buffer_destroy(render *r, vk_buffer *b);
/* Creates/recreates the swapchain; RENDER_SKIP when the window is 0x0. */
render_status rvk_swapchain_create(render *r);
render_status rvk_offscreen_create(render *r, uint32_t width, uint32_t height);
void rvk_target_destroy(render *r);

/* vk_draw.c */
render_status rvk_pipeline_ensure(render *r);
void rvk_pipeline_destroy(render *r);
/* Uploads r->pending into the frame's buffer and records the draw. */
render_status rvk_draw_pending(render *r, frame_slot *f);

#endif /* RENDER_VK_INTERNAL_H */
