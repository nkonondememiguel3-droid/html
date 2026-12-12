/*
 * vk_choose.h - pure decision functions used to configure Vulkan. They take
 * plain data (what the driver reported) and return a choice, so they are unit
 * tested without a GPU.
 */
#ifndef VK_CHOOSE_H
#define VK_CHOOSE_H

#include <vulkan/vulkan.h>

#define VKC_NO_QUEUE UINT32_MAX

/* Prefers B8G8R8A8_UNORM / SRGB_NONLINEAR, then R8G8B8A8_UNORM, else the
 * first reported format. UNORM (not *_SRGB) because browsers composite in
 * sRGB-encoded space; writing CSS colours unconverted matches them. A single
 * VK_FORMAT_UNDEFINED entry means "anything", which gives B8G8R8A8_UNORM.
 * count must be > 0. */
VkSurfaceFormatKHR vkc_choose_surface_format(const VkSurfaceFormatKHR *formats,
                                             uint32_t count);

/* vsync: FIFO (always available). Otherwise MAILBOX, then IMMEDIATE, then
 * FIFO. */
VkPresentModeKHR vkc_choose_present_mode(const VkPresentModeKHR *modes,
                                         uint32_t count, int vsync);

/* Uses currentExtent when the surface dictates it, else clamps the window's
 * size to the allowed range. */
VkExtent2D vkc_choose_extent(const VkSurfaceCapabilitiesKHR *caps,
                             uint32_t window_w, uint32_t window_h);

/* minImageCount + 1, capped at maxImageCount (0 = no limit). */
uint32_t vkc_choose_image_count(const VkSurfaceCapabilitiesKHR *caps);

/* Index of a queue family with graphics that can present, preferring one
 * family that does both. *present_family receives the present family.
 * Returns VKC_NO_QUEUE if none. */
uint32_t vkc_choose_queue_family(const VkQueueFamilyProperties *families,
                                 const VkBool32 *can_present, uint32_t count,
                                 uint32_t *present_family);

typedef struct vkc_device_info {
  uint32_t api_version;
  VkPhysicalDeviceType type;
  int has_swapchain_ext;
  int dynamic_rendering;
  int synchronization2;
  int has_queue; /* a graphics + present queue family exists */
} vkc_device_info;

/* 0 = unusable; higher is better (discrete > integrated > virtual > cpu). */
int vkc_score_device(const vkc_device_info *info);

#endif /* VK_CHOOSE_H */
