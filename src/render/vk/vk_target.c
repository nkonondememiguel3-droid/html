/* Render targets (swapchain or offscreen image) and host-visible buffers. */
#include "ui_mem.h"
#include "render_vk_internal.h"
#include "vk_choose.h"

#include <stdlib.h>
#include <string.h>

/* --- memory ------------------------------------------------------------- */

uint32_t rvk_find_memory(const render *r, uint32_t type_bits,
                            VkMemoryPropertyFlags want) {
  for (uint32_t i = 0; i < r->mem_props.memoryTypeCount; ++i)
    if ((type_bits & (1u << i)) &&
        (r->mem_props.memoryTypes[i].propertyFlags & want) == want)
      return i;
  return UINT32_MAX;
}

render_status rvk_buffer_create(render *r, VkDeviceSize size,
                                VkBufferUsageFlags usage, vk_buffer *out) {
  memset(out, 0, sizeof *out);
  VkBufferCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .size = size,
      .usage = usage,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
  };
  RVK_TRY(r, vkCreateBuffer(r->device, &info, NULL, &out->buffer));
  VkMemoryRequirements req;
  vkGetBufferMemoryRequirements(r->device, out->buffer, &req);
  /* Coherent: no explicit flush/invalidate needed for writes or readback. */
  uint32_t type = rvk_find_memory(r, req.memoryTypeBits,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (type == UINT32_MAX) {
    rvk_buffer_destroy(r, out);
    rvk_log(r, RENDER_LOG_ERROR, "no host-visible coherent memory type");
    return RENDER_ERR_VULKAN;
  }
  VkMemoryAllocateInfo alloc = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = req.size,
      .memoryTypeIndex = type,
  };
  VkResult res = vkAllocateMemory(r->device, &alloc, NULL, &out->memory);
  if (res == VK_SUCCESS)
    res = vkBindBufferMemory(r->device, out->buffer, out->memory, 0);
  if (res == VK_SUCCESS)
    res = vkMapMemory(r->device, out->memory, 0, VK_WHOLE_SIZE, 0,
                      &out->mapped);
  if (res != VK_SUCCESS) {
    rvk_buffer_destroy(r, out);
    return rvk_fail(r, res, "buffer memory");
  }
  out->size = size;
  return RENDER_OK;
}

void rvk_buffer_destroy(render *r, vk_buffer *b) {
  if (b->memory != VK_NULL_HANDLE && b->mapped != NULL)
    vkUnmapMemory(r->device, b->memory);
  vkDestroyBuffer(r->device, b->buffer, NULL);
  vkFreeMemory(r->device, b->memory, NULL);
  memset(b, 0, sizeof *b);
}

/* --- targets ------------------------------------------------------------ */

static void destroy_images(render *r) {
  for (uint32_t i = 0; i < r->image_count; ++i) {
    if (r->views)
      vkDestroyImageView(r->device, r->views[i], NULL);
    if (r->render_done)
      vkDestroySemaphore(r->device, r->render_done[i], NULL);
  }
  ui_mem_free(r->images);
  ui_mem_free(r->views);
  ui_mem_free(r->render_done);
  r->images = NULL;
  r->views = NULL;
  r->render_done = NULL;
  r->image_count = 0;
}

static render_status alloc_image_arrays(render *r, uint32_t count) {
  r->images = ui_mem_calloc(count, sizeof *r->images);
  r->views = ui_mem_calloc(count, sizeof *r->views);
  r->render_done = ui_mem_calloc(count, sizeof *r->render_done);
  if (r->images == NULL || r->views == NULL || r->render_done == NULL) {
    ui_mem_free(r->images);
    ui_mem_free(r->views);
    ui_mem_free(r->render_done);
    r->images = NULL;
    r->views = NULL;
    r->render_done = NULL;
    return RENDER_ERR_NOMEM;
  }
  r->image_count = count;
  return RENDER_OK;
}

static render_status create_view(render *r, VkImage image, VkImageView *out) {
  VkImageViewCreateInfo view = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = image,
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = r->format,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
  };
  RVK_TRY(r, vkCreateImageView(r->device, &view, NULL, out));
  return RENDER_OK;
}

void rvk_target_destroy(render *r) {
  /* In headless mode the image is ours; swapchain images are not. */
  if (r->headless && r->images != NULL)
    vkDestroyImage(r->device, r->images[0], NULL);
  destroy_images(r);
  /* Headless devices do not enable VK_KHR_swapchain, so its functions are
   * not loaded and must not be called even with a null handle. */
  if (r->swapchain != VK_NULL_HANDLE)
    vkDestroySwapchainKHR(r->device, r->swapchain, NULL);
  r->swapchain = VK_NULL_HANDLE;
  rvk_buffer_destroy(r, &r->readback);
  vkFreeMemory(r->device, r->offscreen_memory, NULL);
  r->offscreen_memory = VK_NULL_HANDLE;
}

