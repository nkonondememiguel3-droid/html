#include "strmap.h"
#include "ui_mem.h"

#include <stdlib.h>
#include <string.h>

#define STRMAP_MIN_CAPACITY 16

/* FNV-1a, 64-bit. Keys are short (ids, class names). */
static uint64_t
hash_bytes (const char *s, size_t n)
{
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i)
        {
            h ^= (unsigned char)s[i];
            h *= 1099511628211ull;
        }
    return h;
}

void
strmap_init (strmap *m)
{
    memset (m, 0, sizeof *m);
}

static void
free_entry (strmap_entry *e)
{
    ui_mem_free (e->key);
    ui_mem_free (e->values);
    memset (e, 0, sizeof *e);
}

void
strmap_clear (strmap *m)
{
    for (size_t i = 0; i < m->capacity; ++i)
        if (m->slots[i].key != NULL)
            free_entry (&m->slots[i]);
    m->size = 0;
}

void
strmap_free (strmap *m)
{
    strmap_clear (m);
    ui_mem_free (m->slots);
    strmap_init (m);
}

static strmap_entry *
find_slot (strmap_entry *slots, size_t capacity, uint64_t hash,
           const char *key, size_t len)
{
    size_t mask = capacity - 1;
    for (size_t i = (size_t)hash & mask;; i = (i + 1) & mask)
        {
            strmap_entry *e = &slots[i];
            if (e->key == NULL)
                return e;
            if (e->hash == hash && e->key_len == len
                && memcmp (e->key, key, len) == 0)
                return e;
        }
}

static int
grow (strmap *m)
{
    size_t cap = m->capacity ? m->capacity * 2 : STRMAP_MIN_CAPACITY;
    if (cap > SIZE_MAX / sizeof (strmap_entry))
        return 0;
    strmap_entry *slots = ui_mem_calloc (cap, sizeof *slots);
    if (slots == NULL)
        return 0;
    for (size_t i = 0; i < m->capacity; ++i)
        {
            strmap_entry *e = &m->slots[i];
            if (e->key != NULL)
                *find_slot (slots, cap, e->hash, e->key, e->key_len) = *e;
        }
    ui_mem_free (m->slots);
    m->slots = slots;
    m->capacity = cap;
    return 1;
}

int
strmap_add (strmap *m, const char *key, size_t key_len, void *value)
{
    /* Keep the load factor at or below 1/2: probes stay short. */
    if ((m->size + 1) * 2 > m->capacity && !grow (m))
        return 0;
    uint64_t h = hash_bytes (key, key_len);
    strmap_entry *e = find_slot (m->slots, m->capacity, h, key, key_len);
    if (e->key == NULL)
        {
            char *copy = ui_mem_malloc (key_len + 1);
            if (copy == NULL)
                return 0;
            memcpy (copy, key, key_len);
            copy[key_len] = '\0';
            e->key = copy;
            e->key_len = key_len;
            e->hash = h;
            ++m->size;
        }
    if (e->count == e->capacity)
        {
            size_t cap = e->capacity ? e->capacity * 2 : 1;
            void **v = ui_mem_realloc (e->values, cap * sizeof *v);
            if (v == NULL)
                return 0; /* the key stays, with its previous values */
            e->values = v;
            e->capacity = cap;
        }
    e->values[e->count++] = value;
    return 1;
}

void *const *
strmap_get (const strmap *m, const char *key, size_t key_len, size_t *count)
{
    *count = 0;
    if (m->capacity == 0)
        return NULL;
    strmap_entry *e = find_slot (m->slots, m->capacity,
                                 hash_bytes (key, key_len), key, key_len);
    if (e->key == NULL)
        return NULL;
    *count = e->count;
    return e->values;
}
