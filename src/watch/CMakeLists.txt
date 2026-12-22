# Folder watcher for hot reload, on its own thread: ReadDirectoryChangesW
# on Windows, inotify on Linux.
add_library(ui_watch STATIC watch.c)
if(WIN32)
  target_sources(ui_watch PRIVATE watch_win32.c)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(ui_watch PRIVATE watch_inotify.c)
else()
  message(FATAL_ERROR "ui_watch: no backend for ${CMAKE_SYSTEM_NAME}")
endif()
ui_target_defaults(ui_watch)
target_include_directories(ui_watch PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
