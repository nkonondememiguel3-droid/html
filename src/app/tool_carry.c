/*
 * tool_carry.c - see tool_carry.h.
 */
#include "tool_carry.h"

#include "bind_internal.h"

#include <string.h>

static int same_field(const html_field *a, const html_field *b) {
  return strcmp(a->name, b->name) == 0 && a->type == b->type &&
         a->size == b->size && a->at == b->at;
}

static int same_items(const html_table *a, const html_table *b) {
  int same = a->stride == b->stride && a->nfields == b->nfields &&
             a->is_pointer == b->is_pointer;
  for (int i = 0; same && i < a->nfields; ++i)
    same = same_field(&a->fields[i], &b->fields[i]);
  return same;
}

/* One item, field by field. */
static void carry_item(const html_table *from, const char *a,
                       const html_table *to, char *b) {
  for (int i = 0; i < to->nfields; ++i)
    for (int k = 0; k < from->nfields; ++k) {
      const html_field *f = &from->fields[k], *t = &to->fields[i];
      if (strcmp(f->name, t->name) != 0)
        continue;
      if (f->type == t->type && f->size == t->size) {
        memcpy(b + t->at, a + f->at, (size_t)t->size);
        continue;
      }
      /* another type: by its value */
      html_table one = *from, other = *to;
      one.at = (void *)(uintptr_t)a;
      other.at = b;
      one.count = other.count = NULL;
      ref r = {REF_FIELD, &one, f, 0, ""}, w = {REF_FIELD, &other, t, 0, ""};
      datum v = bind_get(NULL, &r, -1);
      if (v.type == 's')
        bind_set_text(NULL, &w, -1, v.s);
      else
        bind_set_number(NULL, &w, -1, bind_number(&v));
    }
}

static void set_count(const html_table *t, long long n) {
  html_field f = {"", t->count_type, t->count_size, 0};
  html_table one = {0};
  one.at = t->count;
  one.fields = &f;
  ref r = {REF_FIELD, &one, &f, 0, ""};
  bind_set_number(NULL, &r, -1, (double)n);
}

static void carry_table(const html_table *from, const html_table *to) {
  if (to->count == NULL) {
    if (same_items(from, to))
      memcpy(to->at, from->at, to->size);
    else
      carry_item(from, from->at, to, to->at);
    return;
  }
  long long n, room = (long long)(to->size / to->stride);
  const char *a = bind_data(from, &n);
  if (to->is_pointer) {
    if (same_items(from, to)) {
      memcpy(to->at, from->at, sizeof(void *));
      set_count(to, n);
    }
    return;
  }
  if (n > room)
    n = room;
  for (long long i = 0; i < n; ++i) {
    char *b = (char *)to->at + (size_t)i * to->stride;
    if (same_items(from, to))
      memcpy(b, a + (size_t)i * from->stride, to->stride);
    else
      carry_item(from, a + (size_t)i * from->stride, to, b);
  }
  set_count(to, n);
}

void html_carry(const html_module *from, html_module *to) {
  for (int lists = 0; lists < 2; ++lists)
    for (html_table *t = lists ? to->lists : to->states; t; t = t->next)
      for (html_table *f = lists ? from->lists : from->states; f; f = f->next)
        if (strcmp(f->name, t->name) == 0)
          carry_table(f, t);
}
