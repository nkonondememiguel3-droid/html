/*
 * text_fonts.c - font files, family matching and fallback.
 *
 * Registered fonts (text_add_font_file) are opened at once. System fonts
 * are only catalogued (name -> file) by text_sysfonts_win32.c or
 * text_sysfonts_fontconfig.c; a file is opened the first time its family
 * is asked for, either directly or while looking for a fallback.
 */
#include "ui_mem.h"
#include "text_internal.h"
#include "ui_os.h"

#include FT_TRUETYPE_TABLES_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_IDS_H

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- small helpers ------------------------------------------------------ */

static char *dup_str(const char *s, size_t n) {
  char *d = ui_mem_malloc(n + 1);
  if (d != NULL) {
    memcpy(d, s, n);
    d[n] = '\0';
  }
  return d;
}

static int grow(void **p, uint32_t *cap, uint32_t need, size_t elem) {
  if (need <= *cap)
    return 1;
  uint32_t c = *cap ? *cap * 2 : 16;
  while (c < need)
    c *= 2;
  void *q = ui_mem_realloc(*p, (size_t)c * elem);
  if (q == NULL)
    return 0;
  *p = q;
  *cap = c;
  return 1;
}

static int ieq(const char *a, const char *b) {
  for (; *a && *b; ++a, ++b)
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
      return 0;
  return *a == *b;
}

/* --- reading a face ----------------------------------------------------- */

/* UTF-16BE name record to UTF-8. */
static char *name_to_utf8(const FT_SfntName *n) {
  size_t count = n->string_len / 2, o = 0;
  char *s = ui_mem_malloc(count * 3 + 1);
  if (s == NULL)
    return NULL;
  for (size_t i = 0; i < count; ++i) {
    uint32_t c = (uint32_t)n->string[2 * i] << 8 | n->string[2 * i + 1];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < count) {
      uint32_t lo =
          (uint32_t)n->string[2 * i + 2] << 8 | n->string[2 * i + 3];
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
        ++i;
      }
    }
    if (c >= 0xD800 && c <= 0xDFFF)
      c = 0xFFFD;
    if (c < 0x80) {
      s[o++] = (char)c;
    } else if (c < 0x800) {
      s[o++] = (char)(0xC0 | c >> 6);
      s[o++] = (char)(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      s[o++] = (char)(0xE0 | c >> 12);
      s[o++] = (char)(0x80 | (c >> 6 & 0x3F));
      s[o++] = (char)(0x80 | (c & 0x3F));
    } else { /* two units, so up to 6 bytes of room */
      s[o++] = (char)(0xF0 | c >> 18);
      s[o++] = (char)(0x80 | (c >> 12 & 0x3F));
      s[o++] = (char)(0x80 | (c >> 6 & 0x3F));
      s[o++] = (char)(0x80 | (c & 0x3F));
    }
  }
  s[o] = '\0';
  return s;
}

/* The typographic family (name 16) groups weights under one name
 * ("Segoe UI" for "Segoe UI Semibold"); fall back to the legacy name. */
static char *family_name(FT_Face ft) {
  char *best = NULL;
  int best_rank = 0;
  FT_UInt n = FT_Get_Sfnt_Name_Count(ft);
  for (FT_UInt i = 0; i < n; ++i) {
    FT_SfntName nm;
    if (FT_Get_Sfnt_Name(ft, i, &nm) != 0 ||
        nm.platform_id != TT_PLATFORM_MICROSOFT ||
        (nm.encoding_id != TT_MS_ID_UNICODE_CS &&
         nm.encoding_id != TT_MS_ID_SYMBOL_CS))
      continue;
    int english = nm.language_id == TT_MS_LANGID_ENGLISH_UNITED_STATES;
    int rank = (nm.name_id == TT_NAME_ID_TYPOGRAPHIC_FAMILY ? 4 : 0) +
               (nm.name_id == TT_NAME_ID_FONT_FAMILY ? 2 : 0);
    if (rank == 0)
      continue;
    rank += english;
    if (rank > best_rank) {
      char *s = name_to_utf8(&nm);
      if (s != NULL) {
        ui_mem_free(best);
        best = s;
        best_rank = rank;
      }
    }
  }
  if (best == NULL && ft->family_name != NULL)
    best = dup_str(ft->family_name, strlen(ft->family_name));
  return best;
}

