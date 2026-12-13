/*
 * page_test.c - a page's files on disk, reloaded as they change.
 */
#include "page.h"
#include "ut.h"

#include <stdio.h>
#include <string.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

static char dir[MAX_PATH];
static page *pg;
static char logbuf[4096];
static int nlogs;

static void on_log(const char *file, unsigned line, unsigned col,
                   const char *msg, void *ud) {
  (void)ud;
  ++nlogs;
  size_t used = strlen(logbuf);
  snprintf(logbuf + used, sizeof logbuf - used, "%s:%u:%u: %s\n", file, line,
           col, msg);
}

static void remove_dir(void) {
  char pattern[MAX_PATH];
  snprintf(pattern, sizeof pattern, "%s\\*", dir);
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA(pattern, &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      char child[MAX_PATH];
      snprintf(child, sizeof child, "%s\\%s", dir, fd.cFileName);
      DeleteFileA(child);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
  }
  RemoveDirectoryA(dir);
}

static void teardown(void) {
  page_close(pg);
  pg = NULL;
  if (dir[0])
    remove_dir();
  dir[0] = '\0';
}

static void write_file(const char *name, const char *text) {
  char path[MAX_PATH];
  snprintf(path, sizeof path, "%s\\%s", dir, name);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  fputs(text, f);
  fclose(f);
}

static void make_dir(void) {
  teardown();
  char tmp[MAX_PATH];
  GetTempPathA(sizeof tmp, tmp);
  static int serial;
  snprintf(dir, sizeof dir, "%sui_page_%lu_%d", tmp, GetCurrentProcessId(),
           ++serial);
  UT_ASSERT(CreateDirectoryA(dir, NULL));
  logbuf[0] = '\0';
  nlogs = 0;
}

static void open_page(void) {
  char path[MAX_PATH];
  snprintf(path, sizeof path, "%s\\index.html", dir);
  page_options o = {0};
  o.log = on_log;
  UT_ASSERT_EQ_INT(PAGE_OK, page_open(path, &o, &pg));
  int changed = 0;
  UT_ASSERT_EQ_INT(PAGE_OK, page_update(pg, 800, 600, &changed));
  UT_ASSERT(changed);
}

static const style_computed *cs(const char *id) {
  dom_node *n = dom_get_by_id(page_document(pg), id);
  UT_ASSERT_NOT_NULL(n);
  const style_computed *c = style_get(page_styles(pg), n);
  UT_ASSERT_NOT_NULL(c);
  return c;
}

static int is_rgb(style_color c, unsigned r, unsigned g, unsigned b) {
  return c.r == r && c.g == g && c.b == b;
}

static void update(void) {
  UT_ASSERT_EQ_INT(PAGE_OK, page_update(pg, 800, 600, NULL));
}

static const char k_html[] =
    "<link rel=stylesheet href=app.css>"
    "<link rel='alternate stylesheet' href=alt.css>"
    "<p id=p>text</p><button id=b class=btn>go</button>";

/* --- tests -------------------------------------------------------------- */

UT_TEST(rejects_bad_arguments) {
  page *x = (page *)1;
  UT_ASSERT_EQ_INT(PAGE_ERR_INVALID_ARG, page_open(NULL, NULL, &x));
  UT_ASSERT_NULL(x);
  UT_ASSERT_EQ_INT(PAGE_ERR_IO, page_open("C:\\no\\such\\page.html", NULL,
                                          &x));
  UT_ASSERT_NULL(x);
  page_close(NULL);
  UT_ASSERT_EQ_UINT(0, page_file_changed(NULL, "a.css"));
  UT_ASSERT_EQ_STR("I/O error", page_status_str(PAGE_ERR_IO));
}

UT_TEST(linked_sheets_are_loaded) {
  make_dir();
  write_file("index.html", k_html);
  write_file("app.css", "#p { color: #ff0000 }");
  write_file("alt.css", "#p { color: #00ff00 }"); /* not a plain stylesheet */
  open_page();
  UT_ASSERT(is_rgb(cs("p")->color, 255, 0, 0));
  UT_ASSERT_NOT_NULL(page_folder(pg));
  teardown();
}

UT_TEST(a_changed_sheet_restyles_in_place) {
  make_dir();
  write_file("index.html", k_html);
  write_file("app.css", "#p { color: #ff0000 }");
  open_page();
  dom_document *before = page_document(pg);
  write_file("app.css", "#p { color: #0000ff }");
  UT_ASSERT_EQ_UINT(PAGE_RELOAD_CSS, page_file_changed(pg, "app.css"));
  update();
  UT_ASSERT(is_rgb(cs("p")->color, 0, 0, 255));
  UT_ASSERT(page_document(pg) == before); /* the document was kept */
  /* paths are matched like Windows does: any case, either slash */
  write_file("app.css", "#p { color: #00ff00 }");
  UT_ASSERT_EQ_UINT(PAGE_RELOAD_CSS, page_file_changed(pg, ".\\APP.css"));
  update();
  UT_ASSERT(is_rgb(cs("p")->color, 0, 255, 0));
  /* files the page does not use */
  UT_ASSERT_EQ_UINT(0, page_file_changed(pg, "other.css"));
  UT_ASSERT_EQ_UINT(0, page_file_changed(pg, "index.html.tmp"));
  teardown();
}

