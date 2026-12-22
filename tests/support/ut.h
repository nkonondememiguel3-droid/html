/*
 * ut.h - a tiny unit-test framework for the project's C tests.
 *
 * Every test runs with a heap check around it: in MSVC debug builds the CRT
 * debug heap snapshots the heap before and after the test, and any block
 * still allocated afterwards fails the test and is dumped with its allocation
 * number (use _CrtSetBreakAlloc(n) to break on it). Under AddressSanitizer
 * the sanitizer reports memory errors instead, and on Linux its leak checker
 * runs after every test.
 *
 * Usage:
 *   UT_TEST(adds_numbers) { UT_ASSERT_EQ_INT(4, 2 + 2); }
 *   int main(void) {
 *     static const ut_case cases[] = { UT_CASE(adds_numbers) };
 *     return ut_run("math", cases, UT_COUNT(cases));
 *   }
 */
#ifndef UT_H
#define UT_H

#include <stddef.h>
#include <stdint.h>

typedef void (*ut_fn)(void);

typedef struct ut_case {
  const char *name;
  ut_fn fn;
} ut_case;

#define UT_TEST(name) static void name(void)
#define UT_CASE(name) {#name, name}
#define UT_COUNT(arr) (sizeof(arr) / sizeof((arr)[0]))

/* Runs every case; returns 0 when all pass, 1 otherwise (CTest exit code). */
int ut_run(const char *suite, const ut_case *cases, size_t count);

/* What a test program returns when nothing in it can run here; CTest then
 * lists it as skipped. */
#define UT_SKIP_CODE 77

/* Optional: called after every test, including failed ones (a failed
 * assertion skips the rest of the test body), before the leak check. Use
 * it to free shared fixtures so one failure cannot leak into the next
 * test. Pass NULL to remove. */
void ut_set_teardown(ut_fn fn);

/* Internal: record a failure and abort the current test. */
_Noreturn void ut_fail(const char *file, int line, const char *fmt, ...);
/* Internal: mark the current test as skipped and abort it. */
_Noreturn void ut_skip(const char *file, int line, const char *reason);

#define UT_ASSERT(cond)                                                        \
  do {                                                                         \
    if (!(cond))                                                               \
      ut_fail(__FILE__, __LINE__, "assertion failed: %s", #cond);              \
  } while (0)

#define UT_ASSERT_MSG(cond, ...)                                               \
  do {                                                                         \
    if (!(cond))                                                               \
      ut_fail(__FILE__, __LINE__, __VA_ARGS__);                                \
  } while (0)

#define UT_ASSERT_EQ_INT(expected, actual)                                     \
  do {                                                                         \
    long long ut_e_ = (long long)(expected), ut_a_ = (long long)(actual);      \
    if (ut_e_ != ut_a_)                                                        \
      ut_fail(__FILE__, __LINE__, "%s == %s: expected %lld, got %lld",         \
              #expected, #actual, ut_e_, ut_a_);                               \
  } while (0)

#define UT_ASSERT_EQ_UINT(expected, actual)                                    \
  do {                                                                         \
    unsigned long long ut_e_ = (unsigned long long)(expected);                 \
    unsigned long long ut_a_ = (unsigned long long)(actual);                   \
    if (ut_e_ != ut_a_)                                                        \
      ut_fail(__FILE__, __LINE__, "%s == %s: expected %llu, got %llu",         \
              #expected, #actual, ut_e_, ut_a_);                               \
  } while (0)

#define UT_ASSERT_EQ_STR(expected, actual)                                     \
  do {                                                                         \
    const char *ut_e_ = (expected), *ut_a_ = (actual);                         \
    if (!ut_str_eq_(ut_e_, ut_a_))                                             \
      ut_fail(__FILE__, __LINE__, "%s == %s: expected \"%s\", got \"%s\"",     \
              #expected, #actual, ut_e_ ? ut_e_ : "(null)",                    \
              ut_a_ ? ut_a_ : "(null)");                                       \
  } while (0)

#define UT_ASSERT_NULL(ptr) UT_ASSERT_MSG((ptr) == NULL, "%s is not NULL", #ptr)
#define UT_ASSERT_NOT_NULL(ptr)                                                \
  UT_ASSERT_MSG((ptr) != NULL, "%s is NULL", #ptr)

#define UT_SKIP(reason) ut_skip(__FILE__, __LINE__, (reason))

int ut_str_eq_(const char *a, const char *b);

#endif /* UT_H */
