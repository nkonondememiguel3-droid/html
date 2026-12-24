/* hello_world_app - what is behind index.html: one number, one action. */
#include "html.h"

static struct {
    int clicks;
} app;
HTML_STATE(app, clicks)

HTML_ACTION(click_me) { ++app.clicks; }
