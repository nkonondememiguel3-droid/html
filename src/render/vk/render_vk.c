/*
 * Vulkan 1.3 implementation of render.h.
 *
 * - dynamic rendering (no VkRenderPass / VkFramebuffer objects)
 * - synchronization2 for barriers and submits
 * - two frames in flight; one "image acquired" semaphore and fence per frame,
 *   one "render done" semaphore per swapchain image (a present may still be
 *   waiting on it when the frame slot comes round again)
 * - the swapchain is recreated on resize, OUT_OF_DATE and SUBOPTIMAL, and
 *   frames are skipped while the drawable is 0x0
 */
#include "render.h"
#include "vk_choose.h"

#include <vulkan/vulkan.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAMES_IN_FLIGHT 2
#define VALIDATION_LAYER "VK_LAYER_KHRONOS_validation"

typedef struct frame_slot {
  VkCommandPool pool;
  VkCommandBuffer cmd;
  VkSemaphore image_acquired;
  VkFence in_flight;
} frame_slot;

struct render {
  render_surface_fn create_surface;
  render_size_fn get_size;
  void *window_userdata;
  render_log_fn log;
  void *log_userdata;
  int vsync;

  VkInstance instance;
  VkDebugUtilsMessengerEXT messenger;
  PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger;
  VkSurfaceKHR surface;
  VkPhysicalDevice gpu;
  VkDevice device;
  uint32_t graphics_family, present_family;
  VkQueue graphics_queue, present_queue;

  VkSwapchainKHR swapchain;
  VkSurfaceFormatKHR surface_format;
  VkExtent2D extent;
  uint32_t image_count;
  VkImage *images;
  VkImageView *views;
  VkSemaphore *render_done; /* one per swapchain image */

  frame_slot frames[FRAMES_IN_FLIGHT];
  uint32_t frame_index;
  uint32_t image_index;
  int in_frame;
  int needs_recreate;

  render_stats stats;
};

/* --- logging ------------------------------------------------------------ */

static void logf_(render *r, render_log_level level, const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (r->log != NULL)
    r->log(r->log_userdata, level, buf);
  else if (level != RENDER_LOG_INFO)
    fprintf(stderr, "render: %s\n", buf);
}

static VKAPI_ATTR VkBool32 VKAPI_CALL
on_validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
              VkDebugUtilsMessageTypeFlagsEXT types,
              const VkDebugUtilsMessengerCallbackDataEXT *data, void *ud) {
  (void)types;
  render *r = ud;
  const char *msg = data && data->pMessage ? data->pMessage : "(no message)";
  if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
    ++r->stats.validation_errors;
    if (r->log)
      r->log(r->log_userdata, RENDER_LOG_ERROR, msg);
    else
      fprintf(stderr, "vulkan error: %s\n", msg);
  } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
    ++r->stats.validation_warnings;
    if (r->log)
      r->log(r->log_userdata, RENDER_LOG_WARNING, msg);
    else
      fprintf(stderr, "vulkan warning: %s\n", msg);
  }
  return VK_FALSE; /* never abort the call */
}

static render_status vk_fail(render *r, VkResult res, const char *what) {
  r->stats.last_vk_result = (int)res;
  logf_(r, RENDER_LOG_ERROR, "%s failed (VkResult %d)", what, (int)res);
  switch (res) {
  case VK_ERROR_OUT_OF_HOST_MEMORY:
  case VK_ERROR_OUT_OF_DEVICE_MEMORY:
    return RENDER_ERR_NOMEM;
  case VK_ERROR_DEVICE_LOST:
    return RENDER_ERR_DEVICE_LOST;
  case VK_ERROR_SURFACE_LOST_KHR:
    return RENDER_ERR_SURFACE;
  default:
    return RENDER_ERR_VULKAN;
  }
}

