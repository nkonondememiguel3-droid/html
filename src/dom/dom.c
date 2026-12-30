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
    lxb_dom_node_t *node;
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
    node_ext root_ext;
    ext_block *blocks;
    node_ext *free_ext;
    strmap ids, classes;
    int index_valid;
    domReleaseFn release_fn;
    void *release_userdata;
};

#define LXB(n) ((lxb_dom_node_t *)(n))
#define DOMN(n) ((domNode *)(n))

/* ASCII whitespace as HTML defines it. */
static int
is_space (unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

static domStatus
from_lxb (lxb_status_t st)
{
    if (st == LXB_STATUS_OK)
        return DOM_OK;
    return st == LXB_STATUS_ERROR_MEMORY_ALLOCATION ? DOM_ERR_NOMEM
                                                    : DOM_ERR_PARSE;
}

static domDocument *
doc_of (const lxb_dom_node_t *n)
{
    return n->owner_document->user;
}

static node_ext *
ext_get (const lxb_dom_node_t *n)
{
    return n->user;
}

static node_ext *
ext_ensure (lxb_dom_node_t *n)
{
    if (n->user != nullptr)
        return n->user;
    domDocument *doc = doc_of (n);
    if (doc->free_ext == nullptr)
        {
            ext_block *b
                = ui_mem_calloc (1, sizeof *b); /* in_use = 0 everywhere */
            if (b == nullptr)
                return nullptr;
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
    e->userdata = nullptr;
    e->dirty = DOM_DIRTY_ALL; /* same meaning as having no record */
    e->in_use = 1;
    e->node = n;
    e->next_free = nullptr;
    n->user = e;
    return e;
}

static void
notify_release (domDocument *doc, node_ext *e)
{
    if (doc->release_fn != nullptr && e->userdata != nullptr)
        doc->release_fn (DOMN (e->node), e->userdata, doc->release_userdata);
    e->userdata = nullptr;
}

static void
ext_release_subtree (domDocument *doc, lxb_dom_node_t *root)
{
    lxb_html_document_t *html = doc->html;
    for (lxb_dom_node_t *n = root; n != nullptr;
         n = (lxb_dom_node_t *)domNextInTree (DOMN (root), DOMN (n)))
        {
            /* lexbor keeps direct pointers to <head> and <body>. */
            if (n == lxb_dom_interface_node (html->head))
                html->head = nullptr;
            if (n == lxb_dom_interface_node (html->body))
                html->body = nullptr;
            node_ext *e = n->user;
            if (e != nullptr && e != &doc->root_ext)
                {
                    notify_release (doc, e);
                    e->in_use = 0;
                    e->node = nullptr;
                    e->next_free = doc->free_ext;
                    doc->free_ext = e;
                    n->user = nullptr;
                }
        }
}

static void
mark_up (lxb_dom_node_t *n)
{
    for (n = n->parent; n != nullptr; n = n->parent)
        {
            node_ext *e = ext_get (n);
            if (e != nullptr)
                e->dirty |= DOM_DIRTY_DESCENDANT;
        }
}

static void
mark (lxb_dom_node_t *n, unsigned flags)
{
    node_ext *e = ext_get (n);
    if (e != nullptr)
        e->dirty |= flags;
    mark_up (n);
}

/* A subtree that moves must be restyled where it lands. */
static void
mark_subtree_all (lxb_dom_node_t *root)
{
    for (lxb_dom_node_t *n = root; n != nullptr;
         n = (lxb_dom_node_t *)domNextInTree (DOMN (root), DOMN (n)))
        {
            node_ext *e = ext_get (n);
            if (e != nullptr)
                e->dirty = DOM_DIRTY_ALL;
        }
}

static int
is_attached (const lxb_dom_node_t *n)
{
    while (n->parent != nullptr)
        n = n->parent;
    return n->type == LXB_DOM_NODE_TYPE_DOCUMENT;
}

static void
invalidate_index (domDocument *doc)
{
    doc->index_valid = 0;
}

static domStatus
doc_create (domDocument **out)
{
    domDocument *doc = ui_mem_calloc (1, sizeof (typeof (*doc)));
    if (doc == nullptr)
        return DOM_ERR_NOMEM;

    doc->html = lxb_html_document_create ();
    if (doc->html == nullptr)
        {
            ui_mem_free (doc);
            return DOM_ERR_NOMEM;
        }

    doc->ids = (strmap){ 0 };
    doc->classes = (strmap){ 0 };

    lxb_dom_document_t *d = lxb_dom_interface_document (doc->html);
    d->user = doc;
    doc->root_ext.dirty = DOM_DIRTY_ALL;
    doc->root_ext.node = lxb_dom_interface_node (doc->html);
    *out = doc;

    return DOM_OK;
}

domStatus
domParse (const char *html, size_t len, domDocument **out)
{
    if (out == nullptr)
        return DOM_ERR_INVALID_ARG;

    *out = nullptr;
    if (html == nullptr)
        return DOM_ERR_INVALID_ARG;

    // check the presence for UTF-8 BOM.
    if (len >= 3 && memcmp (html, "\xEF\xBB\xBF", 3) == 0)
        {
            html += 3;
            len -= 3;
        }

    domDocument *doc;
    domStatus st = doc_create (&doc);
    if (st != DOM_OK)
        return st;

    st = from_lxb (
        lxb_html_document_parse (doc->html, (const lxb_char_t *)html, len));
    if (st != DOM_OK)
        {
            domDestroy (doc);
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
    int n = MultiByteToWideChar (CP_UTF8, MB_ERR_INVALID_CHARS, path, -1,
                                 nullptr, 0);
    if (n <= 0)
        return nullptr;

    wchar_t *w = ui_mem_malloc ((size_t)n * sizeof *w);
    if (w == nullptr)
        return nullptr;

    FILE *f = nullptr;
    if (MultiByteToWideChar (CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, n)
        > 0)
        f = _wfopen (w, L"rb");

    ui_mem_free (w);
    return f;
#else
    return fopen (path, "rb");
#endif
}

domStatus
domLoadFile (const char *path, domDocument **out)
{
    if (out == nullptr)
        return DOM_ERR_INVALID_ARG;

    *out = nullptr;
    if (path == nullptr)
        return DOM_ERR_INVALID_ARG;

    FILE *f = open_utf8 (path);
    if (f == nullptr)
        return DOM_ERR_IO;

    size_t cap = 64 * 1024, len = 0;
    char *buf = ui_mem_malloc (cap);
    domStatus st = buf ? DOM_OK : DOM_ERR_NOMEM;

    while (st == DOM_OK)
        {
            if (len == cap)
                {
                    char *bigger = cap <= SIZE_MAX / 2
                                       ? ui_mem_realloc (buf, cap * 2)
                                       : nullptr;
                    if (bigger == nullptr)
                        {
                            st = DOM_ERR_NOMEM;
                            break;
                        }
                    buf = bigger;
                    cap *= 2;
                } // len == cap

            size_t got = fread (buf + len, 1, cap - len, f);
            len += got;
            if (got == 0)
                {
                    if (ferror (f))
                        st = DOM_ERR_IO;

                    // read nothing more or an error occurred.
                    break;
                }
        }

    fclose (f);
    if (st == DOM_OK)
        st = domParse (buf, len, out);

    ui_mem_free (buf);
    return st;
}

void
domDestroy (domDocument *doc)
{
    if (doc == nullptr)
        return;

    /* Every live record, attached or not, is in a block. */
    for (ext_block *b = doc->blocks; b != nullptr; b = b->next)
        for (int i = 0; i < EXT_BLOCK; ++i)
            if (b->items[i].in_use)
                notify_release (doc, &b->items[i]);

    notify_release (doc, &doc->root_ext);
    lxb_html_document_destroy (doc->html);
    strmap_free (&doc->ids);
    strmap_free (&doc->classes);
    while (doc->blocks != nullptr)
        {
            ext_block *next = doc->blocks->next;
            ui_mem_free (doc->blocks);
            doc->blocks = next;
        }

    ui_mem_free (doc);
}

domNode *
domRoot (const domDocument *doc)
{
    return doc ? DOMN (lxb_dom_interface_node (doc->html)) : nullptr;
}

domNode *
domHtml (const domDocument *doc)
{
    if (doc == nullptr)
        return nullptr;
    return DOMN (
        lxb_dom_document_element (lxb_dom_interface_document (doc->html)));
}

domNode *
domHead (const domDocument *doc)
{
    return doc ? DOMN (lxb_html_document_head_element (doc->html)) : nullptr;
}

domNode *
domBody (const domDocument *doc)
{
    return doc ? DOMN (lxb_html_document_body_element (doc->html)) : nullptr;
}

domDocument *
domOwner (const domNode *node)
{
    return node ? doc_of (LXB (node)) : nullptr;
}

domNode *
domParent (const domNode *n)
{
    return n ? DOMN (LXB (n)->parent) : nullptr;
}

domNode *
domFirstChild (const domNode *n)
{
    return n ? DOMN (LXB (n)->first_child) : nullptr;
}

domNode *
domLastChild (const domNode *n)
{
    return n ? DOMN (LXB (n)->last_child) : nullptr;
}

domNode *
domNextSibling (const domNode *n)
{
    return n ? DOMN (LXB (n)->next) : nullptr;
}

domNode *
domPrevSibling (const domNode *n)
{
    return n ? DOMN (LXB (n)->prev) : nullptr;
}

domNode *
domNextSkipChild (const domNode *root, const domNode *node)
{
    const lxb_dom_node_t *n = LXB (node);
    while (n != nullptr && n != LXB (root))
        {
            if (n->next != nullptr)
                return DOMN (n->next);
            n = n->parent;
        }
    return nullptr;
}

domNode *
domNextInTree (const domNode *root, const domNode *node)
{
    if (node == nullptr)
        return nullptr;
    if (LXB (node)->first_child != nullptr)
        return DOMN (LXB (node)->first_child);
    return domNextSkipChild (root, node);
}

domNodeType
domType (const domNode *node)
{
    if (node == nullptr)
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
is_element (const domNode *n)
{
    return n != nullptr && LXB (n)->type == LXB_DOM_NODE_TYPE_ELEMENT;
}

static int
is_chardata (const domNode *n)
{
    domNodeType t = domType (n);
    return n != nullptr && (t == DOM_NODE_TEXT || t == DOM_NODE_COMMENT);
}

const char *
domTag (const domNode *node, size_t *len)
{
    size_t dummy;
    if (len == nullptr)
        len = &dummy;
    *len = 0;
    if (!is_element (node))
        return nullptr;
    return (const char *)lxb_dom_element_local_name (
        lxb_dom_interface_element (LXB (node)), len);
}

const char *
domData (const domNode *node, size_t *len)
{
    size_t dummy;
    if (len == nullptr)
        len = &dummy;
    *len = 0;
    if (!is_chardata (node))
        return nullptr;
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
            if (b == nullptr)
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

domStatus
domTextContent (const domNode *node, char **out, size_t *len)
{
    if (out != nullptr)
        *out = nullptr;
    if (len != nullptr)
        *len = 0;
    if (node == nullptr || out == nullptr)
        return DOM_ERR_INVALID_ARG;

    strbuf sb = { 0 };
    if (!sb_append (&sb, "", 0))
        return DOM_ERR_NOMEM;
    for (const domNode *n = node; n != nullptr; n = domNextInTree (node, n))
        {
            if (domType (n) != DOM_NODE_TEXT)
                continue;
            size_t dl;
            const char *d = domData (n, &dl);
            if (!sb_append (&sb, d, dl))
                {
                    ui_mem_free (sb.buf);
                    return DOM_ERR_NOMEM;
                }
        }
    *out = sb.buf;
    if (len != nullptr)
        *len = sb.len;
    return DOM_OK;
}

static void
remove_children (domDocument *doc, lxb_dom_node_t *parent)
{
    while (parent->first_child != nullptr)
        {
            lxb_dom_node_t *c = parent->first_child;
            ext_release_subtree (doc, c);
            lxb_dom_node_remove (c);
            lxb_dom_node_destroy_deep (c);
        }
}

domStatus
domSetText (domNode *node, const char *text, size_t len)
{
    if (node == nullptr || (text == nullptr && len > 0))
        return DOM_ERR_INVALID_ARG;
    if (text == nullptr)
        text = "";
    domDocument *doc = doc_of (LXB (node));

    if (is_chardata (node))
        {
            lxb_dom_character_data_t *cd
                = lxb_dom_interface_character_data (LXB (node));
            lxb_status_t st = lxb_dom_character_data_replace (
                cd, (const lxb_char_t *)text, len, 0, cd->data.length);
            if (st != LXB_STATUS_OK)
                return DOM_ERR_NOMEM;
            mark (LXB (node), DOM_DIRTY_CHILDREN);
            if (LXB (node)->parent != nullptr)
                mark (LXB (node)->parent, DOM_DIRTY_CHILDREN);
            return DOM_OK;
        }
    if (!is_element (node))
        return DOM_ERR_INVALID_ARG;

    /* Create first so a failure leaves the element untouched. */
    lxb_dom_text_t *t = nullptr;
    if (len > 0)
        {
            t = lxb_dom_document_create_text_node (
                lxb_dom_interface_document (doc->html),
                (const lxb_char_t *)text, len);
            if (t == nullptr)
                return DOM_ERR_NOMEM;
        }
    remove_children (doc, LXB (node));
    if (t != nullptr)
        lxb_dom_node_insert_child (LXB (node), lxb_dom_interface_node (t));
    invalidate_index (doc);
    mark (LXB (node), DOM_DIRTY_CHILDREN);
    return DOM_OK;
}

static size_t
attr_name (const char *name, char *buf, size_t cap)
{
    if (name == nullptr)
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
domAttr (const domNode *node, const char *name, size_t *len)
{
    size_t dummy;
    if (len == nullptr)
        len = &dummy;
    *len = 0;
    char key[NAME_MAX_LEN];
    size_t kl = attr_name (name, key, sizeof key);
    if (!is_element (node) || kl == 0)
        return nullptr;
    lxb_dom_attr_t *attr = lxb_dom_element_attr_by_name (
        lxb_dom_interface_element (LXB (node)), (const lxb_char_t *)key, kl);
    if (attr == nullptr)
        return nullptr;
    if (attr->value == nullptr || attr->value->data == nullptr)
        return "";
    *len = attr->value->length;
    return (const char *)attr->value->data;
}

static void
attr_changed (domNode *node, const char *name)
{
    if (is_index_attr (name))
        invalidate_index (doc_of (LXB (node)));
    mark (LXB (node), DOM_DIRTY_STYLE);
}

domStatus
domSetAttr (domNode *node, const char *name, const char *value)
{
    char key[NAME_MAX_LEN];
    size_t kl = attr_name (name, key, sizeof key);
    if (!is_element (node) || kl == 0 || value == nullptr)
        return DOM_ERR_INVALID_ARG;
    lxb_dom_attr_t *a = lxb_dom_element_set_attribute (
        lxb_dom_interface_element (LXB (node)), (const lxb_char_t *)key, kl,
        (const lxb_char_t *)value, strlen (value));
    if (a == nullptr)
        return DOM_ERR_NOMEM;
    attr_changed (node, key);
    return DOM_OK;
}

domStatus
domRemoveAttr (domNode *node, const char *name)
{
    char key[NAME_MAX_LEN];
    size_t kl = attr_name (name, key, sizeof key);
    if (!is_element (node) || kl == 0)
        return DOM_ERR_INVALID_ARG;
    lxb_dom_element_t *el = lxb_dom_interface_element (LXB (node));
    if (lxb_dom_element_attr_by_name (el, (const lxb_char_t *)key, kl)
        == nullptr)
        return DOM_OK;
    lxb_status_t st
        = lxb_dom_element_remove_attribute (el, (const lxb_char_t *)key, kl);
    if (st != LXB_STATUS_OK)
        return DOM_ERR_NOMEM;
    attr_changed (node, key);
    return DOM_OK;
}

int
domAttrAt (const domNode *node, size_t index, const char **name,
           const char **value)
{
    if (!is_element (node))
        return 0;
    lxb_dom_attr_t *a = lxb_dom_interface_element (LXB (node))->first_attr;
    for (; a != nullptr && index > 0; --index)
        a = a->next;
    if (a == nullptr)
        return 0;
    size_t len;
    if (name != nullptr)
        *name = (const char *)lxb_dom_attr_qualified_name (a, &len);
    if (value != nullptr)
        *value
            = (a->value && a->value->data) ? (const char *)a->value->data : "";
    return 1;
}

static int
valid_class (const char *cls)
{
    if (cls == nullptr || *cls == '\0')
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
domHasClass (const domNode *node, const char *cls)
{
    if (!valid_class (cls))
        return 0;
    size_t len;
    const char *v = domAttr (node, "class", &len);
    return v != nullptr && each_token (v, len, token_equals, (void *)cls);
}

domStatus
domAddClass (domNode *node, const char *cls)
{
    if (!is_element (node) || !valid_class (cls))
        return DOM_ERR_INVALID_ARG;
    if (domHasClass (node, cls))
        return DOM_OK;
    size_t len = 0;
    const char *v = domAttr (node, "class", &len);
    /* Trim trailing whitespace so we add exactly one separator. */
    while (len > 0 && is_space ((unsigned char)v[len - 1]))
        --len;
    strbuf sb = { 0 };
    int ok = sb_append (&sb, v ? v : "", len)
             && (len == 0 || sb_append (&sb, " ", 1))
             && sb_append (&sb, cls, strlen (cls));
    domStatus st = ok ? domSetAttr (node, "class", sb.buf) : DOM_ERR_NOMEM;
    ui_mem_free (sb.buf);
    return st;
}

typedef struct
{
    const char *drop;
    strbuf *out;
    int failed;
} rebuildCtx;

static int
keep_token (const char *tok, size_t n, void *ud)
{
    rebuildCtx *c = ud;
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

domStatus
domRemoveClass (domNode *node, const char *cls)
{
    if (!is_element (node) || !valid_class (cls))
        return DOM_ERR_INVALID_ARG;
    if (!domHasClass (node, cls))
        return DOM_OK;
    size_t len;
    const char *v = domAttr (node, "class", &len);
    strbuf sb = { 0 };
    rebuildCtx c = { cls, &sb, !sb_append (&sb, "", 0) };
    if (!c.failed)
        each_token (v, len, keep_token, &c);
    domStatus st
        = c.failed ? DOM_ERR_NOMEM : domSetAttr (node, "class", sb.buf);
    ui_mem_free (sb.buf);
    return st;
}

typedef struct
{
    strmap *map;
    void *node;
    int failed;
} indexCtx;

static int
index_token (const char *tok, size_t n, void *ud)
{
    indexCtx *c = ud;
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
build_index (domDocument *doc)
{
    if (doc->index_valid)
        return 1;
    strmap_clear (&doc->ids);
    strmap_clear (&doc->classes);
    domNode *root = domRoot (doc);
    for (domNode *n = root; n != nullptr; n = domNextInTree (root, n))
        {
            if (!is_element (n))
                continue;
            size_t len;
            const char *id = domAttr (n, "id", &len);
            if (id != nullptr && len > 0
                && !strmap_add (&doc->ids, id, len, n))
                goto fail;
            const char *cls = domAttr (n, "class", &len);
            if (cls != nullptr)
                {
                    indexCtx c = { &doc->classes, n, 0 };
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
static domNode *
scan_id (domDocument *doc, const char *id)
{
    domNode *root = domRoot (doc);
    size_t want = strlen (id);
    for (domNode *n = root; n != nullptr; n = domNextInTree (root, n))
        {
            size_t len;
            const char *v = domAttr (n, "id", &len);
            if (v != nullptr && len == want && memcmp (v, id, len) == 0)
                return n;
        }
    return nullptr;
}

domNode *
domGetById (domDocument *doc, const char *id)
{
    if (doc == nullptr || id == nullptr || *id == '\0')
        return nullptr;
    if (!build_index (doc))
        return scan_id (doc, id);
    size_t count;
    void *const *v = strmap_get (&doc->ids, id, strlen (id), &count);
    return count > 0 ? v[0] : nullptr;
}

size_t
domGetByClass (domDocument *doc, const char *cls, domNode **out, size_t cap)
{
    if (doc == nullptr || !valid_class (cls))
        return 0;
    if (!build_index (doc))
        {
            size_t total = 0;
            domNode *root = domRoot (doc);
            for (domNode *n = root; n != nullptr; n = domNextInTree (root, n))
                if (domHasClass (n, cls))
                    {
                        if (out != nullptr && total < cap)
                            out[total] = n;
                        ++total;
                    }
            return total;
        }
    size_t count;
    void *const *v = strmap_get (&doc->classes, cls, strlen (cls), &count);
    if (out != nullptr)
        for (size_t i = 0; i < count && i < cap; ++i)
            out[i] = v[i];
    return count;
}

static int
valid_tag (const char *tag, char *buf, size_t cap)
{
    if (tag == nullptr)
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

domStatus
domCreateElement (domDocument *doc, const char *tag, domNode **out)
{
    if (out != nullptr)
        *out = nullptr;
    char name[NAME_MAX_LEN];
    int n = valid_tag (tag, name, sizeof name);
    if (doc == nullptr || out == nullptr || n == 0)
        return DOM_ERR_INVALID_ARG;
    lxb_dom_element_t *el = lxb_dom_document_create_element (
        lxb_dom_interface_document (doc->html), (const lxb_char_t *)name,
        (size_t)n, nullptr);
    if (el == nullptr)
        return DOM_ERR_NOMEM;
    *out = DOMN (lxb_dom_interface_node (el));
    return DOM_OK;
}

domStatus
domCreateText (domDocument *doc, const char *text, size_t len, domNode **out)
{
    if (out != nullptr)
        *out = nullptr;
    if (doc == nullptr || out == nullptr || (text == nullptr && len > 0))
        return DOM_ERR_INVALID_ARG;
    lxb_dom_text_t *t = lxb_dom_document_create_text_node (
        lxb_dom_interface_document (doc->html),
        (const lxb_char_t *)(text ? text : ""), len);
    if (t == nullptr)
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
    for (; n != nullptr; n = n->parent)
        if (n == a)
            return 1;
    return 0;
}

/* Checks moving `node` under `parent`. */
static domStatus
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
    if (node->parent != nullptr)
        {
            mark (node->parent, DOM_DIRTY_CHILDREN);
            lxb_dom_node_remove (node);
        }
}

static void
after_insert (domDocument *doc, lxb_dom_node_t *node)
{
    mark_subtree_all (node);
    mark (node->parent, DOM_DIRTY_CHILDREN);
    if (is_attached (node))
        invalidate_index (doc);
}

domStatus
domAppend (domNode *parent, domNode *child)
{
    if (parent == nullptr || child == nullptr)
        return DOM_ERR_INVALID_ARG;
    domStatus st = check_move (LXB (parent), LXB (child));
    if (st != DOM_OK)
        return st;
    domDocument *doc = doc_of (LXB (parent));
    int was_attached = is_attached (LXB (child));
    detach_for_move (LXB (child));
    lxb_dom_node_insert_child (LXB (parent), LXB (child));
    if (was_attached)
        invalidate_index (doc);
    after_insert (doc, LXB (child));
    return DOM_OK;
}

domStatus
domInsertBefore (domNode *ref, domNode *node)
{
    if (ref == nullptr || node == nullptr)
        return DOM_ERR_INVALID_ARG;
    lxb_dom_node_t *parent = LXB (ref)->parent;
    if (parent == nullptr)
        return DOM_ERR_HIERARCHY;
    if (node == ref)
        return DOM_OK;
    domStatus st = check_move (parent, LXB (node));
    if (st != DOM_OK)
        return st;
    domDocument *doc = doc_of (parent);
    int was_attached = is_attached (LXB (node));
    detach_for_move (LXB (node));
    lxb_dom_node_insert_before (LXB (ref), LXB (node));
    if (was_attached)
        invalidate_index (doc);
    after_insert (doc, LXB (node));
    return DOM_OK;
}

domStatus
domRemove (domNode *node)
{
    if (node == nullptr)
        return DOM_ERR_INVALID_ARG;
    domDocument *doc = doc_of (LXB (node));
    if (node == domRoot (doc) || node == domHtml (doc))
        return DOM_ERR_INVALID_ARG;
    if (is_attached (LXB (node)))
        invalidate_index (doc);
    if (LXB (node)->parent != nullptr)
        mark (LXB (node)->parent, DOM_DIRTY_CHILDREN);
    ext_release_subtree (doc, LXB (node));
    lxb_dom_node_remove (LXB (node));
    lxb_dom_node_destroy_deep (LXB (node));
    return DOM_OK;
}

unsigned
domDirty (const domNode *node)
{
    if (node == nullptr)
        return 0;
    node_ext *e = ext_get (LXB (node));
    return e ? e->dirty : DOM_DIRTY_ALL;
}

void
domMarkDirty (domNode *node, unsigned flags)
{
    if (node != nullptr)
        mark (LXB (node), flags & DOM_DIRTY_ALL);
}

void
domClearDirty (domNode *node, unsigned flags)
{
    if (node == nullptr)
        return;
    node_ext *e = ext_ensure (LXB (node));
    if (e != nullptr)
        e->dirty &= ~flags;
}

void
domClearDirtySubtree (domNode *root)
{
    for (domNode *n = root; n != nullptr;)
        {
            if (domDirty (n) == 0)
                { /* nor is anything in it */
                    n = domNextSkipChild (root, n);
                    continue;
                }
            domClearDirty (n, DOM_DIRTY_ALL);
            n = domNextInTree (root, n);
        }
}

void
domSetUserData (domNode *node, void *userdata)
{
    if (node == nullptr)
        return;
    node_ext *e = userdata ? ext_ensure (LXB (node)) : ext_get (LXB (node));
    if (e != nullptr)
        e->userdata = userdata;
}

void
domSetReleaseHook (domDocument *doc, domReleaseFn fn, void *userdata)
{
    if (doc == nullptr)
        return;
    doc->release_fn = fn;
    doc->release_userdata = userdata;
}

void *
domUserData (const domNode *node)
{
    node_ext *e = node ? ext_get (LXB (node)) : nullptr;
    return e ? e->userdata : nullptr;
}

typedef struct
{
    domWriteFn write;
    void *userdata;
} serializeCtx;

static lxb_status_t
serialize_cb (const lxb_char_t *data, size_t len, void *ctx)
{
    serializeCtx *c = ctx;
    return c->write ((const char *)data, len, c->userdata) == 0
               ? LXB_STATUS_OK
               : LXB_STATUS_STOP;
}

domStatus
domSerialize (const domNode *node, domWriteFn write, void *userdata)
{
    if (node == nullptr || write == nullptr)
        return DOM_ERR_INVALID_ARG;

    serializeCtx ctx = { write, userdata };

    lxb_status_t st
        = lxb_html_serialize_tree_cb (LXB (node), serialize_cb, &ctx);
    if (st == LXB_STATUS_STOP)
        return DOM_ERR_IO;

    return st == LXB_STATUS_OK ? DOM_OK : DOM_ERR_NOMEM;
}

void
domFree (void *p)
{
    ui_mem_free (p);
}

const char *
domStatusStr (domStatus status)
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

