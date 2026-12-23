#include "dom.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

/* --- helpers ------------------------------------------------------------ */

static dom_document *parse(const char *html) {
  dom_document *doc = NULL;
  dom_status st = dom_parse(html, strlen(html), &doc);
  if (st != DOM_OK || doc == NULL) {
    fprintf(stderr, "parse failed: %s\n", dom_status_str(st));
    return NULL;
  }
  return doc;
}

typedef struct {
  char buf[4096];
  size_t len;
  int fail_after; /* <0: never */
  int calls;
} sink;

static int sink_write(const char *data, size_t len, void *userdata) {
  sink *s = userdata;
  if (s->fail_after >= 0 && s->calls >= s->fail_after)
    return -1;
  ++s->calls;
  if (s->len + len >= sizeof s->buf)
    return -1;
  memcpy(s->buf + s->len, data, len);
  s->len += len;
  s->buf[s->len] = '\0';
  return 0;
}

static const char *serialize(const dom_node *n, sink *s) {
  memset(s, 0, sizeof *s);
  s->fail_after = -1;
  return dom_serialize(n, sink_write, s) == DOM_OK ? s->buf : "<error>";
}

static int is_tag(const dom_node *n, const char *tag) {
  size_t len;
  const char *t = dom_tag(n, &len);
  return t != NULL && len == strlen(tag) && memcmp(t, tag, len) == 0;
}

/* Text content as a NUL-terminated malloc'd string; the caller frees. */
static char *text_of(const dom_node *n) {
  char *s = NULL;
  size_t len = 0;
  if (dom_text_content(n, &s, &len) != DOM_OK)
    return NULL;
  return s;
}

/* --- parsing and documents ---------------------------------------------- */

UT_TEST(parse_rejects_bad_arguments) {
  dom_document *doc = (dom_document *)1;
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_parse(NULL, 0, &doc));
  UT_ASSERT_NULL(doc);
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_parse("<p>", 3, NULL));
  dom_destroy(NULL);
}

UT_TEST(parse_builds_implied_structure) {
  dom_document *doc = parse("<p>hi");
  UT_ASSERT_NOT_NULL(doc);
  UT_ASSERT_EQ_INT(DOM_NODE_DOCUMENT, dom_type(dom_root(doc)));
  UT_ASSERT(is_tag(dom_html(doc), "html"));
  UT_ASSERT(is_tag(dom_head(doc), "head"));
  UT_ASSERT(is_tag(dom_body(doc), "body"));
  UT_ASSERT(dom_parent(dom_body(doc)) == dom_html(doc));
  UT_ASSERT(dom_owner(dom_body(doc)) == doc);
  UT_ASSERT(dom_owner(dom_root(doc)) == doc);
  dom_node *p = dom_first_child(dom_body(doc));
  UT_ASSERT(is_tag(p, "p"));
  dom_node *t = dom_first_child(p);
  UT_ASSERT_EQ_INT(DOM_NODE_TEXT, dom_type(t));
  size_t len;
  UT_ASSERT_EQ_STR("hi", dom_data(t, &len));
  UT_ASSERT_EQ_UINT(2, len);
  UT_ASSERT_NULL(dom_tag(t, &len));
  UT_ASSERT_NULL(dom_data(p, &len));
  dom_destroy(doc);
}

UT_TEST(parse_does_not_need_nul_terminated_input) {
  const char src[] = "<b>abcXXXX";
  dom_document *doc = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_parse(src, 6, &doc)); /* "<b>abc" */
  char *text = text_of(dom_body(doc));
  UT_ASSERT_EQ_STR("abc", text);
  dom_free(text);
  dom_destroy(doc);
}

UT_TEST(parse_skips_utf8_bom_and_keeps_utf8) {
  const char src[] = "\xEF\xBB\xBF<p>caf\xC3\xA9 \xE2\x82\xAC</p>";
  dom_document *doc = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_parse(src, sizeof src - 1, &doc));
  char *text = text_of(dom_body(doc));
  UT_ASSERT_EQ_STR("caf\xC3\xA9 \xE2\x82\xAC", text);
  dom_free(text);
  dom_destroy(doc);
}

