cmake_minimum_required(VERSION 3.28)

project(html LANGUAGES C)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(UiOptions)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# HTML/CSS parsing (lexbor wrapped)
add_subdirectory(parser)

# Command-line demo of the parser.
add_executable(${PROJECT_NAME} main.c)
ui_target_defaults(${PROJECT_NAME})
ui_executable_runtime(${PROJECT_NAME})
target_link_libraries(${PROJECT_NAME} PRIVATE hcparser)

if(UI_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
