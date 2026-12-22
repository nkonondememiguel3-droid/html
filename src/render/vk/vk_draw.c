/* The rounded-box pipeline and instance upload. One pipeline, one instanced
 * draw per frame: clipping is resolved per instance by the encoder. */
#include "render_vk_internal.h"

#include <stddef.h>
#include <string.h>

static const uint32_t rect_vert_spv[] =
#include "rect_vert.inc"
    ;
static const uint32_t rect_frag_spv[] =
#include "rect_frag.inc"
    ;

typedef struct push_constants {
  float viewport[2];
} push_constants;

static render_status create_module(render *r, const uint32_t *code,
                                   size_t size, VkShaderModule *out) {
  VkShaderModuleCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = size,
      .pCode = code,
  };
  RVK_TRY(r, vkCreateShaderModule(r->device, &info, NULL, out));
  return RENDER_OK;
}

static render_status create_pipeline(render *r) {
  if (r->pipeline_layout == VK_NULL_HANDLE) {
    VkPushConstantRange range = {VK_SHADER_STAGE_VERTEX_BIT, 0,
                                 sizeof(push_constants)};
    VkDescriptorSetLayout sets[2] = {r->atlas_set_layout,
                                     r->states_set_layout};
    VkPipelineLayoutCreateInfo layout = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 2,
        .pSetLayouts = sets,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range,
    };
    RVK_TRY(r, vkCreatePipelineLayout(r->device, &layout, NULL,
                                      &r->pipeline_layout));
  }

  VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE;
  render_status st =
      create_module(r, rect_vert_spv, sizeof rect_vert_spv, &vert);
  if (st == RENDER_OK)
    st = create_module(r, rect_frag_spv, sizeof rect_frag_spv, &frag);
  if (st != RENDER_OK) {
    vkDestroyShaderModule(r->device, vert, NULL);
    return st;
  }

  VkPipelineShaderStageCreateInfo stages[2] = {
      {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
       .stage = VK_SHADER_STAGE_VERTEX_BIT,
       .module = vert,
       .pName = "main"},
      {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
       .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
       .module = frag,
       .pName = "main"},
  };
  VkVertexInputBindingDescription binding = {0, sizeof(dl_instance),
                                             VK_VERTEX_INPUT_RATE_INSTANCE};
  VkVertexInputAttributeDescription attrs[7] = {
      {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(dl_instance, rect)},
      {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(dl_instance, radii)},
      {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(dl_instance, radii_y)},
      {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(dl_instance, widths)},
      {4, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(dl_instance, color)},
      {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(dl_instance, uv)},
      {6, 0, VK_FORMAT_R32_UINT, offsetof(dl_instance, state)},
  };
  VkPipelineVertexInputStateCreateInfo vertex_input = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
      .vertexBindingDescriptionCount = 1,
      .pVertexBindingDescriptions = &binding,
      .vertexAttributeDescriptionCount = 7,
      .pVertexAttributeDescriptions = attrs,
  };
  VkPipelineInputAssemblyStateCreateInfo assembly = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
      .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
  };
  VkPipelineViewportStateCreateInfo viewport = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
      .viewportCount = 1,
      .scissorCount = 1,
  };
  VkPipelineRasterizationStateCreateInfo raster = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
      .polygonMode = VK_POLYGON_MODE_FILL,
      .cullMode = VK_CULL_MODE_NONE,
      .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
      .lineWidth = 1.0f,
  };
  VkPipelineMultisampleStateCreateInfo multisample = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
  };
  VkPipelineColorBlendAttachmentState blend_attachment = {
      .blendEnable = VK_TRUE,
      .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
      .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
      .colorBlendOp = VK_BLEND_OP_ADD,
      .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
      .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
      .alphaBlendOp = VK_BLEND_OP_ADD,
      .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
  };
  VkPipelineColorBlendStateCreateInfo blend = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
      .attachmentCount = 1,
      .pAttachments = &blend_attachment,
  };
  VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT,
                                      VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
      .dynamicStateCount = 2,
      .pDynamicStates = dynamic_states,
  };
  VkPipelineRenderingCreateInfo rendering = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
      .colorAttachmentCount = 1,
      .pColorAttachmentFormats = &r->format,
  };
  VkGraphicsPipelineCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
      .pNext = &rendering,
      .stageCount = 2,
      .pStages = stages,
      .pVertexInputState = &vertex_input,
      .pInputAssemblyState = &assembly,
      .pViewportState = &viewport,
      .pRasterizationState = &raster,
      .pMultisampleState = &multisample,
      .pColorBlendState = &blend,
      .pDynamicState = &dynamic,
      .layout = r->pipeline_layout,
  };
  VkResult res = vkCreateGraphicsPipelines(r->device, VK_NULL_HANDLE, 1,
                                           &info, NULL, &r->pipeline);
  vkDestroyShaderModule(r->device, vert, NULL);
  vkDestroyShaderModule(r->device, frag, NULL);
  if (res != VK_SUCCESS)
    return rvk_fail(r, res, "vkCreateGraphicsPipelines");
  r->pipeline_format = r->format;
  return RENDER_OK;
}

