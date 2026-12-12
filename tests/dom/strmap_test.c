#include "strmap.h"
#include "ut.h"

#include <stdio.h>
#include <string.h>

static int v1, v2, v3;

UT_TEST(empty_map_finds_nothing) {
  strmap m;
  size_t n = 99;
  strmap_init(&m);
  UT_ASSERT_NULL(strmap_get(&m, "x", 1, &n));
  UT_ASSERT_EQ_UINT(0, n);
  strmap_free(&m);
  strmap_free(&m); /* idempotent */
}

UT_TEST(values_keep_insertion_order) {
  strmap m;
  size_t n;
  strmap_init(&m);
  UT_ASSERT(strmap_add(&m, "card", 4, &v1));
  UT_ASSERT(strmap_add(&m, "card", 4, &v2));
  UT_ASSERT(strmap_add(&m, "big", 3, &v3));
  void *const *vals = strmap_get(&m, "card", 4, &n);
  UT_ASSERT_EQ_UINT(2, n);
  UT_ASSERT(vals[0] == &v1 && vals[1] == &v2);
  vals = strmap_get(&m, "big", 3, &n);
  UT_ASSERT_EQ_UINT(1, n);
  UT_ASSERT(vals[0] == &v3);
  UT_ASSERT_EQ_UINT(2, m.size);
  strmap_free(&m);
}

UT_TEST(keys_are_copied_and_length_bounded) {
  strmap m;
  size_t n;
  char key[] = "alphabet";
  strmap_init(&m);
  UT_ASSERT(strmap_add(&m, key, 5, &v1)); /* "alpha" */
  memset(key, 'z', sizeof key - 1);
  UT_ASSERT_NOT_NULL(strmap_get(&m, "alpha", 5, &n));
  UT_ASSERT_NULL(strmap_get(&m, "alphabet", 8, &n));
  UT_ASSERT_NULL(strmap_get(&m, "alph", 4, &n));
  strmap_free(&m);
}

UT_TEST(grows_with_many_keys) {
  strmap m;
  char key[32];
  size_t n;
  strmap_init(&m);
  for (int i = 0; i < 5000; ++i) {
    int len = snprintf(key, sizeof key, "id-%d", i);
    UT_ASSERT(strmap_add(&m, key, (size_t)len, &v1));
  }
  UT_ASSERT_EQ_UINT(5000, m.size);
  for (int i = 0; i < 5000; ++i) {
    int len = snprintf(key, sizeof key, "id-%d", i);
    UT_ASSERT_NOT_NULL(strmap_get(&m, key, (size_t)len, &n));
  }
  UT_ASSERT_NULL(strmap_get(&m, "id-5000", 7, &n));
  strmap_free(&m);
}

UT_TEST(clear_removes_all_keys) {
  strmap m;
  size_t n;
  strmap_init(&m);
  strmap_add(&m, "a", 1, &v1);
  strmap_add(&m, "b", 1, &v2);
  strmap_clear(&m);
  UT_ASSERT_EQ_UINT(0, m.size);
  UT_ASSERT_NULL(strmap_get(&m, "a", 1, &n));
  UT_ASSERT(strmap_add(&m, "a", 1, &v3));
  UT_ASSERT(strmap_get(&m, "a", 1, &n)[0] == &v3);
  strmap_free(&m);
}

UT_TEST(empty_key_is_a_valid_key) {
  strmap m;
  size_t n;
  strmap_init(&m);
  UT_ASSERT(strmap_add(&m, "", 0, &v1));
  UT_ASSERT_NOT_NULL(strmap_get(&m, "", 0, &n));
  strmap_free(&m);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(empty_map_finds_nothing),
      UT_CASE(values_keep_insertion_order),
      UT_CASE(keys_are_copied_and_length_bounded),
      UT_CASE(grows_with_many_keys),
      UT_CASE(clear_removes_all_keys),
      UT_CASE(empty_key_is_a_valid_key),
  };
  return ut_run("strmap", cases, UT_COUNT(cases));
}
