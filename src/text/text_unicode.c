/*
 * text_unicode.c - bidi levels (SheenBidi, UAX #9), visual reordering
 * (rule L2) and line break opportunities (libunibreak, UAX #14).
 */
#include "ui_mem.h"
#include "text_internal.h"

#include <SheenBidi.h>
#include <linebreak.h>

#include <string.h>

text_status text_bidi_levels(const char *utf8, size_t len, int base,
                             uint8_t *levels, uint8_t *para_level) {
  if ((utf8 == NULL && len > 0) || (levels == NULL && len > 0) || base < -1 ||
      base > 1)
    return TEXT_ERR_INVALID_ARG;
  SBLevel want = base < 0 ? SBLevelDefaultLTR : (SBLevel)base;
  if (para_level != NULL)
    *para_level = base < 0 ? 0 : (uint8_t)base;
  if (len == 0)
    return TEXT_OK;
  SBCodepointSequence seq = {SBStringEncodingUTF8, (void *)utf8,
                             (SBUInteger)len};
  SBAlgorithmRef algo = SBAlgorithmCreate(&seq);
  if (algo == NULL)
    return TEXT_ERR_NOMEM;
  size_t off = 0;
  int first = 1;
  while (off < len) {
    SBParagraphRef p = SBAlgorithmCreateParagraph(algo, (SBUInteger)off,
                                                  (SBUInteger)(len - off), want);
    if (p == NULL) {
      SBAlgorithmRelease(algo);
      return TEXT_ERR_NOMEM;
    }
    size_t plen = SBParagraphGetLength(p);
    memcpy(levels + off, SBParagraphGetLevelsPtr(p), plen);
    if (first && para_level != NULL)
      *para_level = SBParagraphGetBaseLevel(p);
    first = 0;
    SBParagraphRelease(p);
    off += plen ? plen : len - off;
  }
  SBAlgorithmRelease(algo);
  return TEXT_OK;
}

static void reverse(uint32_t *a, size_t i, size_t j) {
  while (i + 1 < j) {
    uint32_t t = a[i];
    a[i] = a[j - 1];
    a[j - 1] = t;
    ++i;
    --j;
  }
}

void text_bidi_reorder(const uint8_t *levels, size_t count, uint32_t *order) {
  if (count == 0 || levels == NULL || order == NULL)
    return;
  uint8_t hi = 0, lo = 0xFF;
  for (size_t i = 0; i < count; ++i) {
    order[i] = (uint32_t)i;
    if (levels[i] > hi)
      hi = levels[i];
    if (levels[i] < lo)
      lo = levels[i];
  }
  uint8_t lowest_odd = (uint8_t)(lo | 1);
  for (int lvl = hi; lvl >= lowest_odd; --lvl) {
    size_t i = 0;
    while (i < count) {
      if (levels[order[i]] < lvl) {
        ++i;
        continue;
      }
      size_t j = i;
      while (j < count && levels[order[j]] >= lvl)
        ++j;
      reverse(order, i, j);
      i = j;
    }
  }
}

text_status text_line_breaks(const char *utf8, size_t len, uint8_t *brk) {
  if ((utf8 == NULL || brk == NULL) && len > 0)
    return TEXT_ERR_INVALID_ARG;
  if (len == 0)
    return TEXT_OK;
  char small[256];
  char *b = len <= sizeof small ? small : ui_mem_malloc(len);
  if (b == NULL)
    return TEXT_ERR_NOMEM;
  /* libunibreak marks the opportunity after each code unit; we mark the
   * byte the next line would start with. */
  set_linebreaks_utf8((const utf8_t *)utf8, len, NULL, b);
  brk[0] = 0;
  for (size_t i = 0; i + 1 < len; ++i)
    brk[i + 1] = b[i] == LINEBREAK_ALLOWBREAK  ? 1
                 : b[i] == LINEBREAK_MUSTBREAK ? 2
                                               : 0;
  if (b != small)
    ui_mem_free(b);
  return TEXT_OK;
}