#define VK_TRY(r, call)                                                        \
  do {                                                                         \
    VkResult vk_res_ = (call);                                                 \
    if (vk_res_ != VK_SUCCESS)                                                 \
      return vk_fail((r), vk_res_, #call);                                     \
  } while (0)

/* --- instance ----------------------------------------------------------- */

static int layer_available(const char *name) {
  uint32_t n = 0;
  if (vkEnumerateInstanceLayerProperties(&n, NULL) != VK_SUCCESS || n == 0)
    return 0;
  VkLayerProperties *props = malloc(n * sizeof *props);
  if (props == NULL)
    return 0;
  int found = 0;
  if (vkEnumerateInstanceLayerProperties(&n, props) == VK_SUCCESS)
    for (uint32_t i = 0; i < n && !found; ++i)
      found = strcmp(props[i].layerName, name) == 0;
  free(props);
  return found;
}

static int instance_ext_available(const char *layer, const char *name) {
  uint32_t n = 0;
  if (vkEnumerateInstanceExtensionProperties(layer, &n, NULL) != VK_SUCCESS ||
      n == 0)
    return 0;
  VkExtensionProperties *props = malloc(n * sizeof *props);
  if (props == NULL)
    return 0;
  int found = 0;
  if (vkEnumerateInstanceExtensionProperties(layer, &n, props) == VK_SUCCESS)
    for (uint32_t i = 0; i < n && !found; ++i)
      found = strcmp(props[i].extensionName, name) == 0;
  free(props);
  return found;
}

static render_status create_instance(render *r, const render_desc *d) {
  uint32_t api = 0;
  if (vkEnumerateInstanceVersion(&api) != VK_SUCCESS ||
      api < VK_API_VERSION_1_3)
    return RENDER_ERR_NO_VULKAN;

  int validation = d->enable_validation && layer_available(VALIDATION_LAYER);
  if (d->enable_validation && !validation)
    logf_(r, RENDER_LOG_WARNING,
          "validation requested but " VALIDATION_LAYER " is not installed");
  int debug_utils =
      validation &&
      instance_ext_available(NULL, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  int layer_settings =
      validation && instance_ext_available(VALIDATION_LAYER,
                                           VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);

  const char **exts =
      malloc((d->instance_extension_count + 2) * sizeof *exts);
  if (exts == NULL)
    return RENDER_ERR_NOMEM;
  uint32_t ext_count = 0;
  for (uint32_t i = 0; i < d->instance_extension_count; ++i)
    exts[ext_count++] = d->instance_extensions[i];
  if (debug_utils)
    exts[ext_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
  if (layer_settings)
    exts[ext_count++] = VK_EXT_LAYER_SETTINGS_EXTENSION_NAME;

  /* Synchronization validation catches missing barriers, which the core
   * checks do not. */
  static const VkBool32 on = VK_TRUE;
  VkLayerSettingEXT settings[] = {
      {VALIDATION_LAYER, "validate_sync", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1,
       &on},
  };
  VkLayerSettingsCreateInfoEXT settings_info = {
      .sType = VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT,
      .settingCount = (uint32_t)(sizeof settings / sizeof *settings),
      .pSettings = settings,
  };
  VkDebugUtilsMessengerCreateInfoEXT messenger_info = {
      .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
      .pNext = layer_settings ? &settings_info : NULL,
      .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
      .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                     VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                     VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
      .pfnUserCallback = on_validation,
      .pUserData = r,
  };
  VkApplicationInfo app = {
      .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
      .pApplicationName = "html-ui",
      .pEngineName = "html-ui",
      .apiVersion = VK_API_VERSION_1_3,
  };
  const char *layers[] = {VALIDATION_LAYER};
  VkInstanceCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      /* Chained so instance creation and destruction are validated too. */
      .pNext = debug_utils ? (const void *)&messenger_info
               : layer_settings ? (const void *)&settings_info
                                : NULL,
      .pApplicationInfo = &app,
      .enabledLayerCount = validation ? 1u : 0u,
      .ppEnabledLayerNames = layers,
      .enabledExtensionCount = ext_count,
      .ppEnabledExtensionNames = exts,
  };
  VkResult res = vkCreateInstance(&info, NULL, &r->instance);
  free(exts);
  if (res == VK_ERROR_INCOMPATIBLE_DRIVER || res == VK_ERROR_LAYER_NOT_PRESENT ||
      res == VK_ERROR_EXTENSION_NOT_PRESENT) {
    r->stats.last_vk_result = (int)res;
    return RENDER_ERR_NO_VULKAN;
  }
  if (res != VK_SUCCESS)
    return vk_fail(r, res, "vkCreateInstance");
  r->stats.validation_enabled = validation;

  if (debug_utils) {
    PFN_vkCreateDebugUtilsMessengerEXT create =
        (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
            r->instance, "vkCreateDebugUtilsMessengerEXT");
    r->destroy_messenger =
        (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
            r->instance, "vkDestroyDebugUtilsMessengerEXT");
    if (create != NULL && r->destroy_messenger != NULL) {
      messenger_info.pNext = NULL;
      VK_TRY(r, create(r->instance, &messenger_info, NULL, &r->messenger));
    }
  }
  return RENDER_OK;
}

/* --- device ------------------------------------------------------------- */

static int device_has_extension(VkPhysicalDevice gpu, const char *name) {
  uint32_t n = 0;
  if (vkEnumerateDeviceExtensionProperties(gpu, NULL, &n, NULL) != VK_SUCCESS)
    return 0;
  VkExtensionProperties *props = malloc((n ? n : 1) * sizeof *props);
  if (props == NULL)
    return 0;
  int found = 0;
  if (vkEnumerateDeviceExtensionProperties(gpu, NULL, &n, props) ==
      VK_SUCCESS)
    for (uint32_t i = 0; i < n && !found; ++i)
      found = strcmp(props[i].extensionName, name) == 0;
  free(props);
  return found;
}

/* Finds the graphics/present families for `gpu`. Returns 0 if unusable or
 * on allocation failure. */
static int find_queues(render *r, VkPhysicalDevice gpu, uint32_t *graphics,
                       uint32_t *present) {
  uint32_t n = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, NULL);
  if (n == 0)
    return 0;
  VkQueueFamilyProperties *fams = malloc(n * sizeof *fams);
  VkBool32 *can_present = calloc(n, sizeof *can_present);
  int ok = 0;
  if (fams != NULL && can_present != NULL) {
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, fams);
    for (uint32_t i = 0; i < n; ++i)
      if (vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, r->surface,
                                               &can_present[i]) != VK_SUCCESS)
        can_present[i] = VK_FALSE;
    *graphics = vkc_choose_queue_family(fams, can_present, n, present);
    ok = *graphics != VKC_NO_QUEUE;
  }
  free(fams);
  free(can_present);
  return ok;
}

