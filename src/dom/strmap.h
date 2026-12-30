/*
 * strmap.h - an open-addressing hash map from byte strings to a growable
 * list of pointers. Keys are copied. Used for the id and class indexes.
 * Private to src/dom (exposed to its tests).
 */
#ifndef STRMAP_H
#define STRMAP_H

#include <stddef.h>
#include <stdint.h>

typedef struct strmap_entry
{
    char *key; /* NULL = empty slot */
    size_t key_len;
    uint64_t hash;
    void **values;
    size_t count, capacity;
} strmap_entry;

typedef struct strmap
{
    strmap_entry *slots;
    size_t capacity; /* power of two, 0 when empty */
    size_t size;     /* number of keys */
} strmap;

void strmap_init (strmap *m);
void strmap_free (strmap *m);
/* Removes every key; keeps the slot array. */
void strmap_clear (strmap *m);

/* Appends `value` to the list for `key`. Returns 0 on allocation failure. */
int strmap_add (strmap *m, const char *key, size_t key_len, void *value);

/* The values for `key` in insertion order, or NULL (and *count = 0). */
void *const *strmap_get (const strmap *m, const char *key, size_t key_len,
                         size_t *count);

#endif /* STRMAP_H */
