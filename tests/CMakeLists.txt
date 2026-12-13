add_library(ut STATIC support/ut.c)
ui_target_defaults(ut)
target_include_directories(ut PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/support)

# ui_add_test(<name> SOURCES <files...> LIBS <targets...> [LABELS <labels...>])
function(ui_add_test name)
  cmake_parse_arguments(T "" "" "SOURCES;LIBS;LABELS" ${ARGN})
  add_executable(${name} ${T_SOURCES})
  ui_target_defaults(${name})
  ui_executable_runtime(${name})
  target_link_libraries(${name} PRIVATE ut ${T_LIBS})
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 120 LABELS "${T_LABELS}")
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

ui_add_test(plat_window_test
  SOURCES platform/plat_window_test.c
  LIBS ui_platform
  LABELS integration)
target_compile_definitions(plat_window_test PRIVATE _WIN32_WINNT=0x0A00)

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

ui_add_test(image_test
  SOURCES image/image_test.c
  LIBS ui_image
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
  LIBS ui_app
  LABELS integration gpu)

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

ui_add_test(text_layout_test
  SOURCES text_layout/text_layout_test.c
  LIBS ui_text_layout
  LABELS unit)
target_compile_definitions(text_layout_test PRIVATE
  UI_TEST_FONT_DIR="${UI_TEST_FONT_DIR}")
