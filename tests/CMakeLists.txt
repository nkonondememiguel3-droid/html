add_library(ut STATIC support/ut.c)
ui_target_defaults(ut NO_CORE)
target_include_directories(ut PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/support
  ${PROJECT_SOURCE_DIR}/src/core/include) # ui_os.h
if(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(ut PUBLIC Threads::Threads)
endif()

# The Vulkan SDK's validation layer, for shells that have not run the SDK's
# setup-env.sh. (On Windows its installer registers the layer.)
get_filename_component(sdk_bin "${Vulkan_GLSLC_EXECUTABLE}" DIRECTORY)
# (Spelled as setup-env.sh does: the loader warns of layers it finds twice.)
get_filename_component(UI_VK_LAYERS
  "${sdk_bin}/../share/vulkan/explicit_layer.d" REALPATH)
if(NOT EXISTS "${UI_VK_LAYERS}/VkLayer_khronos_validation.json")
  set(UI_VK_LAYERS "")
endif()

# ui_add_test(<name> SOURCES <files...> LIBS <targets...> [LABELS <labels...>])
function(ui_add_test name)
  cmake_parse_arguments(T "" "" "SOURCES;LIBS;LABELS" ${ARGN})
  add_executable(${name} ${T_SOURCES})
  ui_target_defaults(${name})
  ui_executable_runtime(${name})
  target_link_libraries(${name} PRIVATE ut ${T_LIBS})
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 120
    SKIP_RETURN_CODE 77 LABELS "${T_LABELS}")
  if(UI_VK_LAYERS)
    set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION
      "VK_ADD_LAYER_PATH=path_list_append:${UI_VK_LAYERS}")
  endif()
endfunction()

ui_add_test(strmap_test
  SOURCES dom/strmap_test.c
  LIBS ui_dom ui_dom_internal
  LABELS unit)

ui_add_test(dom_test
  SOURCES dom/dom_test.c
  LIBS ui_dom
  LABELS unit)

ui_add_test(css_tokenizer_test
  SOURCES style/css_tokenizer_test.c
  LIBS ui_style ui_style_internal
  LABELS unit)

ui_add_test(css_props_test
  SOURCES style/css_props_test.c
  LIBS ui_style ui_style_internal
  LABELS unit)

ui_add_test(css_selector_test
  SOURCES style/css_selector_test.c
  LIBS ui_style ui_style_internal
  LABELS unit)

ui_add_test(css_sheet_test
  SOURCES style/css_sheet_test.c
  LIBS ui_style ui_style_internal
  LABELS unit)

ui_add_test(css_values_test
  SOURCES style/css_values_test.c
  LIBS ui_style
  LABELS unit)

ui_add_test(style_test
  SOURCES style/style_test.c
  LIBS ui_style
  LABELS unit)

if(UI_ENABLE_ASAN)
  # Must fail: guards against a build where ASan is silently not applied.
  ui_add_test(asan_canary SOURCES support/asan_canary.c LABELS sanitizer)
  set_tests_properties(asan_canary PROPERTIES WILL_FAIL TRUE)
endif()

ui_add_test(plat_util_test
  SOURCES platform/plat_util_test.c
  LIBS ui_platform ui_platform_internal
  LABELS unit)

if(WIN32)
  ui_add_test(plat_window_test
    SOURCES platform/plat_window_test.c platform/plat_native_win32.c
    LIBS ui_platform
    LABELS integration)
  target_compile_definitions(plat_window_test PRIVATE _WIN32_WINNT=0x0A00)
else()
  find_package(X11 REQUIRED)
  ui_add_test(plat_window_test
    SOURCES platform/plat_window_test.c platform/plat_native_x11.c
    LIBS ui_platform X11::X11
    LABELS integration)
endif()

ui_add_test(vk_choose_test
  SOURCES render/vk_choose_test.c
  LIBS ui_render ui_render_internal
  LABELS unit)

ui_add_test(render_vk_test
  SOURCES render/render_vk_test.c
  LIBS ui_render ui_platform
  LABELS integration gpu)

ui_add_test(display_list_test
  SOURCES display_list/display_list_test.c
  LIBS ui_display_list
  LABELS unit)

ui_add_test(render_draw_test
  SOURCES render/render_draw_test.c
  LIBS ui_render
  LABELS integration gpu)

ui_add_test(layout_test
  SOURCES layout/layout_test.c
  LIBS ui_layout
  LABELS unit)

ui_add_test(watch_test
  SOURCES watch/watch_test.c
  LIBS ui_watch
  LABELS integration)

ui_add_test(page_test
  SOURCES page/page_test.c
  LIBS ui_page
  LABELS unit)

# The reference encoders the image tests (and mem_test) decode.
add_library(test_encoders STATIC image/encoders.c)
ui_target_defaults(test_encoders)
target_include_directories(test_encoders PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/image)
target_link_libraries(test_encoders PUBLIC ui_png ui_jpeg webp)