UT_TEST(empty_input_gives_empty_body) {
  dom_document *doc = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_parse("", 0, &doc));
  UT_ASSERT_NOT_NULL(dom_body(doc));
  UT_ASSERT_NULL(dom_first_child(dom_body(doc)));
  dom_destroy(doc);
}

UT_TEST(node_types_are_mapped) {
  dom_document *doc = parse("<!DOCTYPE html><!-- note --><p>x</p>");
  dom_node *first = dom_first_child(dom_root(doc));
  UT_ASSERT_EQ_INT(DOM_NODE_DOCTYPE, dom_type(first));
  dom_node *comment = dom_next_sibling(first);
  UT_ASSERT_EQ_INT(DOM_NODE_COMMENT, dom_type(comment));
  size_t len;
  UT_ASSERT_EQ_STR(" note ", dom_data(comment, &len));
  UT_ASSERT_EQ_INT(DOM_NODE_ELEMENT, dom_type(dom_next_sibling(comment)));
  dom_destroy(doc);
}

UT_TEST(load_file_reads_utf8_paths) {
  /* A non-ASCII file name exercises the UTF-8 -> UTF-16 path. */
  const char *path = "dom_test_\xC3\xA9t\xC3\xA9.html";
  const char html[] = "<title>T</title><h1 id=main>Hello</h1>";
#ifdef _WIN32
  wchar_t wpath[64];
  UT_ASSERT(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wpath, 64) > 0);
#endif
  FILE *f = NULL;
#ifdef _WIN32
  f = _wfopen(wpath, L"wb");
#else
  f = fopen(path, "wb");
#endif
  UT_ASSERT_NOT_NULL(f);
  fwrite(html, 1, sizeof html - 1, f);
  fclose(f);

  dom_document *doc = NULL;
  dom_status st = dom_load_file(path, &doc);
#ifdef _WIN32
  _wremove(wpath);
#else
  remove(path);
#endif
  UT_ASSERT_EQ_INT(DOM_OK, st);
  dom_node *h1 = dom_get_by_id(doc, "main");
  UT_ASSERT(is_tag(h1, "h1"));
  dom_destroy(doc);
}

UT_TEST(load_file_reports_missing_file) {
  dom_document *doc = (dom_document *)1;
  UT_ASSERT_EQ_INT(DOM_ERR_IO, dom_load_file("no/such/file.html", &doc));
  UT_ASSERT_NULL(doc);
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_load_file(NULL, &doc));
}

/* --- navigation --------------------------------------------------------- */

UT_TEST(siblings_and_children_link_both_ways) {
  dom_document *doc = parse("<ul><li>a</li><li>b</li><li>c</li></ul>");
  dom_node *ul = dom_first_child(dom_body(doc));
  dom_node *a = dom_first_child(ul), *c = dom_last_child(ul);
  dom_node *b = dom_next_sibling(a);
  UT_ASSERT(dom_next_sibling(b) == c);
  UT_ASSERT(dom_prev_sibling(c) == b);
  UT_ASSERT_NULL(dom_prev_sibling(a));
  UT_ASSERT_NULL(dom_next_sibling(c));
  UT_ASSERT(dom_parent(b) == ul);
  UT_ASSERT_NULL(dom_parent(dom_root(doc)));
  UT_ASSERT_NULL(dom_first_child(NULL));
  dom_destroy(doc);
}

UT_TEST(next_in_tree_walks_document_order) {
  dom_document *doc =
      parse("<div id=r><a></a><b><i></i><u></u></b><s></s></div><p></p>");
  dom_node *root = dom_get_by_id(doc, "r");
  char order[16] = {0};
  size_t n = 0;
  for (dom_node *it = root; it; it = dom_next_in_tree(root, it)) {
    size_t len;
    order[n++] = dom_tag(it, &len)[0];
  }
  UT_ASSERT_EQ_STR("dabius", order); /* stays inside root: no <p> */

  n = 0;
  memset(order, 0, sizeof order);
  for (dom_node *it = root; it;) {
    size_t len;
    order[n++] = dom_tag(it, &len)[0];
    it = is_tag(it, "b") ? dom_next_skip_children(root, it)
                         : dom_next_in_tree(root, it);
  }
  UT_ASSERT_EQ_STR("dabs", order);
  UT_ASSERT_NULL(dom_next_skip_children(root, root));
  dom_destroy(doc);
}

