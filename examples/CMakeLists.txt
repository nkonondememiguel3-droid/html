# Every folder under examples/ that has a main.c, or an app.c (written with
# html.h), becomes the target example_<folder>. A folder may provide its own CMakeLists.txt instead.
# Folders without either are skipped. scripts/run-example.ps1 (.sh on Linux)
# builds and launches them by name.

file(GLOB example_dirs LIST_DIRECTORIES true RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
     ${CMAKE_CURRENT_SOURCE_DIR}/*)
foreach(name IN LISTS example_dirs)
  set(dir ${CMAKE_CURRENT_SOURCE_DIR}/${name})
  if(NOT IS_DIRECTORY ${dir})
    continue()
  endif()
  if(EXISTS ${dir}/CMakeLists.txt)
    add_subdirectory(${name})
  elseif(EXISTS ${dir}/app.c)
    html_add_app(example_${name} ${dir}/app.c)
    set_target_properties(example_${name} PROPERTIES
      OUTPUT_NAME ${name}
      VS_DEBUGGER_WORKING_DIRECTORY ${dir})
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

# cmake --install <build> --component player --prefix <folder> puts the media
# player there, ready to run: the program with its page, icons and files.
if(TARGET example_media_player)
  install(TARGETS example_media_player RUNTIME DESTINATION .
          COMPONENT player EXCLUDE_FROM_ALL)
  install(DIRECTORY media_player/icons media_player/media DESTINATION .
          COMPONENT player EXCLUDE_FROM_ALL)
  install(FILES media_player/index.html media_player/app.css DESTINATION .
          COMPONENT player EXCLUDE_FROM_ALL)
endif()
