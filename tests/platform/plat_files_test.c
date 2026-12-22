/*
 * plat_files_test.c - the file dialog, with a program in zenity's place that
 * answers by itself. (No session bus is given, so the desktop's portal is
 * not asked; there is nobody to click on it.)
 */
#include "plat.h"
#include "ui_mem.h"
#include "ui_os.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32

static char dir[400];

static void teardown(void) {
  if (dir[0] != '\0')
    os_remove_tree(dir);
  dir[0] = '\0';
}

/* Makes `name` on the PATH, nothing else being there, a script. */
static void fake(const char *name, const char *script) {
  char path[600];
  if (dir[0] == '\0') {
    UT_ASSERT(os_make_temp_dir("plat_files", dir, sizeof dir));
    setenv("PATH", dir, 1);
    setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nowhere", 1);
  }
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *f = fopen(path, "w");
  UT_ASSERT_NOT_NULL(f);
  fprintf(f, "#!/bin/sh\n%s\n", script);
  fclose(f);
  UT_ASSERT_EQ_INT(0, chmod(path, 0700));
}

UT_TEST(chosen_files_come_back) {
  /* its arguments first: they are no paths, so they are left out */
  char script[700];
  fake("true", "");
  snprintf(script, sizeof script,
           "for a; do echo \"$a\"; done > '%s/args'\n"
           "echo '/music/a b.mp3'; echo '/films/\xC3\xA9t\xC3\xA9.mp4'",
           dir);
  fake("zenity", script);
  static const plat_file_filter filters[] = {{"Media", "*.mp3;*.mp4"},
                                             {"All", "*"}};
  plat_pick_files_desc d = {0};
  d.title = "Open";
  d.filters = filters;
  d.filter_count = 2;
  d.multiple = 1;
  char **paths;
  size_t n;
  UT_ASSERT_EQ_INT(PLAT_OK, plat_pick_files(&d, &paths, &n));
  UT_ASSERT_EQ_UINT(2, n);
  UT_ASSERT_EQ_STR("/music/a b.mp3", paths[0]);
  UT_ASSERT_EQ_STR("/films/\xC3\xA9t\xC3\xA9.mp4", paths[1]);
  ui_mem_free(paths);
  char file[500], *args;
  size_t len;
  snprintf(file, sizeof file, "%s/args", dir);
  UT_ASSERT_EQ_INT(OS_FILE_OK, os_read_file(file, 1 << 20, &args, &len));
  UT_ASSERT(strstr(args, "--multiple\n") != NULL);
  UT_ASSERT(strstr(args, "--title=Open\n") != NULL);
  UT_ASSERT(strstr(args, "--file-filter=Media | *.[mM][pP]3 *.[mM][pP]4\n") !=
            NULL);
  UT_ASSERT(strstr(args, "--file-filter=All | *\n") != NULL);
  ui_mem_free(args);
}

UT_TEST(cancelling_gives_nothing) {
  char **paths = (char **)1;
  size_t n = 1;
  plat_pick_files_desc d = {0};
  fake("zenity", "echo /not/this; exit 1");
  UT_ASSERT_EQ_INT(PLAT_OK, plat_pick_files(&d, &paths, &n));
  UT_ASSERT_EQ_UINT(0, n);
  UT_ASSERT_NULL(paths);
}

UT_TEST(the_next_program_is_tried) {
  char **paths;
  size_t n;
  plat_pick_files_desc d = {0};
  fake("true", "");
  UT_ASSERT_EQ_INT(PLAT_ERR_OS, plat_pick_files(&d, &paths, &n));
  fake("kdialog", "echo /from/kde");
  UT_ASSERT_EQ_INT(PLAT_OK, plat_pick_files(&d, &paths, &n));
  UT_ASSERT_EQ_UINT(1, n);
  UT_ASSERT_EQ_STR("/from/kde", paths[0]);
  ui_mem_free(paths);
  UT_ASSERT_EQ_INT(PLAT_ERR_INVALID_ARG, plat_pick_files(NULL, &paths, &n));
}

static OS_THREAD_FN(cancel_soon, arg) {
  os_sleep_ms(150);
  os_atomic_swap(arg, 1);
  return 0;
}

UT_TEST(a_dialog_can_be_closed) {
  char **paths;
  size_t n;
  volatile long cancel = 0;
  plat_pick_files_desc d = {0};
  d.cancel = &cancel;
  fake("zenity", "exec /bin/sleep 30");
  os_thread t;
  UT_ASSERT(os_thread_start(&t, cancel_soon, (void *)&cancel));
  uint64_t start = os_ticks_ms();
  UT_ASSERT_EQ_INT(PLAT_OK, plat_pick_files(&d, &paths, &n));
  os_thread_join(t);
  UT_ASSERT_EQ_UINT(0, n);
  UT_ASSERT(os_ticks_ms() - start < 5000);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(chosen_files_come_back),
      UT_CASE(cancelling_gives_nothing),
      UT_CASE(the_next_program_is_tried),
      UT_CASE(a_dialog_can_be_closed),
  };
  ut_set_teardown(teardown);
  return ut_run("plat_files", cases, UT_COUNT(cases));
}

#else

int main(void) { return 0; } /* Explorer's dialog needs somebody to click */

#endif
