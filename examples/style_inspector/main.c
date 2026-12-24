/*
 * style_inspector - module 4 example: CSS parsing and the cascade.
 *
 * Loads index.html and app.css, computes styles, and prints what the
 * engine decided for each element with an id. Then it hovers the Save
 * button the way the event layer will, and shows that only the affected
 * elements were restyled. CSS problems are printed with file:line:col.
 *
 *   style_inspector [page.html [sheet.css]] [--bench N]
 */
#include "dom.h"
#include "style.h"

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

static char* read_file(const char* path, size_t* len)
{
    FILE* f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    size_t cap = 4096, n = 0;
    char* buf = malloc(cap);
    while (buf != NULL) {
        if (n == cap) {
            char* b = realloc(buf, cap * 2);
            if (b == NULL) {
                free(buf);
                buf = NULL;
                break;
            }
            buf = b;
            cap *= 2;
        }
        size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (got == 0)
            break;
    }
    fclose(f);
    *len = n;
    return buf;
}

static void on_problem(const char* where, unsigned line, unsigned col, const char* msg, void* ud)
{
    (void)ud;
    printf("  css: %s:%u:%u: %s\n", where, line, col, msg);
}

static const char* display_name(int d)
{
    static const char* const names[]
        = { "inline", "block", "inline-block", "flex", "inline-flex", "list-item", "none" };
    return d >= 0 && d < 7 ? names[d] : "?";
}

static void print_len(const char* label, style_length l)
{
    switch (l.unit) {
    case STYLE_UNIT_PX:
        printf("%s%gpx", label, l.value);
        break;
    case STYLE_UNIT_PERCENT:
        printf("%s%g%%", label, l.value);
        break;
    case STYLE_UNIT_AUTO:
        printf("%sauto", label);
        break;
    case STYLE_UNIT_NONE:
        printf("%snone", label);
        break;
    case STYLE_UNIT_CALC:
        printf("%scalc(%gpx at 0, %gpx at 1000px)", label, style_length_px(l, 0), style_length_px(l, 1000));
        break;
    default:
        printf("%s?", label);
        break;
    }
}

static void print_color(const char* label, style_color c)
{
    if (c.a == 0)
        printf("%stransparent", label);
    else if (c.a == 255)
        printf("%s#%02x%02x%02x", label, c.r, c.g, c.b);
    else
        printf("%srgba(%d,%d,%d,%.2f)", label, c.r, c.g, c.b, c.a / 255.0);
}

static void print_element(const style_engine* eng, const dom_node* n)
{
    const style_computed* c = style_get(eng, n);
    size_t len, idl;
    const char* tag = dom_tag(n, &len);
    const char* id = dom_attr(n, "id", &idl);
    if (c == NULL || id == NULL)
        return;
    printf("  %-7s #%-8s %-12s", tag, id, display_name(c->display));
    printf(" font %4.1fpx/%u", c->font_size, c->font_weight);
    print_color("  color ", c->color);
    print_color("  bg ", c->background_color);
    print_len("  pad ", c->padding[STYLE_TOP]);
    print_len(" ", c->padding[STYLE_RIGHT]);
    if (c->border_radius[0].value > 0)
        print_len("  radius ", c->border_radius[0]);
    if (c->opacity < 1)
        printf("  opacity %.2f", c->opacity);
    if (c->display == STYLE_DISPLAY_FLEX)
        printf("  gap %gpx", c->column_gap.value);
    putchar('\n');
}

static void print_all(const style_engine* eng, dom_document* doc)
{
    dom_node* root = dom_root(doc);
    for (dom_node* n = root; n; n = dom_next_in_tree(root, n))
        if (dom_type(n) == DOM_NODE_ELEMENT)
            print_element(eng, n);
}

