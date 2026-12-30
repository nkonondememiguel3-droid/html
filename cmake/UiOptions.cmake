# Project-wide build options and per-target defaults.
#
# Every first-party target calls ui_target_defaults(<target>) so it builds as
# C11 with high warning levels. Third-party code (lexbor, ...) does not, so
# their warnings never break our build.

option(UI_BUILD_TESTS          "Build the unit and integration tests" ON)
option(UI_BUILD_EXAMPLES       "Build the examples under examples/" ON)
option(UI_WARNINGS_AS_ERRORS   "Treat warnings in first-party code as errors" ON)
option(UI_ENABLE_ASAN          "Build everything with AddressSanitizer" OFF)
option(UI_VULKAN_VALIDATION    "Enable Vulkan validation layers (debug builds)" ON)

# Static libraries end up in the shared htmlui library too.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(UI_ENABLE_ASAN)
  if(MSVC)
    # /RTC* and incremental linking are incompatible with MSVC's ASan.
    foreach(flag_var CMAKE_C_FLAGS_DEBUG CMAKE_CXX_FLAGS_DEBUG)
      string(REGEX REPLACE "/RTC[1csu]+" "" ${flag_var} "${${flag_var}}")
    endforeach()
    add_compile_options(/fsanitize=address /Zi)
    add_link_options(/INCREMENTAL:NO /DEBUG)
    # The ASan runtime DLL lives next to cl.exe; copy it beside our binaries.
    get_filename_component(UI_MSVC_BIN_DIR "${CMAKE_C_COMPILER}" DIRECTORY)
    set(UI_ASAN_RUNTIME "${UI_MSVC_BIN_DIR}/clang_rt.asan_dynamic-x86_64.dll")
    if(NOT EXISTS "${UI_ASAN_RUNTIME}")
      message(FATAL_ERROR "ASan runtime not found at ${UI_ASAN_RUNTIME}")
    endif()
  else()
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
  endif()
endif()

# ui_target_defaults(<target> [NO_CORE]): NO_CORE leaves out ui_core (for
# code that must not carry its own copy, like a DLL's tests).
function(ui_target_defaults target)
  cmake_parse_arguments(D "NO_CORE" "" "" ${ARGN})
  set_target_properties(${target} PROPERTIES
    C_STANDARD 23
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8
      /we4013   # undefined function assumed extern returning int
      /we4047)  # differing levels of indirection
    target_compile_definitions(${target} PRIVATE
      _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
    if(UI_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic
      -Wshadow -Wconversion -Wno-sign-conversion
      -Wno-missing-field-initializers # {first} zeroes the rest, on purpose
      # long paths are cut on purpose, and then not found
      $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>)
    # C11 alone hides POSIX (ui_os.h, inotify, eventfd)
    target_compile_definitions(${target} PRIVATE _GNU_SOURCE)
    # if(UI_WARNINGS_AS_ERRORS)
    #   target_compile_options(${target} PRIVATE -Werror)
    # endif()
  endif()
  # Every library allocates through ui_core (ui_mem.h).
  get_target_property(type ${target} TYPE)
  # A DLL keeps it private: its users call the DLL's copy (ui_mem_free),
  # never a static one of their own.
  if(D_NO_CORE)
  elseif(type STREQUAL "SHARED_LIBRARY")
    target_link_libraries(${target} PRIVATE ui_core)
  elseif(NOT target STREQUAL "ui_core" AND NOT type STREQUAL "EXECUTABLE")
    target_link_libraries(${target} PUBLIC ui_core)
  endif()
endfunction()

# For executables: copy runtime DLLs (ASan) next to the binary so tests and
# examples start without PATH tweaks.
function(ui_executable_runtime target)
  if(UI_ENABLE_ASAN AND MSVC)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${UI_ASAN_RUNTIME}" "$<TARGET_FILE_DIR:${target}>")
  endif()
endfunction()