static render_status pick_device(render *r) {
  uint32_t n = 0;
  VK_TRY(r, vkEnumeratePhysicalDevices(r->instance, &n, NULL));
  if (n == 0)
    return RENDER_ERR_NO_DEVICE;
  VkPhysicalDevice *gpus = malloc(n * sizeof *gpus);
  if (gpus == NULL)
    return RENDER_ERR_NOMEM;
  VkResult res = vkEnumeratePhysicalDevices(r->instance, &n, gpus);
  if (res != VK_SUCCESS && res != VK_INCOMPLETE) {
    free(gpus);
    return vk_fail(r, res, "vkEnumeratePhysicalDevices");
  }

  int best_score = 0;
  for (uint32_t i = 0; i < n; ++i) {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpus[i], &props);
    VkPhysicalDeviceVulkan13Features f13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceFeatures2 f2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f13};
    if (props.apiVersion >= VK_API_VERSION_1_1)
      vkGetPhysicalDeviceFeatures2(gpus[i], &f2);

    uint32_t gfx = VKC_NO_QUEUE, present = VKC_NO_QUEUE;
    vkc_device_info info = {
        .api_version = props.apiVersion,
        .type = props.deviceType,
        .has_swapchain_ext =
            device_has_extension(gpus[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME),
        .dynamic_rendering = f13.dynamicRendering == VK_TRUE,
        .synchronization2 = f13.synchronization2 == VK_TRUE,
        .has_queue = find_queues(r, gpus[i], &gfx, &present),
    };
    int score = vkc_score_device(&info);
    if (score > best_score) {
      best_score = score;
      r->gpu = gpus[i];
      r->graphics_family = gfx;
      r->present_family = present;
      snprintf(r->stats.device_name, sizeof r->stats.device_name, "%s",
               props.deviceName);
    }
  }
  free(gpus);
  if (best_score == 0)
    return RENDER_ERR_NO_DEVICE;
  logf_(r, RENDER_LOG_INFO, "using GPU: %s", r->stats.device_name);
  return RENDER_OK;
}