render_status rvk_pipeline_ensure(render *r) {
  if (r->pipeline != VK_NULL_HANDLE && r->pipeline_format == r->format)
    return RENDER_OK;
  if (r->pipeline != VK_NULL_HANDLE) {
    /* The target format changed (rare: a monitor switch). */
    RVK_TRY(r, vkDeviceWaitIdle(r->device));
    vkDestroyPipeline(r->device, r->pipeline, NULL);
    r->pipeline = VK_NULL_HANDLE;
  }
  return create_pipeline(r);
}

void rvk_pipeline_destroy(render *r) {
  vkDestroyPipeline(r->device, r->pipeline, NULL);
  vkDestroyPipelineLayout(r->device, r->pipeline_layout, NULL);
  r->pipeline = VK_NULL_HANDLE;
  r->pipeline_layout = VK_NULL_HANDLE;
}

/* Makes room in a buffer of the slot. Its previous frame has completed (its
 * fence was waited on in render_begin_frame), so the old one can go. *grown
 * is set if it did. */
static render_status make_room(render *r, vk_buffer *b, VkDeviceSize needed,
                               VkBufferUsageFlags usage, int *grown) {
  *grown = b->size < needed;
  if (!*grown)
    return RENDER_OK;
  VkDeviceSize size = b->size ? b->size : 64 * 1024;
  while (size < needed)
    size *= 2;
  rvk_buffer_destroy(r, b);
  return rvk_buffer_create(r, size, usage, b);
}

render_status rvk_draw_pending(render *r, frame_slot *f) {
  size_t count = r->pending.count;
  r->stats.instances_drawn = count;
  if (count == 0)
    return RENDER_OK;

  VkDeviceSize bytes = (VkDeviceSize)count * sizeof(dl_instance);
  VkDeviceSize sbytes =
      (VkDeviceSize)r->pending.state_count * sizeof(dl_state);
  int grown = 0;
  render_status st = make_room(r, &f->instances, bytes,
                               VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &grown);
  if (st == RENDER_OK)
    st = make_room(r, &f->states, sbytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                   &grown);
  if (st != RENDER_OK)
    return st;
  if (grown) {
    VkDescriptorBufferInfo info = {f->states.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = f->states_set,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .pBufferInfo = &info,
    };
    vkUpdateDescriptorSets(r->device, 1, &write, 0, NULL);
  }
  memcpy(f->instances.mapped, r->pending.data, (size_t)bytes);
  memcpy(f->states.mapped, r->pending.states, (size_t)sbytes);

  VkViewport vp = {0.0f, 0.0f, (float)r->extent.width,
                   (float)r->extent.height, 0.0f, 1.0f};
  VkRect2D scissor = {{0, 0}, r->extent};
  push_constants pc = {{(float)r->extent.width, (float)r->extent.height}};
  VkDeviceSize offset = 0;
  vkCmdBindPipeline(f->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->pipeline);
  vkCmdSetViewport(f->cmd, 0, 1, &vp);
  vkCmdSetScissor(f->cmd, 0, 1, &scissor);
  vkCmdPushConstants(f->cmd, r->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                     0, sizeof pc, &pc);
  VkDescriptorSet sets[2] = {r->atlas_set, f->states_set};
  vkCmdBindDescriptorSets(f->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          r->pipeline_layout, 0, 2, sets, 0, NULL);
  vkCmdBindVertexBuffers(f->cmd, 0, 1, &f->instances.buffer, &offset);
  vkCmdDraw(f->cmd, 6, (uint32_t)count, 0, 0);
  return RENDER_OK;
}
