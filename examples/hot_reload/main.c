/*
 * hot_reload - module 7 example: edit index.html or app.css while the
 * window is open and see the change right away.
 *
 * A watcher thread notices saves, waits 30 ms for
 * the editor to finish, and wakes the UI thread with plat_wake. The page
 * then replaces the changed stylesheet in place, or rebuilds the document
 * for HTML changes; bindings put the application's state (counters kept
 * in C) back into the new document. CSS problems are shown in the page and
 * on stderr; the window stays up.
 *
 *   hot_reload [folder/page.html]
 *   hot_reload --selftest     edits a copy of the page headless and checks
 *                             that each save is on screen within 100 ms
 */
#include "conc.h"
#include "page.h"
#include "plat.h"
#include "render.h"
#include "text_layout.h"
#include "ui_os.h"
#include "watch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEBOUNCE_MS 30

static double now_ms(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}

static const render_color k_clear = { 1, 1, 1, 1 };

/* --- the application ---------------------------------------------------- */

typedef struct app {
    /* state that lives in C and survives reloads */
    unsigned reloads;
    unsigned long long frames;
    char last[128];
    char problems[512];

    /* text and page */
    conc_pool* pool;
    text_system* text;
    text_layout tl;
    page* page;
    watch* watch;

    /* elements found by the bindings (re-found after each HTML reload) */
    dom_node *el_reloads, *el_frames, *el_last, *el_problems;

    plat_window* window;
    render* renderer;
    dl_list* list;
    float scale;
    int failed;
} app;

static void set_text(dom_node* el, const char* text)
{
    if (el != NULL)
        dom_set_text(el, text, strlen(text));
}

static void show_state(app* a)
{
    char buf[64];
    snprintf(buf, sizeof buf, "reloads: %u", a->reloads);
    set_text(a->el_reloads, buf);
    snprintf(buf, sizeof buf, "%llu", a->frames);
    set_text(a->el_frames, buf);
    set_text(a->el_last, a->last[0] ? a->last : "none yet");
    set_text(a->el_problems, a->problems);
}

/* Bindings: remember the element and show the state in it. */
static void bind_reloads(page* p, dom_node* el, void* ud)
{
    (void)p;
    ((app*)ud)->el_reloads = el;
    show_state(ud);
}
static void bind_frames(page* p, dom_node* el, void* ud)
{
    (void)p;
    ((app*)ud)->el_frames = el;
    show_state(ud);
}
static void bind_last(page* p, dom_node* el, void* ud)
{
    (void)p;
    ((app*)ud)->el_last = el;
    show_state(ud);
}
static void bind_problems(page* p, dom_node* el, void* ud)
{
    (void)p;
    ((app*)ud)->el_problems = el;
    show_state(ud);
}

/* The old document is gone: forget its elements; bindings find the new. */
static void on_reload(page* p, void* ud)
{
    (void)p;
    app* a = ud;
    a->el_reloads = a->el_frames = a->el_last = a->el_problems = NULL;
}

static void on_log(const char* file, unsigned line, unsigned col, const char* msg, void* ud)
{
    app* a = ud;
    fprintf(stderr, "%s:%u:%u: %s\n", file, line, col, msg);
    size_t used = strlen(a->problems);
    if (used + 1 < sizeof a->problems)
        snprintf(a->problems + used, sizeof a->problems - used, "%s%s:%u: %s", used ? " | " : "", file, line, msg);
}

static void wake_window(void* ud) { plat_wake(ud); }

