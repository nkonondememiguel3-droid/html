/*
 * ui_mem_redirect.h - force-included (/FI, -include) into the C libraries built
 * with the project (lexbor, SheenBidi, libunibreak), so their malloc,
 * calloc, realloc and free are the library's allocator. Object-like
 * macros, so `= malloc;` (lexbor's default hook) is redirected too.
 */
#ifndef UI_MEM_REDIRECT_H
#define UI_MEM_REDIRECT_H

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include "ui_mem.h"

#define malloc ui_mem_malloc
#define calloc ui_mem_calloc
#define realloc ui_mem_realloc
#define free ui_mem_free

#endif /* UI_MEM_REDIRECT_H */
