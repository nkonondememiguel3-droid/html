# Interactive pages: DOM events from platform input, hover/active/focus,
# scrolling (ui.h).
add_library(ui_ui STATIC ui.c ui_forms.c ui_pick.c ui_popup.c
                         textedit.c)
ui_target_defaults(ui_ui)
target_include_directories(ui_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(ui_ui PRIVATE ${PROJECT_SOURCE_DIR}/src/layout)
target_link_libraries(ui_ui PUBLIC ui_page ui_platform ui_display_list)

# A ui in a window (or offscreen): renderer, real text, hot reload.
add_library(ui_app STATIC ui_app.c ui_images.c ui_media.c)
ui_target_defaults(ui_app)
target_link_libraries(ui_app PUBLIC ui_ui ui_render ui_text_layout ui_watch
                                    ui_conc ui_image)
target_link_libraries(ui_app PRIVATE ui_media)
