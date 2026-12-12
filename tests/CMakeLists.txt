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

ui_add_test(html_parser_test
  SOURCES parsers/html_parser_test.c
  LIBS hcparser
  LABELS unit)

if(UI_ENABLE_ASAN)
  # Must fail: guards against a build where ASan is silently not applied.
  ui_add_test(asan_canary SOURCES support/asan_canary.c LABELS sanitizer)
  set_tests_properties(asan_canary PROPERTIES WILL_FAIL TRUE)
endif()
