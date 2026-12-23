/*
 * ui.h - interactive pages: input events dispatched to handlers bound by
 * CSS selector, :hover / :active / :focus, keyboard focus, scrolling.
 *
 * A ui owns a page (page.h): HTML and linked stylesheets, hot-reloadable.
 * It turns platform input (plat_event) into DOM events, the way a browser
 * does, without a script engine: C handlers are bound to selectors, and
 * an event bubbles from its target up through the ancestors, calling each
 * handler whose selector matches the element it has reached. Selectors
 * are matched at dispatch time, so a handler bound to ".item" also serves
 * items added later and survives an HTML reload.
 *
 * Built-in behaviour, skipped when a handler calls ui_prevent_default:
 *   mouse down  focuses the nearest focusable element (or blurs);
 *   mouse up    clicks the nearest common ancestor of the down and up
 *               targets (a press that moved within a button still clicks);
 *   wheel       scrolls the nearest scroll container under the pointer
 *               that can still move that way, else the page;
 *   Tab         moves focus in tab order (Shift+Tab backwards);
 *   Enter       clicks the focused element (Space too, for buttons);
 *   arrows, Page Up/Down, Home, End, Space
 *               scroll the scroll container holding the focus (or under
 *               the pointer), else the page.
 * Focusable: elements with a tabindex (Tab order only for tabindex >= 0),
 * a[href], and button / input / select / textarea unless disabled.
 *
 * Forms. <input> (text, password and the other text types; checkbox,
 * radio; submit, button, reset) and <textarea> are drawn and edited by
 * ui: typing, the caret and selection (mouse, Shift+arrows, Ctrl for
 * words, Home / End, Ctrl+A), Backspace / Delete, Ctrl+C / X / V,
 * maxlength, readonly, disabled, placeholder; textareas wrap and move by
 * line with Up / Down. A click (or Space) toggles a checkbox, checks a
 * radio (unchecking the others with its name in the same form) and
 * follows a <label> (for=id, or the control inside it); a submit button,
 * or Enter in a text field, fires UI_EV_SUBMIT at the form. Values live
 * in ui, not in the DOM: read them with ui_value; checked state is the
 * `checked` attribute (so :checked styles follow). <select> is not
 * interactive yet; values do not survive an HTML reload.
 *
 * Media. ui_app plays <audio> and <video> (src, or <source> elements to
 * choose from; autoplay, loop, muted, poster, controls). With `controls` a
 * bar with a play button, a slider, the time and the volume is drawn and
 * works with the mouse and, once focused, the keyboard: Space, the arrows,
 * M. Without it, use the ui_media functions from your own buttons.
 *
 * Headless use (tests, tools): create a ui, call ui_update with a size,
 * feed it events with ui_handle. ui_app.h runs one in a window.
 *
 * Coordinates in plat_events are physical pixels; ui_set_scale gives the
 * physical pixels per CSS px (DPI / 96). Event fields are CSS px.
 *
 * Elements that handlers remove while an event is being dispatched are
 * skipped safely; ui never keeps a pointer to a freed element.
 */
#ifndef UI_UI_H
#define UI_UI_H

#include "display_list.h"
#include "dom.h"
#include "layout.h"
#include "page.h"
#include "plat.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ui_status {
  UI_OK = 0,
  UI_ERR_INVALID_ARG,
  UI_ERR_NOMEM,
  UI_ERR_IO,      /* the page could not be read */
  UI_ERR_PLATFORM /* window or renderer (ui_app) */
} ui_status;

typedef enum ui_event_type {
  UI_EV_MOUSE_DOWN = 0, /* bubbles */
  UI_EV_MOUSE_UP,       /* bubbles */
  UI_EV_CLICK,          /* bubbles; also from Enter / Space */
  UI_EV_MOUSE_MOVE,     /* bubbles */
  UI_EV_MOUSE_ENTER,    /* to each element the pointer entered; no bubbling */
  UI_EV_MOUSE_LEAVE,    /* to each element the pointer left; no bubbling */
  UI_EV_WHEEL,          /* bubbles */
  UI_EV_KEY_DOWN,       /* bubbles; target: the focused element or <body> */
  UI_EV_KEY_UP,         /* bubbles */
  UI_EV_TEXT,           /* bubbles; a typed character */
  UI_EV_FOCUS,          /* no bubbling */
  UI_EV_BLUR,           /* no bubbling */
  UI_EV_SCROLL,         /* to the element that scrolled (<html>: the page) */
  UI_EV_INPUT,          /* bubbles; the user changed a text field */
  UI_EV_CHANGE,         /* bubbles; a checkbox or radio toggled by the user,
                           or a text field left (blur, Enter) changed */
  UI_EV_SUBMIT,         /* bubbles; to a <form>: Enter in one of its text
                           fields, or a click on its submit button */
 /* audio and video elements; none of these bubble */
  UI_EV_MEDIA_LOADED, /* its size and length are known */
  UI_EV_MEDIA_ERROR,  /* it cannot be played: ui_media_get says why */
  UI_EV_MEDIA_PLAY,
  UI_EV_MEDIA_PAUSE,  /* also when it ends, before ENDED */
  UI_EV_MEDIA_ENDED,
  UI_EV_MEDIA_TIME,   /* its position changed: some four times a second */
  UI_EV_COUNT
} ui_event_type;

