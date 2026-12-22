/*
 * page.h - an HTML file with its stylesheets, styled and laid out, that
 * reloads itself as its files change (hot reload).
 *
 *   page *pg;
 *   page_open("ui/index.html", &opts, &pg);   // + <link rel=stylesheet>s
 *   page_bind(pg, "#count", show_count, &app); // re-run after reloads
 *   watch_create(page_folder(pg), 30, wake, window, &w);
 *   ...when the watcher wakes the UI thread:
 *   for each path from watch_take: page_file_changed(pg, path);
 *   page_update(pg, width, height, &changed);  // restyle + relayout
 *
 * A changed stylesheet replaces its rules in place: the document, element
 * states and the app's node pointers survive. A changed HTML file builds a
 * new document, style engine and layout, then copies interaction states
 * (hover, focus, checked) to the elements with the same id and re-runs the
 * bindings, so the app's state is shown again. Node pointers from before
 * an HTML reload are invalid afterwards: look elements up in bindings.
 * Errors (unreadable files, CSS problems) go to the log; the page keeps
 * what it had.
 */
#ifndef UI_PAGE_H
#define UI_PAGE_H

#include "dom.h"
#include "layout.h"
#include "style.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum page_status {
  PAGE_OK = 0,
  PAGE_ERR_INVALID_ARG,
  PAGE_ERR_NOMEM,
  PAGE_ERR_IO /* a file could not be read */
} page_status;

/* What page_file_changed reloaded. */
enum { PAGE_RELOAD_CSS = 1, PAGE_RELOAD_HTML = 2 };

typedef struct page page;

/* Problems for the developer: `file` relative to the page's folder;
 * line and col are 0 when unknown. */
typedef void (*page_log_fn)(const char *file, unsigned line, unsigned col,
                            const char *message, void *userdata);

/* Called after an HTML reload replaced the document, before the bindings
 * run again: drop every pointer into the old document here. */
typedef void (*page_reload_fn)(page *page, void *userdata);

/* Called for each element matching a bound selector. */
typedef void (*page_bind_fn)(page *page, dom_node *element, void *userdata);

typedef struct page_options {
  page_log_fn log; /* NULL: problems go to stderr */
  void *log_userdata;
  const layout_text_measurer *measurer; /* NULL: layout's built-in one */
  const layout_replaced_handler *replaced; /* NULL: layout's default */
  page_reload_fn on_reload;             /* may be NULL */
  void *reload_userdata;
} page_options;

/* `html_path` is UTF-8. Stylesheets linked with <link rel=stylesheet
 * href=...> are read relative to the HTML file's folder. */
page_status page_open(const char *html_path, const page_options *options,
                      page **out);
void page_close(page *page); /* accepts NULL */

dom_document *page_document(const page *page);
style_engine *page_styles(const page *page);
layout_engine *page_layout(const page *page);
/* The HTML file's folder (UTF-8), the one to watch. */
const char *page_folder(const page *page);

/* Adds a stylesheet file (relative to the page's folder) after the linked
 * ones; it is reloaded when it changes and kept across HTML reloads. */
page_status page_add_stylesheet(page *page, const char *path);

/* Calls fn for every element matching `selector` now, and again after
 * every HTML reload. Bindings run in the order they were added. */
page_status page_bind(page *page, const char *selector, page_bind_fn fn,
                      void *userdata);

/* Tells the page that a file changed (a path relative to its folder, as
 * watch_take gives them; "*" means anything may have changed). Returns
 * PAGE_RELOAD_* bits for what was reloaded, 0 if the file is not one of
 * the page's or could not be read (then the page is unchanged and the
 * problem is logged). */
unsigned page_file_changed(page *page, const char *path);

/* Lays the whole document out again at the next page_update (for example
 * when an image's natural size changed). */
void page_invalidate_layout(page *page);

/* The time, in ms from any fixed point, for CSS transitions; without it
 * they take effect at once. While page_animating, set it and update for
 * every frame. */
void page_set_time(page *page, double ms);
int page_animating(const page *page);

/* Restyles and lays out for a viewport in CSS px; *changed (may be NULL)
 * is set when the layout changed. */
page_status page_update(page *page, float width, float height,
                        int *changed);

const char *page_status_str(page_status status);

#ifdef __cplusplus
}
#endif

#endif /* UI_PAGE_H */
