# htmlui.dll (libhtmlui.so): the whole library behind one frozen C ABI
# (htmlui.h), for applications and language bindings (Java FFM, Python
# ctypes, C#...).
# htmlui.def lists the exports; tests/embed/abi_test.c checks it covers
# every public function and that struct layouts and enum values hold.
add_library(htmlui SHARED htmlui.c)
if(WIN32)
  target_sources(htmlui PRIVATE htmlui.def)
else()
  # The same list as a linker version script: anything else stays inside.
  set(def ${CMAKE_CURRENT_SOURCE_DIR}/htmlui.def)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${def})
  file(STRINGS ${def} exports REGEX "^  [a-z]")
  list(TRANSFORM exports STRIP)
  list(JOIN exports "; " exports)
  file(CONFIGURE OUTPUT htmlui.map CONTENT "{ global: @exports@; local: *; };\n"
       @ONLY)
  target_link_options(htmlui PRIVATE
    "LINKER:--version-script=${CMAKE_CURRENT_BINARY_DIR}/htmlui.map")
endif()
ui_target_defaults(htmlui)
target_include_directories(htmlui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# Consumers get the public headers only, never the static libraries.
target_link_libraries(htmlui PRIVATE ui_app)
target_include_directories(htmlui INTERFACE
  $<TARGET_PROPERTY:ui_app,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(htmlui PROPERTIES
  OUTPUT_NAME htmlui
  VERSION 1.0
  SOVERSION 1
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
  ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
