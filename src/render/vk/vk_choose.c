#include "vk_choose.h"

VkSurfaceFormatKHR vkc_choose_surface_format(const VkSurfaceFormatKHR *formats,
                                             uint32_t count) {
  static const VkFormat preferred[] = {VK_FORMAT_B8G8R8A8_UNORM,
                                       VK_FORMAT_R8G8B8A8_UNORM};
  if (count == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
    VkSurfaceFormatKHR any = {VK_FORMAT_B8G8R8A8_UNORM,
                              VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    return any;
  }
  for (size_t p = 0; p < sizeof preferred / sizeof *preferred; ++p)
    for (uint32_t i = 0; i < count; ++i)
      if (formats[i].format == preferred[p] &&
          formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        return formats[i];
  return formats[0];
}

static int has_mode(const VkPresentModeKHR *modes, uint32_t count,
                    VkPresentModeKHR mode) {
  for (uint32_t i = 0; i < count; ++i)
    if (modes[i] == mode)
      return 1;
  return 0;
}

VkPresentModeKHR vkc_choose_present_mode(const VkPresentModeKHR *modes,
                                         uint32_t count, int vsync) {
  if (!vsync) {
    if (has_mode(modes, count, VK_PRESENT_MODE_MAILBOX_KHR))
      return VK_PRESENT_MODE_MAILBOX_KHR;
    if (has_mode(modes, count, VK_PRESENT_MODE_IMMEDIATE_KHR))
      return VK_PRESENT_MODE_IMMEDIATE_KHR;
  }
  return VK_PRESENT_MODE_FIFO_KHR; /* required by the spec */
}

static uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

VkExtent2D vkc_choose_extent(const VkSurfaceCapabilitiesKHR *caps,
                             uint32_t window_w, uint32_t window_h) {
  if (caps->currentExtent.width != UINT32_MAX)
    return caps->currentExtent;
  VkExtent2D e = {
      clamp_u32(window_w, caps->minImageExtent.width,
                caps->maxImageExtent.width),
      clamp_u32(window_h, caps->minImageExtent.height,
                caps->maxImageExtent.height),
  };
  return e;
}

uint32_t vkc_choose_image_count(const VkSurfaceCapabilitiesKHR *caps) {
  uint32_t n = caps->minImageCount + 1;
  if (caps->maxImageCount > 0 && n > caps->maxImageCount)
    n = caps->maxImageCount;
  return n;
}

uint32_t vkc_choose_queue_family(const VkQueueFamilyProperties *families,
                                 const VkBool32 *can_present, uint32_t count,
                                 uint32_t *present_family) {
  uint32_t graphics = VKC_NO_QUEUE, present = VKC_NO_QUEUE;
  for (uint32_t i = 0; i < count; ++i) {
    int gfx = (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 &&
              families[i].queueCount > 0;
    if (gfx && can_present[i]) {
      *present_family = i;
      return i;
    }
    if (gfx && graphics == VKC_NO_QUEUE)
      graphics = i;
    if (can_present[i] && present == VKC_NO_QUEUE)
      present = i;
  }
  if (graphics == VKC_NO_QUEUE || present == VKC_NO_QUEUE)
    return VKC_NO_QUEUE;
  *present_family = present;
  return graphics;
}

int vkc_score_device(const vkc_device_info *info) {
  if (info->api_version < VK_API_VERSION_1_3 || !info->has_swapchain_ext ||
      !info->dynamic_rendering || !info->synchronization2 || !info->has_queue)
    return 0;
  switch (info->type) {
  case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
    return 1000;
  case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
    return 500;
  case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
    return 100;
  default:
    return 10;
  }
}