/* --- attributes and classes --------------------------------------------- */

UT_TEST(attributes_read_write_remove) {
  dom_document *doc = parse("<input id=x type=text disabled value='a b'>");
  dom_node *in = dom_get_by_id(doc, "x");
  size_t len;
  UT_ASSERT_EQ_STR("text", dom_attr(in, "type", &len));
  UT_ASSERT_EQ_UINT(4, len);
  UT_ASSERT_EQ_STR("", dom_attr(in, "disabled", &len)); /* present, empty */
  UT_ASSERT_EQ_UINT(0, len);
  UT_ASSERT_EQ_STR("a b", dom_attr(in, "value", &len));
  UT_ASSERT_NULL(dom_attr(in, "missing", &len));
  UT_ASSERT_EQ_STR("text", dom_attr(in, "TYPE", &len)); /* HTML: case-folded */

  UT_ASSERT_EQ_INT(DOM_OK, dom_set_attr(in, "value", "new"));
  UT_ASSERT_EQ_STR("new", dom_attr(in, "value", &len));
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_attr(in, "data-k", ""));
  UT_ASSERT_EQ_STR("", dom_attr(in, "data-k", &len));
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove_attr(in, "disabled"));
  UT_ASSERT_NULL(dom_attr(in, "disabled", &len));
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove_attr(in, "never-there"));

  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_set_attr(in, "", "v"));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_set_attr(in, "a b", "v"));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_set_attr(in, "x", NULL));
  /* Attributes only exist on elements. */
  dom_node *text = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_text(doc, "t", 1, &text));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_set_attr(text, "a", "b"));
  UT_ASSERT_NULL(dom_attr(text, "a", &len));
  dom_destroy(doc);
}

UT_TEST(attribute_iteration_in_source_order) {
  dom_document *doc = parse("<a href=/x title=T class=c>link</a>");
  dom_node *a = dom_first_child(dom_body(doc));
  const char *name, *value;
  UT_ASSERT(dom_attr_at(a, 0, &name, &value));
  UT_ASSERT_EQ_STR("href", name);
  UT_ASSERT_EQ_STR("/x", value);
  UT_ASSERT(dom_attr_at(a, 2, &name, &value));
  UT_ASSERT_EQ_STR("class", name);
  UT_ASSERT(!dom_attr_at(a, 3, &name, &value));
  UT_ASSERT(!dom_attr_at(dom_root(doc), 0, &name, &value));
  dom_destroy(doc);
}

UT_TEST(class_list_operations) {
  dom_document *doc = parse("<div class='  card\tbig  card '></div>");
  dom_node *d = dom_first_child(dom_body(doc));
  size_t len;
  UT_ASSERT(dom_has_class(d, "card"));
  UT_ASSERT(dom_has_class(d, "big"));
  UT_ASSERT(!dom_has_class(d, "car"));
  UT_ASSERT(!dom_has_class(d, "Card")); /* classes are case-sensitive */

  UT_ASSERT_EQ_INT(DOM_OK, dom_add_class(d, "big")); /* already there */
  UT_ASSERT_EQ_STR("  card\tbig  card ", dom_attr(d, "class", &len));
  UT_ASSERT_EQ_INT(DOM_OK, dom_add_class(d, "active"));
  UT_ASSERT(dom_has_class(d, "active"));
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove_class(d, "card")); /* every copy */
  UT_ASSERT(!dom_has_class(d, "card"));
  UT_ASSERT_EQ_STR("big active", dom_attr(d, "class", &len));
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove_class(d, "zzz"));

  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_add_class(d, ""));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_add_class(d, "a b"));

  dom_node *p = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_element(doc, "p", &p));
  UT_ASSERT(!dom_has_class(p, "x"));
  UT_ASSERT_EQ_INT(DOM_OK, dom_add_class(p, "x"));
  UT_ASSERT_EQ_STR("x", dom_attr(p, "class", &len));
  dom_destroy(doc);
}

/* --- lookup ------------------------------------------------------------- */

