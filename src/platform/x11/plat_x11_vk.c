/* Vulkan surface hook for the X11 backend. */
#include "plat_x11.h"

#define VK_USE_PLATFORM_XLIB_KHR
#include <vulkan/vulkan.h>

static const char *const plat_vk_extensions[] = {
    VK_KHR_SURFACE_EXTENSION_NAME,
    VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
};

const char *const *plat_vk_instance_extensions(uint32_t *count) {
  if (count)
    *count = (uint32_t)(sizeof plat_vk_extensions / sizeof *plat_vk_extensions);
  return plat_vk_extensions;
}

int plat_vk_create_surface(plat_window *window, void *vk_instance,
                           void *vk_surface_out) {
  if (window == NULL || vk_instance == NULL || vk_surface_out == NULL)
    return VK_ERROR_INITIALIZATION_FAILED;
  Display *dpy = plat_x11_vk_display(window);
  if (dpy == NULL)
    return VK_ERROR_INITIALIZATION_FAILED;
  VkXlibSurfaceCreateInfoKHR info = {
      .sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
      .dpy = dpy,
      .window = (Window)(uintptr_t)plat_window_native(window),
  };
  return (int)vkCreateXlibSurfaceKHR((VkInstance)vk_instance, &info, NULL,
                                     (VkSurfaceKHR *)vk_surface_out);
}