render_status rvk_offscreen_create(render *r, uint32_t width,
                                   uint32_t height) {
  r->format = VK_FORMAT_R8G8B8A8_UNORM;
  r->extent.width = width;
  r->extent.height = height;
  render_status st = alloc_image_arrays(r, 1);
  if (st != RENDER_OK)
    return st;

  VkImageCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = r->format,
      .extent = {width, height, 1},
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
               VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  RVK_TRY(r, vkCreateImage(r->device, &info, NULL, &r->images[0]));
  VkMemoryRequirements req;
  vkGetImageMemoryRequirements(r->device, r->images[0], &req);
  uint32_t type = rvk_find_memory(r, req.memoryTypeBits,
                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (type == UINT32_MAX)
    type = rvk_find_memory(r, req.memoryTypeBits, 0);
  VkMemoryAllocateInfo alloc = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = req.size,
      .memoryTypeIndex = type,
  };
  RVK_TRY(r, vkAllocateMemory(r->device, &alloc, NULL, &r->offscreen_memory));
  RVK_TRY(r, vkBindImageMemory(r->device, r->images[0], r->offscreen_memory,
                               0));
  st = create_view(r, r->images[0], &r->views[0]);
  if (st != RENDER_OK)
    return st;
  st = rvk_buffer_create(r, (VkDeviceSize)width * height * 4,
                         VK_BUFFER_USAGE_TRANSFER_DST_BIT, &r->readback);
  if (st != RENDER_OK)
    return st;
  r->stats.width = width;
  r->stats.height = height;
  return RENDER_OK;
}

render_status rvk_swapchain_create(render *r) {
  uint32_t win_w = 0, win_h = 0;
  r->get_size(r->window_userdata, &win_w, &win_h);
  if (win_w == 0 || win_h == 0)
    return RENDER_SKIP;

  VkSurfaceCapabilitiesKHR caps;
  RVK_TRY(r, vkGetPhysicalDeviceSurfaceCapabilitiesKHR(r->gpu, r->surface,
                                                       &caps));
  VkExtent2D extent = vkc_choose_extent(&caps, win_w, win_h);
  if (extent.width == 0 || extent.height == 0)
    return RENDER_SKIP;

  uint32_t nf = 0, nm = 0;
  RVK_TRY(r, vkGetPhysicalDeviceSurfaceFormatsKHR(r->gpu, r->surface, &nf,
                                                  NULL));
  RVK_TRY(r, vkGetPhysicalDeviceSurfacePresentModesKHR(r->gpu, r->surface,
                                                       &nm, NULL));
  if (nf == 0 || nm == 0)
    return RENDER_ERR_SURFACE;
  VkSurfaceFormatKHR *formats = ui_mem_malloc(nf * sizeof *formats);
  VkPresentModeKHR *modes = ui_mem_malloc(nm * sizeof *modes);
  if (formats == NULL || modes == NULL) {
    ui_mem_free(formats);
    ui_mem_free(modes);
    return RENDER_ERR_NOMEM;
  }
  VkResult res1 = vkGetPhysicalDeviceSurfaceFormatsKHR(r->gpu, r->surface,
                                                       &nf, formats);
  VkResult res2 = vkGetPhysicalDeviceSurfacePresentModesKHR(r->gpu, r->surface,
                                                            &nm, modes);
  if ((res1 != VK_SUCCESS && res1 != VK_INCOMPLETE) ||
      (res2 != VK_SUCCESS && res2 != VK_INCOMPLETE)) {
    ui_mem_free(formats);
    ui_mem_free(modes);
    return rvk_fail(r, res1 != VK_SUCCESS ? res1 : res2,
                    "query surface formats");
  }
  VkSurfaceFormatKHR surface_format = vkc_choose_surface_format(formats, nf);
  VkPresentModeKHR mode = vkc_choose_present_mode(modes, nm, r->vsync);
  ui_mem_free(formats);
  ui_mem_free(modes);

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
      .imageFormat = surface_format.format,
      .imageColorSpace = surface_format.colorSpace,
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
    RVK_TRY(r, vkDeviceWaitIdle(r->device));

  r->needs_recreate = 1; /* until all below has worked */
  VkSwapchainKHR created = VK_NULL_HANDLE;
  VkResult res = vkCreateSwapchainKHR(r->device, &info, NULL, &created);
  /* The old swapchain is retired either way. */
  destroy_images(r);
  vkDestroySwapchainKHR(r->device, old, NULL);
  r->swapchain = VK_NULL_HANDLE;
  if (res != VK_SUCCESS)
    return rvk_fail(r, res, "vkCreateSwapchainKHR");
  r->swapchain = created;
  r->extent = extent;
  r->format = surface_format.format;

  uint32_t count = 0;
  RVK_TRY(r, vkGetSwapchainImagesKHR(r->device, r->swapchain, &count, NULL));
  render_status st = alloc_image_arrays(r, count);
  if (st != RENDER_OK)
    return st;
  RVK_TRY(r, vkGetSwapchainImagesKHR(r->device, r->swapchain, &count,
                                     r->images));
  for (uint32_t i = 0; i < count; ++i) {
    st = create_view(r, r->images[i], &r->views[i]);
    if (st != RENDER_OK)
      return st;
    VkSemaphoreCreateInfo sem = {.sType =
                                     VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    RVK_TRY(r, vkCreateSemaphore(r->device, &sem, NULL, &r->render_done[i]));
  }

  r->stats.width = extent.width;
  r->stats.height = extent.height;
  if (old != VK_NULL_HANDLE)
    ++r->stats.swapchain_recreations;
  r->needs_recreate = 0;
  return RENDER_OK;
}
