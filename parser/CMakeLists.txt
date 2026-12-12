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
  SYSTEM)
FetchContent_MakeAvailable(lexbor)

add_library(hcparser STATIC html_parser.c)
ui_target_defaults(hcparser)
target_include_directories(hcparser PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# lexbor is private: nothing in include/ exposes it.
target_link_libraries(hcparser PRIVATE lexbor_static)

# lexbor's sources contain non-ASCII literals (U+FFFD); without /utf-8 MSVC
# reads them in the ANSI code page and silently turns them into '?'.
if(MSVC)
  target_compile_options(lexbor_static PRIVATE /utf-8)
endif()
