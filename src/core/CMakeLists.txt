# vmbla: miguel's virtual-memory-backed linear arena, pinned to a commit.
# Only vmbla.c is built (its own CMakeLists also builds a demo program).
ui_fetch_archive(vmbla
  URL https://codeload.github.com/nkonondememiguel3-droid/virtual-memory-backed-linear-arena/tar.gz/431a0a19b72486b32a225abdb3f778477ede82b8
  FILE vmbla-431a0a1.tar.gz SOURCE_SUBDIR none
  SHA256 16f320182f9cba873b235819c48c56d4f74168c34b4c1fcbcb8becab2b252144)
FetchContent_MakeAvailable(vmbla)
add_library(vmbla STATIC ${vmbla_SOURCE_DIR}/vmbla.c)
target_include_directories(vmbla SYSTEM PUBLIC ${vmbla_SOURCE_DIR}/include)
if(MSVC)
  target_compile_options(vmbla PRIVATE /W4 /WX)
endif()

# The allocator hook every other library goes through (ui_mem.h), and
# ui_arena (ui_arena.h), the bulk allocator over vmbla.
add_library(ui_core STATIC mem.c arena.c)
ui_target_defaults(ui_core)
target_include_directories(ui_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_core PUBLIC vmbla)

# Force-included into third-party C libraries (see ui_mem_redirect.h).
set(UI_MEM_REDIRECT ${CMAKE_CURRENT_SOURCE_DIR}/include/ui_mem_redirect.h
    CACHE INTERNAL "")

# Routes a third-party C target's malloc/calloc/realloc/free to ui_core.
function(ui_redirect_allocations target)
  if(MSVC)
    target_compile_options(${target} PRIVATE "/FI${UI_MEM_REDIRECT}")
  else()
    target_compile_options(${target} PRIVATE -include ${UI_MEM_REDIRECT})
  endif()
  # No link dependency (it would leak into the library's install export):
  # every user of these targets is one of ours and links ui_core.
endfunction()
