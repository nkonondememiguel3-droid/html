/*
 * css_sheet.h - stylesheets and style attributes (internal).
 *
 * Error handling follows CSS: an invalid selector drops its rule, an
 * invalid declaration drops only itself, and parsing always continues.
 * Each problem is reported through the log callback with its position.
 */
#ifndef CSS_SHEET_H
#define CSS_SHEET_H

#include "css_media.h"
#include "css_props.h"
#include "css_selector.h"

#include <stddef.h>
#include <stdint.h>

/* One selector with the declarations of its rule; a rule with a selector
 * list becomes one css_rule per selector. */
typedef struct css_rule {
  css_selector selector;
  size_t decl_begin, decl_count; /* range in css_sheet.decls */
  uint32_t order;                /* source order within the sheet */
  int media;                     /* index in css_sheet.media, -1: always */
} css_rule;

/* An @media block. */
typedef struct css_media {
  const css_token *t; /* the condition */
  size_t n;
  int outer;          /* the block it is in, or -1 */
  uint8_t applies;    /* as of the last css_sheet_eval_media */
} css_media;

/* A step of @keyframes. "0%, 50% { }" makes two. */
typedef struct css_keyframe {
  float offset; /* 0..1 */
  size_t decl_begin, decl_count; /* range in css_sheet.decls */
} css_keyframe;

typedef struct css_keyframes {
  const char *name;
  int media;            /* like css_rule.media */
  size_t begin, count;  /* range in css_sheet.frames, by offset */
} css_keyframes;

typedef struct css_sheet {
  css_rule *rules;
  size_t rule_count, rule_cap;
  css_decl_list decls;
  css_media *media;
  size_t media_count, media_cap;
  css_keyframes *keyframes;
  size_t keyframes_count, keyframes_cap;
  css_keyframe *frames;
  size_t frame_count, frame_cap;
  css_arena *arena;
  size_t problems; /* how many messages were logged */
  uint8_t flags;   /* union of CSS_SEL_F_* over all selectors */
} css_sheet;

typedef void (*css_log_fn)(unsigned line, unsigned col, const char *message,
                           void *userdata);

/* Parses a stylesheet. Returns 0 only on allocation failure. */
int css_sheet_parse(const char *css, size_t len, css_sheet *out,
                    css_log_fn log, void *userdata);
void css_sheet_free(css_sheet *sheet);

/* Evaluates the @media conditions; 1 if any result is a new one. */
int css_sheet_eval_media(css_sheet *sheet, const css_media_env *env);

/* Parses a style="" attribute value into `out`. Returns 0 only on
 * allocation failure. */
int css_parse_inline(const char *css, size_t len, css_decl_list *out,
                     css_arena **arena, css_log_fn log, void *userdata);

#endif /* CSS_SHEET_H */
