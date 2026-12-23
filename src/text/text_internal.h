/* Internal structures shared by the text sources. Not installed. */
#ifndef UI_TEXT_INTERNAL_H
#define UI_TEXT_INTERNAL_H

#include "conc.h"
#include "text.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>

#include <stddef.h>
#include <stdint.h>

/* --- UTF-8 -------------------------------------------------------------- */

/* Decodes one code point at s[*i] (i < len), advancing *i. Ill-formed
 * input yields U+FFFD for each maximal invalid subpart, like browsers. */
static inline uint32_t utf8_next(const char *str, size_t len, size_t *i) {
  const unsigned char *s = (const unsigned char *)str;
  unsigned c = s[(*i)++];
  if (c < 0x80)
    return c;
  int need;
  uint32_t cp;
  unsigned lo = 0x80, hi = 0xBF;
  if (c >= 0xC2 && c <= 0xDF) {
    need = 1;
    cp = c & 0x1F;
  } else if (c >= 0xE0 && c <= 0xEF) {
    need = 2;
    cp = c & 0x0F;
    if (c == 0xE0)
      lo = 0xA0;
    else if (c == 0xED)
      hi = 0x9F;
  } else if (c >= 0xF0 && c <= 0xF4) {
    need = 3;
    cp = c & 0x07;
    if (c == 0xF0)
      lo = 0x90;
    else if (c == 0xF4)
      hi = 0x8F;
  } else {
    return 0xFFFD;
  }
  for (int k = 0; k < need; ++k) {
    if (*i >= len || s[*i] < lo || s[*i] > hi)
      return 0xFFFD; /* the valid prefix is consumed, the rest retried */
    cp = cp << 6 | (s[(*i)++] & 0x3F);
    lo = 0x80;
    hi = 0xBF;
  }
  return cp;
}

/* --- fonts (text_fonts.c) ----------------------------------------------- */

typedef struct font_file {
  char *path;
  hb_blob_t *blob; /* the file's bytes, shared by FreeType and HarfBuzz */
} font_file;

typedef struct face_rec {
  uint32_t file;
  int index;      /* face index inside the file (.ttc) */
  char *family;   /* typographic family name, UTF-8 */
  uint16_t weight;
  uint8_t width;  /* 1 (ultra-condensed) .. 5 (normal) .. 9 */
  uint8_t italic, fixed;
  FT_Face ft;     /* main-thread FreeType face */
  hb_font_t *hb;  /* scaled to font units */
  int upem;
  float ascent, descent, line_gap; /* font units, positive */
} face_rec;

/* A resolved font-family list: candidate faces in order. */
typedef struct chain {
  char *key; /* families + weight + italic */
  uint32_t *faces;
  uint32_t count;
} chain;

typedef struct sys_font {
  char *name; /* lower case; see fonts_sys_matches */
  char *path;
} sys_font;

typedef struct font_db {
  font_file *files;
  uint32_t nfiles, capfiles;
  face_rec *faces;
  uint32_t nfaces, capfaces;
  uint32_t registered; /* faces from text_add_font_file come first */
  chain *chains;
  uint32_t nchains, capchains;
  sys_font *sys;
  uint32_t nsys, capsys;
  void *sys_ctx; /* the system backend's own state */
  char **searched; /* system families already looked up */
  uint32_t nsearched, capsearched;
  int use_system;
  /* fallback cache: (cp, weight, italic) -> face + 1 */
  uint64_t *fb_keys;
  uint32_t *fb_vals;
  uint32_t fb_cap, fb_count;
} font_db;

text_status fonts_init(font_db *db, FT_Library lib, int use_system);
void fonts_free(font_db *db);
text_status fonts_add_file(font_db *db, FT_Library lib, const char *path,
                           int registered);
/* Resolves a family list to a chain (cached). NULL when no font exists. */
const chain *fonts_chain(font_db *db, FT_Library lib, const char *families,
                         uint16_t weight, int italic);
/* Forgets them all, and which fonts served as fallbacks. */
void fonts_forget_chains(font_db *db);
/* Face for a code point: the chain, then registered fonts, then the system
 * fallback list; the chain's first face when nothing has it. */
uint32_t fonts_face_for(font_db *db, FT_Library lib, const chain *c,
                        uint32_t cp, uint16_t weight, int italic);
int fonts_has_glyph(const face_rec *f, uint32_t cp);
/* Adds a file to the catalogue of system fonts (copies both strings). */
void fonts_sys_add(font_db *db, const char *name, const char *path);

/* --- the system's fonts (text_sysfonts_*.c) ------------------------------ */

/* Lists the installed fonts with fonts_sys_add. */
void fonts_sys_open(font_db *db);
void fonts_sys_close(font_db *db);
/* Could the catalogue entry `name` be a face of `family`? */
int fonts_sys_matches(const char *name, const char *family);
/* The installed family a generic name ("serif") or a stand-in is for;
 * NULL when `name` means itself. Valid until the next call. */
const char *fonts_sys_alias(font_db *db, const char *name);
/* The k-th family to try for a character no other font has; NULL ends the
 * list. Valid until the next call. */
const char *fonts_sys_fallback(font_db *db, uint32_t k, uint32_t cp);

/* --- atlas (text_atlas.c) ----------------------------------------------- */

typedef struct shelf {
  uint32_t y, h, x;
} shelf;

typedef struct atlas {
  uint8_t *px;
  uint32_t size;
  shelf *shelves;
  uint32_t nshelves, capshelves;
  uint32_t bottom;     /* first row no shelf uses */
  uint32_t dirty_y0, dirty_y1;
  int dirty;
  uint32_t resets;
} atlas;

text_status atlas_init(atlas *a, uint32_t size);
void atlas_free(atlas *a);
/* Finds room for w x h; 0 when the atlas is full. */
int atlas_alloc(atlas *a, uint32_t w, uint32_t h, uint32_t *x, uint32_t *y);
void atlas_write(atlas *a, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                 const uint8_t *src, int pitch);
void atlas_reset(atlas *a);

#endif /* UI_TEXT_INTERNAL_H */
