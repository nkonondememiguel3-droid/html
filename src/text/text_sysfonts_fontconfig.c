/*
 * text_sysfonts_fontconfig.c - the installed fonts of a Linux desktop,
 * through fontconfig: which exist, what "sans-serif" means here, and which
 * font has a given character.
 */
#include "ui_mem.h"
#include "text_internal.h"

#include <fontconfig/fontconfig.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_FAMILY 256

typedef struct fc_ctx {
  FcConfig *config;
  char name[MAX_FAMILY]; /* the last answer */
  char (*found)[MAX_FAMILY]; /* families that served as fallbacks */
  uint32_t nfound, capfound;
} fc_ctx;

/* The pattern's English family name, as text_fonts.c reads it from the
 * file; the typographic family comes first. */
static const char *family_of(FcPattern *p) {
  FcChar8 *name, *lang;
  for (int i = 0; FcPatternGetString(p, FC_FAMILY, i, &name) == FcResultMatch;
       ++i)
    if (FcPatternGetString(p, FC_FAMILYLANG, i, &lang) == FcResultMatch &&
        strcmp((const char *)lang, "en") == 0)
      return (const char *)name;
  return FcPatternGetString(p, FC_FAMILY, 0, &name) == FcResultMatch
             ? (const char *)name
             : NULL;
}

/* Which font fontconfig picks for `family` (or none) having `cp` (or 0). */
static int match(fc_ctx *c, const char *family, uint32_t cp) {
  int ok = 0;
  FcPattern *p = FcPatternCreate(), *m = NULL;
  FcCharSet *cs = NULL;
  if (p == NULL)
    return 0;
  if (family != NULL)
    FcPatternAddString(p, FC_FAMILY, (const FcChar8 *)family);
  if (cp != 0 && (cs = FcCharSetCreate()) != NULL) {
    FcCharSetAddChar(cs, cp);
    FcPatternAddCharSet(p, FC_CHARSET, cs);
  }
  FcPatternAddBool(p, FC_SCALABLE, FcTrue);
  FcPatternAddBool(p, FC_COLOR, FcFalse); /* glyphs are drawn as outlines */
  FcConfigSubstitute(c->config, p, FcMatchPattern);
#if FC_VERSION >= 21700
  FcConfigSetDefaultSubstitute(c->config, p);
#else /* loads the process-wide configuration as well */
  FcDefaultSubstitute(p);
#endif
  FcResult r;
  m = FcFontMatch(c->config, p, &r);
  const char *name = m != NULL ? family_of(m) : NULL;
  FcCharSet *has;
  if (name != NULL && strlen(name) < sizeof c->name &&
      (cp == 0 || (FcPatternGetCharSet(m, FC_CHARSET, 0, &has) ==
                       FcResultMatch &&
                   FcCharSetHasChar(has, cp)))) {
    snprintf(c->name, sizeof c->name, "%s", name);
    ok = 1;
  }
  if (cs != NULL)
    FcCharSetDestroy(cs);
  if (m != NULL)
    FcPatternDestroy(m);
  FcPatternDestroy(p);
  return ok;
}

static int by_name_and_path(const void *a, const void *b) {
  const sys_font *x = a, *y = b;
  int c = strcmp(x->name, y->name);
  return c != 0 ? c : strcmp(x->path, y->path);
}

void fonts_sys_open(font_db *db) {
  fc_ctx *c = ui_mem_calloc(1, sizeof *c);
  if (c == NULL)
    return;
  db->sys_ctx = c;
  c->config = FcInitLoadConfigAndFonts();
  if (c->config == NULL)
    return;
  FcPattern *all = FcPatternCreate();
  FcObjectSet *what = FcObjectSetBuild(FC_FAMILY, FC_FILE, (char *)NULL);
  if (all != NULL)
    FcPatternAddBool(all, FC_SCALABLE, FcTrue);
  FcFontSet *set =
      all != NULL && what != NULL ? FcFontList(c->config, all, what) : NULL;
  for (int i = 0; set != NULL && i < set->nfont; ++i) {
    FcChar8 *file, *name;
    if (FcPatternGetString(set->fonts[i], FC_FILE, 0, &file) != FcResultMatch)
      continue;
    for (int k = 0; FcPatternGetString(set->fonts[i], FC_FAMILY, k, &name) ==
                    FcResultMatch;
         ++k)
      fonts_sys_add(db, (const char *)name, (const char *)file);
  }
  if (set != NULL)
    FcFontSetDestroy(set);
  if (what != NULL)
    FcObjectSetDestroy(what);
  if (all != NULL)
    FcPatternDestroy(all);
  /* the list comes in no particular order, and names a file once per face:
   * sort it, so that ties between faces always end the same way */
  if (db->nsys == 0)
    return;
  qsort(db->sys, db->nsys, sizeof *db->sys, by_name_and_path);
  uint32_t n = 1;
  for (uint32_t i = 1; i < db->nsys; ++i) {
    if (by_name_and_path(&db->sys[i], &db->sys[n - 1]) == 0) {
      ui_mem_free(db->sys[i].name);
      ui_mem_free(db->sys[i].path);
    } else {
      db->sys[n++] = db->sys[i];
    }
  }
  db->nsys = n;
}