UT_TEST(get_by_id_returns_first_in_document_order) {
  dom_document *doc = parse("<p id=a>1</p><div><span id=a>2</span></div>"
                            "<b id=b></b>");
  dom_node *a = dom_get_by_id(doc, "a");
  UT_ASSERT(is_tag(a, "p"));
  UT_ASSERT(is_tag(dom_get_by_id(doc, "b"), "b"));
  UT_ASSERT_NULL(dom_get_by_id(doc, "c"));
  UT_ASSERT_NULL(dom_get_by_id(doc, ""));
  UT_ASSERT_NULL(dom_get_by_id(NULL, "a"));
  dom_destroy(doc);
}

UT_TEST(get_by_class_counts_and_fills) {
  dom_document *doc = parse("<i class=x></i><b class='y x'></b>"
                            "<u class=x><s class=x></s></u>");
  dom_node *out[2];
  UT_ASSERT_EQ_UINT(4, dom_get_by_class(doc, "x", NULL, 0));
  UT_ASSERT_EQ_UINT(4, dom_get_by_class(doc, "x", out, 2));
  UT_ASSERT(is_tag(out[0], "i"));
  UT_ASSERT(is_tag(out[1], "b"));
  UT_ASSERT_EQ_UINT(1, dom_get_by_class(doc, "y", out, 2));
  UT_ASSERT_EQ_UINT(0, dom_get_by_class(doc, "z", out, 2));
  dom_destroy(doc);
}

UT_TEST(lookups_follow_mutations) {
  dom_document *doc = parse("<p id=a class=k></p>");
  dom_node *p = dom_get_by_id(doc, "a");
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_attr(p, "id", "b"));
  UT_ASSERT_NULL(dom_get_by_id(doc, "a"));
  UT_ASSERT(dom_get_by_id(doc, "b") == p);

  dom_node *q = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_element(doc, "q", &q));
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_attr(q, "id", "c"));
  UT_ASSERT_NULL(dom_get_by_id(doc, "c")); /* detached: not findable */
  UT_ASSERT_EQ_INT(DOM_OK, dom_add_class(q, "k"));
  UT_ASSERT_EQ_UINT(1, dom_get_by_class(doc, "k", NULL, 0));
  UT_ASSERT_EQ_INT(DOM_OK, dom_append(dom_body(doc), q));
  UT_ASSERT(dom_get_by_id(doc, "c") == q);
  UT_ASSERT_EQ_UINT(2, dom_get_by_class(doc, "k", NULL, 0));

  UT_ASSERT_EQ_INT(DOM_OK, dom_remove_class(p, "k"));
  UT_ASSERT_EQ_UINT(1, dom_get_by_class(doc, "k", NULL, 0));
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove_attr(p, "id"));
  UT_ASSERT_NULL(dom_get_by_id(doc, "b"));
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove(q));
  UT_ASSERT_NULL(dom_get_by_id(doc, "c"));
  UT_ASSERT_EQ_UINT(0, dom_get_by_class(doc, "k", NULL, 0));
  dom_destroy(doc);
}

/* --- text --------------------------------------------------------------- */

UT_TEST(text_content_concatenates_subtree) {
  dom_document *doc = parse("<div id=d>a<b>b<i>c</i></b><!--x-->d</div>");
  char *s = text_of(dom_get_by_id(doc, "d"));
  UT_ASSERT_EQ_STR("abcd", s); /* comments excluded */
  dom_free(s);
  s = text_of(dom_first_child(dom_get_by_id(doc, "d")));
  UT_ASSERT_EQ_STR("a", s);
  dom_free(s);
  char *out = (char *)1;
  size_t len = 7;
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_text_content(NULL, &out, &len));
  dom_destroy(doc);
}

