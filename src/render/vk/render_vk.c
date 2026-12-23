/*
 * Vulkan 1.3 implementation of render.h: instance, device, frame loop.
 *
 * - dynamic rendering (no VkRenderPass / VkFramebuffer objects)
 * - synchronization2 for barriers and submits
 * - window mode: two frames in flight; one "image acquired" semaphore and
 *   fence per frame, one "render done" semaphore per swapchain image (a
 *   present may still be waiting on it when the frame slot comes round
 *   again); the swapchain is recreated on resize, OUT_OF_DATE and
 *   SUBOPTIMAL, and frames are skipped while the drawable is 0x0
 * - headless mode: one offscreen image; every frame is copied to a readback
 *   buffer and completed before render_end_frame returns
 *
 * See vk_target.c for targets and buffers, vk_draw.c for the pipeline.
 */
#include "ui_mem.h"
#include "render_vk_internal.h"
#include "vk_choose.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VALIDATION_LAYER "VK_LAYER_KHRONOS_validation"

/* --- logging ------------------------------------------------------------ */

void rvk_log(render *r, render_log_level level, const char *fmt, ...) {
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
  /* The Vulkan loader warns through here too, about how the machine is set
   * up (a layer installed twice): nothing this program did wrong. */
  int loader = data && data->pMessageIdName &&
               strcmp(data->pMessageIdName, "Loader Message") == 0;
  render_log_level level;
  if (loader && !(severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)) {
    rvk_log(r, RENDER_LOG_INFO, "%s", msg);
    return VK_FALSE;
  }
  if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
    ++r->stats.validation_errors;
    level = RENDER_LOG_ERROR;
  } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
    ++r->stats.validation_warnings;
    level = RENDER_LOG_WARNING;
  } else {
    return VK_FALSE;
  }
  if (r->log)
    r->log(r->log_userdata, level, msg);
  else
    fprintf(stderr, "vulkan %s: %s\n",
            level == RENDER_LOG_ERROR ? "error" : "warning", msg);
  return VK_FALSE; /* never abort the call */
}

render_status rvk_fail(render *r, VkResult res, const char *what) {
  r->stats.last_vk_result = (int)res;
  rvk_log(r, RENDER_LOG_ERROR, "%s failed (VkResult %d)", what, (int)res);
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

/* --- instance ----------------------------------------------------------- */

static int layer_available(const char *name) {
  uint32_t n = 0;
  if (vkEnumerateInstanceLayerProperties(&n, NULL) != VK_SUCCESS || n == 0)
    return 0;
  VkLayerProperties *props = ui_mem_malloc(n * sizeof *props);
  if (props == NULL)
    return 0;
  int found = 0;
  if (vkEnumerateInstanceLayerProperties(&n, props) == VK_SUCCESS)
    for (uint32_t i = 0; i < n && !found; ++i)
      found = strcmp(props[i].layerName, name) == 0;
  ui_mem_free(props);
  return found;
}

static int instance_ext_available(const char *layer, const char *name) {
  uint32_t n = 0;
  if (vkEnumerateInstanceExtensionProperties(layer, &n, NULL) != VK_SUCCESS ||
      n == 0)
    return 0;
  VkExtensionProperties *props = ui_mem_malloc(n * sizeof *props);
  if (props == NULL)
    return 0;
  int found = 0;
  if (vkEnumerateInstanceExtensionProperties(layer, &n, props) == VK_SUCCESS)
    for (uint32_t i = 0; i < n && !found; ++i)
      found = strcmp(props[i].extensionName, name) == 0;
  ui_mem_free(props);
  return found;
}

static render_status create_instance(render *r, const render_desc *d) {
  uint32_t api = 0;
  if (vkEnumerateInstanceVersion(&api) != VK_SUCCESS ||
      api < VK_API_VERSION_1_3)
    return RENDER_ERR_NO_VULKAN;

  int validation = d->enable_validation && layer_available(VALIDATION_LAYER);
  if (d->enable_validation && !validation)
    rvk_log(r, RENDER_LOG_INFO, /* checks are a bonus, not a condition */
            "validation requested but " VALIDATION_LAYER " is not installed");
  int debug_utils =
      validation &&
      instance_ext_available(NULL, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  int layer_settings =
      validation && instance_ext_available(
                        VALIDATION_LAYER, VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);

  uint32_t want = r->headless ? 0 : d->instance_extension_count;
  const char **exts = ui_mem_malloc((want + 2) * sizeof *exts);
  if (exts == NULL)
    return RENDER_ERR_NOMEM;
  uint32_t ext_count = 0;
  for (uint32_t i = 0; i < want; ++i)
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
      .pNext = debug_utils      ? (const void *)&messenger_info
               : layer_settings ? (const void *)&settings_info
                                : NULL,
      .pApplicationInfo = &app,
      .enabledLayerCount = validation ? 1u : 0u,
      .ppEnabledLayerNames = layers,
      .enabledExtensionCount = ext_count,
      .ppEnabledExtensionNames = exts,
  };
  VkResult res = vkCreateInstance(&info, NULL, &r->instance);
  ui_mem_free(exts);
  if (res == VK_ERROR_INCOMPATIBLE_DRIVER ||
      res == VK_ERROR_LAYER_NOT_PRESENT ||
      res == VK_ERROR_EXTENSION_NOT_PRESENT) {
    r->stats.last_vk_result = (int)res;
    return RENDER_ERR_NO_VULKAN;
  }
  if (res != VK_SUCCESS)
    return rvk_fail(r, res, "vkCreateInstance");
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
      RVK_TRY(r, create(r->instance, &messenger_info, NULL, &r->messenger));
    }
  }
  return RENDER_OK;
}

