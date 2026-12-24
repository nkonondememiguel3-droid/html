/*
 * layout_viewer - HTML + CSS laid out and drawn with Vulkan, with real
 * text: the installed fonts with fallback, HarfBuzz shaping, bidi and UAX #14
 * line breaking (module 6). Resize the window to watch the layout reflow.
 * text_viewer is the same program over pages in several scripts.
 *
 *   layout_viewer [page.html [sheet.css]]
 *   layout_viewer --screenshot out.ppm [width height [page.html]]  headless
 *   layout_viewer --dump [width]      print element boxes, no window
 *   layout_viewer --bench N           time style + layout + text for N cards
 */
#include "conc.h"
#include "dom.h"
#include "layout.h"
#include "plat.h"
#include "render.h"
#include "style.h"
#include "text_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifndef VIEWER_NAME
#define VIEWER_NAME "layout_viewer"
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
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (buf != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    if (buf != NULL) {
        buf[n] = '\0';
        *len = (size_t)n;
    }
    return buf;
}

/* --- the document ------------------------------------------------------- */

typedef struct page {
    dom_document* doc;
    style_engine* styles;
    layout_engine* layout;
    conc_pool* pool; /* rasterizes glyphs in parallel */
    text_system* text;
    text_layout tl;
    double style_ms, layout_ms, text_ms;
} page;

/* The installed fonts, with glyph rasterization spread over a pool. */
static int text_open(page* p)
{
    if (conc_pool_create(0, &p->pool) != CONC_OK)
        return 0;
    text_options o = { 0 };
    o.use_system_fonts = 1;
    o.pool = p->pool;
    text_status st = text_create(&o, &p->text);
    if (st != TEXT_OK) {
        fprintf(stderr, VIEWER_NAME ": text: %s\n", text_status_str(st));
        return 0;
    }
    text_layout_init(&p->tl, p->text);
    layout_text_measurer m;
    text_layout_measurer(&p->tl, &m);
    layout_set_measurer(p->layout, &m);
    return 1;
}

static void on_css_problem(const char* where, unsigned line, unsigned col, const char* msg, void* ud)
{
    (void)ud;
    fprintf(stderr, "css: %s:%u:%u: %s\n", where, line, col, msg);
}

static int page_open(page* p, const char* html_path, const char* css_path)
{
    memset(p, 0, sizeof *p);
    dom_status ds = dom_load_file(html_path, &p->doc);
    if (ds != DOM_OK) {
        fprintf(stderr,
            VIEWER_NAME ": cannot read \"%s\" (%s)\n"
                        "usage: " VIEWER_NAME " [page.html [style.css]]   one page at a "
                        "time, e.g. " VIEWER_NAME " arabic.html\n",
            html_path, dom_status_str(ds));
        return 0;
    }
    if (style_engine_create(p->doc, &p->styles) != STYLE_OK || layout_create(p->doc, p->styles, &p->layout) != LAYOUT_OK
        || !text_open(p))
        return 0;
    style_set_log(p->styles, on_css_problem, NULL);
    if (css_path != NULL) {
        size_t len = 0;
        char* css = read_file(css_path, &len);
        if (css == NULL) {
            fprintf(stderr, VIEWER_NAME ": cannot read %s\n", css_path);
            return 0;
        }
        style_add_sheet(p->styles, css_path, css, len, NULL);
        free(css);
    }
    return 1;
}

static void page_close(page* p)
{
    layout_destroy(p->layout);
    style_engine_destroy(p->styles);
    dom_destroy(p->doc);
    text_destroy(p->text);
    conc_pool_destroy(p->pool);
    memset(p, 0, sizeof *p);
}

/* Styles and lays out for a viewport in CSS pixels; returns 1 if the
 * layout changed. */
static int page_update(page* p, float w, float h)
{
    double t0 = now_ms();
    style_set_viewport(p->styles, w, h);
    style_compute(p->styles, NULL);
    double t1 = now_ms();
    int changed = 0;
    layout_run(p->layout, w, h, 0, &changed);
    double t2 = now_ms();
    dom_clear_dirty_subtree(dom_root(p->doc));
    if (changed) {
        p->style_ms = t1 - t0;
        p->layout_ms = t2 - t1;
    }
    return changed;
}

/* Paints the page at `scale` physical px per CSS px. Glyphs are prepared
 * (rasterized in parallel) first; then the changed atlas rows go to the
 * renderer, which must happen outside a frame. */
