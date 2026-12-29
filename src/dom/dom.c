/*
 * dom.c - the document tree, implemented over lexbor.
 *
 * A dom_node* is the lexbor node pointer itself; the cast is confined to
 * this file. Our per-node state (dirty flags, userdata) lives in a small
 * record hung off lexbor's spare `user` field and allocated lazily: a node
 * with no record is fully dirty and has no userdata, so parsing allocates
 * nothing extra. Records come from a pooled free list owned by the
 * document, and are returned to it when nodes are removed.
 *
 * id and class lookups use hash indexes built in one document-order walk
 * and dropped on any change that could affect them.
 */
#include "dom.h"
#include "strmap.h"
#include "ui_mem.h"

#include <lexbor/dom/interfaces/character_data.h>
#include <lexbor/dom/interfaces/element.h>
#include <lexbor/dom/interfaces/text.h>
#include <lexbor/html/interfaces/document.h>
#include <lexbor/html/serialize.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

typedef struct node_ext
{
    void *userdata;
    unsigned dirty;
    int in_use;
    lxb_dom_node_t *node; /* owner, for the release hook */
    struct node_ext *next_free;
} node_ext;

#define EXT_BLOCK 256

typedef struct ext_block
{
    struct ext_block *next;
    node_ext items[EXT_BLOCK];
} ext_block;

struct dom_document
{
    lxb_html_document_t *html;
    node_ext root_ext; /* the document node's record, never pooled */
    ext_block *blocks;
    node_ext *free_ext;
    strmap ids, classes;
    int index_valid;
    dom_release_fn release_fn;
    void *release_userdata;
};

#define LXB(n) ((lxb_dom_node_t *)(n))
#define DOMN(n) ((dom_node *)(n))