UT_TEST(set_text_replaces_children) {
  dom_document *doc = parse("<p id=p>old <b id=b>bold</b> tail</p>");
  dom_node *p = dom_get_by_id(doc, "p");
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_text(p, "new <text> & more", 17));
  UT_ASSERT_NULL(dom_get_by_id(doc, "b")); /* removed */
  dom_node *t = dom_first_child(p);
  UT_ASSERT_EQ_INT(DOM_NODE_TEXT, dom_type(t));
  UT_ASSERT_NULL(dom_next_sibling(t));
  sink s;
  UT_ASSERT_EQ_STR("<p id=\"p\">new &lt;text&gt; &amp; more</p>",
                   serialize(p, &s));

  UT_ASSERT_EQ_INT(DOM_OK, dom_set_text(p, "", 0));
  UT_ASSERT_NULL(dom_first_child(p));

  /* On a text node it replaces the data in place. */
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_text(p, "abc", 3));
  t = dom_first_child(p);
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_text(t, "xy", 2));
  UT_ASSERT(dom_first_child(p) == t);
  size_t len;
  UT_ASSERT_EQ_STR("xy", dom_data(t, &len));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_set_text(NULL, "a", 1));
  dom_destroy(doc);
}

/* --- tree changes ------------------------------------------------------- */

UT_TEST(create_append_insert_remove) {
  dom_document *doc = parse("<ul id=l><li id=b>b</li></ul>");
  dom_node *ul = dom_get_by_id(doc, "l"), *b = dom_get_by_id(doc, "b");
  dom_node *a = NULL, *c = NULL, *text = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_element(doc, "LI", &a));
  UT_ASSERT(is_tag(a, "li")); /* names are lower-cased */
  UT_ASSERT_NULL(dom_parent(a));
  UT_ASSERT(dom_owner(a) == doc);
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_element(doc, "li", &c));
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_text(doc, "A", 1, &text));
  UT_ASSERT_EQ_INT(DOM_OK, dom_append(a, text));
  UT_ASSERT_EQ_INT(DOM_OK, dom_insert_before(b, a));
  UT_ASSERT_EQ_INT(DOM_OK, dom_append(ul, c));
  sink s;
  UT_ASSERT_EQ_STR("<ul id=\"l\"><li>A</li><li id=\"b\">b</li><li></li></ul>",
                   serialize(ul, &s));

  /* Appending an attached node moves it. */
  UT_ASSERT_EQ_INT(DOM_OK, dom_append(ul, a));
  UT_ASSERT_EQ_STR("<ul id=\"l\"><li id=\"b\">b</li><li></li><li>A</li></ul>",
                   serialize(ul, &s));

  UT_ASSERT_EQ_INT(DOM_OK, dom_remove(c));
  UT_ASSERT_EQ_STR("<ul id=\"l\"><li id=\"b\">b</li><li>A</li></ul>",
                   serialize(ul, &s));
  dom_destroy(doc);
}

UT_TEST(tree_changes_reject_invalid_moves) {
  dom_document *doc = parse("<div id=o><div id=i></div></div>");
  dom_node *o = dom_get_by_id(doc, "o"), *i = dom_get_by_id(doc, "i");
  dom_node *el = NULL;
  UT_ASSERT_EQ_INT(DOM_ERR_HIERARCHY, dom_append(i, o)); /* cycle */
  UT_ASSERT_EQ_INT(DOM_ERR_HIERARCHY, dom_append(o, o));
  UT_ASSERT_EQ_INT(DOM_ERR_HIERARCHY, dom_insert_before(i, o));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_remove(dom_root(doc)));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_remove(dom_html(doc)));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_create_element(doc, "", &el));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_create_element(doc, "a b", &el));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_create_element(doc, "1x", &el));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_append(NULL, o));
  /* Text nodes cannot have children; the root node has no siblings. */
  dom_node *t = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_text(doc, "x", 1, &t));
  UT_ASSERT_EQ_INT(DOM_ERR_HIERARCHY, dom_append(t, i));
  UT_ASSERT_EQ_INT(DOM_ERR_HIERARCHY, dom_insert_before(dom_root(doc), t));
  /* Nodes from another document are refused. */
  dom_document *other = parse("<p id=p></p>");
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG,
                   dom_append(o, dom_get_by_id(other, "p")));
  dom_destroy(other);
  dom_destroy(doc);
}

UT_TEST(remove_detached_subtree_frees_it) {
  dom_document *doc = parse("");
  for (int i = 0; i < 200; ++i) {
    dom_node *d = NULL, *t = NULL;
    UT_ASSERT_EQ_INT(DOM_OK, dom_create_element(doc, "div", &d));
    UT_ASSERT_EQ_INT(DOM_OK, dom_create_text(doc, "xx", 2, &t));
    UT_ASSERT_EQ_INT(DOM_OK, dom_append(d, t));
    dom_set_userdata(d, &i);
    dom_clear_dirty_subtree(d);
    UT_ASSERT_EQ_INT(DOM_OK, dom_remove(d)); /* never attached */
  }
  dom_destroy(doc);
}

