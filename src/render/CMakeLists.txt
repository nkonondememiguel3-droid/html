# --- shaders: GLSL -> SPIR-V -> C initializer, embedded in the library ----
set(UI_SHADER_OUT ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${UI_SHADER_OUT})
set(UI_SHADER_INCS)
foreach(shader rect.vert rect.frag)
  string(REPLACE "." "_" stem ${shader})
  set(out ${UI_SHADER_OUT}/${stem}.inc)
  add_custom_command(
    OUTPUT ${out}
    COMMAND Vulkan::glslc --target-env=vulkan1.3 -O -Werror -mfmt=c
            -o ${out} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}
    COMMENT "glslc ${shader}"
    VERBATIM)
  list(APPEND UI_SHADER_INCS ${out})
endforeach()

add_library(ui_render STATIC
  vk/render_vk.c
  vk/vk_choose.c
  vk/vk_target.c
  vk/vk_draw.c
  vk/vk_atlas.c
  ${UI_SHADER_INCS})
ui_target_defaults(ui_render)
target_include_directories(ui_render
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vk ${UI_SHADER_OUT})
target_link_libraries(ui_render
  PUBLIC ui_display_list
  PRIVATE Vulkan::Vulkan)

# Internal choice logic, linked by its unit test.
add_library(ui_render_internal INTERFACE)
target_include_directories(ui_render_internal INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/vk)
target_link_libraries(ui_render_internal INTERFACE Vulkan::Vulkan)
