/*
 * vk_atlas.c - the glyph atlas: one R8 image, sampled 1:1 (texelFetch) by
 * glyph instances through a single descriptor set.
 *
 * render_update_atlas only copies rows into a CPU mirror and widens the
 * dirty row range. render_begin_frame then uploads the dirty rows in a
 * submission of their own, through the frame slot's staging buffer. The
 * barriers order the copy after earlier frames' fragment shading and
 * before later ones (same queue, submission order), so a frame in flight
 * never sees a half-written atlas.
 *
 * Why not record the copy in the frame's command buffer: on this machine's
 * driver, a copy recorded ahead of a fresh render target's first clear in
 * the same command buffer left half of that clear unwritten, although
 * synchronization validation found no hazard. A separate submission is
 * also simpler to reason about.
 */
#include "render_vk_internal.h"

#include <stdlib.h>
#include <string.h>

static render_status create_image(render *r, uint32_t w, uint32_t h) {
  VkImageCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = VK_FORMAT_R8_UNORM,
      .extent = {w, h, 1},
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  RVK_TRY(r, vkCreateImage(r->device, &info, NULL, &r->atlas_image));
  VkMemoryRequirements req;
  vkGetImageMemoryRequirements(r->device, r->atlas_image, &req);
  uint32_t type = rvk_find_memory(r, req.memoryTypeBits,
                                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (type == UINT32_MAX)
    type = rvk_find_memory(r, req.memoryTypeBits, 0);
  if (type == UINT32_MAX)
    return rvk_fail(r, VK_ERROR_OUT_OF_DEVICE_MEMORY, "atlas memory type");
  VkMemoryAllocateInfo alloc = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = req.size,
      .memoryTypeIndex = type,
  };
  RVK_TRY(r, vkAllocateMemory(r->device, &alloc, NULL, &r->atlas_memory));
  RVK_TRY(r, vkBindImageMemory(r->device, r->atlas_image, r->atlas_memory, 0));
  VkImageViewCreateInfo view = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = r->atlas_image,
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = VK_FORMAT_R8_UNORM,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
  };
  RVK_TRY(r, vkCreateImageView(r->device, &view, NULL, &r->atlas_view));

  VkDescriptorImageInfo image = {r->atlas_sampler, r->atlas_view,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = r->atlas_set,
      .dstBinding = 0,
      .descriptorCount = 1,
      .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      .pImageInfo = &image,
  };
  vkUpdateDescriptorSets(r->device, 1, &write, 0, NULL);

  uint8_t *mirror = calloc((size_t)w * h, 1);
  if (mirror == NULL)
    return RENDER_ERR_NOMEM;
  free(r->atlas_mirror);
  r->atlas_mirror = mirror;
  r->atlas_w = w;
  r->atlas_h = h;
  r->atlas_y0 = 0; /* a new image is uploaded whole */
  r->atlas_y1 = h;
  r->atlas_initialized = 0;
  return RENDER_OK;
}

static void destroy_image(render *r) {
  vkDestroyImageView(r->device, r->atlas_view, NULL);
  vkDestroyImage(r->device, r->atlas_image, NULL);
  vkFreeMemory(r->device, r->atlas_memory, NULL);
  r->atlas_view = VK_NULL_HANDLE;
  r->atlas_image = VK_NULL_HANDLE;
  r->atlas_memory = VK_NULL_HANDLE;
}

render_status rvk_atlas_init(render *r) {
  VkDescriptorSetLayoutBinding binding = {
      0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
      VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
  VkDescriptorSetLayoutCreateInfo layout = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .bindingCount = 1,
      .pBindings = &binding,
  };
  RVK_TRY(r, vkCreateDescriptorSetLayout(r->device, &layout, NULL,
                                         &r->atlas_set_layout));
  VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
  VkDescriptorPoolCreateInfo pool = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .maxSets = 1,
      .poolSizeCount = 1,
      .pPoolSizes = &size,
  };
  RVK_TRY(r, vkCreateDescriptorPool(r->device, &pool, NULL, &r->atlas_pool));
  VkDescriptorSetAllocateInfo alloc = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorPool = r->atlas_pool,
      .descriptorSetCount = 1,
      .pSetLayouts = &r->atlas_set_layout,
  };
  RVK_TRY(r, vkAllocateDescriptorSets(r->device, &alloc, &r->atlas_set));
  VkSamplerCreateInfo sampler = {
      .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .magFilter = VK_FILTER_NEAREST,
      .minFilter = VK_FILTER_NEAREST,
      .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
      .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
  };
  RVK_TRY(r, vkCreateSampler(r->device, &sampler, NULL, &r->atlas_sampler));
  return create_image(r, 1, 1); /* empty until the first update */
}

