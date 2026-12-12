# Display list: drawing commands and their GPU-ready encoding. Pure C, no
# Vulkan or OS dependency.
add_library(ui_display_list STATIC display_list.c dl_encode.c)
ui_target_defaults(ui_display_list)
target_include_directories(ui_display_list PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