/* --- dirty tracking ----------------------------------------------------- */

UT_TEST(new_nodes_are_fully_dirty) {
  dom_document *doc = parse("<p>x</p>");
  dom_node *p = dom_first_child(dom_body(doc));
  UT_ASSERT_EQ_UINT(DOM_DIRTY_ALL, dom_dirty(p));
  dom_clear_dirty_subtree(dom_root(doc));
  UT_ASSERT_EQ_UINT(0, dom_dirty(p));
  UT_ASSERT_EQ_UINT(0, dom_dirty(dom_root(doc)));
  dom_destroy(doc);
}

UT_TEST(mutations_mark_node_and_ancestors) {
  dom_document *doc = parse("<div id=o><p id=p>x</p><i id=s></i></div>");
  dom_node *o = dom_get_by_id(doc, "o"), *p = dom_get_by_id(doc, "p");
  dom_node *s = dom_get_by_id(doc, "s");
  dom_clear_dirty_subtree(dom_root(doc));

  UT_ASSERT_EQ_INT(DOM_OK, dom_add_class(p, "on"));
  UT_ASSERT_EQ_UINT(DOM_DIRTY_STYLE, dom_dirty(p));
  UT_ASSERT_EQ_UINT(DOM_DIRTY_DESCENDANT, dom_dirty(o));
  UT_ASSERT_EQ_UINT(DOM_DIRTY_DESCENDANT, dom_dirty(dom_body(doc)));
  UT_ASSERT_EQ_UINT(DOM_DIRTY_DESCENDANT, dom_dirty(dom_root(doc)));
  UT_ASSERT_EQ_UINT(0, dom_dirty(s)); /* siblings untouched */

  dom_clear_dirty_subtree(dom_root(doc));
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_text(p, "y", 1));
  UT_ASSERT(dom_dirty(p) & DOM_DIRTY_CHILDREN);
  UT_ASSERT(dom_dirty(o) & DOM_DIRTY_DESCENDANT);

  dom_clear_dirty_subtree(dom_root(doc));
  UT_ASSERT_EQ_INT(DOM_OK, dom_remove(s));
  UT_ASSERT_EQ_UINT(DOM_DIRTY_CHILDREN, dom_dirty(o));

  dom_clear_dirty_subtree(dom_root(doc));
  dom_node *t = dom_first_child(p);
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_text(t, "zz", 2));
  UT_ASSERT(dom_dirty(p) & DOM_DIRTY_CHILDREN); /* text changes the parent */

  dom_clear_dirty(p, DOM_DIRTY_CHILDREN);
  UT_ASSERT_EQ_UINT(0, dom_dirty(p) & DOM_DIRTY_CHILDREN);
  dom_destroy(doc);
}

UT_TEST(moving_a_node_dirties_both_parents) {
  dom_document *doc = parse("<a id=a><i id=i></i></a><b id=b></b>");
  dom_node *a = dom_get_by_id(doc, "a"), *b = dom_get_by_id(doc, "b");
  dom_node *i = dom_get_by_id(doc, "i");
  dom_clear_dirty_subtree(dom_root(doc));
  UT_ASSERT_EQ_INT(DOM_OK, dom_append(b, i));
  UT_ASSERT(dom_dirty(a) & DOM_DIRTY_CHILDREN);
  UT_ASSERT(dom_dirty(b) & DOM_DIRTY_CHILDREN);
  UT_ASSERT_EQ_UINT(DOM_DIRTY_ALL, dom_dirty(i)); /* restyle where it lands */
  dom_destroy(doc);
}

/* --- userdata and serialization ----------------------------------------- */