static int demo(const char* page, const char* css_path)
{
    dom_document* doc = NULL;
    style_engine* eng = NULL;
    size_t css_len = 0;
    char* css = read_file(css_path, &css_len);
    int rc = 1;

    dom_status ds = dom_load_file(page, &doc);
    if (ds != DOM_OK) {
        fprintf(stderr, "style_inspector: %s: %s\n", page, dom_status_str(ds));
        goto out;
    }
    if (css == NULL) {
        fprintf(stderr, "style_inspector: cannot read %s\n", css_path);
        goto out;
    }
    if (style_engine_create(doc, &eng) != STYLE_OK)
        goto out;
    style_set_log(eng, on_problem, NULL);
    style_set_viewport(eng, 1024, 768);

    printf("== loading %s + %s\n", page, css_path);
    int sheet_id;
    style_add_sheet(eng, css_path, css, css_len, &sheet_id);

    size_t n = 0;
    double t0 = now_ms();
    style_compute(eng, &n);
    printf("\n== first compute: %zu elements in %.3f ms\n\n", n, now_ms() - t0);
    print_all(eng, doc);
    dom_clear_dirty_subtree(dom_root(doc));

    /* Hover the Save button, as the event layer will on mouse-over. */
    dom_node* save = dom_get_by_id(doc, "save");
    style_set_state(eng, save, STYLE_STATE_HOVER);
    t0 = now_ms();
    style_compute(eng, &n);
    printf("\n== hover #save: restyled %zu element(s) in %.3f ms\n", n, now_ms() - t0);
    print_element(eng, save);
    dom_clear_dirty_subtree(dom_root(doc));

    /* Edit the page from C: a theme class on <body> restyles everything
     * under it; an inline style change restyles one element. */
    dom_add_class(dom_body(doc), "compact");
    dom_set_attr(dom_get_by_id(doc, "hint"), "style", "color: #b91c1c");
    style_compute(eng, &n);
    printf("\n== class on <body> + inline style on #hint: restyled %zu\n", n);
    print_element(eng, dom_get_by_id(doc, "hint"));

    /* Swap the stylesheet, as hot reload will. */
    static const char dark[] = ".card { background: #111827; color: #f9fafb;"
                               " border-color: #374151 }";
    style_replace_sheet(eng, sheet_id, dark, sizeof dark - 1);
    style_compute(eng, &n);
    printf("\n== replaced %s with a 1-rule sheet: restyled %zu\n", css_path, n);
    print_element(eng, dom_get_by_id(doc, "general"));
    rc = 0;

out:
    style_engine_destroy(eng);
    dom_destroy(doc);
    free(css);
    return rc;
}

static int bench(int count)
{
    size_t cap = (size_t)count * 80 + 256, len = 0;
    char* html = malloc(cap);
    if (html == NULL)
        return 1;
    len += (size_t)snprintf(html, cap, "<ul id=list class=list>");
    for (int i = 0; i < count; ++i)
        len += (size_t)snprintf(html + len, cap - len, "<li class='row r%d'><b>%d</b> <i>item</i></li>", i % 7, i);
    dom_document* doc = NULL;
    style_engine* eng = NULL;
    dom_status ds = dom_parse(html, len, &doc);
    free(html);
    if (ds != DOM_OK || style_engine_create(doc, &eng) != STYLE_OK) {
        dom_destroy(doc);
        return 1;
    }
    static const char css[] = ".list { display: flex; flex-direction: column; gap: 2px }"
                              ".row { padding: 4px 8px; border-bottom: 1px solid #eee; color: #222 }"
                              ".row:nth-child(odd) { background: #fafafa }"
                              ".r3 b, .r5 b { color: crimson } .row:hover { background: #eef }"
                              ".list.dense .row { padding: 2px 4px; font-size: .9em }"
                              "ul > li.row > i { font-style: italic; color: #666 }";
    style_add_sheet(eng, "bench.css", css, sizeof css - 1, NULL);

    size_t n;
    double t0 = now_ms();
    style_compute(eng, &n);
    double t_first = now_ms() - t0;
    dom_clear_dirty_subtree(dom_root(doc));

    dom_node* rows[1];
    dom_get_by_class(doc, "r3", rows, 1);
    t0 = now_ms();
    style_set_state(eng, rows[0], STYLE_STATE_HOVER);
    size_t n_hover;
    style_compute(eng, &n_hover);
    double t_hover = now_ms() - t0;
    dom_clear_dirty_subtree(dom_root(doc));

    t0 = now_ms();
    dom_add_class(dom_get_by_id(doc, "list"), "dense");
    size_t n_dense;
    style_compute(eng, &n_dense);
    double t_dense = now_ms() - t0;

    printf("bench: %d rows (%zu elements)\n", count, n);
    printf("  first compute       %8.2f ms (%.2f us/element)\n", t_first, t_first * 1000.0 / (double)n);
    printf("  hover one row       %8.3f ms (%zu restyled)\n", t_hover, n_hover);
    printf("  class on the list   %8.2f ms (%zu restyled)\n", t_dense, n_dense);
    style_engine_destroy(eng);
    dom_destroy(doc);
    return 0;
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const char *page = "index.html", *css = "app.css";
    int bench_count = 0, positional = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--bench") == 0 && i + 1 < argc)
            bench_count = atoi(argv[++i]);
        else if (positional++ == 0)
            page = argv[i];
        else
            css = argv[i];
    }
    int rc = bench_count > 0 ? bench(bench_count) : demo(page, css);
    fflush(stdout);
    return rc;
}
