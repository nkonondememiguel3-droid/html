/*
 * ui_app_internal.h - what the runtime of applications (src/app) needs of a
 * ui_app besides ui_app.h.
 */
#ifndef UI_APP_INTERNAL_H
#define UI_APP_INTERNAL_H

#include "ui_app.h"

/* Called before every frame is laid out, and after ui_app__wake: to bring
 * the document up to date. */
void ui_app__set_turn(ui_app *app, void (*turn)(void *userdata),
                      void *userdata);
/* Files of the page's folder have been saved: called with each path, before
 * the page itself looks at it. */
void ui_app__set_saved(ui_app *app, void (*saved)(const char *path,
                                                  void *userdata),
                       void *userdata);
/* From any thread. */
void ui_app__wake(ui_app *app);

#endif /* UI_APP_INTERNAL_H */
