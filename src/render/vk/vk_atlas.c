/*
 * vk_atlas.c - the textures, in one descriptor set: binding 0 is the
 * R8 glyph atlas, sampled 1:1 (texelFetch) by glyph instances; binding 1
 * is the RGBA image atlas, sampled with bilinear filtering by images;
 * binding 2 holds DL_TEXTURES more like it, one image each.
 *
 * render_update_atlas and the like only copy rows into a
 * CPU mirror and widen its dirty row range. render_begin_frame then
 * uploads the dirty rows of all in a submission of their own, through
 * the frame slot's staging buffers. The barriers order the copies after
 * earlier frames' fragment shading and before later ones (same queue,
 * submission order), so a frame in flight never sees a half-written
 * atlas.
 *
 * Why not record the copy in the frame's command buffer: on this machine's
 * driver, a copy recorded ahead of a fresh render target's first clear in
 * the same command buffer left half of that clear unwritten, although
 * synchronization validation found no hazard. A separate submission is
 * also simpler to reason about.
 */
#include "ui_mem.h"
#include "render_vk_internal.h"

#include <stdlib.h>
#include <string.h>

static render_status create_image(render *r, int which, uint32_t w,
                                  uint32_t h) {
  rvk_texture *t = &r->tex[which];
  VkImageCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = t->format,
      .extent = {w, h, 1},
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  RVK_TRY(r, vkCreateImage(r->device, &info, NULL, &t->image));
  VkMemoryRequirements req;
  vkGetImageMemoryRequirements(r->device, t->image, &req);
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
  RVK_TRY(r, vkAllocateMemory(r->device, &alloc, NULL, &t->memory));
  RVK_TRY(r, vkBindImageMemory(r->device, t->image, t->memory, 0));
  VkImageViewCreateInfo view = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = t->image,
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = t->format,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
  };
  RVK_TRY(r, vkCreateImageView(r->device, &view, NULL, &t->view));

  VkDescriptorImageInfo image = {t->sampler, t->view,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = r->atlas_set,
      .dstBinding = (uint32_t)(which < RVK_TEX_OWN ? which : RVK_TEX_OWN),
      .dstArrayElement =
          (uint32_t)(which < RVK_TEX_OWN ? 0 : which - RVK_TEX_OWN),
      .descriptorCount = 1,
      .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      .pImageInfo = &image,
  };
  vkUpdateDescriptorSets(r->device, 1, &write, 0, NULL);

  uint8_t *mirror = ui_mem_calloc((size_t)w * h, t->bpp);
  if (mirror == NULL)
    return RENDER_ERR_NOMEM;
  ui_mem_free(t->mirror);
  t->mirror = mirror;
  t->w = w;
  t->h = h;
  t->y0 = 0; /* a new image is uploaded whole */
  t->y1 = h;
  t->initialized = 0;
  return RENDER_OK;
}

static void destroy_image(render *r, int which) {
  rvk_texture *t = &r->tex[which];
  vkDestroyImageView(r->device, t->view, NULL);
  vkDestroyImage(r->device, t->image, NULL);
  vkFreeMemory(r->device, t->memory, NULL);
  t->view = VK_NULL_HANDLE;
  t->image = VK_NULL_HANDLE;
  t->memory = VK_NULL_HANDLE;
}

static render_status create_sampler(render *r, VkFilter filter,
                                    VkSampler *out) {
  VkSamplerCreateInfo sampler = {
      .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .magFilter = filter,
      .minFilter = filter,
      .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
      .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
  };
  RVK_TRY(r, vkCreateSampler(r->device, &sampler, NULL, out));
  return RENDER_OK;
}

