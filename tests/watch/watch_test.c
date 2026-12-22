/*
 * watch_test.c - the directory watcher against a real temporary folder.
 */
#include "watch.h"
#include "ui_os.h"
#include "ut.h"

#include <stdio.h>
#include <string.h>

static char dir[OS_PATH_MAX];
static watch *w;
static volatile long notifies; /* counted by the notify callback */
static long waited;            /* of those, seen by wait_notify */

static void on_notify(void *ud) {
  (void)ud;
  os_atomic_add(&notifies, 1);
}

/* Waits for a notification since the last call; 0 when none comes. */
static int wait_notify(unsigned ms) {
  uint64_t end = os_ticks_ms() + ms;
  while (os_atomic_load(&notifies) == waited) {
    if (os_ticks_ms() >= end)
      return 0;
    os_sleep_ms(1);
  }
  waited = os_atomic_load(&notifies);
  return 1;
}

static void teardown(void) {
  watch_destroy(w);
  w = NULL;
  if (dir[0])
    os_remove_tree(dir);
  dir[0] = '\0';
}

static void setup(unsigned debounce_ms) {
  teardown();
  UT_ASSERT(os_make_temp_dir("ui_watch", dir, sizeof dir));
  notifies = waited = 0;
  UT_ASSERT_EQ_INT(WATCH_OK,
                   watch_create(dir, debounce_ms, on_notify, NULL, &w));
}

static void write_file(const char *name, const char *text) {
  char path[OS_PATH_MAX];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  fputs(text, f);
  fclose(f);
}

static int has(const char *const *paths, size_t n, const char *name) {
  for (size_t i = 0; i < n; ++i)
    if (strcmp(paths[i], name) == 0)
      return 1;
  return 0;
}

/* --- tests -------------------------------------------------------------- */

UT_TEST(rejects_bad_arguments) {
  watch *x = (watch *)1;
  UT_ASSERT_EQ_INT(WATCH_ERR_INVALID_ARG, watch_create(NULL, 10, NULL, NULL,
                                                       &x));
  UT_ASSERT_NULL(x);
  UT_ASSERT_EQ_INT(WATCH_ERR_IO,
                   watch_create("no/such/folder/here", 10, NULL, NULL,
                                &x));
  UT_ASSERT_NULL(x);
  watch_destroy(NULL);
  const char *const *p = NULL;
  UT_ASSERT_EQ_UINT(0, watch_take(NULL, &p));
  UT_ASSERT_EQ_STR("I/O error", watch_status_str(WATCH_ERR_IO));
}

UT_TEST(reports_a_changed_file) {
  setup(20);
  write_file("app.css", "p { color: red }");
  UT_ASSERT(wait_notify(3000));
  const char *const *paths = NULL;
  size_t n = watch_take(w, &paths);
  UT_ASSERT(n >= 1);
  UT_ASSERT(has(paths, n, "app.css"));
  /* taken: nothing left */
  UT_ASSERT_EQ_UINT(0, watch_take(w, &paths));
  teardown();
}

UT_TEST(bursts_are_debounced_into_one_batch) {
  setup(150);
  for (int i = 0; i < 5; ++i) {
    write_file("index.html", "<p>x</p>");
    write_file("app.css", "p {}");
    os_sleep_ms(20);
  }
  uint64_t last_write = os_ticks_ms();
  UT_ASSERT(wait_notify(3000));
  uint64_t fired = os_ticks_ms();
  /* one notification, at least the debounce delay after the last write */
  UT_ASSERT(fired - last_write >= 100);
  os_sleep_ms(300);
  UT_ASSERT_EQ_INT(1, (int)notifies);
  const char *const *paths = NULL;
  size_t n = watch_take(w, &paths);
  UT_ASSERT_EQ_UINT(2, n); /* each file once */
  UT_ASSERT(has(paths, n, "index.html"));
  UT_ASSERT(has(paths, n, "app.css"));
  teardown();
}

UT_TEST(subfolders_use_forward_slashes) {
  setup(20);
  char sub[OS_PATH_MAX];
  snprintf(sub, sizeof sub, "%s/css", dir);
  UT_ASSERT(os_make_dir(sub));
  /* let the folder creation settle into its own batch */
  wait_notify(1000);
  os_sleep_ms(50);
  const char *const *paths = NULL;
  watch_take(w, &paths);
  write_file("css/theme.css", "a {}");
  UT_ASSERT(wait_notify(3000));
  size_t n = watch_take(w, &paths);
  UT_ASSERT(has(paths, n, "css/theme.css"));
  teardown();
}

