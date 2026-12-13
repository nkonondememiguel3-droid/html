include(FetchContent)

# lexbor, pinned to a release. Static library only, no examples or tests.
set(LEXBOR_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_UTILS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  lexbor
  GIT_REPOSITORY https://github.com/lexbor/lexbor.git
  GIT_TAG        v3.0.1
  GIT_SHALLOW    TRUE
  # Out-of-memory fixes found by tests/core/mem_test.c: failed document,
  # parser, tokenizer and tree setups crashed or leaked.
  PATCH_COMMAND ${CMAKE_COMMAND}
    -DPATCH=${PROJECT_SOURCE_DIR}/cmake/patches/lexbor-3.0.1-oom.patch
    -P ${PROJECT_SOURCE_DIR}/cmake/ApplyPatch.cmake
  SYSTEM)
FetchContent_MakeAvailable(lexbor)

# lexbor's sources contain non-ASCII literals (U+FFFD); without /utf-8 MSVC
# reads them in the ANSI code page and silently turns them into '?'.
if(MSVC)
  target_compile_options(lexbor_static PRIVATE /utf-8)
endif()
ui_redirect_allocations(lexbor_static)

# The document tree. lexbor is private: nothing in include/ exposes it.
add_library(ui_dom STATIC dom.c strmap.c)
ui_target_defaults(ui_dom)
target_include_directories(ui_dom PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_dom PRIVATE lexbor_static)

# Internal headers (strmap.h) for unit tests.
add_library(ui_dom_internal INTERFACE)
target_include_directories(ui_dom_internal INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
