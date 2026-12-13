/*
 * mem.c - the library's allocator (see ui_mem.h).
 */
#include "ui_mem.h"

#include <stdlib.h>
#include <string.h>

static void *crt_alloc(void *ud, size_t size) {
  (void)ud;
  return malloc(size);
}
static void *crt_realloc(void *ud, void *p, size_t size) {
  (void)ud;
  return realloc(p, size);
}
static void crt_free(void *ud, void *p) {
  (void)ud;
  free(p);
}

/* Written once, before any other call (see ui_set_allocator); read-only
 * afterwards, so threads need no synchronization. */
static ui_allocator g_alloc = {crt_alloc, crt_realloc, crt_free, NULL};
static volatile int g_used;

ui_mem_status ui_set_allocator(const ui_allocator *allocator) {
  if (g_used)
    return UI_MEM_IN_USE;
  if (allocator == NULL) {
    g_alloc.alloc = crt_alloc;
    g_alloc.realloc = crt_realloc;
    g_alloc.free = crt_free;
    g_alloc.userdata = NULL;
    return UI_MEM_OK;
  }
  if (allocator->alloc == NULL || allocator->realloc == NULL ||
      allocator->free == NULL)
    return UI_MEM_INVALID;
  g_alloc = *allocator;
  return UI_MEM_OK;
}

void *ui_mem_malloc(size_t size) {
  if (!g_used)
    g_used = 1;
  return g_alloc.alloc(g_alloc.userdata, size ? size : 1);
}

void *ui_mem_calloc(size_t count, size_t size) {
  if (size != 0 && count > (size_t)-1 / size)
    return NULL;
  void *p = ui_mem_malloc(count * size);
  if (p != NULL)
    memset(p, 0, count * size);
  return p;
}

void *ui_mem_realloc(void *ptr, size_t size) {
  if (ptr == NULL)
    return ui_mem_malloc(size);
  return g_alloc.realloc(g_alloc.userdata, ptr, size ? size : 1);
}

void ui_mem_free(void *ptr) {
  if (ptr != NULL)
    g_alloc.free(g_alloc.userdata, ptr);
}

char *ui_mem_strdup(const char *s) {
  if (s == NULL)
    return NULL;
  size_t n = strlen(s) + 1;
  char *d = ui_mem_malloc(n);
  if (d != NULL)
    memcpy(d, s, n);
  return d;
}
