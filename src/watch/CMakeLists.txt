# Folder watcher for hot reload (ReadDirectoryChangesW on its own thread).
add_library(ui_watch STATIC watch.c)
ui_target_defaults(ui_watch)
target_include_directories(ui_watch PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