static render_status create_device(render *r) {
  const float priority = 1.0f;
  VkDeviceQueueCreateInfo queues[2] = {
      {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
       .queueFamilyIndex = r->graphics_family,
       .queueCount = 1,
       .pQueuePriorities = &priority},
      {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
       .queueFamilyIndex = r->present_family,
       .queueCount = 1,
       .pQueuePriorities = &priority},
  };
  VkPhysicalDeviceVulkan13Features f13 = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
      .synchronization2 = VK_TRUE,
      .dynamicRendering = VK_TRUE,
  };
  const char *exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
  VkDeviceCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
      .pNext = &f13,
      .queueCreateInfoCount = r->graphics_family == r->present_family ? 1u : 2u,
      .pQueueCreateInfos = queues,
      .enabledExtensionCount = 1,
      .ppEnabledExtensionNames = exts,
  };
  VK_TRY(r, vkCreateDevice(r->gpu, &info, NULL, &r->device));
  vkGetDeviceQueue(r->device, r->graphics_family, 0, &r->graphics_queue);
  vkGetDeviceQueue(r->device, r->present_family, 0, &r->present_queue);
  return RENDER_OK;
}

static render_status create_frames(render *r) {
  for (int i = 0; i < FRAMES_IN_FLIGHT; ++i) {
    frame_slot *f = &r->frames[i];
    VkCommandPoolCreateInfo pool = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        .queueFamilyIndex = r->graphics_family,
    };
    VK_TRY(r, vkCreateCommandPool(r->device, &pool, NULL, &f->pool));
    VkCommandBufferAllocateInfo alloc = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = f->pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VK_TRY(r, vkAllocateCommandBuffers(r->device, &alloc, &f->cmd));
    VkSemaphoreCreateInfo sem = {.sType =
                                     VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VK_TRY(r, vkCreateSemaphore(r->device, &sem, NULL, &f->image_acquired));
    VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
                               .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    VK_TRY(r, vkCreateFence(r->device, &fence, NULL, &f->in_flight));
  }
  return RENDER_OK;
}

/* --- swapchain ---------------------------------------------------------- */

static void destroy_swapchain_images(render *r) {
  for (uint32_t i = 0; i < r->image_count; ++i) {
    if (r->views)
      vkDestroyImageView(r->device, r->views[i], NULL);
    if (r->render_done)
      vkDestroySemaphore(r->device, r->render_done[i], NULL);
  }
  free(r->images);
  free(r->views);
  free(r->render_done);
  r->images = NULL;
  r->views = NULL;
  r->render_done = NULL;
  r->image_count = 0;
}

static void window_size(const render *r, uint32_t *w, uint32_t *h) {
  *w = *h = 0;
  r->get_size(r->window_userdata, w, h);
}

/* Creates or recreates the swapchain. RENDER_SKIP when the drawable is 0x0
 * (the old swapchain, if any, is kept). */