static void read_style(face_rec *f) {
  FT_Face ft = f->ft;
  const TT_OS2 *os2 = FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
  f->weight = (ft->style_flags & FT_STYLE_FLAG_BOLD) ? 700 : 400;
  f->italic = (ft->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
  f->width = 5;
  if (os2 != NULL && os2->version != 0xFFFF) {
    if (os2->usWeightClass >= 1 && os2->usWeightClass <= 1000)
      f->weight = os2->usWeightClass;
    if (os2->usWidthClass >= 1 && os2->usWidthClass <= 9)
      f->width = (uint8_t)os2->usWidthClass;
    if (os2->fsSelection & (1 | 512)) /* italic or oblique */
      f->italic = 1;
  }
  f->fixed = FT_IS_FIXED_WIDTH(ft) != 0;
  f->upem = ft->units_per_EM ? ft->units_per_EM : 1000;
  float asc = ft->ascender, desc = -(float)ft->descender;
  float gap = (float)ft->height - asc - desc;
  if (os2 != NULL && os2->version != 0xFFFF && (os2->fsSelection & 128)) {
    asc = os2->sTypoAscender; /* USE_TYPO_METRICS */
    desc = -(float)os2->sTypoDescender;
    gap = os2->sTypoLineGap;
  }
  f->ascent = asc;
  f->descent = desc;
  f->line_gap = gap > 0 ? gap : 0;
}

text_status fonts_add_file(font_db *db, FT_Library lib, const char *path,
                           int registered) {
  for (uint32_t i = 0; i < db->nfiles; ++i)
    if (strcmp(db->files[i].path, path) == 0)
      return TEXT_OK; /* already loaded */
  if (!os_file_exists(path))
    return TEXT_ERR_IO;
  hb_blob_t *blob = hb_blob_create_from_file_or_fail(path);
  if (blob == NULL)
    return TEXT_ERR_IO;
  unsigned size = 0;
  const char *data = hb_blob_get_data(blob, &size);
  FT_Face probe;
  if (size == 0 || FT_New_Memory_Face(lib, (const FT_Byte *)data,
                                      (FT_Long)size, -1, &probe) != 0) {
    hb_blob_destroy(blob);
    return TEXT_ERR_FONT;
  }
  long nfaces = probe->num_faces;
  FT_Done_Face(probe);
  if (!grow((void **)&db->files, &db->capfiles, db->nfiles + 1,
            sizeof *db->files) ||
      !grow((void **)&db->faces, &db->capfaces,
            db->nfaces + (uint32_t)nfaces, sizeof *db->faces)) {
    hb_blob_destroy(blob);
    return TEXT_ERR_NOMEM;
  }
  font_file *file = &db->files[db->nfiles];
  file->path = dup_str(path, strlen(path));
  file->blob = blob;
  if (file->path == NULL) {
    hb_blob_destroy(blob);
    return TEXT_ERR_NOMEM;
  }
  uint32_t file_id = db->nfiles++;
  hb_face_t *hbf_all = NULL;
  int added = 0;
  for (long i = 0; i < nfaces; ++i) {
    face_rec f;
    memset(&f, 0, sizeof f);
    f.file = file_id;
    f.index = (int)i;
    if (FT_New_Memory_Face(lib, (const FT_Byte *)data, (FT_Long)size, i,
                           &f.ft) != 0 ||
        !FT_IS_SCALABLE(f.ft)) {
      if (f.ft)
        FT_Done_Face(f.ft);
      continue;
    }
    f.family = family_name(f.ft);
    hbf_all = hb_face_create(blob, (unsigned)i);
    f.hb = hb_font_create(hbf_all);
    hb_face_destroy(hbf_all); /* the font keeps a reference */
    if (f.family == NULL || f.hb == NULL) {
      ui_mem_free(f.family);
      hb_font_destroy(f.hb);
      FT_Done_Face(f.ft);
      continue;
    }
    read_style(&f);
    hb_font_set_scale(f.hb, f.upem, f.upem);
    hb_font_make_immutable(f.hb);
    db->faces[db->nfaces++] = f;
    ++added;
  }
  if (added == 0)
    return TEXT_ERR_FONT; /* the file stays listed so it is not retried */
  if (registered)
    db->registered = db->nfaces;
  return TEXT_OK;
}

/* --- system catalogue --------------------------------------------------- */

void fonts_sys_add(font_db *db, const char *name, const char *path) {
  if (!grow((void **)&db->sys, &db->capsys, db->nsys + 1, sizeof *db->sys))
    return;
  char *n = dup_str(name, strlen(name)), *p = dup_str(path, strlen(path));
  if (n == NULL || p == NULL) {
    ui_mem_free(n);
    ui_mem_free(p);
    return;
  }
  for (char *c = n; *c; ++c)
    *c = (char)tolower((unsigned char)*c);
  db->sys[db->nsys].name = n;
  db->sys[db->nsys].path = p;
  ++db->nsys;
}

/* Opens every system file whose catalogue name could hold `family`. */
static void load_system_family(font_db *db, FT_Library lib,
                               const char *family) {
  if (!db->use_system)
    return;
  for (uint32_t i = 0; i < db->nsearched; ++i)
    if (ieq(db->searched[i], family))
      return;
  char *copy = dup_str(family, strlen(family));
  if (copy == NULL || !grow((void **)&db->searched, &db->capsearched,
                            db->nsearched + 1, sizeof *db->searched)) {
    ui_mem_free(copy);
    return;
  }
  db->searched[db->nsearched++] = copy;
  for (uint32_t i = 0; i < db->nsys; ++i)
    if (fonts_sys_matches(db->sys[i].name, family))
      fonts_add_file(db, lib, db->sys[i].path, 0);
}

text_status fonts_init(font_db *db, FT_Library lib, int use_system) {
  (void)lib;
  memset(db, 0, sizeof *db);
  db->use_system = use_system;
  if (use_system)
    fonts_sys_open(db);
  return TEXT_OK;
}

void fonts_free(font_db *db) {
  if (db->use_system)
    fonts_sys_close(db);
  for (uint32_t i = 0; i < db->nfaces; ++i) {
    hb_font_destroy(db->faces[i].hb);
    FT_Done_Face(db->faces[i].ft);
    ui_mem_free(db->faces[i].family);
  }
  for (uint32_t i = 0; i < db->nfiles; ++i) {
    hb_blob_destroy(db->files[i].blob);
    ui_mem_free(db->files[i].path);
  }
  fonts_forget_chains(db);
  for (uint32_t i = 0; i < db->nsys; ++i) {
    ui_mem_free(db->sys[i].name);
    ui_mem_free(db->sys[i].path);
  }
  for (uint32_t i = 0; i < db->nsearched; ++i)
    ui_mem_free(db->searched[i]);
  ui_mem_free(db->faces);
  ui_mem_free(db->files);
  ui_mem_free(db->chains);
  ui_mem_free(db->sys);
  ui_mem_free(db->searched);
  ui_mem_free(db->fb_keys);
  ui_mem_free(db->fb_vals);
  memset(db, 0, sizeof *db);
}

/* --- matching ----------------------------------------------------------- */

/* CSS Fonts 4 font-weight matching: how much worse candidate w is for the
 * desired weight (lower is better). */
static int weight_rank(uint16_t want, uint16_t w) {
  if (w == want)
    return 0;
  if (want >= 400 && want <= 500) {
    if (w > want && w <= 500)
      return 1000 + (w - want);
    if (w < want)
      return 2000 + (want - w);
    return 3000 + (w - want);
  }
  if (want < 400) {
    if (w < want)
      return 1000 + (want - w);
    return 2000 + (w - want);
  }
  if (w > want)
    return 1000 + (w - want);
  return 2000 + (want - w);
}

/* Best face of `family` for the style, among those with a glyph for `cp`
 * unless that is 0; UINT32_MAX if there is none. */
static uint32_t best_with_glyph(const font_db *db, const char *family,
                                uint16_t weight, int italic, uint32_t cp) {
  uint32_t best = UINT32_MAX;
  int best_score = 1 << 30;
  for (uint32_t i = 0; i < db->nfaces; ++i) {
    const face_rec *f = &db->faces[i];
    if (!ieq(f->family, family) || (cp != 0 && !fonts_has_glyph(f, cp)))
      continue;
    int score = weight_rank(weight, f->weight) +
                ((f->italic != 0) != (italic != 0) ? 100000 : 0) +
                (f->width > 5 ? f->width - 5 : 5 - f->width) * 1000000;
    if (score < best_score) {
      best_score = score;
      best = i;
    }
  }
  return best;
}

/* Best face of `family` for the style; UINT32_MAX if none is loaded. */
static uint32_t best_in_family(const font_db *db, const char *family,
                               uint16_t weight, int italic) {
  return best_with_glyph(db, family, weight, italic, 0);
}

/* `needle` in lower case. */
static int contains_ci(const char *hay, const char *needle) {
  for (; *hay; ++hay) {
    size_t i = 0;
    while (needle[i] && tolower((unsigned char)hay[i]) == needle[i])
      ++i;
    if (needle[i] == '\0')
      return 1;
  }
  return 0;
}

/* Generic family without a system font for it: pick among loaded fonts
 * by their properties. */
static uint32_t generic_from_loaded(const font_db *db, const char *generic,
                                    uint16_t weight, int italic) {
  for (uint32_t i = 0; i < db->nfaces; ++i) {
    const face_rec *f = &db->faces[i];
    int ok;
    if (ieq(generic, "monospace"))
      ok = f->fixed;
    else if (ieq(generic, "sans-serif") || ieq(generic, "system-ui"))
      ok = !f->fixed && contains_ci(f->family, "sans");
    else if (ieq(generic, "serif"))
      ok = !f->fixed && !contains_ci(f->family, "sans");
    else
      ok = 0;
    if (ok)
      return best_in_family(db, f->family, weight, italic);
  }
  return UINT32_MAX;
}

static uint32_t resolve_family(font_db *db, FT_Library lib, const char *name,
                               uint16_t weight, int italic) {
  const char *sys = db->use_system ? fonts_sys_alias(db, name) : NULL;
  if (sys != NULL) {
    load_system_family(db, lib, sys);
    uint32_t f = best_in_family(db, sys, weight, italic);
    if (f != UINT32_MAX)
      return f;
  }
  uint32_t f = best_in_family(db, name, weight, italic);
  if (f == UINT32_MAX && db->use_system) {
    load_system_family(db, lib, name);
    f = best_in_family(db, name, weight, italic);
  }
  if (f == UINT32_MAX)
    f = generic_from_loaded(db, name, weight, italic);
  return f;
}

void fonts_forget_chains(font_db *db) {
  for (uint32_t i = 0; i < db->nchains; ++i) {
    ui_mem_free(db->chains[i].key);
    ui_mem_free(db->chains[i].faces);
  }
  db->nchains = 0;
  if (db->fb_vals != NULL)
    memset(db->fb_vals, 0, db->fb_cap * sizeof *db->fb_vals);
  db->fb_count = 0;
}

const chain *fonts_chain(font_db *db, FT_Library lib, const char *families,
                         uint16_t weight, int italic) {
  if (families == NULL)
    families = "";
  char key[600];
  snprintf(key, sizeof key, "%u\x1f%d\x1f%s", weight, italic, families);
  for (uint32_t i = 0; i < db->nchains; ++i)
    if (strcmp(db->chains[i].key, key) == 0)
      return db->chains[i].count ? &db->chains[i] : NULL;

  chain c;
  memset(&c, 0, sizeof c);
  c.key = dup_str(key, strlen(key));
  uint32_t cap = 0;
  /* Split "A, 'B C', serif" into names. */
  const char *p = families;
  while (c.key != NULL && *p) {
    while (*p == ' ' || *p == ',' || *p == '\t')
      ++p;
    if (!*p)
      break;
    char name[256];
    size_t n = 0;
    if (*p == '"' || *p == '\'') {
      char q = *p++;
      while (*p && *p != q && n < sizeof name - 1)
        name[n++] = *p++;
      if (*p == q)
        ++p;
    } else {
      while (*p && *p != ',' && n < sizeof name - 1)
        name[n++] = *p++;
      while (n > 0 && name[n - 1] == ' ')
        --n;
    }
    name[n] = '\0';
    if (n == 0)
      continue;
    uint32_t f = resolve_family(db, lib, name, weight, italic);
    int dup = 0;
    for (uint32_t k = 0; k < c.count; ++k)
      dup |= c.faces[k] == f;
    if (f != UINT32_MAX && !dup &&
        grow((void **)&c.faces, &cap, c.count + 1, sizeof *c.faces))
      c.faces[c.count++] = f;
  }
  if (c.key != NULL && c.count == 0) {
    /* Nothing matched: the first registered font, else system serif. */
    uint32_t f = UINT32_MAX;
    if (db->registered > 0)
      f = best_in_family(db, db->faces[0].family, weight, italic);
    else if (db->use_system)
      f = resolve_family(db, lib, "serif", weight, italic);
    if (f == UINT32_MAX && db->nfaces > 0)
      f = 0;
    if (f != UINT32_MAX &&
        grow((void **)&c.faces, &cap, 1, sizeof *c.faces))
      c.faces[c.count++] = f;
  }
  if (c.key == NULL || !grow((void **)&db->chains, &db->capchains,
                             db->nchains + 1, sizeof *db->chains)) {
    ui_mem_free(c.key);
    ui_mem_free(c.faces);
    return NULL;
  }
  db->chains[db->nchains++] = c;
  return c.count ? &db->chains[db->nchains - 1] : NULL;
}

int fonts_has_glyph(const face_rec *f, uint32_t cp) {
  hb_codepoint_t g;
  return hb_font_get_nominal_glyph(f->hb, cp, &g) && g != 0;
}

static uint32_t fb_get(const font_db *db, uint64_t key) {
  if (db->fb_cap == 0)
    return 0;
  uint32_t mask = db->fb_cap - 1;
  for (uint32_t i = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 40) & mask;;
       i = (i + 1) & mask) {
    if (db->fb_vals[i] == 0)
      return 0;
    if (db->fb_keys[i] == key)
      return db->fb_vals[i];
  }
}

