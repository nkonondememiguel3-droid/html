# Concurrency: thread pool, wait groups, mutexes, channels, select.
add_library(ui_conc STATIC conc.c)
ui_target_defaults(ui_conc)
target_include_directories(ui_conc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
