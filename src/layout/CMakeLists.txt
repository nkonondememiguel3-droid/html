# Layout: box tree, block/inline/flex layout, paint order, hit testing.
add_library(ui_layout STATIC layout.c)
ui_target_defaults(ui_layout)
target_include_directories(ui_layout PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_layout PUBLIC ui_style ui_display_list)
