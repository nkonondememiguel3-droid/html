/*
 * plat_internal.h - OS-independent helpers shared by platform backends.
 * Exposed to the platform tests; not part of the public interface.
 */
#ifndef PLAT_INTERNAL_H
#define PLAT_INTERNAL_H

#include "plat.h"

#include <stddef.h>
#include <stdint.h>

/* Fixed-capacity FIFO of events. When full, the oldest event is dropped,
 * except that consecutive resizes are coalesced into one (only the final
 * size matters), so a window drag never floods the queue. */
#define PLAT_EVENT_QUEUE_CAP 128

typedef struct plat_event_queue {
  plat_event items[PLAT_EVENT_QUEUE_CAP];
  size_t head;  /* index of the oldest item */
  size_t count;
  uint64_t dropped;
} plat_event_queue;

void plat_queue_init(plat_event_queue *q);
void plat_queue_push(plat_event_queue *q, const plat_event *ev);
int plat_queue_pop(plat_event_queue *q, plat_event *ev);

/* UTF-8 <-> UTF-16 conversion. Both return the number of code units the
 * full conversion needs (excluding the terminator), or (size_t)-1 when the
 * input is malformed. Output is truncated to `cap` units and always
 * NUL-terminated when cap > 0. Truncation never splits a code point. */
size_t plat_utf8_to_utf16(const char *src, uint16_t *dst, size_t cap);
size_t plat_utf16_to_utf8(const uint16_t *src, char *dst, size_t cap);

/* A growing list of paths, and the block plat_pick_files returns. */
typedef struct plat_path_list {
  char *bytes; /* the strings, one after the other */
  size_t used, cap, count;
  int nomem;
} plat_path_list;
void plat_paths_add(plat_path_list *l, const char *path, size_t len);
/* Turns it into the result and frees it. */
plat_status plat_paths_finish(plat_path_list *l, char ***paths,
                              size_t *count);

#endif /* PLAT_INTERNAL_H */
