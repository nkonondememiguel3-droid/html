add_library(ui_platform STATIC plat_util.c)
ui_target_defaults(ui_platform)
target_include_directories(ui_platform
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(WIN32)
  target_sources(ui_platform PRIVATE win32/plat_win32.c win32/plat_win32_vk.c)
  target_compile_definitions(ui_platform PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_link_libraries(ui_platform PRIVATE user32 Vulkan::Vulkan)
else()
  message(FATAL_ERROR "ui_platform: only the Win32 backend exists for v1")
endif()

# Internal helpers, linked by the platform tests.
add_library(ui_platform_internal INTERFACE)
target_include_directories(ui_platform_internal INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
