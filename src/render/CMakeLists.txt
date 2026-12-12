add_library(ui_render STATIC vk/render_vk.c vk/vk_choose.c)
ui_target_defaults(ui_render)
target_include_directories(ui_render
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vk)
target_link_libraries(ui_render PRIVATE Vulkan::Vulkan)

# Internal choice logic, linked by its unit test.
add_library(ui_render_internal INTERFACE)
target_include_directories(ui_render_internal INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/vk)
target_link_libraries(ui_render_internal INTERFACE Vulkan::Vulkan)