static int app_open(app* a, const char* html, watch_notify_fn notify, void* notify_ud)
{
    text_options to = { 0 };
    if (conc_pool_create(0, &a->pool) != CONC_OK)
        return 0;
    to.use_system_fonts = 1;
    to.pool = a->pool;
    if (text_create(&to, &a->text) != TEXT_OK)
        return 0;
    text_layout_init(&a->tl, a->text);
    layout_text_measurer m;
    text_layout_measurer(&a->tl, &m);
    page_options po = { 0 };
    po.log = on_log;
    po.log_userdata = a;
    po.measurer = &m;
    po.on_reload = on_reload;
    po.reload_userdata = a;
    page_status ps = page_open(html, &po, &a->page);
    if (ps != PAGE_OK) {
        fprintf(stderr, "hot_reload: %s: %s\n", html, page_status_str(ps));
        return 0;
    }
    if (dl_create(&a->list) != DL_OK || page_bind(a->page, "#reloads", bind_reloads, a) != PAGE_OK
        || page_bind(a->page, "#frames", bind_frames, a) != PAGE_OK
        || page_bind(a->page, "#last", bind_last, a) != PAGE_OK
        || page_bind(a->page, "#problems", bind_problems, a) != PAGE_OK)
        return 0;
    watch_status ws = watch_create(page_folder(a->page), DEBOUNCE_MS, notify, notify_ud, &a->watch);
    if (ws != WATCH_OK) {
        fprintf(stderr, "hot_reload: watching %s: %s\n", page_folder(a->page), watch_status_str(ws));
        return 0;
    }
    return 1;
}

static void app_close(app* a)
{
    watch_destroy(a->watch); /* first: it may call plat_wake */
    dl_destroy(a->list);
    page_close(a->page);
    text_destroy(a->text);
    conc_pool_destroy(a->pool);
}

/* Applies the changed files; returns 1 if anything was reloaded. */
static int apply_changes(app* a)
{
    const char* const* paths;
    size_t n = watch_take(a->watch, &paths);
    if (n == 0)
        return 0;
    double t0 = now_ms();
    a->problems[0] = '\0'; /* refilled by the reload's own messages */
    unsigned done = 0;
    for (size_t i = 0; i < n; ++i)
        done |= page_file_changed(a->page, paths[i]);
    if (done == 0)
        return 0;
    ++a->reloads;
    snprintf(a->last, sizeof a->last, "%s in %.1f ms", done & PAGE_RELOAD_HTML ? "HTML" : "CSS", now_ms() - t0);
    show_state(a);
    return 1;
}

/* Lays out, paints and renders one frame at w x h physical px. */
static render_status frame(app* a, int32_t pw, int32_t ph)
{
    float w = (float)pw / a->scale, h = (float)ph / a->scale;
    ++a->frames;
    show_state(a);
    if (page_update(a->page, w, h, NULL) != PAGE_OK)
        return RENDER_ERR_VULKAN;
    a->tl.scale = a->scale;
    text_layout_prepare(&a->tl, page_layout(a->page));
    dl_reset(a->list);
    layout_paint(page_layout(a->page), a->list, 0, a->scale, text_layout_paint, &a->tl);
    const uint8_t* px;
    uint32_t aw, ah, y0, y1;
    if (text_atlas_dirty(a->text, &px, &aw, &ah, &y0, &y1)) {
        render_status st = render_update_atlas(a->renderer, px, aw, ah, y0, y1);
        if (st != RENDER_OK)
            return st;
        text_atlas_mark_clean(a->text);
    }
    render_status st = render_begin_frame(a->renderer, k_clear);
    if (st != RENDER_OK)
        return st;
    st = render_submit(a->renderer, a->list);
    render_status end = render_end_frame(a->renderer);
    return st != RENDER_OK ? st : end;
}

