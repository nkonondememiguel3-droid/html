/*
 * arena.c - ui_arena over vmbla (see ui_arena.h).
 *
 * vmbla is used through arena_init, arena_allocate, arena_restore(.., 0)
 * and arena_destroy only: its arena_mark/arena_restore pair cannot
 * round-trip a mark at this version (the mark is rounded to the commit
 * chunk, and arena_restore takes it as a uint8_t), and nothing here needs
 * partial rewinds.
 */
#include "ui_arena.h"

#include <string.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/asan_interface.h>
#define POISON(p, n) __asan_poison_memory_region((p), (n))
#define UNPOISON(p, n) __asan_unpoison_memory_region((p), (n))
#else
#define POISON(p, n) ((void)(p), (void)(n))
#define UNPOISON(p, n) ((void)(p), (void)(n))
#endif

static volatile LONG g_live;
static int (*g_fail)(void *);
static void *g_fail_ud;

void ui_arena_set_fail_hook(int (*fail)(void *), void *userdata) {
  g_fail = fail;
  g_fail_ud = fail != NULL ? userdata : NULL;
}

int ui_arena_init(ui_arena *arena, size_t reserve) {
  if (arena == NULL)
    return 0;
  memset(arena, 0, sizeof *arena);
  if (reserve == 0 || (g_fail != NULL && g_fail(g_fail_ud)) ||
      !arena_init(&arena->a, reserve)) {
    memset(arena, 0, sizeof *arena);
    return 0;
  }
  InterlockedIncrement(&g_live);
  return 1;
}

long ui_arena_live(void) { return (long)g_live; }

void ui_arena_destroy(ui_arena *arena) {
  if (arena == NULL || arena->a.base == NULL)
    return;
  /* the pages go back to the OS: leave no poisoned shadow behind */
  UNPOISON(arena->a.base, arena->a.committed);
  arena_destroy(&arena->a);
  InterlockedDecrement(&g_live);
  memset(arena, 0, sizeof *arena);
}

static size_t align_up(size_t v, size_t align) {
  return (v + (align - 1)) & ~(align - 1);
}

void *ui_arena_push(ui_arena *arena, size_t size, size_t align) {
  if (arena == NULL || arena->a.base == NULL || align == 0 ||
      (align & (align - 1)) != 0)
    return NULL;
  arena_t *a = &arena->a;
  size_t start = align_up(a->used, align);
  if (start < a->used || start > a->reserved || size > a->reserved - start)
    return NULL;
  size_t end = start + size;
  if (end > a->committed && g_fail != NULL && g_fail(g_fail_ud))
    return NULL;
  size_t old_committed = a->committed;
  uint8_t *p = arena_allocate(a, size, align);
  if (p == NULL)
    return NULL;
  if (a->committed > old_committed) /* fresh pages: poisoned until pushed */
    POISON(a->base + old_committed, a->committed - old_committed);
  UNPOISON(p, size);
  /* fresh pages are zero; only memory used before a reset needs clearing */
  if (start < arena->dirty)
    memset(p, 0, (end < arena->dirty ? end : arena->dirty) - start);
  if (end > arena->dirty)
    arena->dirty = end;
  return p;
}

void *ui_arena_push_n(ui_arena *arena, size_t count, size_t size,
                      size_t align) {
  if (size != 0 && count > SIZE_MAX / size)
    return NULL;
  return ui_arena_push(arena, count * size, align);
}

void *ui_arena_grow(ui_arena *arena, void *p, size_t old, size_t size,
                    size_t align) {
  if (p == NULL)
    return ui_arena_push(arena, size, align);
  if (arena == NULL || size <= old)
    return p;
  arena_t *a = &arena->a;
  if ((uint8_t *)p + old == a->base + a->used) {
    /* the last block: extend it where it is */
    if (ui_arena_push(arena, size - old, 1) == NULL)
      return NULL;
    return p;
  }
  void *q = ui_arena_push(arena, size, align);
  if (q != NULL)
    memcpy(q, p, old);
  return q;
}

void ui_arena_reset(ui_arena *arena) {
  if (arena == NULL || arena->a.base == NULL)
    return;
  POISON(arena->a.base, arena->a.committed);
  arena_restore(&arena->a, 0); /* a full rewind: 0 survives the uint8_t */
}

size_t ui_arena_used(const ui_arena *arena) {
  return arena != NULL ? arena->a.used : 0;
}
