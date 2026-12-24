# html.h: an application is a page, its data and its actions. This library
# ties them together (bind.h) and runs them (html_run.h).
add_library(ui_html STATIC bind.c bind_names.c html_api.c html_run.c)
ui_target_defaults(ui_html)
target_include_directories(ui_html PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(ui_html PRIVATE
  ${PROJECT_SOURCE_DIR}/src/ui ${PROJECT_SOURCE_DIR}/src/page)
target_link_libraries(ui_html PUBLIC ui_app)

# html_add_app(<target> <file.c>...): an application of those files, with the
# library inside. Its page is index.html beside the program or in the current
# folder. (htmlui, below, needs no CMake: it runs and builds a folder.)
set(UI_HTML_MAIN ${CMAKE_CURRENT_SOURCE_DIR}/html_main.c CACHE INTERNAL "")
function(html_add_app target)
  add_executable(${target} ${ARGN} ${UI_HTML_MAIN})
  ui_target_defaults(${target})
  ui_executable_runtime(${target})
  target_link_libraries(${target} PRIVATE ui_html)
  if(MSVC)
    target_compile_options(${target} PRIVATE /Zc:preprocessor)
  endif()
endfunction()

# htmlui: `htmlui dev` runs a folder's page and C code and reloads them,
# `htmlui build` makes one program of them. It carries html.h for them.
set(html_h ${CMAKE_CURRENT_SOURCE_DIR}/include/html.h)
set(html_h_c ${CMAKE_CURRENT_BINARY_DIR}/html_h.c)
add_custom_command(
  OUTPUT ${html_h_c}
  COMMAND ${CMAKE_COMMAND} -DIN=${html_h} -DOUT=${html_h_c} -DNAME=k_html_h
          -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_text.cmake
  DEPENDS ${html_h} embed_text.cmake
  VERBATIM)
add_library(ui_html_tool STATIC tool_build.c tool_dev.c tool_carry.c tool_os.c
  ${html_h_c})
ui_target_defaults(ui_html_tool)
target_include_directories(ui_html_tool PRIVATE
  ${PROJECT_SOURCE_DIR}/src/ui ${PROJECT_SOURCE_DIR}/src/page)
target_link_libraries(ui_html_tool PUBLIC ui_html ${CMAKE_DL_LIBS})
# (the target htmlui is the shared library, src/embed)
add_executable(htmlui_tool tool_main.c)
ui_target_defaults(htmlui_tool)
ui_executable_runtime(htmlui_tool)
target_link_libraries(htmlui_tool PRIVATE ui_html_tool)
set_target_properties(htmlui_tool PROPERTIES
  OUTPUT_NAME htmlui
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tool)
# cmake --install <build> --config Release --component htmlui --prefix <dir>
install(TARGETS htmlui_tool RUNTIME DESTINATION bin
        COMPONENT htmlui EXCLUDE_FROM_ALL)
