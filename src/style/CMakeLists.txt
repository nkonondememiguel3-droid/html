# CSS parsing, selector matching and the cascade. Depends only on the DOM.
add_library(ui_style STATIC
  css_tokenizer.c
  css_calc.c
  css_vars.c
  css_media.c
  css_grid.c
  css_effects.c
  css_props.c
  css_selector.c
  css_sheet.c
  style.c
  style_ua.c)
ui_target_defaults(ui_style)
if(NOT MSVC) # the built-in stylesheet is one long string
  set_source_files_properties(style_ua.c PROPERTIES
    COMPILE_OPTIONS -Wno-overlength-strings)
endif()
target_include_directories(ui_style PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_style PUBLIC ui_dom PRIVATE ui_dom_internal)

# Internal headers for unit tests.
add_library(ui_style_internal INTERFACE)
target_include_directories(ui_style_internal INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