render_status rvk_atlas_init(render *r) {
  VkDescriptorSetLayoutBinding bindings[3] = {
      {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
       VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
      {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
       VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
      {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, DL_TEXTURES,
       VK_SHADER_STAGE_FRAGMENT_BIT, NULL}};
  VkDescriptorSetLayoutCreateInfo layout = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .bindingCount = 3,
      .pBindings = bindings,
  };
  RVK_TRY(r, vkCreateDescriptorSetLayout(r->device, &layout, NULL,
                                         &r->atlas_set_layout));
  VkDescriptorSetLayoutBinding states = {
      0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
  layout.bindingCount = 1;
  layout.pBindings = &states;
  RVK_TRY(r, vkCreateDescriptorSetLayout(r->device, &layout, NULL,
                                         &r->states_set_layout));
  VkDescriptorPoolSize sizes[2] = {
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, RVK_TEX_COUNT},
      {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, FRAMES_IN_FLIGHT}};
  VkDescriptorPoolCreateInfo pool = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .maxSets = 1 + FRAMES_IN_FLIGHT,
      .poolSizeCount = 2,
      .pPoolSizes = sizes,
  };
  RVK_TRY(r, vkCreateDescriptorPool(r->device, &pool, NULL, &r->atlas_pool));
  VkDescriptorSetAllocateInfo alloc = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorPool = r->atlas_pool,
      .descriptorSetCount = 1,
      .pSetLayouts = &r->atlas_set_layout,
  };
  RVK_TRY(r, vkAllocateDescriptorSets(r->device, &alloc, &r->atlas_set));
  alloc.pSetLayouts = &r->states_set_layout;
  for (int i = 0; i < FRAMES_IN_FLIGHT; ++i)
    RVK_TRY(r, vkAllocateDescriptorSets(r->device, &alloc,
                                        &r->frames[i].states_set));
  render_status st = RENDER_OK;
  for (int i = 0; i < RVK_TEX_COUNT && st == RENDER_OK; ++i) {
    int glyphs = i == RVK_TEX_GLYPHS;
    r->tex[i].format = glyphs ? VK_FORMAT_R8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
    r->tex[i].bpp = glyphs ? 1 : 4;
    st = create_sampler(r, glyphs ? VK_FILTER_NEAREST : VK_FILTER_LINEAR,
                        &r->tex[i].sampler);
    if (st == RENDER_OK)
      st = create_image(r, i, 1, 1); /* empty until the first update */
  }
  return st;
}

void rvk_atlas_destroy(render *r) {
  for (int i = 0; i < RVK_TEX_COUNT; ++i) {
    destroy_image(r, i);
    vkDestroySampler(r->device, r->tex[i].sampler, NULL);
    r->tex[i].sampler = VK_NULL_HANDLE;
    ui_mem_free(r->tex[i].mirror);
    r->tex[i].mirror = NULL;
  }
  vkDestroyDescriptorPool(r->device, r->atlas_pool, NULL); /* frees the sets */
  vkDestroyDescriptorSetLayout(r->device, r->states_set_layout, NULL);
  vkDestroyDescriptorSetLayout(r->device, r->atlas_set_layout, NULL);
}

static render_status update(render *r, int which, const uint8_t *pixels,
                            uint32_t width, uint32_t height, uint32_t y0,
                            uint32_t y1) {
  if (r == NULL || pixels == NULL || width == 0 || height == 0 ||
      width > 16384 || height > 16384 || y0 > y1 || y1 > height)
    return RENDER_ERR_INVALID_ARG;
  if (r->in_frame)
    return RENDER_ERR_STATE;
  rvk_texture *t = &r->tex[which];
  if (width != t->w || height != t->h) {
    /* A new size: every frame using the old image must be done. */
    RVK_TRY(r, vkDeviceWaitIdle(r->device));
    destroy_image(r, which);
    t->w = t->h = 0; /* if this fails, the next update tries again */
    render_status st = create_image(r, which, width, height);
    if (st != RENDER_OK)
      return st;
    y0 = 0;
    y1 = height;
  }
  if (y0 == y1)
    return RENDER_OK;
  size_t row = (size_t)width * t->bpp;
  memcpy(t->mirror + (size_t)y0 * row, pixels + (size_t)y0 * row,
         (size_t)(y1 - y0) * row);
  if (t->y0 == t->y1) {
    t->y0 = y0;
    t->y1 = y1;
  } else {
    if (y0 < t->y0)
      t->y0 = y0;
    if (y1 > t->y1)
      t->y1 = y1;
  }
  return RENDER_OK;
}