static int page_paint(page* p, render* r, dl_list* list, float scale)
{
    double t0 = now_ms();
    p->tl.scale = scale;
    text_status ts = text_layout_prepare(&p->tl, p->layout);
    dl_reset(list);
    layout_paint(p->layout, list, 0, scale, text_layout_paint, &p->tl);
    if (ts == TEXT_OK)
        ts = p->tl.status;
    if (ts != TEXT_OK)
        fprintf(stderr, VIEWER_NAME ": text: %s\n", text_status_str(ts));
    p->text_ms = now_ms() - t0;
    const uint8_t* px;
    uint32_t aw, ah, y0, y1;
    if (r != NULL && text_atlas_dirty(p->text, &px, &aw, &ah, &y0, &y1)) {
        if (render_update_atlas(r, px, aw, ah, y0, y1) != RENDER_OK)
            return 0;
        text_atlas_mark_clean(p->text);
    }
    return 1;
}

/* --- --dump ------------------------------------------------------------- */

static int dump(const char* html, const char* css, float width)
{
    page p;
    if (!page_open(&p, html, css)) {
        page_close(&p);
        return 1;
    }
    page_update(&p, width, 768);
    printf("viewport %.0fx768, document %.0fx%.0f, style %.2f ms, layout "
           "%.2f ms\n\n",
        width, layout_document_width(p.layout), layout_document_height(p.layout), p.style_ms, p.layout_ms);
    dom_node* root = dom_root(p.doc);
    for (dom_node* n = root; n; n = dom_next_in_tree(root, n)) {
        size_t len, cl;
        const char* id = dom_attr(n, "id", &len);
        const char* cls = dom_attr(n, "class", &cl);
        layout_box_info b;
        if ((id == NULL && cls == NULL) || !layout_box(p.layout, n, &b))
            continue;
        const char* tag = dom_tag(n, &len);
        char name[64];
        if (id != NULL)
            snprintf(name, sizeof name, "%s#%s", tag, id);
        else
            snprintf(name, sizeof name, "%s.%.*s", tag, (int)cl, cls);
        printf("  %-22s x %6.1f  y %6.1f  w %6.1f  h %6.1f\n", name, b.border_box.x, b.border_box.y, b.border_box.w,
            b.border_box.h);
    }
    const layout_text_run* runs;
    size_t nr = layout_text_runs(p.layout, &runs);
    printf("\n%zu text runs, e.g.:\n", nr);
    for (size_t i = 0; i < nr && i < 8; ++i)
        printf("  '%.*s' at (%.1f, %.1f) width %.1f%s\n", (int)runs[i].len, runs[i].text, runs[i].x, runs[i].baseline,
            runs[i].width, runs[i].level & 1 ? " (rtl)" : "");
    page_close(&p);
    return 0;
}

/* --- --bench ------------------------------------------------------------ */

static int bench(int count)
{
    size_t cap = (size_t)count * 200 + 512, len = 0;
    char* html = malloc(cap);
    if (html == NULL)
        return 1;
    len += (size_t)snprintf(html, cap, "<div id=grid>");
    for (int i = 0; i < count; ++i)
        len += (size_t)snprintf(html + len, cap - len,
            "<div class=card><h2>Card %d</h2><p>Some text that wraps across "
            "a few lines in a narrow card.</p><span class=tag>tag</span></div>",
            i);
    len += (size_t)snprintf(html + len, cap - len, "</div>");
    page p;
    memset(&p, 0, sizeof p);
    dom_status ds = dom_parse(html, len, &p.doc);
    free(html);
    if (ds != DOM_OK || style_engine_create(p.doc, &p.styles) != STYLE_OK
        || layout_create(p.doc, p.styles, &p.layout) != LAYOUT_OK || !text_open(&p)) {
        page_close(&p);
        return 1;
    }
    style_engine* st = p.styles;
    layout_engine* lay = p.layout;
    static const char css[] = "#grid { display: flex; flex-wrap: wrap; gap: 12px; padding: 12px }"
                              ".card { flex: 1 1 220px; padding: 12px; border: 1px solid #ddd;"
                              "        border-radius: 8px }"
                              ".card h2 { font-size: 15px; margin: 0 0 6px } .tag { padding: 2px }";
    style_add_sheet(st, "bench.css", css, sizeof css - 1, NULL);
    style_set_viewport(st, 1280, 800);
    double t0 = now_ms();
    style_compute(st, NULL);
    double t1 = now_ms();
    layout_run(lay, 1280, 800, 0, NULL);
    double t2 = now_ms();
    dom_clear_dirty_subtree(dom_root(p.doc));
    layout_run(lay, 1000, 800, 0, NULL); /* a resize */
    double t3 = now_ms();
    dl_list* list = NULL;
    if (dl_create(&list) != DL_OK || !page_paint(&p, NULL, list, 1)) {
        dl_destroy(list);
        page_close(&p);
        return 1;
    }
    double t4 = now_ms();
    page_paint(&p, NULL, list, 1); /* glyphs cached */
    double t5 = now_ms();
    text_stats ts;
    text_get_stats(p.text, &ts);
    printf("bench: %d cards, document height %.0f px\n", count, layout_document_height(lay));
    printf("  style        %8.2f ms\n", t1 - t0);
    printf("  layout       %8.2f ms\n", t2 - t1);
    printf("  relayout     %8.2f ms (after a resize)\n", t3 - t2);
    printf("  paint        %8.2f ms (%zu drawing commands; first paint "
           "rasterizes %u glyphs)\n",
        t4 - t3, dl_count(list), (unsigned)ts.glyphs_cached);
    printf("  repaint      %8.2f ms (glyphs cached)\n", t5 - t4);
    dl_destroy(list);
    page_close(&p);
    return 0;
}