static render_status create_swapchain(render *r) {
  uint32_t win_w, win_h;
  window_size(r, &win_w, &win_h);
  if (win_w == 0 || win_h == 0)
    return RENDER_SKIP;

  VkSurfaceCapabilitiesKHR caps;
  VK_TRY(r, vkGetPhysicalDeviceSurfaceCapabilitiesKHR(r->gpu, r->surface,
                                                      &caps));
  VkExtent2D extent = vkc_choose_extent(&caps, win_w, win_h);
  if (extent.width == 0 || extent.height == 0)
    return RENDER_SKIP;

  uint32_t nf = 0, nm = 0;
  VK_TRY(r, vkGetPhysicalDeviceSurfaceFormatsKHR(r->gpu, r->surface, &nf,
                                                 NULL));
  VK_TRY(r, vkGetPhysicalDeviceSurfacePresentModesKHR(r->gpu, r->surface,
                                                      &nm, NULL));
  if (nf == 0 || nm == 0)
    return RENDER_ERR_SURFACE;
  VkSurfaceFormatKHR *formats = malloc(nf * sizeof *formats);
  VkPresentModeKHR *modes = malloc(nm * sizeof *modes);
  if (formats == NULL || modes == NULL) {
    free(formats);
    free(modes);
    return RENDER_ERR_NOMEM;
  }
  VkResult res1 = vkGetPhysicalDeviceSurfaceFormatsKHR(r->gpu, r->surface,
                                                       &nf, formats);
  VkResult res2 = vkGetPhysicalDeviceSurfacePresentModesKHR(r->gpu, r->surface,
                                                            &nm, modes);
  if ((res1 != VK_SUCCESS && res1 != VK_INCOMPLETE) ||
      (res2 != VK_SUCCESS && res2 != VK_INCOMPLETE)) {
    free(formats);
    free(modes);
    return vk_fail(r, res1 != VK_SUCCESS ? res1 : res2,
                   "query surface formats");
  }
  r->surface_format = vkc_choose_surface_format(formats, nf);
  VkPresentModeKHR mode = vkc_choose_present_mode(modes, nm, r->vsync);
  free(formats);
  free(modes);

  VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  if (!(caps.supportedCompositeAlpha & alpha)) {
    for (uint32_t bit = 1; bit <= VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
         bit <<= 1)
      if (caps.supportedCompositeAlpha & bit) {
        alpha = (VkCompositeAlphaFlagBitsKHR)bit;
        break;
      }
  }
  VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)
    usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;

  uint32_t families[2] = {r->graphics_family, r->present_family};
  int shared = r->graphics_family != r->present_family;
  VkSwapchainKHR old = r->swapchain;
  VkSwapchainCreateInfoKHR info = {
      .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
      .surface = r->surface,
      .minImageCount = vkc_choose_image_count(&caps),
      .imageFormat = r->surface_format.format,
      .imageColorSpace = r->surface_format.colorSpace,
      .imageExtent = extent,
      .imageArrayLayers = 1,
      .imageUsage = usage,
      .imageSharingMode =
          shared ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
      .queueFamilyIndexCount = shared ? 2u : 0u,
      .pQueueFamilyIndices = shared ? families : NULL,
      .preTransform = caps.currentTransform,
      .compositeAlpha = alpha,
      .presentMode = mode,
      .clipped = VK_TRUE,
      .oldSwapchain = old,
  };

  /* Nothing may still use the old images, views or semaphores. */
  if (old != VK_NULL_HANDLE)
    VK_TRY(r, vkDeviceWaitIdle(r->device));

  VkSwapchainKHR created = VK_NULL_HANDLE;
  VkResult res = vkCreateSwapchainKHR(r->device, &info, NULL, &created);
  /* The old swapchain is retired either way. */
  destroy_swapchain_images(r);
  vkDestroySwapchainKHR(r->device, old, NULL);
  r->swapchain = VK_NULL_HANDLE;
  if (res != VK_SUCCESS)
    return vk_fail(r, res, "vkCreateSwapchainKHR");
  r->swapchain = created;
  r->extent = extent;

  uint32_t count = 0;
  VK_TRY(r, vkGetSwapchainImagesKHR(r->device, r->swapchain, &count, NULL));
  r->images = calloc(count, sizeof *r->images);
  r->views = calloc(count, sizeof *r->views);
  r->render_done = calloc(count, sizeof *r->render_done);
  if (r->images == NULL || r->views == NULL || r->render_done == NULL)
    return RENDER_ERR_NOMEM; /* arrays are freed with the swapchain */
  r->image_count = count;
  VK_TRY(r, vkGetSwapchainImagesKHR(r->device, r->swapchain, &count,
                                    r->images));

  for (uint32_t i = 0; i < count; ++i) {
    VkImageViewCreateInfo view = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = r->images[i],
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = r->surface_format.format,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    VK_TRY(r, vkCreateImageView(r->device, &view, NULL, &r->views[i]));
    VkSemaphoreCreateInfo sem = {.sType =
                                     VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VK_TRY(r, vkCreateSemaphore(r->device, &sem, NULL, &r->render_done[i]));
  }

  r->stats.width = extent.width;
  r->stats.height = extent.height;
  if (old != VK_NULL_HANDLE)
    ++r->stats.swapchain_recreations;
  r->needs_recreate = 0;
  return RENDER_OK;
}

/* --- public API --------------------------------------------------------- */

