/*
 * textedit.c - see textedit.h.
 */
#include "ui_mem.h"
#include "textedit.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* --- UTF-8 ------------------------------------------------------------------ */

/* Decodes the code point at s[0..n); its length in *len. Invalid input:
 * U+FFFD over the longest prefix of a valid sequence (at least 1 byte). */
static uint32_t decode(const unsigned char *s, size_t n, size_t *len) {
  unsigned char c = s[0];
  uint32_t cp;
  size_t need;
  if (c < 0x80) {
    *len = 1;
    return c;
  } else if (c >= 0xC2 && c <= 0xDF) {
    need = 1;
    cp = c & 0x1F;
  } else if (c >= 0xE0 && c <= 0xEF) {
    need = 2;
    cp = c & 0x0F;
  } else if (c >= 0xF0 && c <= 0xF4) {
    need = 3;
    cp = c & 0x07;
  } else {
    *len = 1;
    return 0xFFFD;
  }
  size_t i = 1;
  for (; i <= need && i < n && (s[i] & 0xC0) == 0x80; ++i) {
    /* the second byte's range rules out overlongs and surrogates */
    if (i == 1 && ((c == 0xE0 && s[1] < 0xA0) || (c == 0xED && s[1] > 0x9F) ||
                   (c == 0xF0 && s[1] < 0x90) || (c == 0xF4 && s[1] > 0x8F)))
      break;
    cp = cp << 6 | (s[i] & 0x3F);
  }
  if (i <= need) {
    *len = i;
    return 0xFFFD;
  }
  *len = need + 1;
  return cp;
}

