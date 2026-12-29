/*
 * ui_mem.h - the allocator every part of the library uses.
 *
 * By default the library allocates with the C runtime. An embedder can
 * hand it other functions (an arena, a tracking allocator, the host
 * language's heap) with ui_set_allocator, once, before anything else is
 * called. Everything goes through them: the library's own code and the
 * libraries inside it (lexbor, FreeType, HarfBuzz, SheenBidi,
 * libunibreak, zlib, libpng, libjpeg-turbo, libwebp, stb_image). The
 * Vulkan driver keeps its own heap, and so does FFmpeg.
 *
 * Memory the library hands out for the caller to keep (dom_text_content,
 * plat_clipboard_get_text, ...) is freed with ui_mem_free.
 */
#ifndef UI_MEM_H
#define UI_MEM_H

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* All three are called from any thread the library uses (the thread pool,
     * the file watcher), so they must be thread-safe. alloc and realloc return
     * NULL on failure and never see a size of 0; realloc never sees a NULL
     * pointer, free never sees NULL. */
    typedef struct ui_allocator
    {
        void *(*alloc) (void *userdata, size_t size);
        void *(*realloc) (void *userdata, void *ptr, size_t size);
        void (*free) (void *userdata, void *ptr);
        void *userdata;
    } ui_allocator;

    typedef enum ui_mem_status
    {
        UI_MEM_OK = 0,
        UI_MEM_INVALID, /* a function is missing */
        UI_MEM_IN_USE   /* the library has already allocated: too late */
    } ui_mem_status;

    /* Installs `allocator` (copied; NULL: the C runtime). Only before the
     * first allocation; call it first thing, from one thread. */
    ui_mem_status ui_set_allocator (const ui_allocator *allocator);

    /* C semantics, through the installed allocator. A size of 0 allocates a
     * small block; ui_mem_realloc(p, 0) keeps p alive (as a small block). */
    void *ui_mem_malloc (size_t size);
    void *ui_mem_calloc (size_t count, size_t size);
    void *ui_mem_realloc (void *ptr, size_t size);
    void ui_mem_free (void *ptr);        /* accepts NULL */
    char *ui_mem_strdup (const char *s); /* NULL for NULL */

#ifdef __cplusplus
}
#endif

#endif /* UI_MEM_H */
