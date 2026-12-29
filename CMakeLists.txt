cmake_minimum_required(VERSION 3.28)

# project(html LANGUAGES C CXX) # C++ only for HarfBuzz
project(html LANGUAGES C)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(UiOptions)
include(UiFetch)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Vulkan REQUIRED COMPONENTS glslc)

# The allocator hook (ui_mem.h) every library goes through
add_subdirectory(src/core)

# Document tree (lexbor wrapped, never exposed)
add_subdirectory(src/dom)

# CSS parsing, selectors and the cascade
# add_subdirectory(src/style)
# add_subdirectory(src/text)
# add_subdirectory(src/layout)
# add_subdirectory(src/conc)
# add_subdirectory(src/text_layout)
# add_subdirectory(src/watch)
# add_subdirectory(src/page)
# add_subdirectory(src/image)

# Audio and video playback
# add_subdirectory(src/media)

# Window, input and the Vulkan surface hook
# add_subdirectory(src/platform)

# Drawing commands shared by layout and the renderer
# add_subdirectory(src/display_list)

# Vulkan renderer (no Vulkan types in its public header)
# add_subdirectory(src/render)
# add_subdirectory(src/ui)

# Applications written with html.h: page, state, actions
# add_subdirectory(src/app)

# htmlui.dll / libhtmlui.so: the library behind one frozen C ABI, for embedding
# add_subdirectory(src/embed)

# Command-line tool: parse an HTML file and print it back.
add_executable(${PROJECT_NAME} main.c)
# ui_target_defaults(${PROJECT_NAME})
# ui_executable_runtime(${PROJECT_NAME})
target_link_libraries(${PROJECT_NAME} PRIVATE ui_dom)

# if(UI_BUILD_TESTS)
#   enable_testing()
# endif()

# if(UI_BUILD_TESTS)
#   add_subdirectory(tests)
# endif()

# if(UI_BUILD_EXAMPLES)
#   add_subdirectory(examples)
# endif()

