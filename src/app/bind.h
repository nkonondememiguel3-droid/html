/*
 * bind.h - ties a page to the data and the actions of an application by
 * the names in the page's attributes (html.h, and "The page's attributes"
 * in README.md):
 *
 *   data-text="name"             the element's text
 *   data-show, data-hide="name"  is it there? Also "name: value"
 *   data-class="on: name"        a class; "name" alone: a class of that name
 *   data-bind="src: name"        an attribute, or a CSS --variable
 *   data-value="name"            a control's value, both ways
 *   data-as="clock"              how a number is written: clock, percent,
 *                                size, fixed0 .. fixed3
 *   data-each="list"             the first child, once for each item
 *   data-select="name"           the number of the item last clicked
 *   data-do="action argument"    on a click, on a change of a control, on a
 *                                form's submit
 *   data-on="ended: next"        on another event
 *   data-key="Ctrl+O"            a key that clicks the element
 *   data-toggle="name"           a click changes it between 0 and 1
 *   data-set="name: value"       a click sets it
 *
 * A name is looked for in the list item the element is in, then in
 * HTML_STATE; "tracks.count", "player.time" (an <audio> or <video> by id)
 * and "window.fullscreen" come from the library. Any other that is changed
 * by the page itself (data-value, data-toggle, data-set) is a value of the
 * page alone, so that an interface works without C.
 *
 * Only what differs from what is shown is changed in the document, so
 * nothing is styled or laid out again for nothing.
 */
#ifndef BIND_H
#define BIND_H

#include "html.h"
#include "ui_app.h"

typedef struct binder binder;

/* A mistake in the page's attributes. line 0: not known where. */
typedef void (*bind_log_fn)(const char *file, unsigned line, unsigned col,
                            const char *message, void *userdata);

/* One in a process at a time (the functions of html.h have no other way to
 * know which). `module` may be NULL: no C code. NULL when out of memory. */
binder *bind_create(ui_app *app, html_module *module, bind_log_fn log,
                    void *userdata);
void bind_destroy(binder *b); /* accepts NULL; before the ui_app */

/* Other code from now on; everything is shown again. */
void bind_set_module(binder *b, html_module *module);
/* Nothing of the old code will be called any more? (files looked up by
 * html_probe, an open file dialog) */
int bind_can_swap(const binder *b);

/* The functions of html.h, for html_module.api. */
const html_api *bind_api(void);
/* What html_each_argument gives; without the program's name. */
void bind_set_arguments(int argc, char **argv);

/* Runs HTML_START. */
void bind_start(binder *b);
/* Runs what html_after has due, and shows what has changed. */
void bind_turn(binder *b);
/* How many mistakes the page has. */
int bind_problems(const binder *b);
/* Headless: has html_quit or window.close been called? */
int bind_closed(const binder *b);

#endif /* BIND_H */
