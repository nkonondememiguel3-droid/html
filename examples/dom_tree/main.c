/*
 * dom_tree - module 3 example: the document tree.
 *
 * Loads an HTML file (default: index.html next to this example), prints the
 * tree, looks elements up by id and class, changes the document from C the
 * way an app would, and shows which nodes those changes marked dirty.
 *
 *   dom_tree [file.html] [--bench N]
 *
 * --bench N builds an N-item list and times parsing and lookups.
 */
#include "dom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#endif

static double now_ms(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}

/* Prints text with runs of whitespace collapsed, at most `max` bytes. */
static void print_collapsed(const char* s, size_t len, size_t max)
{
    size_t out = 0;
    int pending_space = 0;
    for (size_t i = 0; i < len && out < max; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
            pending_space = out > 0;
            continue;
        }
        if (pending_space) {
            putchar(' ');
            ++out;
            pending_space = 0;
        }
        putchar(c);
        ++out;
    }
    if (out >= max)
        fputs("...", stdout);
}

static int is_blank(const char* s, size_t len)
{
    for (size_t i = 0; i < len; ++i)
        if (!strchr(" \t\n\r\f", s[i]))
            return 0;
    return 1;
}

static int depth_of(const dom_node* n)
{
    int d = 0;
    while ((n = dom_parent(n)) != NULL)
        ++d;
    return d;
}

static void print_tree(dom_document* doc)
{
    dom_node* root = dom_root(doc);
    for (dom_node* n = dom_first_child(root); n; n = dom_next_in_tree(root, n)) {
        size_t len;
        const char* data;
        switch (dom_type(n)) {
        case DOM_NODE_ELEMENT: {
            printf("%*s<%s", (depth_of(n) - 1) * 2, "", dom_tag(n, &len));
            const char *name, *value;
            for (size_t i = 0; dom_attr_at(n, i, &name, &value); ++i) {
                if (strcmp(name, "id") == 0)
                    printf(" #%s", value);
                else if (strcmp(name, "class") == 0)
                    printf(" .%s", value);
                else
                    printf(" %s", name);
            }
            puts(">");
            break;
        }
        case DOM_NODE_TEXT:
            data = dom_data(n, &len);
            if (is_blank(data, len))
                break;
            printf("%*s\"", (depth_of(n) - 1) * 2, "");
            print_collapsed(data, len, 60);
            puts("\"");
            break;
        case DOM_NODE_COMMENT:
            data = dom_data(n, &len);
            printf("%*s<!--", (depth_of(n) - 1) * 2, "");
            print_collapsed(data, len, 60);
            puts("-->");
            break;
        case DOM_NODE_DOCTYPE:
            puts("<!DOCTYPE>");
            break;
        default:
            break;
        }
    }
}

static int count_dirty(dom_node* root, unsigned flag)
{
    int count = 0;
    for (dom_node* n = root; n; n = dom_next_in_tree(root, n))
        if (dom_dirty(n) & flag)
            ++count;
    return count;
}

static int fail(const char* what, dom_status st)
{
    fprintf(stderr, "dom_tree: %s: %s\n", what, dom_status_str(st));
    return 1;
}

static int demo(const char* path)
{
    dom_document* doc = NULL;
    double t0 = now_ms();
    dom_status st = dom_load_file(path, &doc);
    if (st != DOM_OK)
        return fail(path, st);
    printf("== %s parsed in %.3f ms\n\n", path, now_ms() - t0);
    print_tree(doc);

    /* Lookups. */
    dom_node* unread[16];
    size_t n_unread = dom_get_by_class(doc, "unread", unread, 16);
    dom_node* compose = dom_get_by_id(doc, "compose");
    char* label = NULL;
    if (compose != NULL && dom_text_content(compose, &label, NULL) == DOM_OK)
        printf("\n== #compose says \"%s\"; %zu item(s) are .unread\n", label, n_unread);
    dom_free(label);

    /* Pretend the first frame has been styled and laid out. */
    dom_clear_dirty_subtree(dom_root(doc));

    /* What an event handler would do: mark a message read, add one, and
     * update the status line. */
    dom_node* list = dom_get_by_id(doc, "messages");
    dom_node* item = NULL;
    if (n_unread > 0 && (st = dom_remove_class(unread[0], "unread")) != DOM_OK)
        goto out;
    if ((st = dom_create_element(doc, "li", &item)) != DOM_OK || (st = dom_add_class(item, "item")) != DOM_OK
        || (st = dom_add_class(item, "unread")) != DOM_OK
        || (st = dom_set_text(item, "New: hot reload lands next", 26)) != DOM_OK
        || (st = dom_append(list, item)) != DOM_OK)
        goto out;
    size_t total = dom_get_by_class(doc, "item", NULL, 0);
    char status[64];
    int len
        = snprintf(status, sizeof status, "%zu messages, %zu unread", total, dom_get_by_class(doc, "unread", NULL, 0));
    if ((st = dom_set_text(dom_get_by_id(doc, "status"), status, (size_t)len)) != DOM_OK)
        goto out;

    dom_node* root = dom_root(doc);
    printf("\n== after the changes: %d node(s) need restyle, %d need their "
           "children redone, %d contain dirty nodes\n",
        count_dirty(root, DOM_DIRTY_STYLE), count_dirty(root, DOM_DIRTY_CHILDREN),
        count_dirty(root, DOM_DIRTY_DESCENDANT));
    printf("   (the <header> subtree is untouched: %s)\n", dom_dirty(dom_get_by_id(doc, "toolbar")) ? "no" : "yes");

    printf("\n== the updated body:\n\n");
    print_tree(doc);

out:
    if (st != DOM_OK)
        fail("update", st);
    dom_destroy(doc);
    return st == DOM_OK ? 0 : 1;
}

static int bench(int count)
{
    size_t cap = (size_t)count * 64 + 64, len = 0;
    char* src = malloc(cap);
    if (src == NULL)
        return fail("bench", DOM_ERR_NOMEM);
    len += (size_t)snprintf(src, cap, "<ul>");
    for (int i = 0; i < count; ++i)
        len += (size_t)snprintf(src + len, cap - len, "<li id=row%d class='row r%d'>Row %d</li>", i, i % 10, i);

    dom_document* doc = NULL;
    double t0 = now_ms();
    dom_status st = dom_parse(src, len, &doc);
    double t_parse = now_ms() - t0;
    free(src);
    if (st != DOM_OK)
        return fail("bench", st);

    t0 = now_ms();
    size_t rows = dom_get_by_class(doc, "row", NULL, 0); /* builds the index */
    double t_index = now_ms() - t0;

    t0 = now_ms();
    int found = 0;
    char id[32];
    for (int i = 0; i < count; ++i) {
        snprintf(id, sizeof id, "row%d", (i * 7919) % count);
        found += dom_get_by_id(doc, id) != NULL;
    }
    double t_lookup = now_ms() - t0;

    printf("bench: %d items, %.1f KB of HTML\n", count, (double)len / 1024.0);
    printf("  parse          %8.2f ms\n", t_parse);
    printf("  build index    %8.2f ms  (%zu .row elements)\n", t_index, rows);
    printf("  %d id lookups %6.2f ms  (%.0f ns each, %d found)\n", count, t_lookup, t_lookup * 1e6 / count, found);
    dom_destroy(doc);
    return found == count ? 0 : 1;
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const char* path = "index.html";
    int bench_count = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--bench") == 0 && i + 1 < argc)
            bench_count = atoi(argv[++i]);
        else
            path = argv[i];
    }
    int rc = bench_count > 0 ? bench(bench_count) : demo(path);
    fflush(stdout);
    return rc;
}