/* --- window ------------------------------------------------------------- */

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
    render_status st = frame(a, pw, ph);
    if (st != RENDER_OK && st != RENDER_SKIP) {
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

static int run_window(const char* html)
{
    static app a; /* large; and the watcher thread may use it until closed */
    memset(&a, 0, sizeof a);
    plat_enable_dpi_awareness();
    plat_window_desc wd = { 0 };
    wd.title = "hot_reload \xE2\x80\x94 edit app.css or index.html and save";
    wd.width = 1000;
    wd.height = 640;
    wd.visible = 1;
    wd.resizable = 1;
    wd.on_refresh = on_refresh;
    wd.userdata = &a;
    if (plat_window_create(&wd, &a.window) != PLAT_OK)
        return 1;
    if (!app_open(&a, html, wake_window, a.window)) {
        a.failed = 1;
        goto out;
    }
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
    if (render_create(&rd, &a.renderer) != RENDER_OK) {
        a.failed = 1;
        goto out;
    }
    printf("watching %s (save a file there to reload)\n", page_folder(a.page));
    while (!plat_should_close(a.window)) {
        plat_event ev;
        plat_wait_events(a.window);
        while (plat_next_event(a.window, &ev)) {
            if (ev.type == PLAT_EV_RESIZE || ev.type == PLAT_EV_DPI)
                render_notify_resize(a.renderer);
            else if (ev.type == PLAT_EV_WAKE && apply_changes(&a))
                printf("reloaded: %s\n", a.last);
        }
        if (plat_window_get_state(a.window) != PLAT_WINDOW_MINIMIZED)
            draw(&a);
    }
    render_stats s;
    render_get_stats(a.renderer, &s);
    printf("frames: %llu, reloads: %u, validation errors: %u, warnings: %u\n", (unsigned long long)s.frames_presented,
        a.reloads, s.validation_errors, s.validation_warnings);
out:
    watch_destroy(a.watch);
    a.watch = NULL;
    render_destroy(a.renderer);
    app_close(&a);
    plat_window_destroy(a.window);
    return a.failed ? 1 : 0;
}

/* --- self test ---------------------------------------------------------- */

static volatile long g_changed; /* set by the watcher */
static void signal_changed(void* ud)
{
    (void)ud;
    os_atomic_swap(&g_changed, 1);
}

static int wait_changed(unsigned ms)
{
    uint64_t end = os_ticks_ms() + ms;
    while (!os_atomic_swap(&g_changed, 0)) {
        if (os_ticks_ms() >= end)
            return 0;
        os_sleep_ms(1);
    }
    return 1;
}

static int copy_file(const char* from_dir, const char* to_dir, const char* name)
{
    char path[OS_PATH_MAX], buf[8192];
    snprintf(path, sizeof path, "%s/%s", from_dir, name);
    FILE* in = fopen(path, "rb");
    if (in == NULL)
        return 0;
    size_t n = fread(buf, 1, sizeof buf, in);
    int ok = feof(in) != 0; /* the example's files are small */
    fclose(in);
    snprintf(path, sizeof path, "%s/%s", to_dir, name);
    FILE* out = fopen(path, "wb");
    if (out == NULL)
        return 0;
    ok = fwrite(buf, 1, n, out) == n && ok;
    return fclose(out) == 0 && ok;
}

static void save(const char* dir, const char* name, const char* text)
{
    char path[OS_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE* f = fopen(path, "wb");
    if (f != NULL) {
        fputs(text, f);
        fclose(f);
    }
}

/* The colour of the header's pixel, to see a restyle on screen. */
static void probe(app* a, uint8_t* px, int w, int x, int y, uint8_t rgb[3])
{
    (void)a;
    memcpy(rgb, &px[((size_t)y * (size_t)w + (size_t)x) * 4], 3);
}

static int selftest(void)
{
    enum { W = 900, H = 560 };
    char dir[OS_PATH_MAX], html[OS_PATH_MAX];
    if (!os_make_temp_dir("hot_reload_selftest", dir, sizeof dir)) {
        fprintf(stderr, "selftest: no temporary folder\n");
        return 1;
    }
    if (!copy_file(".", dir, "index.html") || !copy_file(".", dir, "app.css")) {
        fprintf(stderr, "selftest: run it from examples/hot_reload\n");
        os_remove_tree(dir);
        return 1;
    }
    snprintf(html, sizeof html, "%s/index.html", dir);

    static app a;
    memset(&a, 0, sizeof a);
    a.scale = 1;
    int ok = 1;
    uint8_t* px = malloc((size_t)W * H * 4);
    render_desc rd = { 0 };
    rd.headless_width = W;
    rd.headless_height = H;
#ifndef NDEBUG
    rd.enable_validation = 1;
#endif
    rd.log = on_render_log;
    rd.log_userdata = &a;
    if (px == NULL || !app_open(&a, html, signal_changed, NULL) || render_create(&rd, &a.renderer) != RENDER_OK
        || frame(&a, W, H) != RENDER_OK) {
        fprintf(stderr, "selftest: setup failed\n");
        ok = 0;
        goto out;
    }

    static const char* const colors[] = { "#cc2929", "#1f9d55", "#7a3fd1", "#d97706", "#0e7490" };
    static const uint8_t rgb[][3] = { { 0xcc, 0x29, 0x29 }, { 0x1f, 0x9d, 0x55 }, { 0x7a, 0x3f, 0xd1 },
        { 0xd9, 0x77, 0x06 }, { 0x0e, 0x74, 0x90 } };
    size_t css_len = 0;
    char css[4096];
    {
        FILE* f = fopen("app.css", "rb");
        css_len = f ? fread(css, 1, sizeof css - 1, f) : 0;
        if (f)
            fclose(f);
        css[css_len] = '\0';
    }
    double worst = 0, total = 0;
    for (int i = 0; i < 5 && ok; ++i) {
        char edited[4200];
        snprintf(edited, sizeof edited, "%s\nheader { background: %s }\n", css, colors[i]);
        os_atomic_swap(&g_changed, 0);
        double t0 = now_ms();
        save(dir, "app.css", edited);
        if (!wait_changed(2000)) {
            fprintf(stderr, "selftest: the save was not noticed\n");
            ok = 0;
            break;
        }
        double t1 = now_ms();
        apply_changes(&a);
        if (frame(&a, W, H) != RENDER_OK || render_read_pixels(a.renderer, px, (size_t)W * H * 4) != RENDER_OK) {
            ok = 0;
            break;
        }
        double t2 = now_ms();
        uint8_t got[3];
        probe(&a, px, W, W - 5, 5, got);
        int right = memcmp(got, rgb[i], 3) == 0;
        printf("css save %d: noticed after %5.1f ms (debounce %d), on screen "
               "after %5.1f ms total%s\n",
            i + 1, t1 - t0, DEBOUNCE_MS, t2 - t0, right ? "" : "  <- wrong header colour");
        ok = ok && right;
        worst = t2 - t0 > worst ? t2 - t0 : worst;
        total += t2 - t0;
    }

    /* a CSS error: reported in the page, the rest still applies */
    if (ok) {
        os_atomic_swap(&g_changed, 0);
        char broken[4200];
        snprintf(broken, sizeof broken, "%s\nheader { background: #123456; color: }\n", css);
        save(dir, "app.css", broken);
        wait_changed(2000);
        apply_changes(&a);
        frame(&a, W, H);
        render_read_pixels(a.renderer, px, (size_t)W * H * 4);
        uint8_t got[3];
        probe(&a, px, W, W - 5, 5, got);
        int applied = got[0] == 0x12 && got[1] == 0x34 && got[2] == 0x56;
        printf("css error: %s; reported: \"%s\"\n", applied ? "valid rules still applied" : "NOT applied", a.problems);
        ok = ok && applied && a.problems[0] != '\0';
    }

    /* an HTML edit keeps the state shown by the bindings */
    if (ok) {
        unsigned reloads = a.reloads;
        os_atomic_swap(&g_changed, 0);
        save(dir, "index.html",
            "<link rel=stylesheet href=app.css><header><h1>Edited</h1>"
            "<span class=badge id=reloads></span></header>"
            "<p>Frames: <b id=frames></b></p>");
        double t0 = now_ms();
        wait_changed(2000);
        apply_changes(&a);
        frame(&a, W, H);
        double t1 = now_ms();
        char* text = NULL;
        size_t len = 0;
        dom_node* badge = dom_get_by_id(page_document(a.page), "reloads");
        if (badge != NULL)
            dom_text_content(badge, &text, &len);
        char want[32];
        snprintf(want, sizeof want, "reloads: %u", reloads + 1);
        int kept = text != NULL && strcmp(text, want) == 0;
        printf("html save: on screen after %.1f ms; state kept: \"%s\"\n", t1 - t0, text ? text : "(none)");
        dom_free(text);
        ok = ok && kept;
    }

    printf("css saves: average %.1f ms, worst %.1f ms (limit 100 ms)\n", total / 5, worst);
    ok = ok && worst < 100 && !a.failed;
out:
    watch_destroy(a.watch);
    a.watch = NULL;
    render_destroy(a.renderer);
    app_close(&a);
    free(px);
    os_remove_tree(dir);
    printf("selftest: %s\n", ok ? "passed" : "FAILED");
    return ok ? 0 : 1;
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    text_global_init();
    if (argc >= 2 && strcmp(argv[1], "--selftest") == 0)
        return selftest();
    int rc = run_window(argc >= 2 ? argv[1] : "index.html");
    fflush(stdout);
    return rc;
}
