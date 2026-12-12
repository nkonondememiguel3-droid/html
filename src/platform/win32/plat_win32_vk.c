/* Vulkan surface hook for the Win32 backend. */
#include "plat.h"

#include <windows.h>

#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>

HINSTANCE plat_win32_hinstance(const plat_window *w);

static const char *const plat_vk_extensions[] = {
    VK_KHR_SURFACE_EXTENSION_NAME,
    VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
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
  VkWin32SurfaceCreateInfoKHR info = {
      .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
      .hinstance = plat_win32_hinstance(window),
      .hwnd = (HWND)plat_window_native(window),
  };
  return (int)vkCreateWin32SurfaceKHR((VkInstance)vk_instance, &info, NULL,
                                      (VkSurfaceKHR *)vk_surface_out);
}
