/*
 * css_selector.h - Selectors Level 4 subset: parsing, specificity and
 * matching against dom nodes (internal).
 *
 * Supported: type, *, #id, .class, [attr], [attr=v], ~= |= ^= $= *= with
 * an optional i/s flag, the descendant, child (>), next-sibling (+) and
 * subsequent-sibling (~) combinators, and the pseudo-classes :hover,
 * :active, :focus, :focus-visible, :focus-within, :checked, :disabled,
 * :enabled, :link, :any-link, :visited, :root, :empty, :first-child,
 * :last-child, :only-child, :first-of-type, :last-of-type, :only-of-type,
 * :nth-child(), :nth-last-child(), :nth-of-type(), :nth-last-of-type(),
 * :not(), :is(), :where(). ::before and ::after may end a selector.
 */
#ifndef CSS_SELECTOR_H
#define CSS_SELECTOR_H

#include "css_props.h"
#include "dom.h"

#include <stddef.h>
#include <stdint.h>

typedef enum css_simple_kind {
  CSS_SEL_TYPE,
  CSS_SEL_UNIVERSAL,
  CSS_SEL_ID,
  CSS_SEL_CLASS,
  CSS_SEL_ATTR,
  CSS_SEL_PSEUDO
} css_simple_kind;

typedef enum css_attr_op {
  CSS_ATTR_EXISTS,
  CSS_ATTR_EQ,       /* = */
  CSS_ATTR_INCLUDES, /* ~= */
  CSS_ATTR_DASH,     /* |= */
  CSS_ATTR_PREFIX,   /* ^= */
  CSS_ATTR_SUFFIX,   /* $= */
  CSS_ATTR_SUBSTR    /* *= */
} css_attr_op;

typedef enum css_pseudo {
  CSS_PC_HOVER,
  CSS_PC_ACTIVE,
  CSS_PC_FOCUS,
  CSS_PC_FOCUS_WITHIN,
  CSS_PC_CHECKED,
  CSS_PC_DISABLED,
  CSS_PC_ENABLED,
  CSS_PC_LINK,
  CSS_PC_VISITED,
  CSS_PC_ROOT,
  CSS_PC_EMPTY,
  CSS_PC_POPOVER_OPEN,
  CSS_PC_MODAL,
  CSS_PC_OPEN,
  CSS_PC_FIRST_CHILD,
  CSS_PC_LAST_CHILD,
  CSS_PC_ONLY_CHILD,
  CSS_PC_FIRST_OF_TYPE,
  CSS_PC_LAST_OF_TYPE,
  CSS_PC_ONLY_OF_TYPE,
  CSS_PC_NTH_CHILD,
  CSS_PC_NTH_LAST_CHILD,
  CSS_PC_NTH_OF_TYPE,
  CSS_PC_NTH_LAST_OF_TYPE,
  CSS_PC_NOT,
  CSS_PC_IS,
  CSS_PC_WHERE
} css_pseudo;

typedef enum css_combinator {
  CSS_COMB_NONE,       /* leftmost compound */
  CSS_COMB_DESCENDANT, /* whitespace */
  CSS_COMB_CHILD,      /* > */
  CSS_COMB_NEXT,       /* + */
  CSS_COMB_SUBSEQUENT  /* ~ */
} css_combinator;

struct css_selector_list;

typedef struct css_simple {
  uint8_t kind;  /* css_simple_kind */
  uint8_t op;    /* css_attr_op */
  uint8_t pseudo;
  uint8_t icase; /* [attr=v i] */
  const char *name; /* type and attribute names are lower-cased */
  size_t name_len;
  const char *value;
  size_t value_len;
  int nth_a, nth_b; /* an+b */
  const struct css_selector_list *args; /* :not, :is, :where */
} css_simple;

typedef struct css_compound {
  const css_simple *simples;
  size_t count;
  uint8_t combinator; /* how this compound relates to the one on its left */
} css_compound;

/* Selector feature flags, for invalidation. */
enum {
  CSS_SEL_F_STATE = 1,        /* :hover, :active, :focus*, :checked */
  CSS_SEL_F_SIBLING = 2,      /* + or ~ combinators */
  CSS_SEL_F_ATTR = 4,         /* attribute selectors */
  CSS_SEL_F_STRUCTURAL = 8,   /* :nth-*, :first-*, :last-*, :only-*, :empty */
  CSS_SEL_F_FOCUS_WITHIN = 16, /* :focus-within */
  CSS_SEL_F_ELEMENT = 32       /* ::before, ::after */
};

typedef struct css_selector {
  const css_compound *compounds; /* left to right */
  size_t count;
  uint32_t specificity; /* a << 20 | b << 10 | c */
  uint8_t flags;
  uint8_t element; /* 0, or style_pseudo + 1: ::before, ::after */
} css_selector;

typedef struct css_selector_list {
  const css_selector *items;
  size_t count;
} css_selector_list;

typedef enum css_sel_result {
  CSS_SEL_OK = 0,
  CSS_SEL_INVALID,
  CSS_SEL_UNSUPPORTED, /* valid CSS we do not implement (::marker) */
  CSS_SEL_NOMEM
} css_sel_result;

/* Parses a comma-separated selector list from [begin, end). All memory
 * comes from `arena`. */
css_sel_result css_parse_selectors(const css_token *begin,
                                   const css_token *end, css_arena **arena,
                                   css_selector_list *out);

/* What matching needs to know beyond the tree. */
typedef struct css_match_ctx {
  unsigned (*state)(const dom_node *element, void *userdata); /* STYLE_STATE_* */
  void *userdata;
  const dom_node *focused; /* for :focus-within; may be NULL */
  /* Optional: the 1-based position of `element` among its element
   * siblings (counted from the end when from_end), or 0 when unknown.
   * Lets the caller cache positions so :nth-child over n siblings costs
   * O(n) instead of O(n^2). Only asked for the plain (not -of-type) form. */
  int (*position)(const dom_node *element, int from_end, void *userdata);
} css_match_ctx;

int css_selector_matches(const css_selector *sel, const dom_node *element,
                         const css_match_ctx *ctx);

/* The rightmost compound's best bucket key. */
typedef enum { CSS_KEY_ID, CSS_KEY_CLASS, CSS_KEY_TYPE, CSS_KEY_UNIVERSAL }
    css_key_kind;
css_key_kind css_selector_key(const css_selector *sel, const char **key,
                              size_t *len);

/* Allocates n bytes aligned for any object from the arena. */
void *css_arena_alloc(css_arena **arena, size_t n);

#endif /* CSS_SELECTOR_H */
