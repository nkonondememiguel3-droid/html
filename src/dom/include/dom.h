/*
 * dom.h - the document tree.
 *
 * lexbor parses the HTML and owns the nodes, but it is an implementation
 * detail: no lexbor type or header appears here. A dom_node* is a stable
 * handle for as long as the node is in the document (or detached but not
 * removed with dom_remove).
 *
 * Strings returned by this API are UTF-8, NUL-terminated, owned by the
 * document, and valid until the node or attribute they belong to changes.
 * Functions returning `char *` through an out-parameter allocate; release
 * those with dom_free.
 *
 * Every mutation marks the affected nodes dirty (see dom_dirty_flags) so
 * style and layout can redo only what changed.
 *
 * Threading: a document may be read from several threads at once, but must
 * not be read while another thread mutates it. Lookups that rebuild an
 * index (dom_get_by_id, dom_get_by_class) count as mutations.
 */
#ifndef DOM_H
#define DOM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum dom_status {
  DOM_OK = 0,
  DOM_ERR_INVALID_ARG,
  DOM_ERR_NOMEM,
  DOM_ERR_PARSE,
  DOM_ERR_IO,       /* file could not be read, or writer failed */
  DOM_ERR_HIERARCHY /* the insertion would create a cycle */
} dom_status;

typedef enum dom_node_type {
  DOM_NODE_ELEMENT,
  DOM_NODE_TEXT,
  DOM_NODE_COMMENT,
  DOM_NODE_DOCUMENT,
  DOM_NODE_DOCTYPE,
  DOM_NODE_OTHER
} dom_node_type;

/* What a node needs redone. A node that was never cleaned is fully dirty. */
typedef enum dom_dirty_flags {
  DOM_DIRTY_STYLE = 1u << 0,      /* attributes, id or classes changed */
  DOM_DIRTY_CHILDREN = 1u << 1,   /* children or text changed */
  DOM_DIRTY_DESCENDANT = 1u << 2, /* some descendant is dirty */
  DOM_DIRTY_ALL = DOM_DIRTY_STYLE | DOM_DIRTY_CHILDREN | DOM_DIRTY_DESCENDANT
} dom_dirty_flags;

typedef struct dom_document dom_document;
typedef struct dom_node dom_node;

/* Output callback for dom_serialize: return 0 to continue. */
typedef int (*dom_write_fn)(const char *data, size_t len, void *userdata);

/* --- documents ---------------------------------------------------------- */

/* Parses `len` bytes of UTF-8 HTML (need not be NUL-terminated; a leading
 * byte-order mark is skipped). */
dom_status dom_parse(const char *html, size_t len, dom_document **out);
/* Reads and parses a file. `path` is UTF-8. */
dom_status dom_load_file(const char *path, dom_document **out);
void dom_destroy(dom_document *doc); /* accepts NULL */

dom_node *dom_root(const dom_document *doc);     /* the document node */
dom_node *dom_html(const dom_document *doc);     /* <html> */
dom_node *dom_head(const dom_document *doc);     /* <head> */
dom_node *dom_body(const dom_document *doc);     /* <body> */
dom_document *dom_owner(const dom_node *node);

/* --- navigation (NULL when absent) -------------------------------------- */

dom_node *dom_parent(const dom_node *node);
dom_node *dom_first_child(const dom_node *node);
dom_node *dom_last_child(const dom_node *node);
dom_node *dom_next_sibling(const dom_node *node);
dom_node *dom_prev_sibling(const dom_node *node);
/* The node after `node` in document order within `root`'s subtree, or NULL
 * at the end. Walk a subtree with:
 *   for (n = root; n; n = dom_next_in_tree(root, n)) ... */
dom_node *dom_next_in_tree(const dom_node *root, const dom_node *node);
/* Same, but skipping `node`'s descendants. */
dom_node *dom_next_skip_children(const dom_node *root, const dom_node *node);

/* --- node data ---------------------------------------------------------- */

dom_node_type dom_type(const dom_node *node);
/* Lower-case local name of an element ("div"); NULL for other nodes. */
const char *dom_tag(const dom_node *node, size_t *len);
/* Character data of a text or comment node; NULL for other nodes. */
const char *dom_data(const dom_node *node, size_t *len);
/* All text in the subtree, concatenated (like Node.textContent), NUL
 * terminated; free *out with dom_free. */
dom_status dom_text_content(const dom_node *node, char **out, size_t *len);
/* Replaces the element's children with one text node (or none if empty). */
dom_status dom_set_text(dom_node *node, const char *text, size_t len);

/* --- attributes --------------------------------------------------------- */

const char *dom_attr(const dom_node *node, const char *name, size_t *len);
dom_status dom_set_attr(dom_node *node, const char *name, const char *value);
dom_status dom_remove_attr(dom_node *node, const char *name);
/* Iterates attributes: index 0..n-1; returns 0 past the end. */
int dom_attr_at(const dom_node *node, size_t index, const char **name,
                const char **value);

int dom_has_class(const dom_node *node, const char *cls);
dom_status dom_add_class(dom_node *node, const char *cls);
dom_status dom_remove_class(dom_node *node, const char *cls);

/* --- lookup ------------------------------------------------------------- */

/* First element in document order with this id, or NULL. */
dom_node *dom_get_by_id(dom_document *doc, const char *id);
/* Elements with this class in document order. Writes up to `cap` of them
 * to `out` (may be NULL) and returns how many there are in total. */
size_t dom_get_by_class(dom_document *doc, const char *cls, dom_node **out,
                        size_t cap);

/* --- tree changes ------------------------------------------------------- */

dom_status dom_create_element(dom_document *doc, const char *tag,
                              dom_node **out);
dom_status dom_create_text(dom_document *doc, const char *text, size_t len,
                           dom_node **out);
/* Moves `child` (detaching it first if needed) to the end of `parent`. */
dom_status dom_append(dom_node *parent, dom_node *child);
/* Moves `node` to just before `ref`. */
dom_status dom_insert_before(dom_node *ref, dom_node *node);
/* Detaches `node` and frees it with its subtree. The handles become
 * invalid. The document node and <html> cannot be removed. */
dom_status dom_remove(dom_node *node);

/* --- dirty tracking ----------------------------------------------------- */

unsigned dom_dirty(const dom_node *node);
/* Sets flags on `node` and DOM_DIRTY_DESCENDANT on its ancestors, e.g. when
 * an interaction state such as :hover changes. */
void dom_mark_dirty(dom_node *node, unsigned flags);
void dom_clear_dirty(dom_node *node, unsigned flags);
/* Clears every flag on every node of the subtree. */
void dom_clear_dirty_subtree(dom_node *root);

/* --- per-node user data (style and layout attach their state here) ------ */

void dom_set_userdata(dom_node *node, void *userdata);
void *dom_userdata(const dom_node *node);

/* Called once for every node with non-NULL userdata that is freed: by
 * dom_remove, by dom_set_text replacing children, and by dom_destroy
 * (including nodes that were created but never attached). The node may
 * only be used to identify it; do not navigate from it. */
typedef void (*dom_release_fn)(dom_node *node, void *node_userdata,
                               void *userdata);
void dom_set_release_hook(dom_document *doc, dom_release_fn fn,
                          void *userdata);

/* --- misc --------------------------------------------------------------- */

dom_status dom_serialize(const dom_node *node, dom_write_fn write,
                         void *userdata);
void dom_free(void *p);
const char *dom_status_str(dom_status status);

#ifdef __cplusplus
}
#endif

#endif /* DOM_H */
