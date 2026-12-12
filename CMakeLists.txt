cmake_minimum_required(VERSION 3.28)

project(html LANGUAGES C)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(UiOptions)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Vulkan REQUIRED COMPONENTS glslc)

# HTML/CSS parsing (lexbor wrapped)
add_subdirectory(parser)
# Window, input and the Vulkan surface hook
add_subdirectory(src/platform)
# Drawing commands shared by layout and the renderer
add_subdirectory(src/display_list)
# Vulkan renderer (no Vulkan types in its public header)
add_subdirectory(src/render)

# Command-line demo of the parser.
add_executable(${PROJECT_NAME} main.c)
ui_target_defaults(${PROJECT_NAME})
ui_executable_runtime(${PROJECT_NAME})
target_link_libraries(${PROJECT_NAME} PRIVATE hcparser)

if(UI_BUILD_EXAMPLES)
  add_subdirectory(examples)
endif()

if(UI_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