UT_TEST(css_errors_are_reported_and_the_rest_applies) {
  make_dir();
  write_file("index.html", k_html);
  write_file("app.css", "#p { color: #ff0000 }");
  open_page();
  UT_ASSERT_EQ_INT(0, nlogs);
  write_file("app.css", "#p { color: ; }\n#b { color: #0000ff }\n@bogus;");
  UT_ASSERT_EQ_UINT(PAGE_RELOAD_CSS, page_file_changed(pg, "app.css"));
  update();
  UT_ASSERT(nlogs >= 1);
  UT_ASSERT_NOT_NULL(strstr(logbuf, "app.css:1:"));
  UT_ASSERT(is_rgb(cs("b")->color, 0, 0, 255));
  teardown();
}

UT_TEST(a_missing_sheet_keeps_the_old_rules) {
  make_dir();
  write_file("index.html", k_html);
  write_file("app.css", "#p { color: #ff0000 }");
  open_page();
  char path[MAX_PATH];
  snprintf(path, sizeof path, "%s\\app.css", dir);
  DeleteFileA(path);
  UT_ASSERT_EQ_UINT(0, page_file_changed(pg, "app.css"));
  update();
  UT_ASSERT(is_rgb(cs("p")->color, 255, 0, 0));
  UT_ASSERT_NOT_NULL(strstr(logbuf, "app.css"));
  teardown();
}

static int binds;
static void bind_label(page *p, dom_node *el, void *ud) {
  (void)p;
  ++binds;
  const char *text = ud;
  dom_set_text(el, text, strlen(text));
}

UT_TEST(html_reload_keeps_states_and_reruns_bindings) {
  make_dir();
  write_file("index.html", k_html);
  write_file("app.css", ".btn:hover { color: #ff0000 }");
  open_page();
  binds = 0;
  UT_ASSERT_EQ_INT(PAGE_OK, page_bind(pg, ".btn", bind_label, "Clicked 3"));
  UT_ASSERT_EQ_INT(1, binds); /* applied right away */
  style_set_state(page_styles(pg), dom_get_by_id(page_document(pg), "b"),
                  STYLE_STATE_HOVER);
  update();
  UT_ASSERT(is_rgb(cs("b")->color, 255, 0, 0));

  write_file("index.html", "<link rel=stylesheet href=app.css>"
                           "<h1 id=t>new</h1><button id=b class=btn>go"
                           "</button><button class=btn>two</button>");
  UT_ASSERT_EQ_UINT(PAGE_RELOAD_HTML, page_file_changed(pg, "index.html"));
  update();
  UT_ASSERT_EQ_INT(3, binds); /* both buttons */
  dom_document *doc = page_document(pg);
  UT_ASSERT_NOT_NULL(dom_get_by_id(doc, "t"));
  UT_ASSERT_NULL(dom_get_by_id(doc, "p"));
  char *text = NULL;
  size_t len = 0;
  UT_ASSERT_EQ_INT(DOM_OK,
                   dom_text_content(dom_get_by_id(doc, "b"), &text, &len));
  UT_ASSERT_EQ_STR("Clicked 3", text);
  dom_free(text);
  /* the hovered element (same id) is still hovered */
  UT_ASSERT(is_rgb(cs("b")->color, 255, 0, 0));
  layout_box_info box;
  UT_ASSERT(layout_box(page_layout(pg), dom_get_by_id(doc, "t"), &box));
  teardown();
}

static int reload_calls, binds_at_reload;
static void on_reload(page *p, void *ud) {
  (void)p;
  (void)ud;
  ++reload_calls;
  binds_at_reload = binds;
}

