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
extern "C"
{
#endif

    typedef enum domStatus
    {
        DOM_OK = 0,
        DOM_ERR_INVALID_ARG,
        DOM_ERR_NOMEM,
        DOM_ERR_PARSE,
        DOM_ERR_IO,       /* file could not be read, or writer failed */
        DOM_ERR_HIERARCHY /* the insertion would create a cycle */
    } domStatus;

    typedef enum domNodeType
    {
        DOM_NODE_ELEMENT,
        DOM_NODE_TEXT,
        DOM_NODE_COMMENT,
        DOM_NODE_DOCUMENT,
        DOM_NODE_DOCTYPE,
        DOM_NODE_OTHER
    } domNodeType;

    typedef enum domDirtyFlags
    {
        DOM_DIRTY_STYLE = 1u << 0,      // attributes, id or classes changed
        DOM_DIRTY_CHILDREN = 1u << 1,   // children or text changed
        DOM_DIRTY_DESCENDANT = 1u << 2, // some descendant are dirty
        DOM_DIRTY_ALL
        = DOM_DIRTY_STYLE | DOM_DIRTY_CHILDREN | DOM_DIRTY_DESCENDANT
    } domDirtyFlags;

    typedef struct dom_document domDocument;
    typedef struct dom_node domNode;

    // Output callback for dom_serialize: return 0 to continue.
    typedef int (*domWriteFn) (const char *data, size_t len, void *userdata);

    domStatus domParse (const char *html, size_t len,
                        domDocument **out);
    // Reads and parses a file. `path` is UTF-8.
    domStatus domLoadFile (const char *path, domDocument **out);
    void domDestroy (domDocument *doc); // accepts NULL

    domNode *domRoot (const domDocument *doc);
    domNode *domHtml (const domDocument *doc);
    domNode *domHead (const domDocument *doc);
    domNode *domBody (const domDocument *doc);
    domDocument *domOwner (const domNode *node);

    domNode *domParent (const domNode *node);
    domNode *domFirstChild (const domNode *node);
    domNode *domLastChild (const domNode *node);
    domNode *domNextSibling (const domNode *node);
    domNode *domPrevSibling (const domNode *node);
    domNode *domNextInTree (const domNode *root, const domNode *node);
    domNode *domNextSkipChild (const domNode *root, const domNode *node);

    domNodeType domType (const domNode *node);
    const char *domTag (const domNode *node, size_t *len);
    const char *domData (const domNode *node, size_t *len);
    domStatus domTextContent (const domNode *node, char **out, size_t *len);
    domStatus domSetText (domNode *node, const char *text, size_t len);

    const char *domAttr (const domNode *node, const char *name, size_t *len);
    domStatus domSetAttr (domNode *node, const char *name, const char *value);
    domStatus domRemoveAttr (domNode *node, const char *name);
    int domAttrAt (const domNode *node, size_t index, const char **name,
                   const char **value);

    int domHasClass (const domNode *node, const char *cls);
    domStatus domAddClass (domNode *node, const char *cls);
    domStatus domRemoveClass (domNode *node, const char *cls);

    domNode *domGetById (domDocument *doc, const char *id);
    size_t domGetByClass (domDocument *doc, const char *cls, domNode **out,
                          size_t cap);

    domStatus domCreateElement (domDocument *doc, const char *tag,
                                domNode **out);
    domStatus domCreateText (domDocument *doc, const char *text, size_t len,
                             domNode **out);
    domStatus domAppend (domNode *parent, domNode *child);
    domStatus domInsertBefore (domNode *ref, domNode *node);
    domStatus domRemove (domNode *node);

    unsigned domDirty (const domNode *node);
    void domMarkDirty (domNode *node, unsigned flags);
    void domClearDirty (domNode *node, unsigned flags);
    void domClearDirtySubtree (domNode *root);

    void domSetUserData (domNode *node, void *userdata);
    void *domUserData (const domNode *node);

    typedef void (*domReleaseFn) (domNode *node, void *nodeUserdata,
                                  void *userdata);
    void domSetReleaseHook (domDocument *doc, domReleaseFn fn, void *userdata);

    domStatus domSerialize (const domNode *node, domWriteFn write,
                            void *userdata);
    void domFree (void *p);
    const char *domStatusStr (domStatus status);

#ifdef __cplusplus
}
#endif

#endif // DOM_H