static void fb_put(font_db *db, uint64_t key, uint32_t val) {
  if ((db->fb_count + 1) * 2 > db->fb_cap) {
    uint32_t cap = db->fb_cap ? db->fb_cap * 2 : 256;
    uint64_t *k = ui_mem_calloc(cap, sizeof *k);
    uint32_t *v = ui_mem_calloc(cap, sizeof *v);
    if (k == NULL || v == NULL) {
      ui_mem_free(k);
      ui_mem_free(v);
      return; /* only a cache */
    }
    uint64_t *ok = db->fb_keys;
    uint32_t *ov = db->fb_vals, ocap = db->fb_cap;
    db->fb_keys = k;
    db->fb_vals = v;
    db->fb_cap = cap;
    db->fb_count = 0;
    for (uint32_t i = 0; i < ocap; ++i)
      if (ov[i])
        fb_put(db, ok[i], ov[i]);
    ui_mem_free(ok);
    ui_mem_free(ov);
  }
  uint32_t mask = db->fb_cap - 1;
  uint32_t i = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 40) & mask;
  while (db->fb_vals[i] != 0 && db->fb_keys[i] != key)
    i = (i + 1) & mask;
  if (db->fb_vals[i] == 0)
    ++db->fb_count;
  db->fb_keys[i] = key;
  db->fb_vals[i] = val;
}