/* ASCII whitespace as HTML defines it. */
static int
is_space (unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

static dom_status
from_lxb (lxb_status_t st)
{
    if (st == LXB_STATUS_OK)
        return DOM_OK;
    return st == LXB_STATUS_ERROR_MEMORY_ALLOCATION ? DOM_ERR_NOMEM
                                                    : DOM_ERR_PARSE;
}

static dom_document *
doc_of (const lxb_dom_node_t *n)
{
    return n->owner_document->user;
}

/* --- per-node records --------------------------------------------------- */

static node_ext *
ext_get (const lxb_dom_node_t *n)
{
    return n->user;
}

static node_ext *
ext_ensure (lxb_dom_node_t *n)
{
    if (n->user != NULL)
        return n->user;
    dom_document *doc = doc_of (n);
    if (doc->free_ext == NULL)
        {
            ext_block *b
                = ui_mem_calloc (1, sizeof *b); /* in_use = 0 everywhere */
            if (b == NULL)
                return NULL;
            b->next = doc->blocks;
            doc->blocks = b;
            for (int i = EXT_BLOCK - 1; i >= 0; --i)
                {
                    b->items[i].next_free = doc->free_ext;
                    doc->free_ext = &b->items[i];
                }
        }
    node_ext *e = doc->free_ext;
    doc->free_ext = e->next_free;
    e->userdata = NULL;
    e->dirty = DOM_DIRTY_ALL; /* same meaning as having no record */
    e->in_use = 1;
    e->node = n;
    e->next_free = NULL;
    n->user = e;
    return e;
}

static void
notify_release (dom_document *doc, node_ext *e)
{
    if (doc->release_fn != NULL && e->userdata != NULL)
        doc->release_fn (DOMN (e->node), e->userdata, doc->release_userdata);
    e->userdata = NULL;
}

/* Before a subtree is freed. */
static void
ext_release_subtree (dom_document *doc, lxb_dom_node_t *root)
{
    lxb_html_document_t *html = doc->html;
    for (lxb_dom_node_t *n = root; n != NULL;
         n = (lxb_dom_node_t *)dom_next_in_tree (DOMN (root), DOMN (n)))
        {
            /* lexbor keeps direct pointers to <head> and <body>. */
            if (n == lxb_dom_interface_node (html->head))
                html->head = NULL;
            if (n == lxb_dom_interface_node (html->body))
                html->body = NULL;
            node_ext *e = n->user;
            if (e != NULL && e != &doc->root_ext)
                {
                    notify_release (doc, e);
                    e->in_use = 0;
                    e->node = NULL;
                    e->next_free = doc->free_ext;
                    doc->free_ext = e;
                    n->user = NULL;
                }
        }
}

/* --- dirty propagation -------------------------------------------------- */

static void
mark_up (lxb_dom_node_t *n)
{
    for (n = n->parent; n != NULL; n = n->parent)
        {
            node_ext *e = ext_get (n);
            if (e != NULL)
                e->dirty |= DOM_DIRTY_DESCENDANT;
        }
}

static void
mark (lxb_dom_node_t *n, unsigned flags)
{
    node_ext *e = ext_get (n);
    if (e != NULL)
        e->dirty |= flags;
    mark_up (n);
}

/* A subtree that moves must be restyled where it lands. */
static void
mark_subtree_all (lxb_dom_node_t *root)
{
    for (lxb_dom_node_t *n = root; n != NULL;
         n = (lxb_dom_node_t *)dom_next_in_tree (DOMN (root), DOMN (n)))
        {
            node_ext *e = ext_get (n);
            if (e != NULL)
                e->dirty = DOM_DIRTY_ALL;
        }
}

static int
is_attached (const lxb_dom_node_t *n)
{
    while (n->parent != NULL)
        n = n->parent;
    return n->type == LXB_DOM_NODE_TYPE_DOCUMENT;
}

static void
invalidate_index (dom_document *doc)
{
    doc->index_valid = 0;
}

/* --- documents ---------------------------------------------------------- */

static dom_status
doc_create (dom_document **out)
{
    dom_document *doc = ui_mem_calloc (1, sizeof *doc);
    if (doc == NULL)
        return DOM_ERR_NOMEM;
    doc->html = lxb_html_document_create ();
    if (doc->html == NULL)
        {
            ui_mem_free (doc);
            return DOM_ERR_NOMEM;
        }
    strmap_init (&doc->ids);
    strmap_init (&doc->classes);
    lxb_dom_document_t *d = lxb_dom_interface_document (doc->html);
    d->user = doc;
    doc->root_ext.dirty = DOM_DIRTY_ALL;
    doc->root_ext.node = lxb_dom_interface_node (doc->html);
    *out = doc;
    return DOM_OK;
}

dom_status
dom_parse (const char *html, size_t len, dom_document **out)
{
    if (out == NULL)
        return DOM_ERR_INVALID_ARG;
    *out = NULL;
    if (html == NULL)
        return DOM_ERR_INVALID_ARG;
    if (len >= 3 && memcmp (html, "\xEF\xBB\xBF", 3) == 0)
        {
            html += 3;
            len -= 3;
        }

    dom_document *doc;
    dom_status st = doc_create (&doc);
    if (st != DOM_OK)
        return st;
    st = from_lxb (
        lxb_html_document_parse (doc->html, (const lxb_char_t *)html, len));
    if (st != DOM_OK)
        {
            dom_destroy (doc);
            return st;
        }
    /* Set after parsing: lexbor may rebuild the document node. */
    lxb_dom_interface_node (doc->html)->user = &doc->root_ext;
    *out = doc;
    return DOM_OK;
}

static FILE *
open_utf8 (const char *path)
{
#ifdef _WIN32
    int n = MultiByteToWideChar (CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL,
                                 0);
    if (n <= 0)
        return NULL;
    wchar_t *w = ui_mem_malloc ((size_t)n * sizeof *w);
    if (w == NULL)
        return NULL;
    FILE *f = NULL;
    if (MultiByteToWideChar (CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, n)
        > 0)
        f = _wfopen (w, L"rb");
    ui_mem_free (w);
    return f;
#else
    return fopen (path, "rb");
#endif
}

dom_status
dom_load_file (const char *path, dom_document **out)
{
    if (out == NULL)
        return DOM_ERR_INVALID_ARG;
    *out = NULL;
    if (path == NULL)
        return DOM_ERR_INVALID_ARG;

    FILE *f = open_utf8 (path);
    if (f == NULL)
        return DOM_ERR_IO;

    /* Read in growing chunks: works for any stream and needs no size query. */
    size_t cap = 64 * 1024, len = 0;
    char *buf = ui_mem_malloc (cap);
    dom_status st = buf ? DOM_OK : DOM_ERR_NOMEM;
    while (st == DOM_OK)
        {
            if (len == cap)
                {
                    char *bigger = cap <= SIZE_MAX / 2
                                       ? ui_mem_realloc (buf, cap * 2)
                                       : NULL;
                    if (bigger == NULL)
                        {
                            st = DOM_ERR_NOMEM;
                            break;
                        }
                    buf = bigger;
                    cap *= 2;
                }
            size_t got = fread (buf + len, 1, cap - len, f);
            len += got;
            if (got == 0)
                {
                    if (ferror (f))
                        st = DOM_ERR_IO;
                    break;
                }
        }
    fclose (f);
    if (st == DOM_OK)
        st = dom_parse (buf, len, out);
    ui_mem_free (buf);
    return st;
}

void
dom_destroy (dom_document *doc)
{
    if (doc == NULL)
        return;

    /* Every live record, attached or not, is in a block. */
    for (ext_block *b = doc->blocks; b != NULL; b = b->next)
        for (int i = 0; i < EXT_BLOCK; ++i)
            if (b->items[i].in_use)
                notify_release (doc, &b->items[i]);

    notify_release (doc, &doc->root_ext);
    lxb_html_document_destroy (doc->html);
    strmap_free (&doc->ids);
    strmap_free (&doc->classes);
    while (doc->blocks != NULL)
        {
            ext_block *next = doc->blocks->next;
            ui_mem_free (doc->blocks);
            doc->blocks = next;
        }

    ui_mem_free (doc);
}

dom_node *
dom_root (const dom_document *doc)
{
    return doc ? DOMN (lxb_dom_interface_node (doc->html)) : NULL;
}

dom_node *
dom_html (const dom_document *doc)
{
    if (doc == NULL)
        return NULL;
    return DOMN (
        lxb_dom_document_element (lxb_dom_interface_document (doc->html)));
}

dom_node *
dom_head (const dom_document *doc)
{
    return doc ? DOMN (lxb_html_document_head_element (doc->html)) : NULL;
}

dom_node *
dom_body (const dom_document *doc)
{
    return doc ? DOMN (lxb_html_document_body_element (doc->html)) : NULL;
}

dom_document *
dom_owner (const dom_node *node)
{
    return node ? doc_of (LXB (node)) : NULL;
}

/* --- navigation --------------------------------------------------------- */

dom_node *
dom_parent (const dom_node *n)
{
    return n ? DOMN (LXB (n)->parent) : NULL;
}
dom_node *
dom_first_child (const dom_node *n)
{
    return n ? DOMN (LXB (n)->first_child) : NULL;
}
dom_node *
dom_last_child (const dom_node *n)
{
    return n ? DOMN (LXB (n)->last_child) : NULL;
}
dom_node *
dom_next_sibling (const dom_node *n)
{
    return n ? DOMN (LXB (n)->next) : NULL;
}
dom_node *
dom_prev_sibling (const dom_node *n)
{
    return n ? DOMN (LXB (n)->prev) : NULL;
}

dom_node *
dom_next_skip_children (const dom_node *root, const dom_node *node)
{
    const lxb_dom_node_t *n = LXB (node);
    while (n != NULL && n != LXB (root))
        {
            if (n->next != NULL)
                return DOMN (n->next);
            n = n->parent;
        }
    return NULL;
}

dom_node *
dom_next_in_tree (const dom_node *root, const dom_node *node)
{
    if (node == NULL)
        return NULL;
    if (LXB (node)->first_child != NULL)
        return DOMN (LXB (node)->first_child);
    return dom_next_skip_children (root, node);
}

/* --- node data ---------------------------------------------------------- */

dom_node_type
dom_type (const dom_node *node)
{
    if (node == NULL)
        return DOM_NODE_OTHER;
    switch (LXB (node)->type)
        {
        case LXB_DOM_NODE_TYPE_ELEMENT:
            return DOM_NODE_ELEMENT;
        case LXB_DOM_NODE_TYPE_TEXT:
        case LXB_DOM_NODE_TYPE_CDATA_SECTION:
            return DOM_NODE_TEXT;
        case LXB_DOM_NODE_TYPE_COMMENT:
            return DOM_NODE_COMMENT;
        case LXB_DOM_NODE_TYPE_DOCUMENT:
            return DOM_NODE_DOCUMENT;
        case LXB_DOM_NODE_TYPE_DOCUMENT_TYPE:
            return DOM_NODE_DOCTYPE;
        default:
            return DOM_NODE_OTHER;
        }
}

static int
is_element (const dom_node *n)
{
    return n != NULL && LXB (n)->type == LXB_DOM_NODE_TYPE_ELEMENT;
}

static int
is_chardata (const dom_node *n)
{
    dom_node_type t = dom_type (n);
    return n != NULL && (t == DOM_NODE_TEXT || t == DOM_NODE_COMMENT);
}

const char *
dom_tag (const dom_node *node, size_t *len)
{
    size_t dummy;
    if (len == NULL)
        len = &dummy;
    *len = 0;
    if (!is_element (node))
        return NULL;
    return (const char *)lxb_dom_element_local_name (
        lxb_dom_interface_element (LXB (node)), len);
}

const char *
dom_data (const dom_node *node, size_t *len)
{
    size_t dummy;
    if (len == NULL)
        len = &dummy;
    *len = 0;
    if (!is_chardata (node))
        return NULL;
    const lxb_dom_character_data_t *cd
        = lxb_dom_interface_character_data (LXB (node));
    *len = cd->data.length;
    return cd->data.data ? (const char *)cd->data.data : "";
}

typedef struct
{
    char *buf;
    size_t len, cap;
} strbuf;

static int
sb_append (strbuf *sb, const char *s, size_t n)
{
    if (n > SIZE_MAX - sb->len - 1)
        return 0;
    if (sb->len + n + 1 > sb->cap)
        {
            size_t cap = sb->cap ? sb->cap : 64;
            while (cap < sb->len + n + 1)
                cap = cap <= SIZE_MAX / 2 ? cap * 2 : SIZE_MAX;
            char *b = ui_mem_realloc (sb->buf, cap);
            if (b == NULL)
                return 0;
            sb->buf = b;
            sb->cap = cap;
        }
    if (n > 0)
        memcpy (sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
    return 1;
}

dom_status
dom_text_content (const dom_node *node, char **out, size_t *len)
{
    if (out != NULL)
        *out = NULL;
    if (len != NULL)
        *len = 0;
    if (node == NULL || out == NULL)
        return DOM_ERR_INVALID_ARG;

    strbuf sb = { 0 };
    if (!sb_append (&sb, "", 0))
        return DOM_ERR_NOMEM;
    for (const dom_node *n = node; n != NULL; n = dom_next_in_tree (node, n))
        {
            if (dom_type (n) != DOM_NODE_TEXT)
                continue;
            size_t dl;
            const char *d = dom_data (n, &dl);
            if (!sb_append (&sb, d, dl))
                {
                    ui_mem_free (sb.buf);
                    return DOM_ERR_NOMEM;
                }
        }
    *out = sb.buf;
    if (len != NULL)
        *len = sb.len;
    return DOM_OK;
}

static void
remove_children (dom_document *doc, lxb_dom_node_t *parent)
{
    while (parent->first_child != NULL)
        {
            lxb_dom_node_t *c = parent->first_child;
            ext_release_subtree (doc, c);
            lxb_dom_node_remove (c);
            lxb_dom_node_destroy_deep (c);
        }
}

dom_status
dom_set_text (dom_node *node, const char *text, size_t len)
{
    if (node == NULL || (text == NULL && len > 0))
        return DOM_ERR_INVALID_ARG;
    if (text == NULL)
        text = "";
    dom_document *doc = doc_of (LXB (node));

    if (is_chardata (node))
        {
            lxb_dom_character_data_t *cd
                = lxb_dom_interface_character_data (LXB (node));
            lxb_status_t st = lxb_dom_character_data_replace (
                cd, (const lxb_char_t *)text, len, 0, cd->data.length);
            if (st != LXB_STATUS_OK)
                return DOM_ERR_NOMEM;
            mark (LXB (node), DOM_DIRTY_CHILDREN);
            if (LXB (node)->parent != NULL)
                mark (LXB (node)->parent, DOM_DIRTY_CHILDREN);
            return DOM_OK;
        }
    if (!is_element (node))
        return DOM_ERR_INVALID_ARG;

    /* Create first so a failure leaves the element untouched. */
    lxb_dom_text_t *t = NULL;
    if (len > 0)
        {
            t = lxb_dom_document_create_text_node (
                lxb_dom_interface_document (doc->html),
                (const lxb_char_t *)text, len);
            if (t == NULL)
                return DOM_ERR_NOMEM;
        }
    remove_children (doc, LXB (node));
    if (t != NULL)
        lxb_dom_node_insert_child (LXB (node), lxb_dom_interface_node (t));
    invalidate_index (doc);
    mark (LXB (node), DOM_DIRTY_CHILDREN);
    return DOM_OK;
}

/* --- attributes --------------------------------------------------------- */

/* Lower-cases an attribute name into buf (HTML names are ASCII
 * case-insensitive). Returns the length, or 0 for an invalid name. */
static size_t
attr_name (const char *name, char *buf, size_t cap)
{
    if (name == NULL)
        return 0;
    size_t n = strlen (name);
    if (n == 0 || n >= cap)
        return 0;
    for (size_t i = 0; i < n; ++i)
        {
            unsigned char c = (unsigned char)name[i];
            if (c < 0x20 || c == 0x7F || is_space (c) || c == '"' || c == '\''
                || c == '>' || c == '/' || c == '=')
                return 0;
            buf[i] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
    buf[n] = '\0';
    return n;
}

#define NAME_MAX_LEN 256

static int
is_index_attr (const char *name)
{
    return strcmp (name, "id") == 0 || strcmp (name, "class") == 0;
}

const char *
dom_attr (const dom_node *node, const char *name, size_t *len)
{
    size_t dummy;
    if (len == NULL)
        len = &dummy;
    *len = 0;
    char key[NAME_MAX_LEN];
    size_t kl = attr_name (name, key, sizeof key);
    if (!is_element (node) || kl == 0)
        return NULL;
    lxb_dom_attr_t *attr = lxb_dom_element_attr_by_name (
        lxb_dom_interface_element (LXB (node)), (const lxb_char_t *)key, kl);
    if (attr == NULL)
        return NULL;
    if (attr->value == NULL || attr->value->data == NULL)
        return "";
    *len = attr->value->length;
    return (const char *)attr->value->data;
}

static void
attr_changed (dom_node *node, const char *name)
{
    if (is_index_attr (name))
        invalidate_index (doc_of (LXB (node)));
    mark (LXB (node), DOM_DIRTY_STYLE);
}

dom_status
dom_set_attr (dom_node *node, const char *name, const char *value)
{
    char key[NAME_MAX_LEN];
    size_t kl = attr_name (name, key, sizeof key);
    if (!is_element (node) || kl == 0 || value == NULL)
        return DOM_ERR_INVALID_ARG;
    lxb_dom_attr_t *a = lxb_dom_element_set_attribute (
        lxb_dom_interface_element (LXB (node)), (const lxb_char_t *)key, kl,
        (const lxb_char_t *)value, strlen (value));
    if (a == NULL)
        return DOM_ERR_NOMEM;
    attr_changed (node, key);
    return DOM_OK;
}

dom_status
dom_remove_attr (dom_node *node, const char *name)
{
    char key[NAME_MAX_LEN];
    size_t kl = attr_name (name, key, sizeof key);
    if (!is_element (node) || kl == 0)
        return DOM_ERR_INVALID_ARG;
    lxb_dom_element_t *el = lxb_dom_interface_element (LXB (node));
    if (lxb_dom_element_attr_by_name (el, (const lxb_char_t *)key, kl) == NULL)
        return DOM_OK;
    lxb_status_t st
        = lxb_dom_element_remove_attribute (el, (const lxb_char_t *)key, kl);
    if (st != LXB_STATUS_OK)
        return DOM_ERR_NOMEM;
    attr_changed (node, key);
    return DOM_OK;
}

int
dom_attr_at (const dom_node *node, size_t index, const char **name,
             const char **value)
{
    if (!is_element (node))
        return 0;
    lxb_dom_attr_t *a = lxb_dom_interface_element (LXB (node))->first_attr;
    for (; a != NULL && index > 0; --index)
        a = a->next;
    if (a == NULL)
        return 0;
    size_t len;
    if (name != NULL)
        *name = (const char *)lxb_dom_attr_qualified_name (a, &len);
    if (value != NULL)
        *value
            = (a->value && a->value->data) ? (const char *)a->value->data : "";
    return 1;
}

static int
valid_class (const char *cls)
{
    if (cls == NULL || *cls == '\0')
        return 0;
    for (const char *p = cls; *p; ++p)
        if (is_space ((unsigned char)*p))
            return 0;
    return 1;
}

/* Calls fn for each class token; stops early when fn returns nonzero. */
static int
each_token (const char *s, size_t len,
            int (*fn) (const char *tok, size_t n, void *ud), void *ud)
{
    size_t i = 0;
    while (i < len)
        {
            while (i < len && is_space ((unsigned char)s[i]))
                ++i;
            size_t start = i;
            while (i < len && !is_space ((unsigned char)s[i]))
                ++i;
            if (i > start && fn (s + start, i - start, ud))
                return 1;
        }
    return 0;
}

static int
token_equals (const char *tok, size_t n, void *ud)
{
    const char *want = ud;
    return strlen (want) == n && memcmp (tok, want, n) == 0;
}

int
dom_has_class (const dom_node *node, const char *cls)
{
    if (!valid_class (cls))
        return 0;
    size_t len;
    const char *v = dom_attr (node, "class", &len);
    return v != NULL && each_token (v, len, token_equals, (void *)cls);
}

dom_status
dom_add_class (dom_node *node, const char *cls)
{
    if (!is_element (node) || !valid_class (cls))
        return DOM_ERR_INVALID_ARG;
    if (dom_has_class (node, cls))
        return DOM_OK;
    size_t len = 0;
    const char *v = dom_attr (node, "class", &len);
    /* Trim trailing whitespace so we add exactly one separator. */
    while (len > 0 && is_space ((unsigned char)v[len - 1]))
        --len;
    strbuf sb = { 0 };
    int ok = sb_append (&sb, v ? v : "", len)
             && (len == 0 || sb_append (&sb, " ", 1))
             && sb_append (&sb, cls, strlen (cls));
    dom_status st = ok ? dom_set_attr (node, "class", sb.buf) : DOM_ERR_NOMEM;
    ui_mem_free (sb.buf);
    return st;
}

typedef struct
{
    const char *drop;
    strbuf *out;
    int failed;
} rebuild_ctx;

static int
keep_token (const char *tok, size_t n, void *ud)
{
    rebuild_ctx *c = ud;
    if (token_equals (tok, n, (void *)c->drop))
        return 0;
    if ((c->out->len > 0 && !sb_append (c->out, " ", 1))
        || !sb_append (c->out, tok, n))
        {
            c->failed = 1;
            return 1;
        }
    return 0;
}

dom_status
dom_remove_class (dom_node *node, const char *cls)
{
    if (!is_element (node) || !valid_class (cls))
        return DOM_ERR_INVALID_ARG;
    if (!dom_has_class (node, cls))
        return DOM_OK;
    size_t len;
    const char *v = dom_attr (node, "class", &len);
    strbuf sb = { 0 };
    rebuild_ctx c = { cls, &sb, !sb_append (&sb, "", 0) };
    if (!c.failed)
        each_token (v, len, keep_token, &c);
    dom_status st
        = c.failed ? DOM_ERR_NOMEM : dom_set_attr (node, "class", sb.buf);
    ui_mem_free (sb.buf);
    return st;
}

/* --- lookup ------------------------------------------------------------- */

typedef struct
{
    strmap *map;
    void *node;
    int failed;
} index_ctx;

static int
index_token (const char *tok, size_t n, void *ud)
{
    index_ctx *c = ud;
    /* An element listing a class twice is indexed once. */
    size_t count;
    void *const *v = strmap_get (c->map, tok, n, &count);
    if (count > 0 && v[count - 1] == c->node)
        return 0;
    if (!strmap_add (c->map, tok, n, c->node))
        {
            c->failed = 1;
            return 1;
        }
    return 0;
}

static int
build_index (dom_document *doc)
{
    if (doc->index_valid)
        return 1;
    strmap_clear (&doc->ids);
    strmap_clear (&doc->classes);
    dom_node *root = dom_root (doc);
    for (dom_node *n = root; n != NULL; n = dom_next_in_tree (root, n))
        {
            if (!is_element (n))
                continue;
            size_t len;
            const char *id = dom_attr (n, "id", &len);
            if (id != NULL && len > 0 && !strmap_add (&doc->ids, id, len, n))
                goto fail;
            const char *cls = dom_attr (n, "class", &len);
            if (cls != NULL)
                {
                    index_ctx c = { &doc->classes, n, 0 };
                    each_token (cls, len, index_token, &c);
                    if (c.failed)
                        goto fail;
                }
        }
    doc->index_valid = 1;
    return 1;
fail:
    strmap_clear (&doc->ids);
    strmap_clear (&doc->classes);
    return 0;
}

/* Linear fallbacks, used only if the index cannot be allocated. */
static dom_node *
scan_id (dom_document *doc, const char *id)
{
    dom_node *root = dom_root (doc);
    size_t want = strlen (id);
    for (dom_node *n = root; n != NULL; n = dom_next_in_tree (root, n))
        {
            size_t len;
            const char *v = dom_attr (n, "id", &len);
            if (v != NULL && len == want && memcmp (v, id, len) == 0)
                return n;
        }
    return NULL;
}

dom_node *
dom_get_by_id (dom_document *doc, const char *id)
{
    if (doc == NULL || id == NULL || *id == '\0')
        return NULL;
    if (!build_index (doc))
        return scan_id (doc, id);
    size_t count;
    void *const *v = strmap_get (&doc->ids, id, strlen (id), &count);
    return count > 0 ? v[0] : NULL;
}

size_t
dom_get_by_class (dom_document *doc, const char *cls, dom_node **out,
                  size_t cap)
{
    if (doc == NULL || !valid_class (cls))
        return 0;
    if (!build_index (doc))
        {
            size_t total = 0;
            dom_node *root = dom_root (doc);
            for (dom_node *n = root; n != NULL; n = dom_next_in_tree (root, n))
                if (dom_has_class (n, cls))
                    {
                        if (out != NULL && total < cap)
                            out[total] = n;
                        ++total;
                    }
            return total;
        }
    size_t count;
    void *const *v = strmap_get (&doc->classes, cls, strlen (cls), &count);
    if (out != NULL)
        for (size_t i = 0; i < count && i < cap; ++i)
            out[i] = v[i];
    return count;
}

/* --- tree changes ------------------------------------------------------- */

static int
valid_tag (const char *tag, char *buf, size_t cap)
{
    if (tag == NULL)
        return 0;
    size_t n = strlen (tag);
    if (n == 0 || n >= cap)
        return 0;
    for (size_t i = 0; i < n; ++i)
        {
            unsigned char c = (unsigned char)tag[i];
            int alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            int ok = alpha || (i > 0 && ((c >= '0' && c <= '9') || c == '-'));
            if (!ok)
                return 0;
            buf[i] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
    buf[n] = '\0';
    return (int)n;
}

dom_status
dom_create_element (dom_document *doc, const char *tag, dom_node **out)
{
    if (out != NULL)
        *out = NULL;
    char name[NAME_MAX_LEN];
    int n = valid_tag (tag, name, sizeof name);
    if (doc == NULL || out == NULL || n == 0)
        return DOM_ERR_INVALID_ARG;
    lxb_dom_element_t *el = lxb_dom_document_create_element (
        lxb_dom_interface_document (doc->html), (const lxb_char_t *)name,
        (size_t)n, NULL);
    if (el == NULL)
        return DOM_ERR_NOMEM;
    *out = DOMN (lxb_dom_interface_node (el));
    return DOM_OK;
}

dom_status
dom_create_text (dom_document *doc, const char *text, size_t len,
                 dom_node **out)
{
    if (out != NULL)
        *out = NULL;
    if (doc == NULL || out == NULL || (text == NULL && len > 0))
        return DOM_ERR_INVALID_ARG;
    lxb_dom_text_t *t = lxb_dom_document_create_text_node (
        lxb_dom_interface_document (doc->html),
        (const lxb_char_t *)(text ? text : ""), len);
    if (t == NULL)
        return DOM_ERR_NOMEM;
    *out = DOMN (lxb_dom_interface_node (t));
    return DOM_OK;
}

static int
can_have_children (const lxb_dom_node_t *n)
{
    return n->type == LXB_DOM_NODE_TYPE_ELEMENT
           || n->type == LXB_DOM_NODE_TYPE_DOCUMENT
           || n->type == LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT;
}

static int
is_ancestor_or_self (const lxb_dom_node_t *a, const lxb_dom_node_t *n)
{
    for (; n != NULL; n = n->parent)
        if (n == a)
            return 1;
    return 0;
}

/* Checks moving `node` under `parent`. */
static dom_status
check_move (lxb_dom_node_t *parent, lxb_dom_node_t *node)
{
    if (parent->owner_document != node->owner_document)
        return DOM_ERR_INVALID_ARG;
    if (node->type == LXB_DOM_NODE_TYPE_DOCUMENT)
        return DOM_ERR_HIERARCHY;
    if (!can_have_children (parent) || is_ancestor_or_self (node, parent))
        return DOM_ERR_HIERARCHY;
    return DOM_OK;
}

static void
detach_for_move (lxb_dom_node_t *node)
{
    if (node->parent != NULL)
        {
            mark (node->parent, DOM_DIRTY_CHILDREN);
            lxb_dom_node_remove (node);
        }
}

static void
after_insert (dom_document *doc, lxb_dom_node_t *node)
{
    mark_subtree_all (node);
    mark (node->parent, DOM_DIRTY_CHILDREN);
    if (is_attached (node))
        invalidate_index (doc);
}

dom_status
dom_append (dom_node *parent, dom_node *child)
{
    if (parent == NULL || child == NULL)
        return DOM_ERR_INVALID_ARG;
    dom_status st = check_move (LXB (parent), LXB (child));
    if (st != DOM_OK)
        return st;
    dom_document *doc = doc_of (LXB (parent));
    int was_attached = is_attached (LXB (child));
    detach_for_move (LXB (child));
    lxb_dom_node_insert_child (LXB (parent), LXB (child));
    if (was_attached)
        invalidate_index (doc);
    after_insert (doc, LXB (child));
    return DOM_OK;
}

dom_status
dom_insert_before (dom_node *ref, dom_node *node)
{
    if (ref == NULL || node == NULL)
        return DOM_ERR_INVALID_ARG;
    lxb_dom_node_t *parent = LXB (ref)->parent;
    if (parent == NULL)
        return DOM_ERR_HIERARCHY;
    if (node == ref)
        return DOM_OK;
    dom_status st = check_move (parent, LXB (node));
    if (st != DOM_OK)
        return st;
    dom_document *doc = doc_of (parent);
    int was_attached = is_attached (LXB (node));
    detach_for_move (LXB (node));
    lxb_dom_node_insert_before (LXB (ref), LXB (node));
    if (was_attached)
        invalidate_index (doc);
    after_insert (doc, LXB (node));
    return DOM_OK;
}

dom_status
dom_remove (dom_node *node)
{
    if (node == NULL)
        return DOM_ERR_INVALID_ARG;
    dom_document *doc = doc_of (LXB (node));
    if (node == dom_root (doc) || node == dom_html (doc))
        return DOM_ERR_INVALID_ARG;
    if (is_attached (LXB (node)))
        invalidate_index (doc);
    if (LXB (node)->parent != NULL)
        mark (LXB (node)->parent, DOM_DIRTY_CHILDREN);
    ext_release_subtree (doc, LXB (node));
    lxb_dom_node_remove (LXB (node));
    lxb_dom_node_destroy_deep (LXB (node));
    return DOM_OK;
}

/* --- dirty tracking ----------------------------------------------------- */

unsigned
dom_dirty (const dom_node *node)
{
    if (node == NULL)
        return 0;
    node_ext *e = ext_get (LXB (node));
    return e ? e->dirty : DOM_DIRTY_ALL;
}

void
dom_mark_dirty (dom_node *node, unsigned flags)
{
    if (node != NULL)
        mark (LXB (node), flags & DOM_DIRTY_ALL);
}

void
dom_clear_dirty (dom_node *node, unsigned flags)
{
    if (node == NULL)
        return;
    node_ext *e = ext_ensure (LXB (node));
    if (e != NULL)
        e->dirty &= ~flags;
}

void
dom_clear_dirty_subtree (dom_node *root)
{
    for (dom_node *n = root; n != NULL;)
        {
            if (dom_dirty (n) == 0)
                { /* nor is anything in it */
                    n = dom_next_skip_children (root, n);
                    continue;
                }
            dom_clear_dirty (n, DOM_DIRTY_ALL);
            n = dom_next_in_tree (root, n);
        }
}

/* --- userdata ----------------------------------------------------------- */

void
dom_set_userdata (dom_node *node, void *userdata)
{
    if (node == NULL)
        return;
    node_ext *e = userdata ? ext_ensure (LXB (node)) : ext_get (LXB (node));
    if (e != NULL)
        e->userdata = userdata;
}

void
dom_set_release_hook (dom_document *doc, dom_release_fn fn, void *userdata)
{
    if (doc == NULL)
        return;
    doc->release_fn = fn;
    doc->release_userdata = userdata;
}

void *
dom_userdata (const dom_node *node)
{
    node_ext *e = node ? ext_get (LXB (node)) : NULL;
    return e ? e->userdata : NULL;
}

/* --- misc --------------------------------------------------------------- */

typedef struct
{
    dom_write_fn write;
    void *userdata;
} serialize_ctx;

static lxb_status_t
serialize_cb (const lxb_char_t *data, size_t len, void *ctx)
{
    serialize_ctx *c = ctx;
    return c->write ((const char *)data, len, c->userdata) == 0
               ? LXB_STATUS_OK
               : LXB_STATUS_STOP;
}

dom_status
dom_serialize (const dom_node *node, dom_write_fn write, void *userdata)
{
    if (node == NULL || write == NULL)
        return DOM_ERR_INVALID_ARG;
    serialize_ctx ctx = { write, userdata };
    lxb_status_t st
        = lxb_html_serialize_tree_cb (LXB (node), serialize_cb, &ctx);
    if (st == LXB_STATUS_STOP)
        return DOM_ERR_IO;
    return st == LXB_STATUS_OK ? DOM_OK : DOM_ERR_NOMEM;
}

void
dom_free (void *p)
{
    ui_mem_free (p);
}

const char *
dom_status_str (dom_status status)
{
    switch (status)
        {
        case DOM_OK:
            return "ok";
        case DOM_ERR_INVALID_ARG:
            return "invalid argument";
        case DOM_ERR_NOMEM:
            return "out of memory";
        case DOM_ERR_PARSE:
            return "parse error";
        case DOM_ERR_IO:
            return "i/o error";
        case DOM_ERR_HIERARCHY:
            return "invalid tree change";
        }
    return "unknown error";
}