/* --- device ------------------------------------------------------------- */

static int device_has_extension(VkPhysicalDevice gpu, const char *name) {
  uint32_t n = 0;
  if (vkEnumerateDeviceExtensionProperties(gpu, NULL, &n, NULL) != VK_SUCCESS)
    return 0;
  VkExtensionProperties *props = ui_mem_malloc((n ? n : 1) * sizeof *props);
  if (props == NULL)
    return 0;
  int found = 0;
  if (vkEnumerateDeviceExtensionProperties(gpu, NULL, &n, props) ==
      VK_SUCCESS)
    for (uint32_t i = 0; i < n && !found; ++i)
      found = strcmp(props[i].extensionName, name) == 0;
  ui_mem_free(props);
  return found;
}

/* Finds the graphics (and, with a surface, present) queue families. */
static int find_queues(render *r, VkPhysicalDevice gpu, uint32_t *graphics,
                       uint32_t *present) {
  uint32_t n = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, NULL);
  if (n == 0)
    return 0;
  VkQueueFamilyProperties *fams = ui_mem_malloc(n * sizeof *fams);
  VkBool32 *can_present = ui_mem_calloc(n, sizeof *can_present);
  int ok = 0;
  if (fams != NULL && can_present != NULL) {
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, fams);
    for (uint32_t i = 0; i < n; ++i) {
      if (r->headless)
        can_present[i] = VK_TRUE; /* nothing to present to */
      else if (vkGetPhysicalDeviceSurfaceSupportKHR(
                   gpu, i, r->surface, &can_present[i]) != VK_SUCCESS)
        can_present[i] = VK_FALSE;
    }
    *graphics = vkc_choose_queue_family(fams, can_present, n, present);
    ok = *graphics != VKC_NO_QUEUE;
  }
  ui_mem_free(fams);
  ui_mem_free(can_present);
  return ok;
}