UT_TEST(userdata_round_trips) {
  dom_document *doc = parse("<p>x</p>");
  dom_node *p = dom_first_child(dom_body(doc));
  int tag = 42;
  UT_ASSERT_NULL(dom_userdata(p));
  dom_set_userdata(p, &tag);
  UT_ASSERT(dom_userdata(p) == &tag);
  UT_ASSERT_EQ_UINT(DOM_DIRTY_ALL, dom_dirty(p)); /* unaffected */
  dom_set_userdata(dom_root(doc), &tag);
  UT_ASSERT(dom_userdata(dom_root(doc)) == &tag);
  UT_ASSERT(dom_owner(p) == doc); /* root userdata is separate */
  dom_set_userdata(p, NULL);
  UT_ASSERT_NULL(dom_userdata(p));
  dom_destroy(doc);
}

UT_TEST(serialize_whole_document_and_writer_errors) {
  dom_document *doc = parse("<p>hi</p>");
  sink s;
  UT_ASSERT_EQ_STR("<html><head></head><body><p>hi</p></body></html>",
                   serialize(dom_root(doc), &s));
  memset(&s, 0, sizeof s);
  s.fail_after = 1;
  UT_ASSERT_EQ_INT(DOM_ERR_IO, dom_serialize(dom_root(doc), sink_write, &s));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG, dom_serialize(NULL, sink_write, &s));
  UT_ASSERT_EQ_INT(DOM_ERR_INVALID_ARG,
                   dom_serialize(dom_root(doc), NULL, &s));
  dom_destroy(doc);
}

UT_TEST(status_strings_are_distinct) {
  const char *seen[8];
  int n = 0;
  for (int st = DOM_OK; st <= DOM_ERR_HIERARCHY; ++st) {
    const char *s = dom_status_str((dom_status)st);
    UT_ASSERT_NOT_NULL(s);
    for (int j = 0; j < n; ++j)
      UT_ASSERT(strcmp(seen[j], s) != 0);
    seen[n++] = s;
  }
  UT_ASSERT_NOT_NULL(dom_status_str((dom_status)999));
}

UT_TEST(large_document_stays_fast_and_correct) {
  /* 20,000 items: lookups go through the index, not a scan per call. */
  size_t cap = 20000 * 40 + 64, len = 0;
  char *src = malloc(cap);
  UT_ASSERT_NOT_NULL(src);
  len += (size_t)snprintf(src + len, cap - len, "<ul>");
  for (int i = 0; i < 20000; ++i)
    len += (size_t)snprintf(src + len, cap - len,
                            "<li id=i%d class='row r%d'>%d</li>", i, i % 3, i);
  dom_document *doc = NULL;
  dom_status st = dom_parse(src, len, &doc);
  free(src);
  UT_ASSERT_EQ_INT(DOM_OK, st);
  UT_ASSERT_EQ_UINT(20000, dom_get_by_class(doc, "row", NULL, 0));
  for (int i = 0; i < 20000; i += 7) {
    char id[16];
    snprintf(id, sizeof id, "i%d", i);
    dom_node *n = dom_get_by_id(doc, id);
    UT_ASSERT_NOT_NULL(n);
  }
  dom_destroy(doc);
}


/* --- release hook and explicit dirty marking ---------------------------- */

typedef struct {
  int calls;
  int sum; /* sum of the ints the userdata pointers point to */
  void *last_ud;
} release_log;

static void on_release(dom_node *node, void *node_userdata, void *userdata) {
  release_log *log = userdata;
  UT_ASSERT_NOT_NULL(node);
  ++log->calls;
  log->sum += *(int *)node_userdata;
  log->last_ud = node_userdata;
}

UT_TEST(release_hook_sees_every_node_with_userdata) {
  static int a = 1, b = 10, c = 100, d = 1000;
  release_log log = {0};
  dom_document *doc = parse("<div id=o><p id=p>x</p></div><i id=i></i>");
  dom_set_release_hook(doc, on_release, &log);
  dom_set_userdata(dom_get_by_id(doc, "o"), &a);
  dom_set_userdata(dom_get_by_id(doc, "p"), &b);
  dom_set_userdata(dom_get_by_id(doc, "i"), &c);
  dom_node *loose = NULL; /* created, never attached */
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_element(doc, "span", &loose));
  dom_set_userdata(loose, &d);

  UT_ASSERT_EQ_INT(DOM_OK, dom_remove(dom_get_by_id(doc, "o")));
  UT_ASSERT_EQ_INT(2, log.calls); /* <div> and <p> */
  UT_ASSERT_EQ_INT(11, log.sum);

  /* Replacing children through dom_set_text releases them too. */
  dom_node *i = dom_get_by_id(doc, "i");
  dom_node *t = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_create_text(doc, "t", 1, &t));
  UT_ASSERT_EQ_INT(DOM_OK, dom_append(i, t));
  static int e = 10000;
  dom_set_userdata(t, &e);
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_text(i, "u", 1));
  UT_ASSERT_EQ_INT(3, log.calls);
  UT_ASSERT(log.last_ud == &e);

  /* A node whose userdata was cleared is not reported. */
  dom_set_userdata(i, NULL);
  dom_destroy(doc);
  UT_ASSERT_EQ_INT(4, log.calls); /* only the loose <span> is left */
  UT_ASSERT_EQ_INT(11011, log.sum);
}