/* --- headless screenshot ------------------------------------------------ */

static const render_color k_clear = { 1, 1, 1, 1 };

static int screenshot(const char* html, const char* css, const char* path, int w, int h)
{
    page p;
    memset(&p, 0, sizeof p);
    render_desc rd = { 0 };
    render* r = NULL;
    dl_list* list = NULL;
    uint8_t* px = malloc((size_t)w * (size_t)h * 4);
    int ok = 0;
    if (px != NULL && page_open(&p, html, css)) {
        rd.headless_width = (uint32_t)w;
        rd.headless_height = (uint32_t)h;
#ifndef NDEBUG
        rd.enable_validation = 1;
#endif
        if (render_create(&rd, &r) == RENDER_OK && dl_create(&list) == DL_OK) {
            page_update(&p, (float)w, (float)h);
            if (page_paint(&p, r, list, 1) && render_begin_frame(r, k_clear) == RENDER_OK
                && render_submit(r, list) == RENDER_OK && render_end_frame(r) == RENDER_OK
                && render_read_pixels(r, px, (size_t)w * (size_t)h * 4) == RENDER_OK) {
                FILE* f = fopen(path, "wb");
                if (f != NULL) {
                    ok = fprintf(f, "P6\n%d %d\n255\n", w, h) > 0;
                    for (size_t i = 0; ok && i < (size_t)w * (size_t)h; ++i)
                        ok = fwrite(&px[i * 4], 1, 3, f) == 3;
                    ok = (fclose(f) == 0) && ok;
                }
            }
        }
    }
    dl_destroy(list);
    render_destroy(r);
    page_close(&p);
    free(px);
    fprintf(ok ? stdout : stderr, ok ? "wrote %s\n" : "screenshot failed: %s\n", path);
    return ok ? 0 : 1;
}

/* --- window ------------------------------------------------------------- */

typedef struct app {
    plat_window* window;
    render* renderer;
    dl_list* list;
    page page;
    float scale;
    int failed;
} app;

static int surface_cb(void* ud, void* instance, void* surface) { return plat_vk_create_surface(ud, instance, surface); }

static void size_cb(void* ud, uint32_t* w, uint32_t* h)
{
    int32_t sw, sh;
    plat_window_size(ud, &sw, &sh);
    *w = (uint32_t)sw;
    *h = (uint32_t)sh;
}

static void on_render_log(void* ud, render_log_level level, const char* msg)
{
    app* a = ud;
    if (level == RENDER_LOG_INFO)
        return;
    a->failed = 1;
    fprintf(stderr, "[vulkan] %s\n", msg);
}

