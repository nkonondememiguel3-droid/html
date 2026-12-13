# The allocator hook every other library goes through (ui_mem.h).
add_library(ui_core STATIC mem.c)
ui_target_defaults(ui_core)
target_include_directories(ui_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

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
