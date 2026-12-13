/*
 * arena_test.c - ui_arena, the bulk allocator over vmbla (miguel's
 * virtual-memory-backed linear arena).
 */
#include "ui_arena.h"
#include "ut.h"

#include <stdint.h>
#include <string.h>

static ui_arena a;

static void teardown(void) {
  ui_arena_set_fail_hook(NULL, NULL);
  ui_arena_destroy(&a);
}

UT_TEST(pushes_are_zeroed_and_aligned) {
  UT_ASSERT(ui_arena_init(&a, 1 << 20));
  for (size_t align = 1; align <= 64; align *= 2) {
    unsigned char *p = ui_arena_push(&a, 3, align);
    UT_ASSERT_NOT_NULL(p);
    UT_ASSERT_EQ_UINT(0, (uintptr_t)p % align);
    UT_ASSERT(p[0] == 0 && p[1] == 0 && p[2] == 0);
    memset(p, 0xAB, 3);
  }
}

UT_TEST(same_size_pushes_form_a_flat_array) {
  UT_ASSERT(ui_arena_init(&a, 1 << 20));
  typedef struct {
    double d;
    int i;
  } rec;
  rec *first = UI_ARENA_PUSH(&a, rec);
  for (int i = 1; i < 1000; ++i) {
    rec *r = UI_ARENA_PUSH(&a, rec);
    UT_ASSERT(r == first + i);
    r->i = i;
  }
  UT_ASSERT_EQ_INT(999, first[999].i);
}

UT_TEST(the_last_block_grows_in_place) {
  UT_ASSERT(ui_arena_init(&a, 1 << 20));
  int *p = UI_ARENA_PUSH_N(&a, int, 4);
  p[3] = 7;
  int *q = ui_arena_grow(&a, p, 4 * sizeof *p, 100 * sizeof *p, sizeof *p);
  UT_ASSERT(q == p); /* nothing pushed since: extended where it is */
  UT_ASSERT_EQ_INT(7, q[3]);
  UT_ASSERT_EQ_INT(0, q[99]); /* the new part is zeroed */
  (void)UI_ARENA_PUSH(&a, int);
  int *r = ui_arena_grow(&a, q, 100 * sizeof *q, 200 * sizeof *q, sizeof *q);
  UT_ASSERT(r != q); /* not the last any more: copied */
  UT_ASSERT_EQ_INT(7, r[3]);
  UT_ASSERT_EQ_INT(0, r[199]);
  /* growing NULL is a push */
  int *s = ui_arena_grow(&a, NULL, 0, 8 * sizeof *s, sizeof *s);
  UT_ASSERT(s != NULL && s[7] == 0);
}

UT_TEST(reset_reuses_the_memory_zeroed) {
  UT_ASSERT(ui_arena_init(&a, 1 << 20));
  unsigned char *p = ui_arena_push(&a, 1000, 16);
  memset(p, 0xFF, 1000);
  UT_ASSERT(ui_arena_used(&a) >= 1000);
  ui_arena_reset(&a);
  UT_ASSERT_EQ_UINT(0, ui_arena_used(&a));
  unsigned char *q = ui_arena_push(&a, 1000, 16);
  UT_ASSERT(q == p);
  for (int i = 0; i < 1000; ++i)
    UT_ASSERT(q[i] == 0);
}

UT_TEST(refuses_more_than_the_reserve) {
  UT_ASSERT(ui_arena_init(&a, 1 << 16));
  UT_ASSERT_NULL(ui_arena_push(&a, (size_t)1 << 20, 1));
  UT_ASSERT_NULL(ui_arena_push(&a, SIZE_MAX - 8, 1));
  UT_ASSERT_NULL(UI_ARENA_PUSH_N(&a, double, SIZE_MAX / 4));
  UT_ASSERT_NOT_NULL(ui_arena_push(&a, 100, 1)); /* still usable */
}

static int fail_always(void *ud) {
  ++*(int *)ud;
  return 1;
}

UT_TEST(the_fail_hook_refuses_reserves_and_fresh_commits) {
  UT_ASSERT(ui_arena_init(&a, 1 << 24));
  void *p = ui_arena_push(&a, 100, 8); /* commits the first chunk */
  UT_ASSERT_NOT_NULL(p);
  int calls = 0;
  ui_arena_set_fail_hook(fail_always, &calls);
  /* inside committed memory: no commit, no failure */
  UT_ASSERT_NOT_NULL(ui_arena_push(&a, 100, 8));
  UT_ASSERT_EQ_INT(0, calls);
  /* past it: the hook is asked and refuses */
  UT_ASSERT_NULL(ui_arena_push(&a, 1 << 20, 8));
  UT_ASSERT_EQ_INT(1, calls);
  /* and a reserve */
  ui_arena b;
  UT_ASSERT(!ui_arena_init(&b, 4096));
  UT_ASSERT_EQ_INT(2, calls);
  ui_arena_set_fail_hook(NULL, NULL);
  UT_ASSERT_NOT_NULL(ui_arena_push(&a, 1 << 20, 8));
}

UT_TEST(live_arenas_are_counted) {
  long before = ui_arena_live();
  UT_ASSERT(ui_arena_init(&a, 4096));
  UT_ASSERT_EQ_INT(before + 1, ui_arena_live());
  ui_arena_destroy(&a);
  ui_arena_destroy(&a); /* twice: once counted */
  UT_ASSERT_EQ_INT(before, ui_arena_live());
}

UT_TEST(bad_arguments) {
  UT_ASSERT(!ui_arena_init(NULL, 100));
  UT_ASSERT(!ui_arena_init(&a, 0));
  UT_ASSERT_NULL(ui_arena_push(NULL, 4, 4));
  ui_arena_reset(NULL);
  ui_arena_destroy(NULL);
  ui_arena_destroy(&a); /* never initialised: zeroed, fine */
  UT_ASSERT(ui_arena_init(&a, 4096));
  UT_ASSERT_NULL(ui_arena_push(&a, 4, 3)); /* not a power of two */
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(pushes_are_zeroed_and_aligned),
      UT_CASE(same_size_pushes_form_a_flat_array),
      UT_CASE(the_last_block_grows_in_place),
      UT_CASE(reset_reuses_the_memory_zeroed),
      UT_CASE(refuses_more_than_the_reserve),
      UT_CASE(the_fail_hook_refuses_reserves_and_fresh_commits),
      UT_CASE(live_arenas_are_counted),
      UT_CASE(bad_arguments),
  };
  ut_set_teardown(teardown);
  return ut_run("arena", cases, UT_COUNT(cases));
}
