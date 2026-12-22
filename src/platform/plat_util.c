#include "plat_internal.h"
#include "ui_mem.h"

#include <string.h>

/* --- event queue -------------------------------------------------------- */

void plat_queue_init(plat_event_queue *q) { memset(q, 0, sizeof *q); }

static plat_event *queue_back(plat_event_queue *q) {
  return &q->items[(q->head + q->count - 1) % PLAT_EVENT_QUEUE_CAP];
}

void plat_queue_push(plat_event_queue *q, const plat_event *ev) {
  if ((ev->type == PLAT_EV_RESIZE || ev->type == PLAT_EV_MOUSE_MOVE) &&
      q->count > 0 && queue_back(q)->type == ev->type) {
    *queue_back(q) = *ev;
    return;
  }
  if (q->count == PLAT_EVENT_QUEUE_CAP) {
    q->head = (q->head + 1) % PLAT_EVENT_QUEUE_CAP;
    --q->count;
    ++q->dropped;
  }
  q->items[(q->head + q->count) % PLAT_EVENT_QUEUE_CAP] = *ev;
  ++q->count;
}

int plat_queue_pop(plat_event_queue *q, plat_event *ev) {
  if (q->count == 0)
    return 0;
  *ev = q->items[q->head];
  q->head = (q->head + 1) % PLAT_EVENT_QUEUE_CAP;
  --q->count;
  return 1;
}

/* --- UTF conversion ----------------------------------------------------- */

#define UTF_BAD ((size_t)-1)

/* Decodes one code point from UTF-8. Returns its byte length, 0 at the end of
 * the string, or -1 if malformed. */
static int utf8_decode(const unsigned char *s, uint32_t *cp) {
  unsigned char c = s[0];
  if (c == 0)
    return 0;
  if (c < 0x80) {
    *cp = c;
    return 1;
  }
  int len;
  uint32_t min, v;
  if ((c & 0xE0) == 0xC0) {
    len = 2, min = 0x80, v = c & 0x1Fu;
  } else if ((c & 0xF0) == 0xE0) {
    len = 3, min = 0x800, v = c & 0x0Fu;
  } else if ((c & 0xF8) == 0xF0) {
    len = 4, min = 0x10000, v = c & 0x07u;
  } else {
    return -1; /* continuation byte or 0xF8.. */
  }
  for (int i = 1; i < len; ++i) {
    if ((s[i] & 0xC0) != 0x80) /* also catches the terminator */
      return -1;
    v = (v << 6) | (s[i] & 0x3Fu);
  }
  if (v < min || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF))
    return -1;
  *cp = v;
  return len;
}

size_t plat_utf8_to_utf16(const char *src, uint16_t *dst, size_t cap) {
  const unsigned char *s = (const unsigned char *)src;
  size_t needed = 0, written = 0;
  int truncated = 0;
  for (;;) {
    uint32_t cp;
    int n = utf8_decode(s, &cp);
    if (n == 0)
      break;
    if (n < 0)
      return UTF_BAD;
    s += n;
    size_t units = cp >= 0x10000 ? 2 : 1;
    if (!truncated && dst != NULL && written + units < cap) {
      if (units == 2) {
        cp -= 0x10000;
        dst[written++] = (uint16_t)(0xD800 + (cp >> 10));
        dst[written++] = (uint16_t)(0xDC00 + (cp & 0x3FF));
      } else {
        dst[written++] = (uint16_t)cp;
      }
    } else {
      truncated = 1;
    }
    needed += units;
  }
  if (dst != NULL && cap > 0)
    dst[written] = 0;
  return needed;
}

size_t plat_utf16_to_utf8(const uint16_t *src, char *dst, size_t cap) {
  size_t needed = 0, written = 0;
  int truncated = 0;
  for (size_t i = 0; src[i] != 0; ++i) {
    uint32_t cp = src[i];
    if (cp >= 0xD800 && cp <= 0xDBFF) {
      uint32_t lo = src[i + 1];
      if (lo < 0xDC00 || lo > 0xDFFF)
        return UTF_BAD;
      cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
      ++i;
    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
      return UTF_BAD;
    }
    unsigned char buf[4];
    size_t len;
    if (cp < 0x80) {
      buf[0] = (unsigned char)cp;
      len = 1;
    } else if (cp < 0x800) {
      buf[0] = (unsigned char)(0xC0 | (cp >> 6));
      buf[1] = (unsigned char)(0x80 | (cp & 0x3F));
      len = 2;
    } else if (cp < 0x10000) {
      buf[0] = (unsigned char)(0xE0 | (cp >> 12));
      buf[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
      buf[2] = (unsigned char)(0x80 | (cp & 0x3F));
      len = 3;
    } else {
      buf[0] = (unsigned char)(0xF0 | (cp >> 18));
      buf[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
      buf[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
      buf[3] = (unsigned char)(0x80 | (cp & 0x3F));
      len = 4;
    }
    if (!truncated && dst != NULL && written + len < cap) {
      memcpy(dst + written, buf, len);
      written += len;
    } else {
      truncated = 1;
    }
    needed += len;
  }
  if (dst != NULL && cap > 0)
    dst[written] = '\0';
  return needed;
}

/* --- lists of paths --------------------------------------------------------- */

void plat_paths_add(plat_path_list *l, const char *path, size_t len) {
  if (len == 0 || l->nomem)
    return;
  if (l->used + len + 1 > l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 1024;
    while (cap < l->used + len + 1)
      cap *= 2;
    char *b = ui_mem_realloc(l->bytes, cap);
    if (b == NULL) {
      l->nomem = 1;
      return;
    }
    l->bytes = b;
    l->cap = cap;
  }
  memcpy(l->bytes + l->used, path, len);
  l->bytes[l->used + len] = '\0';
  l->used += len + 1;
  ++l->count;
}

plat_status plat_paths_finish(plat_path_list *l, char ***paths,
                              size_t *count) {
  *paths = NULL;
  *count = 0;
  char **p = l->nomem || l->count == 0
                 ? NULL
                 : ui_mem_malloc(l->count * sizeof *p + l->used);
  if (p != NULL) {
    char *s = (char *)(p + l->count);
    memcpy(s, l->bytes, l->used);
    for (size_t i = 0; i < l->count; ++i, s += strlen(s) + 1)
      p[i] = s;
    *paths = p;
    *count = l->count;
  }
  int failed = l->nomem || (l->count > 0 && p == NULL);
  ui_mem_free(l->bytes);
  memset(l, 0, sizeof *l);
  return failed ? PLAT_ERR_NOMEM : PLAT_OK;
}
