/*
 * watch_test.c - the directory watcher against a real temporary folder.
 */
#include "watch.h"
#include "ut.h"

#include <stdio.h>
#include <string.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

static char dir[MAX_PATH];
static watch *w;
static HANDLE ready; /* set by the notify callback */
static volatile LONG notifies;

static void on_notify(void *ud) {
  (void)ud;
  InterlockedIncrement(&notifies);
  SetEvent(ready);
}

static void remove_tree(const char *path) {
  char pattern[MAX_PATH];
  snprintf(pattern, sizeof pattern, "%s\\*", path);
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA(pattern, &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
        continue;
      char child[MAX_PATH];
      snprintf(child, sizeof child, "%s\\%s", path, fd.cFileName);
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        remove_tree(child);
      else
        DeleteFileA(child);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
  }
  RemoveDirectoryA(path);
}

static void teardown(void) {
  watch_destroy(w);
  w = NULL;
  if (ready != NULL)
    CloseHandle(ready);
  ready = NULL;
  if (dir[0])
    remove_tree(dir);
  dir[0] = '\0';
}

static void setup(unsigned debounce_ms) {
  teardown();
  char tmp[MAX_PATH];
  GetTempPathA(sizeof tmp, tmp);
  snprintf(dir, sizeof dir, "%sui_watch_%lu_%lu", tmp, GetCurrentProcessId(),
           GetTickCount());
  UT_ASSERT(CreateDirectoryA(dir, NULL));
  ready = CreateEventA(NULL, FALSE, FALSE, NULL);
  notifies = 0;
  UT_ASSERT_EQ_INT(WATCH_OK,
                   watch_create(dir, debounce_ms, on_notify, NULL, &w));
}

static void write_file(const char *name, const char *text) {
  char path[MAX_PATH];
  snprintf(path, sizeof path, "%s\\%s", dir, name);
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
                   watch_create("C:\\no\\such\\folder\\here", 10, NULL, NULL,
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
  UT_ASSERT_EQ_UINT(WAIT_OBJECT_0, WaitForSingleObject(ready, 3000));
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
  DWORD t0 = GetTickCount();
  for (int i = 0; i < 5; ++i) {
    write_file("index.html", "<p>x</p>");
    write_file("app.css", "p {}");
    Sleep(20);
  }
  DWORD last_write = GetTickCount();
  UT_ASSERT_EQ_UINT(WAIT_OBJECT_0, WaitForSingleObject(ready, 3000));
  DWORD fired = GetTickCount();
  /* one notification, at least the debounce delay after the last write */
  UT_ASSERT(fired - last_write >= 100);
  Sleep(300);
  UT_ASSERT_EQ_INT(1, (int)notifies);
  const char *const *paths = NULL;
  size_t n = watch_take(w, &paths);
  UT_ASSERT_EQ_UINT(2, n); /* each file once */
  UT_ASSERT(has(paths, n, "index.html"));
  UT_ASSERT(has(paths, n, "app.css"));
  (void)t0;
  teardown();
}

UT_TEST(subfolders_use_forward_slashes) {
  setup(20);
  char sub[MAX_PATH];
  snprintf(sub, sizeof sub, "%s\\css", dir);
  UT_ASSERT(CreateDirectoryA(sub, NULL));
  /* let the folder creation settle into its own batch */
  WaitForSingleObject(ready, 1000);
  Sleep(50);
  const char *const *paths = NULL;
  watch_take(w, &paths);
  write_file("css\\theme.css", "a {}");
  UT_ASSERT_EQ_UINT(WAIT_OBJECT_0, WaitForSingleObject(ready, 3000));
  size_t n = watch_take(w, &paths);
  UT_ASSERT(has(paths, n, "css/theme.css"));
  teardown();
}

UT_TEST(renames_report_the_new_name) {
  /* editors often save to a temporary file and rename it over the old */
  setup(20);
  write_file("page.tmp", "<p>new</p>");
  char from[MAX_PATH], to[MAX_PATH];
  snprintf(from, sizeof from, "%s\\page.tmp", dir);
  snprintf(to, sizeof to, "%s\\page.html", dir);
  UT_ASSERT(MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING));
  const char *const *paths = NULL;
  size_t n = 0;
  for (int i = 0; i < 10 && !has(paths, n, "page.html"); ++i) {
    WaitForSingleObject(ready, 300);
    n = watch_take(w, &paths);
  }
  UT_ASSERT(has(paths, n, "page.html"));
  teardown();
}

UT_TEST(utf8_names) {
  setup(20);
  /* a Hebrew file name, created through the wide API */
  char path8[MAX_PATH];
  snprintf(path8, sizeof path8, "%s\\\xD7\xA9.css", dir);
  wchar_t wpath[MAX_PATH];
  MultiByteToWideChar(CP_UTF8, 0, path8, -1, wpath, MAX_PATH);
  HANDLE h = CreateFileW(wpath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, NULL);
  UT_ASSERT(h != INVALID_HANDLE_VALUE);
  CloseHandle(h);
  const char *const *paths = NULL;
  size_t n = 0;
  for (int i = 0; i < 10 && !has(paths, n, "\xD7\xA9.css"); ++i) {
    WaitForSingleObject(ready, 300);
    n = watch_take(w, &paths);
  }
  UT_ASSERT(has(paths, n, "\xD7\xA9.css"));
  teardown();
}

UT_TEST(destroy_with_pending_changes) {
  setup(5000); /* never fires during the test */
  write_file("a.css", "x");
  Sleep(50);
  watch_destroy(w);
  w = NULL;
  UT_ASSERT_EQ_INT(0, (int)notifies);
  teardown();
}

UT_TEST(no_callback_is_fine) {
  teardown();
  char tmp[MAX_PATH];
  GetTempPathA(sizeof tmp, tmp);
  snprintf(dir, sizeof dir, "%sui_watch_nc_%lu", tmp, GetCurrentProcessId());
  UT_ASSERT(CreateDirectoryA(dir, NULL));
  UT_ASSERT_EQ_INT(WATCH_OK, watch_create(dir, 10, NULL, NULL, &w));
  write_file("b.css", "x");
  const char *const *paths = NULL;
  size_t n = 0;
  for (int i = 0; i < 100 && n == 0; ++i) {
    Sleep(20);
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
      UT_CASE(renames_report_the_new_name),
      UT_CASE(utf8_names),
      UT_CASE(destroy_with_pending_changes),
      UT_CASE(no_callback_is_fine),
  };
  ut_set_teardown(teardown);
  return ut_run("watch", cases, UT_COUNT(cases));
}