render_status render_update_atlas(render *r, const uint8_t *pixels,
                                  uint32_t width, uint32_t height,
                                  uint32_t y0, uint32_t y1) {
  return update(r, RVK_TEX_GLYPHS, pixels, width, height, y0, y1);
}

render_status render_update_image_atlas(render *r, const uint8_t *rgba,
                                        uint32_t width, uint32_t height,
                                        uint32_t y0, uint32_t y1) {
  return update(r, RVK_TEX_IMAGES, rgba, width, height, y0, y1);
}

render_status render_update_texture(render *r, int texture,
                                    const uint8_t *rgba, uint32_t width,
                                    uint32_t height) {
  if (texture < 1 || texture > DL_TEXTURES)
    return RENDER_ERR_INVALID_ARG;
  return update(r, RVK_TEX_OWN + texture - 1, rgba, width, height, 0, height);
}

/* Records the copy of one texture's dirty rows. */
static render_status record(render *r, frame_slot *f, int which) {
  rvk_texture *t = &r->tex[which];
  uint32_t y0 = t->y0, y1 = t->y1;
  size_t row = (size_t)t->w * t->bpp;
  VkDeviceSize bytes = (VkDeviceSize)(y1 - y0) * row;
  vk_buffer *staging = &f->atlas_staging[which];
  if (staging->size < bytes) {
    VkDeviceSize size = staging->size ? staging->size : 4096;
    while (size < bytes)
      size *= 2;
    rvk_buffer_destroy(r, staging);
    render_status st = rvk_buffer_create(
        r, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging);
    if (st != RENDER_OK)
      return st;
  }
  memcpy(staging->mapped, t->mirror + (size_t)y0 * row, (size_t)bytes);
  /* A partial update keeps the other rows, so it must not start from
   * UNDEFINED; the first upload of a new image covers every row. */
  rvk_image_barrier(
      f->upload_cmd, t->image, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
      VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COPY_BIT,
      VK_ACCESS_2_TRANSFER_WRITE_BIT,
      t->initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                     : VK_IMAGE_LAYOUT_UNDEFINED,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy region = {
      .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .imageOffset = {0, (int32_t)y0, 0},
      .imageExtent = {t->w, y1 - y0, 1},
  };
  vkCmdCopyBufferToImage(f->upload_cmd, staging->buffer, t->image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  rvk_image_barrier(f->upload_cmd, t->image, VK_PIPELINE_STAGE_2_COPY_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  return RENDER_OK;
}

render_status rvk_atlas_upload(render *r, frame_slot *f) {
  int dirty[RVK_TEX_COUNT], any = 0;
  for (int i = 0; i < RVK_TEX_COUNT; ++i)
    any |= dirty[i] = r->tex[i].y0 != r->tex[i].y1;
  if (!any)
    return RENDER_OK;
  /* This slot's previous upload must be done before its staging buffers
   * and command buffer are reused. */
  if (f->upload_submitted)
    RVK_TRY(r, vkWaitForFences(r->device, 1, &f->upload_done, VK_TRUE,
                               UINT64_MAX));
  f->upload_submitted = 0;
  RVK_TRY(r, vkResetCommandPool(r->device, f->upload_pool, 0));
  VkCommandBufferBeginInfo begin = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  RVK_TRY(r, vkBeginCommandBuffer(f->upload_cmd, &begin));
  for (int i = 0; i < RVK_TEX_COUNT; ++i)
    if (dirty[i]) {
      render_status st = record(r, f, i);
      if (st != RENDER_OK) {
        vkEndCommandBuffer(f->upload_cmd);
        return st;
      }
    }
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
  f->upload_submitted = 1;
  for (int i = 0; i < RVK_TEX_COUNT; ++i)
    if (dirty[i]) {
      r->tex[i].initialized = 1;
      r->tex[i].y0 = r->tex[i].y1 = 0;
    }
  return RENDER_OK;
}
