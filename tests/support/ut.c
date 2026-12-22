#include "ut.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

#if defined(_MSC_VER) && defined(_DEBUG) && !defined(__SANITIZE_ADDRESS__)
#define UT_CRT_LEAK_CHECK 1
#include <crtdbg.h>
#else
#define UT_CRT_LEAK_CHECK 0
#endif

/* LeakSanitizer plays the CRT debug heap's part on Linux. */
#if defined(__has_feature)
#if __has_feature(address_sanitizer) && !defined(__SANITIZE_ADDRESS__)
#define __SANITIZE_ADDRESS__ 1 /* clang */
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) && defined(__linux__)
#define UT_LSAN 1
#include <sanitizer/lsan_interface.h>
#else
#define UT_LSAN 0
#endif

typedef enum { UT_PASS, UT_FAILED, UT_SKIPPED } ut_result;

static jmp_buf ut_jump;
static ut_result ut_current;

int ut_str_eq_(const char *a, const char *b) {
  if (a == NULL || b == NULL)
    return a == b;
  return strcmp(a, b) == 0;
}

_Noreturn void ut_fail(const char *file, int line, const char *fmt, ...) {
  va_list ap;
  fprintf(stderr, "    %s(%d): ", file, line);
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  ut_current = UT_FAILED;
  longjmp(ut_jump, 1);
}

_Noreturn void ut_skip(const char *file, int line, const char *reason) {
  fprintf(stderr, "    %s(%d): skipped: %s\n", file, line, reason);
  ut_current = UT_SKIPPED;
  longjmp(ut_jump, 1);
}

static void ut_setup_crt(void) {
#if UT_CRT_LEAK_CHECK
  /* Report to stderr instead of popping modal dialogs, so CI never hangs. */
  _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  /* Track allocations, check heap integrity every 64 allocations and after each test (checking
   * on every one is quadratic: the DOM suite makes ~10^5 small allocations),
   * and dump any leak still present when the process exits. The ASan build
   * catches corruption exactly where it happens. */
  /* The frequency lives in the flag's high 16 bits. */
  _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF | (64 << 16));
#endif
#ifdef _WIN32
  /* No "abort/retry/ignore" or WER dialogs on crash. */
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
  /* Unbuffered output: no lazily-allocated stdio buffers inside a test. */
  setvbuf(stdout, NULL, _IONBF, 0);
  setvbuf(stderr, NULL, _IONBF, 0);
}

static ut_fn ut_teardown_fn;

void ut_set_teardown(ut_fn fn) { ut_teardown_fn = fn; }

int ut_run(const char *suite, const ut_case *cases, size_t count) {
  volatile size_t passed = 0, failed = 0, skipped = 0; /* kept by longjmp */
  ut_setup_crt();
  printf("[suite] %s (%zu tests)\n", suite, count);

  for (size_t i = 0; i < count; ++i) {
#if UT_CRT_LEAK_CHECK
    _CrtMemState before, after, diff;
    _CrtMemCheckpoint(&before);
#endif
    ut_current = UT_PASS;
    if (setjmp(ut_jump) == 0)
      cases[i].fn();
    if (ut_teardown_fn != NULL) {
      ut_result saved = ut_current;
      ut_current = UT_PASS;
      if (setjmp(ut_jump) == 0)
        ut_teardown_fn();
      if (saved != UT_PASS)
        ut_current = saved;
    }

    if (ut_current == UT_PASS) {
#if UT_CRT_LEAK_CHECK
      if (!_CrtCheckMemory()) {
        fprintf(stderr, "    heap corruption detected in %s\n", cases[i].name);
        ut_current = UT_FAILED;
      }
      _CrtMemCheckpoint(&after);
      if (_CrtMemDifference(&diff, &before, &after) &&
          (diff.lCounts[_NORMAL_BLOCK] > 0 || diff.lCounts[_CLIENT_BLOCK] > 0)) {
        fprintf(stderr, "    memory leak detected in %s:\n", cases[i].name);
        _CrtMemDumpStatistics(&diff);
        _CrtMemDumpAllObjectsSince(&before);
        ut_current = UT_FAILED;
      }
#endif
#if UT_LSAN
      if (__lsan_do_recoverable_leak_check() != 0) {
        fprintf(stderr, "    memory leak detected in %s\n", cases[i].name);
        ut_current = UT_FAILED;
      }
#endif
    }
    switch (ut_current) {
    case UT_PASS:
      ++passed;
      printf("  [ ok ] %s\n", cases[i].name);
      break;
    case UT_SKIPPED:
      ++skipped;
      printf("  [skip] %s\n", cases[i].name);
      break;
    case UT_FAILED:
      ++failed;
      printf("  [FAIL] %s\n", cases[i].name);
      break;
    }
  }
  printf("[suite] %s: %zu passed, %zu failed, %zu skipped\n", suite, passed,
         failed, skipped);
  return failed == 0 ? 0 : 1;
}
