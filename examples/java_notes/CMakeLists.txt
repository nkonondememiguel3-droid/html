# java_notes: htmlui.dll driven from Java (FFM, JDK 22+). Nothing to
# compile in C: the target builds the DLL; scripts/run-example.ps1 runs
# Main.java with a JDK 22+ (source launcher, no javac step).
add_custom_target(example_java_notes DEPENDS htmlui)

include(${PROJECT_SOURCE_DIR}/cmake/UiFindJdk.cmake)
ui_find_jdk(22 UI_JAVA)
# The self-test, when a JDK 22+ is installed. Not under ASan: a JVM cannot
# load an ASan-instrumented DLL after starting.
if(UI_JAVA AND NOT UI_ENABLE_ASAN)
  add_test(NAME java_notes_selftest
    COMMAND ${UI_JAVA} --enable-native-access=ALL-UNNAMED
            -Dhtmlui.dll=$<TARGET_FILE:htmlui> Main.java --selftest
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(java_notes_selftest PROPERTIES
    TIMEOUT 120 LABELS "example;java")
else()
  message(STATUS "java_notes: no JDK 22+ found, its self-test is skipped")
endif()
