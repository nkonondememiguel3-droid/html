# vmbla: miguel's virtual-memory-backed linear arena, pinned to a commit.
# Only vmbla.c is built (its own CMakeLists also builds a demo program).
ui_fetch_archive(vmbla
  URL https://codeload.github.com/nkonondememiguel3-droid/virtual-memory-backed-linear-arena/tar.gz/7d893194c0b6fb2d3c074d78cdf5c8e20bba7466
  FILE vmbla-7d89319.tar.gz SOURCE_SUBDIR none
  SHA256 3d5c9d027c47c386a119dcc7bbb765e235ccfc1a7fa7c52aca9a1854fb7ac3de)
FetchContent_MakeAvailable(vmbla)
add_library(vmbla STATIC ${vmbla_SOURCE_DIR}/vmbla.c)
target_include_directories(vmbla SYSTEM PUBLIC ${vmbla_SOURCE_DIR}/include)
if(MSVC)
  target_compile_options(vmbla PRIVATE /W4 /WX)
endif()

# The allocator hook every other library goes through (ui_mem.h),
# ui_arena (ui_arena.h), the bulk allocator over vmbla, and the operating
# system calls the rest of the library shares (ui_os.h).
add_library(ui_core STATIC mem.c arena.c os_file.c)
ui_target_defaults(ui_core)
target_include_directories(ui_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_core PUBLIC vmbla)
if(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(ui_core PUBLIC Threads::Threads m)
endif()

# Force-included into third-party C libraries (see ui_mem_redirect.h).
set(UI_MEM_REDIRECT ${CMAKE_CURRENT_SOURCE_DIR}/include/ui_mem_redirect.h
    CACHE INTERNAL "")

# Routes a third-party C target's malloc/calloc/realloc/free to ui_core.
function(ui_redirect_allocations target)
  if(MSVC)
    target_compile_options(${target} PRIVATE "/FI${UI_MEM_REDIRECT}")
  else()
    # This header comes before a source's own feature macros, too late then
    # to have any effect: ask for everything here.
    target_compile_options(${target} PRIVATE -include ${UI_MEM_REDIRECT})
    target_compile_definitions(${target} PRIVATE _GNU_SOURCE)
  endif()
  # Linkers that read archives in order need ui_core after the target. Only
  # within this build: it must not leak into the library's install export.
  # (The property directly: some of them use the keyword-less signature.)
  set_property(TARGET ${target} APPEND PROPERTY INTERFACE_LINK_LIBRARIES
               $<BUILD_LOCAL_INTERFACE:ui_core>)
endfunction()