static render_status pick_device(render *r) {
  uint32_t n = 0;
  RVK_TRY(r, vkEnumeratePhysicalDevices(r->instance, &n, NULL));
  if (n == 0)
    return RENDER_ERR_NO_DEVICE;
  VkPhysicalDevice *gpus = ui_mem_malloc(n * sizeof *gpus);
  if (gpus == NULL)
    return RENDER_ERR_NOMEM;
  VkResult res = vkEnumeratePhysicalDevices(r->instance, &n, gpus);
  if (res != VK_SUCCESS && res != VK_INCOMPLETE) {
    ui_mem_free(gpus);
    return rvk_fail(r, res, "vkEnumeratePhysicalDevices");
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
            r->headless ||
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
  ui_mem_free(gpus);
  if (best_score == 0)
    return RENDER_ERR_NO_DEVICE;
  vkGetPhysicalDeviceMemoryProperties(r->gpu, &r->mem_props);
  rvk_log(r, RENDER_LOG_INFO, "using GPU: %s", r->stats.device_name);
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
      .enabledExtensionCount = r->headless ? 0u : 1u,
      .ppEnabledExtensionNames = exts,
  };
  RVK_TRY(r, vkCreateDevice(r->gpu, &info, NULL, &r->device));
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
    RVK_TRY(r, vkCreateCommandPool(r->device, &pool, NULL, &f->pool));
    VkCommandBufferAllocateInfo alloc = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = f->pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    RVK_TRY(r, vkAllocateCommandBuffers(r->device, &alloc, &f->cmd));
    if (!r->headless) {
      VkSemaphoreCreateInfo sem = {
          .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
      RVK_TRY(r, vkCreateSemaphore(r->device, &sem, NULL, &f->image_acquired));
    }
    VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
                               .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    RVK_TRY(r, vkCreateFence(r->device, &fence, NULL, &f->in_flight));
    RVK_TRY(r, vkCreateFence(r->device, &fence, NULL, &f->upload_done));
    RVK_TRY(r, vkCreateCommandPool(r->device, &pool, NULL, &f->upload_pool));
    alloc.commandPool = f->upload_pool;
    RVK_TRY(r, vkAllocateCommandBuffers(r->device, &alloc, &f->upload_cmd));
  }
  return RENDER_OK;
}

/* --- lifecycle ---------------------------------------------------------- */

render_status render_create(const render_desc *desc, render **out) {
  if (out == NULL)
    return RENDER_ERR_INVALID_ARG;
  *out = NULL;
  if (desc == NULL)
    return RENDER_ERR_INVALID_ARG;
  int headless = desc->create_surface == NULL;
  if (headless ? (desc->headless_width == 0 || desc->headless_height == 0)
               : (desc->get_size == NULL ||
                  (desc->instance_extension_count > 0 &&
                   desc->instance_extensions == NULL)))
    return RENDER_ERR_INVALID_ARG;

  render *r = ui_mem_calloc(1, sizeof *r);
  if (r == NULL)
    return RENDER_ERR_NOMEM;
  r->create_surface = desc->create_surface;
  r->get_size = desc->get_size;
  r->window_userdata = desc->window_userdata;
  r->log = desc->log;
  r->log_userdata = desc->log_userdata;
  r->vsync = desc->vsync;
  r->headless = headless;

  render_status st = create_instance(r, desc);
  if (st == RENDER_OK && !headless) {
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
  if (st == RENDER_OK)
    st = rvk_atlas_init(r);
  if (st == RENDER_OK) {
    if (headless) {
      st = rvk_offscreen_create(r, desc->headless_width,
                                desc->headless_height);
    } else {
      st = rvk_swapchain_create(r);
      if (st == RENDER_SKIP) { /* created minimized: build on first frame */
        r->needs_recreate = 1;
        st = RENDER_OK;
      }
    }
  }
  /* The pipeline depends on the target format, which a minimized window
   * does not know yet; it is then created on the first frame. */
  if (st == RENDER_OK && r->format != VK_FORMAT_UNDEFINED)
    st = rvk_pipeline_ensure(r);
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
    rvk_pipeline_destroy(r);
    rvk_atlas_destroy(r);
    rvk_target_destroy(r);
    for (int i = 0; i < FRAMES_IN_FLIGHT; ++i) {
      frame_slot *f = &r->frames[i];
      rvk_buffer_destroy(r, &f->instances);
      rvk_buffer_destroy(r, &f->states);
      for (int k = 0; k < RVK_TEX_COUNT; ++k)
        rvk_buffer_destroy(r, &f->atlas_staging[k]);
      vkDestroyFence(r->device, f->in_flight, NULL);
      vkDestroyFence(r->device, f->upload_done, NULL);
      vkDestroyCommandPool(r->device, f->upload_pool, NULL);
      vkDestroySemaphore(r->device, f->image_acquired, NULL);
      vkDestroyCommandPool(r->device, f->pool, NULL); /* frees f->cmd */
    }
    vkDestroyDevice(r->device, NULL);
  }
  if (r->instance != VK_NULL_HANDLE) {
    /* Not called headless: VK_KHR_surface is not enabled then. */
    if (r->surface != VK_NULL_HANDLE)
      vkDestroySurfaceKHR(r->instance, r->surface, NULL);
    if (r->messenger != VK_NULL_HANDLE)
      r->destroy_messenger(r->instance, r->messenger, NULL);
    vkDestroyInstance(r->instance, NULL);
  }
  dl_instances_free(&r->pending);
  ui_mem_free(r);
}