UT_TEST(folders_made_together_with_their_files) {
  /* the files may be there before the new folder can be watched */
  setup(20);
  char sub[OS_PATH_MAX];
  snprintf(sub, sizeof sub, "%s/a", dir);
  UT_ASSERT(os_make_dir(sub));
  snprintf(sub, sizeof sub, "%s/a/b", dir);
  UT_ASSERT(os_make_dir(sub));
  write_file("a/b/deep.css", "a {}");
  const char *const *paths = NULL;
  size_t n = 0;
  int seen = 0;
  for (int i = 0; i < 10 && !seen; ++i) {
    wait_notify(300);
    n = watch_take(w, &paths);
    seen = has(paths, n, "a/b/deep.css");
  }
  UT_ASSERT(seen);
  /* and a folder that was renamed reports its new name */
  char to[OS_PATH_MAX];
  snprintf(sub, sizeof sub, "%s/a", dir);
  snprintf(to, sizeof to, "%s/c", dir);
#ifdef _WIN32 /* a folder with a watched one inside cannot be renamed */
  (void)to;
#else
  UT_ASSERT_EQ_INT(0, rename(sub, to));
  os_sleep_ms(100);
  watch_take(w, &paths);
  write_file("c/b/deep.css", "b {}");
  seen = 0;
  for (int i = 0; i < 10 && !seen; ++i) {
    wait_notify(300);
    n = watch_take(w, &paths);
    seen = has(paths, n, "c/b/deep.css");
    UT_ASSERT(!has(paths, n, "a/b/deep.css"));
  }
  UT_ASSERT(seen);
#endif
  teardown();
}

UT_TEST(renames_report_the_new_name) {
  /* editors often save to a temporary file and rename it over the old */
  setup(20);
  write_file("page.tmp", "<p>new</p>");
  char from[OS_PATH_MAX], to[OS_PATH_MAX];
  snprintf(from, sizeof from, "%s/page.tmp", dir);
  snprintf(to, sizeof to, "%s/page.html", dir);
  UT_ASSERT_EQ_INT(0, rename(from, to));
  const char *const *paths = NULL;
  size_t n = 0;
  for (int i = 0; i < 10 && !has(paths, n, "page.html"); ++i) {
    wait_notify(300);
    n = watch_take(w, &paths);
  }
  UT_ASSERT(has(paths, n, "page.html"));
  teardown();
}

UT_TEST(utf8_names) {
  setup(20);
  /* a Hebrew file name */
#ifdef _WIN32 /* created through the wide API */
  char path8[MAX_PATH];
  snprintf(path8, sizeof path8, "%s/\xD7\xA9.css", dir);
  wchar_t wpath[MAX_PATH];
  MultiByteToWideChar(CP_UTF8, 0, path8, -1, wpath, MAX_PATH);
  HANDLE h = CreateFileW(wpath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, NULL);
  UT_ASSERT(h != INVALID_HANDLE_VALUE);
  CloseHandle(h);
#else
  write_file("\xD7\xA9.css", "");
#endif
  const char *const *paths = NULL;
  size_t n = 0;
  for (int i = 0; i < 10 && !has(paths, n, "\xD7\xA9.css"); ++i) {
    wait_notify(300);
    n = watch_take(w, &paths);
  }
  UT_ASSERT(has(paths, n, "\xD7\xA9.css"));
  teardown();
}

UT_TEST(destroy_with_pending_changes) {
  setup(5000); /* never fires during the test */
  write_file("a.css", "x");
  os_sleep_ms(50);
  watch_destroy(w);
  w = NULL;
  UT_ASSERT_EQ_INT(0, (int)notifies);
  teardown();
}

UT_TEST(no_callback_is_fine) {
  teardown();
  UT_ASSERT(os_make_temp_dir("ui_watch_nc", dir, sizeof dir));
  UT_ASSERT_EQ_INT(WATCH_OK, watch_create(dir, 10, NULL, NULL, &w));
  write_file("b.css", "x");
  const char *const *paths = NULL;
  size_t n = 0;
  for (int i = 0; i < 100 && n == 0; ++i) {
    os_sleep_ms(20);
    n = watch_take(w, &paths);
  }
  UT_ASSERT(has(paths, n, "b.css"));
  teardown();
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(rejects_bad_arguments),
      UT_CASE(reports_a_changed_file),
      UT_CASE(bursts_are_debounced_into_one_batch),
      UT_CASE(subfolders_use_forward_slashes),
      UT_CASE(folders_made_together_with_their_files),
      UT_CASE(renames_report_the_new_name),
      UT_CASE(utf8_names),
      UT_CASE(destroy_with_pending_changes),
      UT_CASE(no_callback_is_fine),
  };
  ut_set_teardown(teardown);
  return ut_run("watch", cases, UT_COUNT(cases));
}
