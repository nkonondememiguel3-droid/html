set(FETCHCONTENT_BASE_DIR "${CMAKE_SOURCE_DIR}/.deps" CACHE PATH "" FORCE)

include(FetchContent)
FetchContent_Declare(
  vmbla
  GIT_REPOSITORY "https://github.com/nkonondememiguel3-droid/virtual-memory-backed-linear-arena.git"
  GIT_TAG ac6929ba75076bb929b2baceb2179517d65fb684
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(vmbla)

add_library(ui_core STATIC mem.c arena.c os_file.c)
set_target_properties(ui_core PROPERTIES
  C_STANDARD 23
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF
)

if(MSVC)
  # TODO: support windows.
else()
  target_compile_options(ui_core PRIVATE
    -Wall -Wextra -Wpedantic
    -Wshadow -Wconversion -Wno-sign-conversion
    -Wno-missing-field-initializers
    $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>)
  target_compile_definitions(ui_core PRIVATE _GNU_SOURCE)
endif()

target_include_directories(ui_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_core PUBLIC vmbla)

if(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(ui_core PUBLIC Threads::Threads m)
endif()

# Force-included into third-party C libraries (see ui_mem_redirect.h).
set(UI_MEM_REDIRECT
  ${CMAKE_CURRENT_SOURCE_DIR}/include/ui_mem_redirect.h
  CACHE INTERNAL ""
)

# Routes a third-party C target's malloc/calloc/realloc/free to ui_core.
function(ui_redirect_allocations target)
  if(MSVC)
    target_compile_options(${target} PRIVATE "/FI${UI_MEM_REDIRECT}")
  else()
    target_compile_options(${target} PRIVATE -include ${UI_MEM_REDIRECT})
    target_compile_definitions(${target} PRIVATE _GNU_SOURCE)
  endif()

  set_property(TARGET ${target}
    APPEND PROPERTY
    INTERFACE_LINK_LIBRARIES $<BUILD_LOCAL_INTERFACE:ui_core>
  )
endfunction()