void fonts_sys_close(font_db *db) {
  fc_ctx *c = db->sys_ctx;
  if (c == NULL)
    return;
  if (c->config != NULL)
    FcConfigDestroy(c->config);
  ui_mem_free(c->found);
  ui_mem_free(c);
  db->sys_ctx = NULL;
}

/* fontconfig lists families, not styles. */
int fonts_sys_matches(const char *name, const char *family) {
  return strcasecmp(name, family) == 0;
}

static int installed(const font_db *db, const char *family) {
  for (uint32_t i = 0; i < db->nsys; ++i)
    if (strcasecmp(db->sys[i].name, family) == 0)
      return 1;
  return 0;
}

const char *fonts_sys_alias(font_db *db, const char *name) {
  /* CSS generic names, as fontconfig knows them */
  static const char *const generics[][2] = {
      {"serif", "serif"},           {"sans-serif", "sans-serif"},
      {"monospace", "monospace"},   {"cursive", "cursive"},
      {"fantasy", "fantasy"},       {"system-ui", "system-ui"},
      {"ui-sans-serif", "sans-serif"}, {"ui-monospace", "monospace"},
      {"ui-serif", "serif"}};
  /* free fonts with the same metrics, which browsers on Linux also use
   * where the font itself is missing */
  static const char *const twins[][2] = {
      {"Arial", "Liberation Sans"},
      {"Helvetica", "Liberation Sans"},
      {"Times New Roman", "Liberation Serif"},
      {"Times", "Liberation Serif"},
      {"Courier New", "Liberation Mono"},
      {"Courier", "Liberation Mono"},
      {"Calibri", "Carlito"},
      {"Cambria", "Caladea"}};
  fc_ctx *c = db->sys_ctx;
  if (c == NULL || c->config == NULL)
    return NULL;
  for (size_t i = 0; i < sizeof generics / sizeof generics[0]; ++i)
    if (strcasecmp(name, generics[i][0]) == 0)
      return match(c, generics[i][1], 0) ? c->name : NULL;
  for (size_t i = 0; i < sizeof twins / sizeof twins[0]; ++i)
    if (strcasecmp(name, twins[i][0]) == 0)
      return !installed(db, name) && installed(db, twins[i][1]) ? twins[i][1]
                                                                : NULL;
  return NULL;
}

/* First the families that already helped (a page in Chinese asks for
 * hundreds of characters of one font), then fontconfig's choice. */
const char *fonts_sys_fallback(font_db *db, uint32_t k, uint32_t cp) {
  fc_ctx *c = db->sys_ctx;
  if (c == NULL || c->config == NULL || k > c->nfound)
    return NULL;
  if (k < c->nfound)
    return c->found[k];
  if (!match(c, NULL, cp))
    return NULL;
  for (uint32_t i = 0; i < c->nfound; ++i)
    if (strcmp(c->found[i], c->name) == 0)
      return NULL; /* tried above */
  if (c->nfound == c->capfound) {
    uint32_t cap = c->capfound ? c->capfound * 2 : 8;
    void *v = ui_mem_realloc(c->found, cap * sizeof *c->found);
    if (v == NULL)
      return c->name;
    c->found = v;
    c->capfound = cap;
  }
  memcpy(c->found[c->nfound++], c->name, sizeof c->name);
  return c->name;
}