render_status render_create(const render_desc *desc, render **out) {
  if (out == NULL)
    return RENDER_ERR_INVALID_ARG;
  *out = NULL;
  if (desc == NULL || desc->create_surface == NULL || desc->get_size == NULL ||
      (desc->instance_extension_count > 0 && desc->instance_extensions == NULL))
    return RENDER_ERR_INVALID_ARG;

  render *r = calloc(1, sizeof *r);
  if (r == NULL)
    return RENDER_ERR_NOMEM;
  r->create_surface = desc->create_surface;
  r->get_size = desc->get_size;
  r->window_userdata = desc->window_userdata;
  r->log = desc->log;
  r->log_userdata = desc->log_userdata;
  r->vsync = desc->vsync;

  render_status st = create_instance(r, desc);
  if (st == RENDER_OK) {
    int res = r->create_surface(r->window_userdata, r->instance, &r->surface);
    if (res != 0) {
      r->stats.last_vk_result = res;
      st = RENDER_ERR_SURFACE;
    }
  }
  if (st == RENDER_OK)
    st = pick_device(r);
  if (st == RENDER_OK)
    st = create_device(r);
  if (st == RENDER_OK)
    st = create_frames(r);
  if (st == RENDER_OK) {
    st = create_swapchain(r);
    if (st == RENDER_SKIP) { /* created minimized: build it on first frame */
      r->needs_recreate = 1;
      st = RENDER_OK;
    }
  }
  if (st != RENDER_OK) {
    render_destroy(r);
    return st;
  }
  *out = r;
  return RENDER_OK;
}

void render_destroy(render *r) {
  if (r == NULL)
    return;
  if (r->device != VK_NULL_HANDLE) {
    vkDeviceWaitIdle(r->device);
    destroy_swapchain_images(r);
    vkDestroySwapchainKHR(r->device, r->swapchain, NULL);
    for (int i = 0; i < FRAMES_IN_FLIGHT; ++i) {
      frame_slot *f = &r->frames[i];
      vkDestroyFence(r->device, f->in_flight, NULL);
      vkDestroySemaphore(r->device, f->image_acquired, NULL);
      vkDestroyCommandPool(r->device, f->pool, NULL); /* frees f->cmd */
    }
    vkDestroyDevice(r->device, NULL);
  }
  if (r->instance != VK_NULL_HANDLE) {
    vkDestroySurfaceKHR(r->instance, r->surface, NULL);
    if (r->messenger != VK_NULL_HANDLE)
      r->destroy_messenger(r->instance, r->messenger, NULL);
    vkDestroyInstance(r->instance, NULL);
  }
  free(r);
}

void render_notify_resize(render *r) {
  if (r != NULL)
    r->needs_recreate = 1;
}

static void image_barrier(VkCommandBuffer cmd, VkImage image,
                          VkPipelineStageFlags2 src_stage,
                          VkAccessFlags2 src_access,
                          VkPipelineStageFlags2 dst_stage,
                          VkAccessFlags2 dst_access, VkImageLayout from,
                          VkImageLayout to) {
  VkImageMemoryBarrier2 barrier = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .srcStageMask = src_stage,
      .srcAccessMask = src_access,
      .dstStageMask = dst_stage,
      .dstAccessMask = dst_access,
      .oldLayout = from,
      .newLayout = to,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = image,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
  };
  VkDependencyInfo dep = {
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &barrier,
  };
  vkCmdPipelineBarrier2(cmd, &dep);
}

