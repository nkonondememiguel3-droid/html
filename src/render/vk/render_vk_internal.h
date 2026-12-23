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

/* A texture mirrored on the CPU; dirty rows are uploaded before frames. */
typedef struct rvk_texture {
  VkFormat format;
  uint32_t bpp; /* bytes per texel */
  VkSampler sampler;
  VkImage image;
  VkDeviceMemory memory;
  VkImageView view;
  uint32_t w, h;
  uint8_t *mirror;
  uint32_t y0, y1;  /* dirty rows, empty when y0 == y1 */
  int initialized;  /* the image has been written once */
} rvk_texture;

/* .. and DL_TEXTURES of their own for images that ask for one */
enum { RVK_TEX_GLYPHS = 0, RVK_TEX_IMAGES = 1, RVK_TEX_OWN = 2,
       RVK_TEX_COUNT = RVK_TEX_OWN + DL_TEXTURES };

typedef struct frame_slot {
  VkCommandPool pool;
  VkCommandBuffer cmd;
  VkSemaphore image_acquired; /* window mode only */
  VkFence in_flight;
  int submitted, upload_submitted; /* .. so the fence will be signalled */
  vk_buffer instances; /* this frame's instance data */
  vk_buffer states;    /* and the states it refers to */
  VkDescriptorSet states_set;
  vk_buffer atlas_staging[RVK_TEX_COUNT]; /* rows uploaded by this frame */
  VkCommandPool upload_pool; /* atlas uploads: their own submission */
  VkCommandBuffer upload_cmd;
  VkFence upload_done;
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

  /* atlases, one descriptor set: binding 0 the R8 glyph atlas (sampled
   * 1:1), binding 1 the RGBA image atlas (bilinear), binding 2 the other
   * textures; and a set per frame slot for its states */
  VkDescriptorSetLayout atlas_set_layout, states_set_layout;
  VkDescriptorPool atlas_pool;
  VkDescriptorSet atlas_set;
  rvk_texture tex[RVK_TEX_COUNT];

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

uint32_t rvk_find_memory(const render *r, uint32_t type_bits,
                         VkMemoryPropertyFlags flags);
void rvk_image_barrier(VkCommandBuffer cmd, VkImage image,
                       VkPipelineStageFlags2 src_stage,
                       VkAccessFlags2 src_access,
                       VkPipelineStageFlags2 dst_stage,
                       VkAccessFlags2 dst_access, VkImageLayout from,
                       VkImageLayout to);

/* vk_atlas.c */
render_status rvk_atlas_init(render *r);
void rvk_atlas_destroy(render *r);
/* Uploads the dirty rows in a submission of their own, ahead of the
 * frame's: queue order and its barriers make the frame see them. */
render_status rvk_atlas_upload(render *r, frame_slot *f);

/* vk_draw.c */
render_status rvk_pipeline_ensure(render *r);
void rvk_pipeline_destroy(render *r);
/* Uploads r->pending into the frame's buffer and records the draw. */
render_status rvk_draw_pending(render *r, frame_slot *f);

#endif /* RENDER_VK_INTERNAL_H */