static size_t encode(uint32_t cp, char *out) {
  if (cp < 0x80) {
    out[0] = (char)cp;
    return 1;
  }
  if (cp < 0x800) {
    out[0] = (char)(0xC0 | cp >> 6);
    out[1] = (char)(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = (char)(0xE0 | cp >> 12);
    out[1] = (char)(0x80 | (cp >> 6 & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
  }
  out[0] = (char)(0xF0 | cp >> 18);
  out[1] = (char)(0x80 | (cp >> 12 & 0x3F));
  out[2] = (char)(0x80 | (cp >> 6 & 0x3F));
  out[3] = (char)(0x80 | (cp & 0x3F));
  return 4;
}

static uint32_t cp_at(const textedit *te, size_t pos, size_t *len) {
  return decode((const unsigned char *)te->text + pos, te->len - pos, len);
}

/* Code points that belong to the character before them. */
static int extends(uint32_t cp) {
  return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
         (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x20D0 && cp <= 0x20FF) ||
         (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xFE20 && cp <= 0xFE2F) ||
         (cp >= 0x1F3FB && cp <= 0x1F3FF) || (cp >= 0xE0020 && cp <= 0xE007F) ||
         cp == 0x200C;
}

#define ZWJ 0x200D

/* --- boundaries ---------------------------------------------------------- */

size_t te_next(const textedit *te, size_t pos) {
  if (pos >= te->len)
    return te->len;
  size_t n;
  uint32_t cp = cp_at(te, pos, &n);
  pos += n;
  while (pos < te->len) {
    uint32_t next = cp_at(te, pos, &n);
    if (cp == ZWJ || extends(next) || next == ZWJ) {
      cp = next;
      pos += n;
    } else {
      break;
    }
  }
  return pos;
}

/* The start of the character holding byte `pos` (texts are short: a scan
 * from the start keeps every rule in te_next). */
static size_t snap(const textedit *te, size_t pos) {
  size_t at = 0;
  while (at < te->len) {
    size_t next = te_next(te, at);
    if (next > pos)
      break;
    at = next;
  }
  return at > te->len ? te->len : at;
}

size_t te_prev(const textedit *te, size_t pos) {
  if (pos == 0)
    return 0;
  return snap(te, pos - 1);
}

size_t te_chars(const textedit *te) {
  size_t n = 0;
  for (size_t i = 0; i < te->len; ++i)
    n += ((unsigned char)te->text[i] & 0xC0) != 0x80;
  return n;
}

/* --- words ------------------------------------------------------------------ */

enum { C_SPACE, C_WORD, C_PUNCT };

static int class_of(uint32_t cp) {
  if (cp == ' ' || cp == '\t' || cp == '\n' || cp == 0xA0 || cp == 0x3000)
    return C_SPACE;
  if (cp >= 0x80 || (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') ||
      (cp >= 'A' && cp <= 'Z') || cp == '_')
    return C_WORD;
  return C_PUNCT;
}

static int class_at(const textedit *te, size_t pos) {
  size_t n;
  return class_of(cp_at(te, pos, &n));
}

/* Ctrl+Right: past this word (or run of punctuation), then the spaces. */
static size_t word_right(const textedit *te, size_t pos) {
  if (pos < te->len) {
    int c = class_at(te, pos);
    if (c != C_SPACE)
      while (pos < te->len && class_at(te, pos) == c)
        pos = te_next(te, pos);
  }
  while (pos < te->len && class_at(te, pos) == C_SPACE)
    pos = te_next(te, pos);
  return pos;
}

/* Ctrl+Left: back over spaces, then to the start of the word. */
static size_t word_left(const textedit *te, size_t pos) {
  while (pos > 0 && class_at(te, te_prev(te, pos)) == C_SPACE)
    pos = te_prev(te, pos);
  if (pos > 0) {
    int c = class_at(te, te_prev(te, pos));
    while (pos > 0 && class_at(te, te_prev(te, pos)) == c)
      pos = te_prev(te, pos);
  }
  return pos;
}

/* --- buffer --------------------------------------------------------------- */

void te_init(textedit *te, int multiline) {
  memset(te, 0, sizeof *te);
  te->multiline = multiline;
}

void te_free(textedit *te) {
  ui_mem_free(te->text);
  int multiline = te->multiline;
  te_init(te, multiline);
}

static int reserve(textedit *te, size_t need) {
  if (need + 1 <= te->cap)
    return 1;
  size_t cap = te->cap ? te->cap : 32;
  while (cap < need + 1)
    cap *= 2;
  char *t = ui_mem_realloc(te->text, cap);
  if (t == NULL)
    return 0;
  te->text = t;
  te->cap = cap;
  return 1;
}

/* Replaces [a, b) with `s`. */
static int splice(textedit *te, size_t a, size_t b, const char *s, size_t n) {
  if (!reserve(te, te->len - (b - a) + n))
    return 0;
  memmove(te->text + a + n, te->text + b, te->len - b + 1);
  memcpy(te->text + a, s, n);
  te->len = te->len - (b - a) + n;
  te->caret = te->anchor = a + n;
  return 1;
}

int te_selection(const textedit *te, size_t *start, size_t *end) {
  size_t a = te->anchor < te->caret ? te->anchor : te->caret;
  size_t b = te->anchor < te->caret ? te->caret : te->anchor;
  *start = a;
  *end = b;
  return a != b;
}

/* -1: out of memory, 0: unchanged, 1: changed. */
static int insert(textedit *te, const char *utf8, size_t len) {
  size_t a, b;
  te_selection(te, &a, &b);
  /* clean the input: valid UTF-8, the line breaks this model allows */
  char *clean = ui_mem_malloc(len * 3 + 1); /* a bad byte grows to 3 */
  if (clean == NULL)
    return -1;
  size_t room = (size_t)-1;
  if (te->max_chars > 0) {
    size_t kept = te_chars(te);
    for (size_t i = a; i < b; ++i)
      kept -= ((unsigned char)te->text[i] & 0xC0) != 0x80;
    room = kept >= te->max_chars ? 0 : te->max_chars - kept;
  }
  size_t o = 0;
  const unsigned char *s = (const unsigned char *)utf8;
  for (size_t i = 0; i < len && room > 0;) {
    size_t n;
    uint32_t cp = decode(s + i, len - i, &n);
    i += n;
    if (cp == '\r') {
      if (i < len && s[i] == '\n')
        ++i;
      cp = '\n';
    }
    if (cp == '\n' || cp == '\t') {
      if (!te->multiline)
        cp = ' ';
    } else if (cp < 0x20 || cp == 0x7F) {
      continue;
    }
    o += encode(cp, clean + o);
    --room;
  }
  int changed = o > 0 || a != b;
  int ok = changed ? splice(te, a, b, clean, o) : 1;
  ui_mem_free(clean);
  return ok ? changed : -1;
}

int te_insert(textedit *te, const char *utf8, size_t len) {
  if (te->text == NULL && !reserve(te, 0))
    return 0;
  if (te->text != NULL && te->len == 0)
    te->text[0] = '\0';
  return insert(te, utf8, len) == 1;
}

/* The value attribute is not cut to max_chars: neither is this. */
int te_set(textedit *te, const char *utf8, size_t len) {
  textedit fresh;
  te_init(&fresh, te->multiline);
  if (!reserve(&fresh, 0))
    return 0;
  fresh.text[0] = '\0';
  if (insert(&fresh, utf8, len) < 0) {
    ui_mem_free(fresh.text);
    return 0;
  }
  fresh.max_chars = te->max_chars;
  ui_mem_free(te->text);
  *te = fresh;
  return 1;
}

int te_delete(textedit *te, int dir, int word) {
  size_t a, b;
  if (!te_selection(te, &a, &b)) {
    if (dir < 0) {
      b = te->caret;
      a = word ? word_left(te, b) : te_prev(te, b);
    } else {
      a = te->caret;
      b = word ? word_right(te, a) : te_next(te, a);
    }
  }
  if (a == b)
    return 0;
  return splice(te, a, b, "", 0);
}

void te_move(textedit *te, int dir, int word, int extend) {
  size_t a, b;
  size_t to;
  if (!extend && te_selection(te, &a, &b) && !word) {
    to = dir < 0 ? a : b;
  } else if (dir < 0) {
    to = word ? word_left(te, te->caret) : te_prev(te, te->caret);
  } else {
    to = word ? word_right(te, te->caret) : te_next(te, te->caret);
  }
  te->caret = to;
  if (!extend)
    te->anchor = to;
}

void te_set_caret(textedit *te, size_t pos, int extend) {
  if (pos > te->len)
    pos = te->len;
  te->caret = snap(te, pos);
  if (!extend)
    te->anchor = te->caret;
}

void te_select_all(textedit *te) {
  te->anchor = 0;
  te->caret = te->len;
}