static void draw(app* a)
{
    int32_t pw, ph;
    plat_window_size(a->window, &pw, &ph);
    if (pw <= 0 || ph <= 0)
        return;
    a->scale = (float)plat_window_dpi(a->window) / 96.0f;
    float w = (float)pw / a->scale, h = (float)ph / a->scale;
    if (page_update(&a->page, w, h)) {
        char title[200];
        snprintf(title, sizeof title,
            VIEWER_NAME " \xE2\x80\x94 %.0fx%.0f css px \xE2\x80\x94 "
                        "style %.2f ms, layout %.2f ms, text %.2f ms",
            w, h, a->page.style_ms, a->page.layout_ms, a->page.text_ms);
        plat_window_set_title(a->window, title);
    }
    /* before the frame: the atlas upload cannot happen inside one */
    render_status st = page_paint(&a->page, a->renderer, a->list, a->scale) ? render_begin_frame(a->renderer, k_clear)
                                                                            : RENDER_ERR_VULKAN;
    if (st == RENDER_SKIP)
        return;
    if (st == RENDER_OK) {
        st = render_submit(a->renderer, a->list);
        render_status end = render_end_frame(a->renderer);
        if (st == RENDER_OK)
            st = end;
    }
    if (st != RENDER_OK) {
        fprintf(stderr, "render: %s\n", render_status_str(st));
        a->failed = 1;
        plat_request_close(a->window);
    }
}

static void on_refresh(plat_window* w, void* ud)
{
    (void)w;
    draw(ud);
}

static int run_window(const char* html, const char* css)
{
    app a;
    memset(&a, 0, sizeof a);
    plat_enable_dpi_awareness();
    if (!page_open(&a.page, html, css) || dl_create(&a.list) != DL_OK) {
        page_close(&a.page);
        return 1;
    }
    plat_window_desc wd = { 0 };
    wd.title = VIEWER_NAME;
    wd.width = 1100;
    wd.height = 720;
    wd.visible = 1;
    wd.resizable = 1;
    wd.on_refresh = on_refresh;
    wd.userdata = &a;
    if (plat_window_create(&wd, &a.window) != PLAT_OK)
        goto out;
    render_desc rd = { 0 };
    rd.instance_extensions = plat_vk_instance_extensions(&rd.instance_extension_count);
    rd.create_surface = surface_cb;
    rd.get_size = size_cb;
    rd.window_userdata = a.window;
#ifndef NDEBUG
    rd.enable_validation = 1;
#endif
    rd.vsync = 1;
    rd.log = on_render_log;
    rd.log_userdata = &a;
    render_status st = render_create(&rd, &a.renderer);
    if (st != RENDER_OK) {
        fprintf(stderr, "render_create: %s\n", render_status_str(st));
        a.failed = 1;
        goto out;
    }
    while (!plat_should_close(a.window)) {
        plat_event ev;
        plat_wait_events(a.window); /* redraw only when something happens */
        while (plat_next_event(a.window, &ev))
            if (ev.type == PLAT_EV_RESIZE || ev.type == PLAT_EV_DPI)
                render_notify_resize(a.renderer);
        if (plat_window_get_state(a.window) != PLAT_WINDOW_MINIMIZED)
            draw(&a);
    }
    render_stats s;
    render_get_stats(a.renderer, &s);
    printf("frames: %llu, validation errors: %u, warnings: %u\n", (unsigned long long)s.frames_presented,
        s.validation_errors, s.validation_warnings);
out:
    render_destroy(a.renderer);
    plat_window_destroy(a.window);
    dl_destroy(a.list);
    page_close(&a.page);
    return a.failed ? 1 : 0;
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const char *html = "index.html", *css = "app.css";
    if (argc >= 3 && strcmp(argv[1], "--screenshot") == 0) {
        int w = argc >= 5 ? atoi(argv[3]) : 1100;
        int h = argc >= 5 ? atoi(argv[4]) : 720;
        if (w <= 0 || h <= 0 || w > 8192 || h > 8192) {
            fprintf(stderr, "bad size\n");
            return 1;
        }
        if (argc >= 6)
            html = argv[5];
        return screenshot(html, css, argv[2], w, h);
    }
    if (argc >= 2 && strcmp(argv[1], "--dump") == 0)
        return dump(html, css, argc >= 3 ? (float)atof(argv[2]) : 1100);
    if (argc >= 3 && strcmp(argv[1], "--bench") == 0)
        return bench(atoi(argv[2]));
    if (argc > 3) {
        fprintf(stderr,
            "usage: " VIEWER_NAME " [page.html [style.css]]\n"
            "       " VIEWER_NAME " --screenshot out.ppm [w h [page]]\n"
            "       " VIEWER_NAME " --dump [width] | --bench n\n");
        return 2;
    }
    if (argc >= 2)
        html = argv[1];
    if (argc >= 3)
        css = argv[2];
    int rc = run_window(html, css);
    fflush(stdout);
    return rc;
}
