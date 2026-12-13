# Every folder under examples/ that has a main.c becomes the target
# example_<folder>. A folder may provide its own CMakeLists.txt instead.
# Folders without either (e.g. hello_world, which is only HTML for now) are
# skipped. scripts/run-example.ps1 builds and launches them by name.

file(GLOB example_dirs LIST_DIRECTORIES true RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
     ${CMAKE_CURRENT_SOURCE_DIR}/*)
foreach(name IN LISTS example_dirs)
  set(dir ${CMAKE_CURRENT_SOURCE_DIR}/${name})
  if(NOT IS_DIRECTORY ${dir})
    continue()
  endif()
  if(EXISTS ${dir}/CMakeLists.txt)
    add_subdirectory(${name})
  elseif(EXISTS ${dir}/main.c)
    set(target example_${name})
    add_executable(${target} ${dir}/main.c)
    ui_target_defaults(${target})
    ui_executable_runtime(${target})
    target_link_libraries(${target} PRIVATE ui_platform ui_render ui_dom ui_style ui_layout ui_conc ui_text_layout ui_page ui_watch ui_ui ui_app)
    set_target_properties(${target} PROPERTIES
      OUTPUT_NAME ${name}
      VS_DEBUGGER_WORKING_DIRECTORY ${dir})
  endif()
endforeach()
