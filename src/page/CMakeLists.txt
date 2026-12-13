# A page: HTML + linked stylesheets, styled and laid out, hot-reloadable.
add_library(ui_page STATIC page.c)
ui_target_defaults(ui_page)
target_include_directories(ui_page PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_page PUBLIC ui_dom ui_style ui_layout)