void render_notify_resize(render *r) {
  if (r != NULL && !r->headless)
    r->needs_recreate = 1;
}

/* --- frame loop --------------------------------------------------------- */

void rvk_image_barrier(VkCommandBuffer cmd, VkImage image,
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

/* Window mode: makes sure the swapchain matches the window and acquires an
 * image. RENDER_SKIP when there is nothing to draw into. */
static render_status acquire(render *r, frame_slot *f) {
  uint32_t win_w = 0, win_h = 0;
  r->get_size(r->window_userdata, &win_w, &win_h);
  if (win_w == 0 || win_h == 0)
    return RENDER_SKIP;
  if (r->swapchain == VK_NULL_HANDLE || r->needs_recreate ||
      win_w != r->extent.width || win_h != r->extent.height) {
    render_status st = rvk_swapchain_create(r);
    if (st != RENDER_OK)
      return st;
  }
  VkResult res = vkAcquireNextImageKHR(r->device, r->swapchain, UINT64_MAX,
                                       f->image_acquired, VK_NULL_HANDLE,
                                       &r->image_index);
  if (res == VK_ERROR_OUT_OF_DATE_KHR) {
    /* The semaphore was not signalled; rebuild and try once more. */
    render_status st = rvk_swapchain_create(r);
    if (st != RENDER_OK)
      return st;
    res = vkAcquireNextImageKHR(r->device, r->swapchain, UINT64_MAX,
                                f->image_acquired, VK_NULL_HANDLE,
                                &r->image_index);
  }
  if (res == VK_ERROR_OUT_OF_DATE_KHR) { /* it is still being resized */
    r->needs_recreate = 1;
    return RENDER_SKIP;
  }
  if (res == VK_SUBOPTIMAL_KHR)
    r->needs_recreate = 1; /* still presentable; rebuild next frame */
  else if (res != VK_SUCCESS)
    return rvk_fail(r, res, "vkAcquireNextImageKHR");
  return RENDER_OK;
}

render_status render_begin_frame(render *r, render_color clear) {
  if (r == NULL)
    return RENDER_ERR_INVALID_ARG;
  if (r->in_frame)
    return RENDER_ERR_STATE;

  frame_slot *f = &r->frames[r->frame_index];
  /* Wait first: a swapchain rebuild and the instance buffer reuse below
   * both need this slot's previous frame to be finished. */
  if (f->submitted)
    RVK_TRY(r, vkWaitForFences(r->device, 1, &f->in_flight, VK_TRUE,
                               UINT64_MAX));
  f->submitted = 0;
  render_status ast = rvk_atlas_upload(r, f);
  if (ast != RENDER_OK)
    return ast;
  if (r->headless) {
    r->image_index = 0;
  } else {
    render_status st = acquire(r, f);
    if (st == RENDER_SKIP)
      ++r->stats.frames_skipped;
    if (st != RENDER_OK)
      return st;
  }
  render_status st = rvk_pipeline_ensure(r);
  if (st != RENDER_OK)
    return st;

  RVK_TRY(r, vkResetCommandPool(r->device, f->pool, 0));
  VkCommandBufferBeginInfo begin = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  RVK_TRY(r, vkBeginCommandBuffer(f->cmd, &begin));

  /* Previous contents are irrelevant (we clear), so UNDEFINED. The stage
   * matches the acquire semaphore's wait stage in window mode; in headless
   * mode it also orders us after the previous frame's attachment writes. */
  rvk_image_barrier(f->cmd, r->images[r->image_index],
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
  dl_instances_clear(&r->pending);
  r->in_frame = 1;
  return RENDER_OK;
}

render_status render_submit(render *r, const dl_list *list) {
  if (r == NULL)
    return RENDER_ERR_INVALID_ARG;
  if (!r->in_frame)
    return RENDER_ERR_STATE;
  if (list == NULL)
    return RENDER_ERR_INVALID_ARG;
  dl_status st = dl_encode(list, (float)r->extent.width,
                           (float)r->extent.height, &r->pending);
  if (st == DL_OK)
    return RENDER_OK;
  return st == DL_ERR_NOMEM ? RENDER_ERR_NOMEM : RENDER_ERR_INVALID_ARG;
}

/* Headless: copies the image into the readback buffer, visible to the host
 * once the frame's fence has signalled. */
static void record_readback(render *r, VkCommandBuffer cmd) {
  rvk_image_barrier(cmd, r->images[0],
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  VkBufferImageCopy region = {
      .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .imageExtent = {r->extent.width, r->extent.height, 1},
  };
  vkCmdCopyImageToBuffer(cmd, r->images[0],
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         r->readback.buffer, 1, &region);
  VkBufferMemoryBarrier2 to_host = {
      .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
      .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
      .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
      .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .buffer = r->readback.buffer,
      .size = VK_WHOLE_SIZE,
  };
  VkDependencyInfo dep = {
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .bufferMemoryBarrierCount = 1,
      .pBufferMemoryBarriers = &to_host,
  };
  vkCmdPipelineBarrier2(cmd, &dep);
}

render_status render_end_frame(render *r) {
  if (r == NULL)
    return RENDER_ERR_INVALID_ARG;
  if (!r->in_frame)
    return RENDER_ERR_STATE;
  r->in_frame = 0;

  frame_slot *f = &r->frames[r->frame_index];
  render_status st = rvk_draw_pending(r, f);
  vkCmdEndRendering(f->cmd);
  if (r->headless)
    record_readback(r, f->cmd);
  else
    rvk_image_barrier(f->cmd, r->images[r->image_index],
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
  /* Submit even if the draw failed: the image was acquired, and its
   * semaphore must be waited on. */
  RVK_TRY(r, vkEndCommandBuffer(f->cmd));

  VkSemaphoreSubmitInfo wait = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = f->image_acquired,
      .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
  };
  VkSemaphoreSubmitInfo signal = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = r->headless ? VK_NULL_HANDLE
                               : r->render_done[r->image_index],
      .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
  };
  VkCommandBufferSubmitInfo cmd = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      .commandBuffer = f->cmd,
  };
  VkSubmitInfo2 submit = {
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .waitSemaphoreInfoCount = r->headless ? 0u : 1u,
      .pWaitSemaphoreInfos = &wait,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &cmd,
      .signalSemaphoreInfoCount = r->headless ? 0u : 1u,
      .pSignalSemaphoreInfos = &signal,
  };
  RVK_TRY(r, vkResetFences(r->device, 1, &f->in_flight));
  RVK_TRY(r, vkQueueSubmit2(r->graphics_queue, 1, &submit, f->in_flight));
  f->submitted = 1;
  uint32_t slot = r->frame_index;
  r->frame_index = (r->frame_index + 1) % FRAMES_IN_FLIGHT;

  if (r->headless) {
    /* Finish now so the pixels can be read back. */
    r->readback_valid = 0;
    RVK_TRY(r, vkWaitForFences(r->device, 1, &r->frames[slot].in_flight,
                               VK_TRUE, UINT64_MAX));
    r->readback_valid = st == RENDER_OK;
    if (st == RENDER_OK)
      ++r->stats.frames_presented;
    return st;
  }

  VkPresentInfoKHR present = {
      .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
      .waitSemaphoreCount = 1,
      .pWaitSemaphores = &r->render_done[r->image_index],
      .swapchainCount = 1,
      .pSwapchains = &r->swapchain,
      .pImageIndices = &r->image_index,
  };
  VkResult res = vkQueuePresentKHR(r->present_queue, &present);
  if (res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR) {
    ++r->stats.frames_presented;
    if (res == VK_SUBOPTIMAL_KHR)
      r->needs_recreate = 1;
  } else if (res == VK_ERROR_OUT_OF_DATE_KHR) {
    r->needs_recreate = 1;
  } else {
    return rvk_fail(r, res, "vkQueuePresentKHR");
  }
  return st;
}

render_status render_read_pixels(render *r, uint8_t *rgba, size_t size) {
  if (r == NULL || rgba == NULL)
    return RENDER_ERR_INVALID_ARG;
  if (!r->headless || !r->readback_valid || r->in_frame)
    return RENDER_ERR_STATE;
  size_t needed = (size_t)r->extent.width * r->extent.height * 4;
  if (size < needed)
    return RENDER_ERR_INVALID_ARG;
  memcpy(rgba, r->readback.mapped, needed);
  return RENDER_OK;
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