typedef struct ui_event {
  ui_event_type type;
  dom_node *target;  /* where it happened; NULL once removed by a handler */
  dom_node *current; /* the element whose handler is running */
  float x, y;        /* pointer, viewport CSS px */
  int button;        /* PLAT_BUTTON_* */
  int key;           /* PLAT_KEY_* */
  unsigned mods;     /* PLAT_MOD_* */
  uint32_t codepoint;
  float wheel_x, wheel_y; /* notches */
  int repeat;
  /* set through ui_stop_propagation / ui_prevent_default */
  int stopped, default_prevented;
} ui_event;

typedef struct ui ui;
typedef void (*ui_handler_fn)(ui *ui, ui_event *event, void *userdata);

/* Opens the page (see page_open; options may be NULL). */
ui_status ui_create(const char *html_path, const page_options *options,
                    ui **out);
void ui_destroy(ui *ui); /* accepts NULL */

page *ui_page(const ui *ui);
dom_document *ui_document(const ui *ui);

/* Calls fn for `type` events reaching an element that matches `selector`.
 * Handlers run in the order they were added. UI_ERR_INVALID_ARG for a
 * selector that does not parse. */
ui_status ui_on(ui *ui, const char *selector, ui_event_type type,
                ui_handler_fn fn, void *userdata);

void ui_stop_propagation(ui_event *event);
void ui_prevent_default(ui_event *event);

/* Physical pixels per CSS px (default 1). */
void ui_set_scale(ui *ui, float scale);
float ui_scale(const ui *ui);

/* The time, for CSS transitions: see page_set_time. */
void ui_set_time(ui *ui, double ms);
int ui_animating(const ui *ui);

/* Styles and lays out for a viewport of width x height CSS px, and
 * updates hover for the pointer's last position (the page may have moved
 * under it). *changed (may be NULL) is set when the layout changed. */
ui_status ui_update(ui *ui, float width, float height, int *changed);

/* Applies one platform event (input; others are ignored). Returns 1 when
 * the page may look different (state, DOM or scroll changed), else 0.
 * Call ui_update before painting. */
int ui_handle(ui *ui, const plat_event *event);

/* A changed file (see page_file_changed); keeps focus, by id, across an
 * HTML reload. */
unsigned ui_file_changed(ui *ui, const char *path);

/* Paints the page at the current scroll position (see layout_paint). */
ui_status ui_paint(ui *ui, dl_list *list, layout_text_paint_fn paint_text,
                   void *userdata);

/* Moves the focus (NULL blurs), with blur/focus events. 0 if `element` is
 * not focusable. */
int ui_focus(ui *ui, dom_node *element);
dom_node *ui_focused(const ui *ui);
dom_node *ui_hovered(const ui *ui); /* innermost element under the pointer */

/* The page's own scroll position (scroll containers: layout_scroll_*). */
float ui_scroll_y(const ui *ui);
void ui_scroll_to(ui *ui, float y);

/* A form control's value: the text of a text field or textarea, the
 * value attribute of a checkbox or radio ("on" without one). NULL for
 * other elements. Valid until the value changes or the element goes. */
const char *ui_value(ui *ui, dom_node *element);
/* Sets a text field's or textarea's value (the caret goes to the end);
 * fires no event. */
ui_status ui_set_value(ui *ui, dom_node *element, const char *utf8);
int ui_checked(const ui *ui, const dom_node *element);
/* Checks or unchecks a checkbox or radio (a radio's group follows);
 * fires no event. */
ui_status ui_set_checked(ui *ui, dom_node *element, int checked);

/* --- audio and video (in a ui_app) ------------------------------------------ */

typedef struct ui_media_state {
  int ready;         /* the file is open, or failed to */
  const char *error; /* what is wrong with it; NULL: nothing */
  int has_audio, has_video;
  int width, height; /* of the video, its natural size */
  double duration, time; /* seconds; a duration of 0 is unknown */
  int playing, ended, seeking;
  float volume; /* 0..1 */
  int muted;
  const char *title, *artist; /* as the file says; "" if it does not */
  double speed; /* 1: as recorded */
} ui_media_state;

/* `element` is an <audio> or <video>, in the page or not. The strings are
 * good until the file is changed. UI_ERR_INVALID_ARG for other elements,
 * without a src, and when no ui_app runs the page. */
ui_status ui_media_get(ui *ui, dom_node *element, ui_media_state *out);
ui_status ui_media_play(ui *ui, dom_node *element); /* from the start if it
                                                       had ended */
ui_status ui_media_pause(ui *ui, dom_node *element);
ui_status ui_media_seek(ui *ui, dom_node *element, double seconds);
ui_status ui_media_set_volume(ui *ui, dom_node *element, float volume,
                              int muted);
/* Faster or slower at the same pitch, from 0.25 to 4. It stays when the
 * element gets another src. */
ui_status ui_media_set_speed(ui *ui, dom_node *element, double speed);

/* Where Ctrl+C / X / V go. `get` returns a malloc'd UTF-8 string (or
 * NULL); ui frees it. NULL: a clipboard inside ui (the default). */
typedef struct ui_clipboard {
  char *(*get)(void *userdata);
  void (*set)(void *userdata, const char *utf8, size_t len);
  void *userdata;
} ui_clipboard;
void ui_set_clipboard(ui *ui, const ui_clipboard *clipboard);

/* The PLAT_CURSOR_* that the element under the pointer asks for. */
int ui_cursor(const ui *ui);

const char *ui_status_str(ui_status status);

#ifdef __cplusplus
}
#endif

#endif /* UI_UI_H */
