# text_viewer: the layout_viewer program over pages in several scripts
# (Latin, Arabic, Hebrew, mixed bidi, CJK). Same code, its own pages.
add_executable(example_text_viewer ../layout_viewer/main.c)
ui_target_defaults(example_text_viewer)
ui_executable_runtime(example_text_viewer)
target_compile_definitions(example_text_viewer PRIVATE
  VIEWER_NAME="text_viewer")
target_link_libraries(example_text_viewer PRIVATE
  ui_platform ui_render ui_dom ui_style ui_layout ui_conc ui_text_layout)
set_target_properties(example_text_viewer PROPERTIES
  OUTPUT_NAME text_viewer
  # next to the other examples, where run-example.ps1 looks
  RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/examples
  VS_DEBUGGER_WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
