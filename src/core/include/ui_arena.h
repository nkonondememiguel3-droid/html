/*
 * ui_arena.h - bulk allocation for data that dies all at once.
 *
 * A thin layer over vmbla(virtual-memory-backed linear arena):
 * the reserve is address space only, and pages are committed in 64 KiB
 * steps as pushes reach them, so one arena is one contiguous block that
 * never moves. Pushes of one size line up as a flat array.
 *
 * Use an arena for memory with one lifetime: everything a layout pass
 * builds, scratch of one style pass, one frame. Objects freed one by one
 * (DOM nodes, caches that evict) belong to ui_mem instead.
 *
 * The memory comes from the OS (VirtualAlloc, mmap), not from
 * ui_set_allocator. Under ASan, memory not handed out (and everything after a
 * reset) is poisoned, so stale pointers into an arena are caught.
 */
#ifndef UI_ARENA_H
#define UI_ARENA_H

#include <stddef.h>
#include <stdint.h>

#include "vmbla.h"

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct ui_arena
    {
        arena_t a;
        size_t
            dirty; /* bytes written to since init: reset leaves them dirty */
    } ui_arena;

    /* Reserves `reserve` bytes of address space (rounded up to pages). A
     * zeroed ui_arena is "not initialised"; destroy accepts it. */
    int ui_arena_init (ui_arena *arena, size_t reserve);
    void ui_arena_destroy (ui_arena *arena); /* accepts NULL */

    /* Zeroed memory, aligned to `align` (a power of two); NULL when the
     * reserve is used up or the OS refuses to commit. */
    void *ui_arena_push (ui_arena *arena, size_t size, size_t align);

    /* Resizes `p` (`old` bytes, the result of a push or grow on this arena)
     * to `size` bytes. The last block in the arena grows where it is;
     * anything else is copied to a new block (the old one stays until reset).
     * The added bytes are zeroed. p == NULL pushes. */
    void *ui_arena_grow (ui_arena *arena, void *p, size_t old, size_t size,
                         size_t align);

    /* Forgets every push; the committed pages are kept for reuse. */
    void ui_arena_reset (ui_arena *arena); /* accepts NULL */
    size_t ui_arena_used (const ui_arena *arena);

    /* Testing: when set, asked before each reserve (ui_arena_init) and each
     * fresh commit; nonzero refuses it, as the OS would when out of memory.
     * Process-wide; NULL clears. */
    void ui_arena_set_fail_hook (int (*fail) (void *userdata), void *userdata);

    /* Testing: arenas initialised and not yet destroyed, process-wide (their
     * memory is the OS's, so allocator hooks cannot see a forgotten one). */
    long ui_arena_live (void);

#define UI_ARENA_PUSH(a, T)                                                   \
    ((T *)ui_arena_push ((a), sizeof (T), _Alignof (T)))
#define UI_ARENA_PUSH_N(a, T, n)                                              \
    ((T *)ui_arena_push_n ((a), (n), sizeof (T), _Alignof (T)))

    /* `count` elements of `size` bytes, overflow-checked. */
    void *ui_arena_push_n (ui_arena *arena, size_t count, size_t size,
                           size_t align);

#ifdef __cplusplus
}
#endif

#endif /* UI_ARENA_H */