UT_TEST(on_reload_runs_before_the_bindings) {
  make_dir();
  write_file("index.html", k_html);
  char path[MAX_PATH];
  snprintf(path, sizeof path, "%s\\index.html", dir);
  page_options o = {0};
  o.log = on_log;
  o.on_reload = on_reload;
  reload_calls = 0;
  UT_ASSERT_EQ_INT(PAGE_OK, page_open(path, &o, &pg));
  UT_ASSERT_EQ_INT(0, reload_calls); /* not for the first load */
  binds = 0;
  UT_ASSERT_EQ_INT(PAGE_OK, page_bind(pg, ".btn", bind_label, "x"));
  write_file("index.html", "<p>no buttons any more</p>");
  UT_ASSERT_EQ_UINT(PAGE_RELOAD_HTML, page_file_changed(pg, "index.html"));
  UT_ASSERT_EQ_INT(1, reload_calls);
  UT_ASSERT_EQ_INT(1, binds_at_reload); /* before re-binding */
  UT_ASSERT_EQ_INT(1, binds);           /* nothing matched afterwards */
  /* a failed reload replaces nothing, so no call */
  DeleteFileA(path);
  UT_ASSERT_EQ_UINT(0, page_file_changed(pg, "index.html"));
  UT_ASSERT_EQ_INT(1, reload_calls);
  teardown();
}

UT_TEST(html_reload_follows_link_changes) {
  make_dir();
  write_file("index.html", k_html);
  write_file("app.css", "#p { color: #ff0000 }");
  write_file("two.css", "#p { color: #0000ff }");
  open_page();
  UT_ASSERT_EQ_UINT(0, page_file_changed(pg, "two.css"));
  write_file("index.html", "<link rel=stylesheet href=two.css><p id=p>x</p>");
  UT_ASSERT_EQ_UINT(PAGE_RELOAD_HTML, page_file_changed(pg, "index.html"));
  update();
  UT_ASSERT(is_rgb(cs("p")->color, 0, 0, 255));
  /* now two.css is watched and app.css is not */
  UT_ASSERT_EQ_UINT(0, page_file_changed(pg, "app.css"));
  write_file("two.css", "#p { color: #00ff00 }");
  UT_ASSERT_EQ_UINT(PAGE_RELOAD_CSS, page_file_changed(pg, "two.css"));
  update();
  UT_ASSERT(is_rgb(cs("p")->color, 0, 255, 0));
  teardown();
}

UT_TEST(a_broken_html_reload_keeps_the_page) {
  make_dir();
  write_file("index.html", k_html);
  write_file("app.css", "#p { color: #ff0000 }");
  open_page();
  char path[MAX_PATH];
  snprintf(path, sizeof path, "%s\\index.html", dir);
  DeleteFileA(path);
  UT_ASSERT_EQ_UINT(0, page_file_changed(pg, "index.html"));
  update();
  UT_ASSERT(is_rgb(cs("p")->color, 255, 0, 0));
  UT_ASSERT_NOT_NULL(strstr(logbuf, "index.html"));
  teardown();
}

UT_TEST(extra_sheets_and_reload_everything) {
  make_dir();
  write_file("index.html", "<p id=p>x</p><style>#p { color: #ff0000 }"
                           "</style>");
  write_file("theme.css", "#p { color: #0000ff }");
  open_page();
  UT_ASSERT(is_rgb(cs("p")->color, 255, 0, 0));
  UT_ASSERT_EQ_INT(PAGE_OK, page_add_stylesheet(pg, "theme.css"));
  update();
  UT_ASSERT(is_rgb(cs("p")->color, 0, 0, 255)); /* after the <style> */
  UT_ASSERT_EQ_INT(PAGE_ERR_IO, page_add_stylesheet(pg, "missing.css"));
  /* "*" from the watcher: changes were lost, reload it all */
  write_file("theme.css", "#p { color: #00ff00 }");
  UT_ASSERT_EQ_UINT(PAGE_RELOAD_HTML, page_file_changed(pg, "*"));
  update();
  UT_ASSERT(is_rgb(cs("p")->color, 0, 255, 0)); /* extra sheet survived */
  teardown();
}

UT_TEST(bind_rejects_bad_selectors) {
  make_dir();
  write_file("index.html", "<p>x</p>");
  open_page();
  UT_ASSERT_EQ_INT(PAGE_ERR_INVALID_ARG,
                   page_bind(pg, "p >", bind_label, NULL));
  UT_ASSERT_EQ_INT(PAGE_ERR_INVALID_ARG, page_bind(pg, "p", NULL, NULL));
  teardown();
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(rejects_bad_arguments),
      UT_CASE(linked_sheets_are_loaded),
      UT_CASE(a_changed_sheet_restyles_in_place),
      UT_CASE(css_errors_are_reported_and_the_rest_applies),
      UT_CASE(a_missing_sheet_keeps_the_old_rules),
      UT_CASE(html_reload_keeps_states_and_reruns_bindings),
      UT_CASE(on_reload_runs_before_the_bindings),
      UT_CASE(html_reload_follows_link_changes),
      UT_CASE(a_broken_html_reload_keeps_the_page),
      UT_CASE(extra_sheets_and_reload_everything),
      UT_CASE(bind_rejects_bad_selectors),
  };
  ut_set_teardown(teardown);
  return ut_run("page", cases, UT_COUNT(cases));
}