ui_add_test(image_test
  SOURCES image/image_test.c
  LIBS ui_image test_encoders
  LABELS unit)

ui_add_test(ui_test
  SOURCES ui/ui_test.c
  LIBS ui_ui
  LABELS unit)

ui_add_test(ui_forms_test
  SOURCES ui/ui_forms_test.c
  LIBS ui_ui
  LABELS unit)

ui_add_test(textedit_test
  SOURCES ui/textedit_test.c
  LIBS ui_ui
  LABELS unit)
target_include_directories(textedit_test PRIVATE ${PROJECT_SOURCE_DIR}/src/ui)

ui_add_test(ui_app_test
  SOURCES ui/ui_app_test.c
  LIBS ui_app ui_media
  LABELS integration gpu)
target_compile_definitions(ui_app_test PRIVATE
  UI_TEST_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/media")

ui_add_test(conc_test
  SOURCES conc/conc_test.c
  LIBS ui_conc
  LABELS unit)

# DejaVu fonts for the text tests: fixed fonts, so results do not depend on
# what is installed. Covers Latin, Hebrew and Arabic (Sans).
ui_fetch_archive(dejavu
  URL https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/dejavu-fonts-ttf-2.37.zip
  FILE dejavu-fonts-ttf-2.37.zip
  SHA256 7576310b219e04159d35ff61dd4a4ec4cdba4f35c00e002a136f00e96a908b0a
  SOURCE_SUBDIR none)
FetchContent_MakeAvailable(dejavu)
set(UI_TEST_FONT_DIR "${dejavu_SOURCE_DIR}/ttf" CACHE INTERNAL "")

ui_add_test(text_test
  SOURCES text/text_test.c
  LIBS ui_text
  LABELS unit)
target_compile_definitions(text_test PRIVATE
  UI_TEST_FONT_DIR="${UI_TEST_FONT_DIR}")

ui_add_test(arena_test
  SOURCES core/arena_test.c
  LIBS ui_core
  LABELS unit)

ui_add_test(mem_test
  SOURCES core/mem_test.c
  LIBS ui_ui ui_text_layout ui_image test_encoders
  LABELS unit)
target_compile_definitions(mem_test PRIVATE
  UI_TEST_FONT_DIR="${UI_TEST_FONT_DIR}")

ui_add_test(text_layout_test
  SOURCES text_layout/text_layout_test.c
  LIBS ui_text_layout
  LABELS unit)
target_compile_definitions(text_layout_test PRIVATE
  UI_TEST_FONT_DIR="${UI_TEST_FONT_DIR}")

# htmlui.dll (libhtmlui.so) seen from outside: only htmlui.h and the DLL (no static
# library, so not even ut's allocator copy), next to the test.
ui_add_test(abi_test
  SOURCES embed/abi_test.c
  LIBS htmlui
  LABELS unit)
set(UI_PUBLIC_HEADERS
  ${PROJECT_SOURCE_DIR}/src/core/include/ui_mem.h
  ${PROJECT_SOURCE_DIR}/src/dom/include/dom.h
  ${PROJECT_SOURCE_DIR}/src/page/include/page.h
  ${PROJECT_SOURCE_DIR}/src/ui/include/ui.h
  ${PROJECT_SOURCE_DIR}/src/ui/include/ui_app.h
  ${PROJECT_SOURCE_DIR}/src/embed/include/htmlui.h)
string(REPLACE ";" "\\;" headers_arg "${UI_PUBLIC_HEADERS}")
target_compile_definitions(abi_test PRIVATE
  "UI_PUBLIC_HEADERS=\"${headers_arg}\"")
if(WIN32) # elsewhere the test finds the library through its rpath
  add_custom_command(TARGET abi_test POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:htmlui> $<TARGET_FILE_DIR:abi_test>)
endif()

ui_add_test(media_test
  SOURCES media/media_test.c
  LIBS ui_media
  LABELS unit)
target_compile_definitions(media_test PRIVATE
  UI_TEST_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/media")

ui_add_test(plat_files_test
  SOURCES platform/plat_files_test.c
  LIBS ui_platform
  LABELS unit)

# An application written with html.h, offscreen
ui_add_test(bind_test
  SOURCES app/bind_test.c
  LIBS ui_html
  LABELS integration gpu)
target_include_directories(bind_test PRIVATE ${PROJECT_SOURCE_DIR}/src/ui)

# htmlui dev and htmlui build
ui_add_test(tool_test
  SOURCES app/tool_test.c
  LIBS ui_html_tool
  LABELS integration gpu)
add_dependencies(tool_test htmlui_tool)
target_compile_definitions(tool_test PRIVATE
  HTMLUI="$<TARGET_FILE:htmlui_tool>")

ui_add_test(ui_elements_test
  SOURCES ui/ui_elements_test.c
  LIBS ui_ui
  LABELS unit)