void rvk_atlas_destroy(render *r) {
  destroy_image(r);
  vkDestroySampler(r->device, r->atlas_sampler, NULL);
  vkDestroyDescriptorPool(r->device, r->atlas_pool, NULL); /* frees the set */
  vkDestroyDescriptorSetLayout(r->device, r->atlas_set_layout, NULL);
  free(r->atlas_mirror);
  r->atlas_mirror = NULL;
}

render_status render_update_atlas(render *r, const uint8_t *pixels,
                                  uint32_t width, uint32_t height,
                                  uint32_t y0, uint32_t y1) {
  if (r == NULL || pixels == NULL || width == 0 || height == 0 ||
      width > 16384 || height > 16384 || y0 > y1 || y1 > height)
    return RENDER_ERR_INVALID_ARG;
  if (r->in_frame)
    return RENDER_ERR_STATE;
  if (width != r->atlas_w || height != r->atlas_h) {
    /* A new size: every frame using the old image must be done. */
    RVK_TRY(r, vkDeviceWaitIdle(r->device));
    destroy_image(r);
    render_status st = create_image(r, width, height);
    if (st != RENDER_OK)
      return st;
    y0 = 0;
    y1 = height;
  }
  if (y0 == y1)
    return RENDER_OK;
  memcpy(r->atlas_mirror + (size_t)y0 * width, pixels + (size_t)y0 * width,
         (size_t)(y1 - y0) * width);
  if (r->atlas_y0 == r->atlas_y1) {
    r->atlas_y0 = y0;
    r->atlas_y1 = y1;
  } else {
    if (y0 < r->atlas_y0)
      r->atlas_y0 = y0;
    if (y1 > r->atlas_y1)
      r->atlas_y1 = y1;
  }
  return RENDER_OK;
}

render_status rvk_atlas_upload(render *r, frame_slot *f) {
  if (r->atlas_y0 == r->atlas_y1)
    return RENDER_OK;
  /* This slot's previous upload must be done before its staging buffer
   * and command buffer are reused. */
  RVK_TRY(r, vkWaitForFences(r->device, 1, &f->upload_done, VK_TRUE,
                             UINT64_MAX));
  uint32_t y0 = r->atlas_y0, y1 = r->atlas_y1;
  VkDeviceSize bytes = (VkDeviceSize)(y1 - y0) * r->atlas_w;
  if (f->atlas_staging.size < bytes) {
    VkDeviceSize size = f->atlas_staging.size ? f->atlas_staging.size : 4096;
    while (size < bytes)
      size *= 2;
    rvk_buffer_destroy(r, &f->atlas_staging);
    render_status st = rvk_buffer_create(
        r, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &f->atlas_staging);
    if (st != RENDER_OK)
      return st;
  }
  memcpy(f->atlas_staging.mapped, r->atlas_mirror + (size_t)y0 * r->atlas_w,
         (size_t)bytes);

  RVK_TRY(r, vkResetCommandPool(r->device, f->upload_pool, 0));
  VkCommandBufferBeginInfo begin = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  RVK_TRY(r, vkBeginCommandBuffer(f->upload_cmd, &begin));
  /* A partial update keeps the other rows, so it must not start from
   * UNDEFINED; the first upload of a new image covers every row. */
  rvk_image_barrier(
      f->upload_cmd, r->atlas_image, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
      VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COPY_BIT,
      VK_ACCESS_2_TRANSFER_WRITE_BIT,
      r->atlas_initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                           : VK_IMAGE_LAYOUT_UNDEFINED,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy region = {
      .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .imageOffset = {0, (int32_t)y0, 0},
      .imageExtent = {r->atlas_w, y1 - y0, 1},
  };
  vkCmdCopyBufferToImage(f->upload_cmd, f->atlas_staging.buffer,
                         r->atlas_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         1, &region);
  rvk_image_barrier(f->upload_cmd, r->atlas_image,
                    VK_PIPELINE_STAGE_2_COPY_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  RVK_TRY(r, vkEndCommandBuffer(f->upload_cmd));
  RVK_TRY(r, vkResetFences(r->device, 1, &f->upload_done));
  VkCommandBufferSubmitInfo cmd = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      .commandBuffer = f->upload_cmd,
  };
  VkSubmitInfo2 submit = {
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &cmd,
  };
  RVK_TRY(r, vkQueueSubmit2(r->graphics_queue, 1, &submit, f->upload_done));
  r->atlas_initialized = 1;
  r->atlas_y0 = r->atlas_y1 = 0;
  return RENDER_OK;
}