render_status render_begin_frame(render *r, render_color clear) {
  if (r == NULL)
    return RENDER_ERR_INVALID_ARG;
  if (r->in_frame)
    return RENDER_ERR_STATE;

  uint32_t win_w, win_h;
  window_size(r, &win_w, &win_h);
  if (win_w == 0 || win_h == 0) {
    ++r->stats.frames_skipped;
    return RENDER_SKIP;
  }
  if (r->swapchain == VK_NULL_HANDLE || r->needs_recreate ||
      win_w != r->extent.width || win_h != r->extent.height) {
    render_status st = create_swapchain(r);
    if (st == RENDER_SKIP)
      ++r->stats.frames_skipped;
    if (st != RENDER_OK)
      return st;
  }

  frame_slot *f = &r->frames[r->frame_index];
  VK_TRY(r, vkWaitForFences(r->device, 1, &f->in_flight, VK_TRUE, UINT64_MAX));

  VkResult res = vkAcquireNextImageKHR(r->device, r->swapchain, UINT64_MAX,
                                       f->image_acquired, VK_NULL_HANDLE,
                                       &r->image_index);
  if (res == VK_ERROR_OUT_OF_DATE_KHR) {
    /* The semaphore was not signalled; rebuild and try once more. */
    render_status st = create_swapchain(r);
    if (st == RENDER_SKIP)
      ++r->stats.frames_skipped;
    if (st != RENDER_OK)
      return st;
    res = vkAcquireNextImageKHR(r->device, r->swapchain, UINT64_MAX,
                                f->image_acquired, VK_NULL_HANDLE,
                                &r->image_index);
  }
  if (res == VK_SUBOPTIMAL_KHR)
    r->needs_recreate = 1; /* still presentable; rebuild next frame */
  else if (res != VK_SUCCESS)
    return vk_fail(r, res, "vkAcquireNextImageKHR");

  /* Only reset the fence once we know work will be submitted with it. */
  VK_TRY(r, vkResetFences(r->device, 1, &f->in_flight));
  VK_TRY(r, vkResetCommandPool(r->device, f->pool, 0));
  VkCommandBufferBeginInfo begin = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  VK_TRY(r, vkBeginCommandBuffer(f->cmd, &begin));

  /* The previous contents are irrelevant (we clear), so UNDEFINED. The
   * stage matches the acquire semaphore's wait stage. */
  image_barrier(f->cmd, r->images[r->image_index],
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

  VkRenderingAttachmentInfo color = {
      .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .imageView = r->views[r->image_index],
      .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
      .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
      .clearValue.color.float32 = {clear.r, clear.g, clear.b, clear.a},
  };
  VkRenderingInfo rendering = {
      .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
      .renderArea = {{0, 0}, r->extent},
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &color,
  };
  vkCmdBeginRendering(f->cmd, &rendering);
  r->in_frame = 1;
  return RENDER_OK;
}

render_status render_end_frame(render *r) {
  if (r == NULL)
    return RENDER_ERR_INVALID_ARG;
  if (!r->in_frame)
    return RENDER_ERR_STATE;
  r->in_frame = 0;

  frame_slot *f = &r->frames[r->frame_index];
  vkCmdEndRendering(f->cmd);
  image_barrier(f->cmd, r->images[r->image_index],
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
  VK_TRY(r, vkEndCommandBuffer(f->cmd));

  VkSemaphore done = r->render_done[r->image_index];
  VkSemaphoreSubmitInfo wait = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = f->image_acquired,
      .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
  };
  VkSemaphoreSubmitInfo signal = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = done,
      .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
  };
  VkCommandBufferSubmitInfo cmd = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      .commandBuffer = f->cmd,
  };
  VkSubmitInfo2 submit = {
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .waitSemaphoreInfoCount = 1,
      .pWaitSemaphoreInfos = &wait,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &cmd,
      .signalSemaphoreInfoCount = 1,
      .pSignalSemaphoreInfos = &signal,
  };
  VK_TRY(r, vkQueueSubmit2(r->graphics_queue, 1, &submit, f->in_flight));

  VkPresentInfoKHR present = {
      .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
      .waitSemaphoreCount = 1,
      .pWaitSemaphores = &done,
      .swapchainCount = 1,
      .pSwapchains = &r->swapchain,
      .pImageIndices = &r->image_index,
  };
  VkResult res = vkQueuePresentKHR(r->present_queue, &present);
  r->frame_index = (r->frame_index + 1) % FRAMES_IN_FLIGHT;
  if (res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR) {
    ++r->stats.frames_presented;
    if (res == VK_SUBOPTIMAL_KHR)
      r->needs_recreate = 1;
    return RENDER_OK;
  }
  if (res == VK_ERROR_OUT_OF_DATE_KHR) {
    r->needs_recreate = 1;
    return RENDER_OK;
  }
  return vk_fail(r, res, "vkQueuePresentKHR");
}

void render_get_stats(const render *r, render_stats *out) {
  if (out == NULL)
    return;
  if (r == NULL) {
    memset(out, 0, sizeof *out);
    return;
  }
  *out = r->stats;
}

const char *render_status_str(render_status status) {
  switch (status) {
  case RENDER_OK:
    return "ok";
  case RENDER_SKIP:
    return "frame skipped";
  case RENDER_ERR_INVALID_ARG:
    return "invalid argument";
  case RENDER_ERR_STATE:
    return "call out of order";
  case RENDER_ERR_NOMEM:
    return "out of memory";
  case RENDER_ERR_NO_VULKAN:
    return "Vulkan 1.3 is not available";
  case RENDER_ERR_NO_DEVICE:
    return "no suitable GPU";
  case RENDER_ERR_SURFACE:
    return "surface error";
  case RENDER_ERR_DEVICE_LOST:
    return "device lost";
  case RENDER_ERR_VULKAN:
    return "Vulkan error";
  }
  return "unknown error";
}
