# Text in layout: measurer callbacks, glyph preparation and run painting.
add_library(ui_text_layout STATIC text_layout.c)
ui_target_defaults(ui_text_layout)
target_include_directories(ui_text_layout
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_text_layout PUBLIC ui_text ui_layout)
