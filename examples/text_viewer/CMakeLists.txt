# text_viewer: the layout_viewer program over pages in several scripts
# (Latin, Arabic, Hebrew, mixed bidi, CJK). Same code, its own pages.
add_executable(example_text_viewer ../layout_viewer/main.c)
ui_target_defaults(example_text_viewer)
ui_executable_runtime(example_text_viewer)
target_compile_definitions(example_text_viewer PRIVATE
  VIEWER_NAME="text_viewer")
target_link_libraries(example_text_viewer PRIVATE
  ui_platform ui_render ui_dom ui_style ui_layout ui_conc ui_text_layout)
# Next to the other examples, where the run-example scripts look. (With a
# single-configuration generator that name is this folder of the build tree.)
get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(multi)
  set(out ${PROJECT_BINARY_DIR}/examples)
else()
  set(out ${CMAKE_CURRENT_BINARY_DIR})
endif()
set_target_properties(example_text_viewer PROPERTIES
  OUTPUT_NAME text_viewer
  RUNTIME_OUTPUT_DIRECTORY ${out}
  VS_DEBUGGER_WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