uint32_t fonts_face_for(font_db *db, FT_Library lib, const chain *c,
                        uint32_t cp, uint16_t weight, int italic) {
  for (uint32_t i = 0; i < c->count; ++i)
    if (fonts_has_glyph(&db->faces[c->faces[i]], cp))
      return c->faces[i];
  uint64_t key = (uint64_t)cp | (uint64_t)weight << 21 |
                 (uint64_t)(italic != 0) << 32;
  uint32_t hit = fb_get(db, key);
  if (hit != 0)
    return hit - 1;
  uint32_t found = UINT32_MAX;
  /* Registered fonts, best style of each family, in the order added. */
  for (uint32_t i = 0; i < db->registered && found == UINT32_MAX; ++i) {
    found = best_with_glyph(db, db->faces[i].family, weight, italic, cp);
  }
  const char *family;
  for (uint32_t k = 0; found == UINT32_MAX && db->use_system &&
                       (family = fonts_sys_fallback(db, k, cp)) != NULL;
       ++k) {
    load_system_family(db, lib, family);
    /* the italic of a family may lack scripts its upright has */
    found = best_with_glyph(db, family, weight, italic, cp);
  }
  if (found == UINT32_MAX)
    found = c->faces[0];
  fb_put(db, key, found + 1);
  return found;
}