UT_TEST(mark_dirty_sets_flags_and_ancestors) {
  dom_document *doc = parse("<div id=o><p id=p></p></div>");
  dom_node *o = dom_get_by_id(doc, "o"), *p = dom_get_by_id(doc, "p");
  dom_clear_dirty_subtree(dom_root(doc));
  dom_mark_dirty(p, DOM_DIRTY_STYLE);
  UT_ASSERT_EQ_UINT(DOM_DIRTY_STYLE, dom_dirty(p));
  UT_ASSERT_EQ_UINT(DOM_DIRTY_DESCENDANT, dom_dirty(o));
  UT_ASSERT_EQ_UINT(DOM_DIRTY_DESCENDANT, dom_dirty(dom_root(doc)));
  dom_mark_dirty(NULL, DOM_DIRTY_STYLE); /* ignored */
  dom_destroy(doc);
}

UT_TEST(head_and_body_are_forgotten_when_freed) {
  static const char html[] = "<p>a";
  dom_document *doc = NULL;
  UT_ASSERT_EQ_INT(DOM_OK, dom_parse(html, strlen(html), &doc));
  UT_ASSERT_NOT_NULL(dom_body(doc));
  /* replaces everything in <html> */
  UT_ASSERT_EQ_INT(DOM_OK, dom_set_text(dom_html(doc), "x", 1));
  UT_ASSERT_NULL(dom_body(doc));
  UT_ASSERT_NULL(dom_head(doc));
  dom_destroy(doc);
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(parse_rejects_bad_arguments),
      UT_CASE(parse_builds_implied_structure),
      UT_CASE(parse_does_not_need_nul_terminated_input),
      UT_CASE(parse_skips_utf8_bom_and_keeps_utf8),
      UT_CASE(empty_input_gives_empty_body),
      UT_CASE(node_types_are_mapped),
      UT_CASE(load_file_reads_utf8_paths),
      UT_CASE(load_file_reports_missing_file),
      UT_CASE(siblings_and_children_link_both_ways),
      UT_CASE(next_in_tree_walks_document_order),
      UT_CASE(attributes_read_write_remove),
      UT_CASE(attribute_iteration_in_source_order),
      UT_CASE(class_list_operations),
      UT_CASE(get_by_id_returns_first_in_document_order),
      UT_CASE(get_by_class_counts_and_fills),
      UT_CASE(lookups_follow_mutations),
      UT_CASE(text_content_concatenates_subtree),
      UT_CASE(set_text_replaces_children),
      UT_CASE(create_append_insert_remove),
      UT_CASE(tree_changes_reject_invalid_moves),
      UT_CASE(remove_detached_subtree_frees_it),
      UT_CASE(new_nodes_are_fully_dirty),
      UT_CASE(mutations_mark_node_and_ancestors),
      UT_CASE(moving_a_node_dirties_both_parents),
      UT_CASE(userdata_round_trips),
      UT_CASE(serialize_whole_document_and_writer_errors),
      UT_CASE(status_strings_are_distinct),
      UT_CASE(large_document_stays_fast_and_correct),
      UT_CASE(release_hook_sees_every_node_with_userdata),
      UT_CASE(mark_dirty_sets_flags_and_ancestors),
      UT_CASE(head_and_body_are_forgotten_when_freed),
  };
  return ut_run("dom", cases, UT_COUNT(cases));
}
