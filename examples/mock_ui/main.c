/*
 * mock_ui - milestone 2: a hard-coded application UI drawn from a display
 * list (toolbar, sidebar, buttons, cards, a clipped scrolling list).
 *
 * The list is rebuilt every frame, as layout will do later. The title shows
 * the frame rate and the CPU time spent building and encoding the list.
 *
 *   mock_ui                         open the window
 *   mock_ui --screenshot out.ppm    render once, headless, to a PPM image
 */
#include "display_list.h"
#include "plat.h"
#include "render.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WIDTH 1100
#define HEIGHT 700

static double now_seconds(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* --- the mock UI -------------------------------------------------------- */

static const dl_color bg_toolbar = { 32, 34, 40, 255 };
static const dl_color bg_sidebar = { 245, 246, 248, 255 };
static const dl_color line = { 222, 225, 230, 255 };
static const dl_color accent = { 37, 99, 235, 255 };
static const dl_color accent_soft = { 219, 234, 254, 255 };
static const dl_color card = { 255, 255, 255, 255 };
static const dl_color muted = { 203, 207, 214, 255 };
static const dl_color dark_text = { 60, 64, 72, 255 };

/* Text does not exist yet (milestone 6): grey bars stand in for it. */
static void text_bar(dl_list* l, float x, float y, float w, dl_color c)
{
    dl_fill_rounded_rect(l, dl_make_rect(x, y, w, 8), dl_uniform_radii(4), c);
}

static void button(dl_list* l, float x, float y, float w, int primary, int hovered)
{
    dl_rect r = dl_make_rect(x, y, w, 32);
    if (primary) {
        dl_color c = hovered ? dl_rgba(29, 78, 216, 255) : accent;
        dl_fill_rounded_rect(l, r, dl_uniform_radii(6), c);
        text_bar(l, x + 16, y + 12, w - 32, dl_rgba(255, 255, 255, 220));
    } else {
        dl_fill_rounded_rect(l, r, dl_uniform_radii(6), card);
        dl_border(l, r, dl_uniform_edges(1), dl_uniform_radii(6), muted);
        text_bar(l, x + 16, y + 12, w - 32, dark_text);
    }
}

static void build_ui(dl_list* l, float w, float h, double t)
{
    const float toolbar_h = 52, sidebar_w = 230;
    dl_reset(l);

    /* toolbar */
    dl_fill_rect(l, dl_make_rect(0, 0, w, toolbar_h), bg_toolbar);
    dl_fill_rounded_rect(l, dl_make_rect(16, 14, 24, 24), dl_uniform_radii(6), accent);
    text_bar(l, 52, 22, 90, dl_rgba(230, 232, 236, 255));
    for (int i = 0; i < 3; ++i)
        dl_fill_rounded_rect(
            l, dl_make_rect(w - 52 - 44.0f * (float)i, 12, 28, 28), dl_uniform_radii(14), dl_rgba(70, 74, 84, 255));

    /* sidebar */
    dl_fill_rect(l, dl_make_rect(0, toolbar_h, sidebar_w, h - toolbar_h), bg_sidebar);
    dl_fill_rect(l, dl_make_rect(sidebar_w - 1, toolbar_h, 1, h - toolbar_h), line);
    int selected = (int)(t * 0.8) % 7;
    for (int i = 0; i < 7; ++i) {
        float y = toolbar_h + 16 + 40.0f * (float)i;
        if (i == selected)
            dl_fill_rounded_rect(l, dl_make_rect(10, y, sidebar_w - 20, 32), dl_uniform_radii(6), accent_soft);
        dl_fill_rounded_rect(l, dl_make_rect(22, y + 9, 14, 14), dl_uniform_radii(3), i == selected ? accent : muted);
        text_bar(l, 46, y + 12, 80 + 10.0f * (float)(i % 3), i == selected ? accent : dark_text);
    }

    /* content: action row */
    float cx = sidebar_w + 24, cy = toolbar_h + 24, cw = w - cx - 24;
    text_bar(l, cx, cy + 4, 180, dark_text);
    int hovered = (int)(t * 1.5) % 2;
    button(l, cx + cw - 120, cy - 6, 120, 1, hovered);
    button(l, cx + cw - 248, cy - 6, 116, 0, 0);

    /* three summary cards */
    float card_w = (cw - 32) / 3, card_y = cy + 44;
    for (int i = 0; i < 3; ++i) {
        float x = cx + (card_w + 16) * (float)i;
        dl_rect r = dl_make_rect(x, card_y, card_w, 96);
        dl_fill_rounded_rect(l, r, dl_uniform_radii(10), card);
        dl_border(l, r, dl_uniform_edges(1), dl_uniform_radii(10), line);
        text_bar(l, x + 16, card_y + 20, 70, muted);
        float bar = (float)(0.35 + 0.3 * sin(t * 1.3 + i));
        dl_fill_rounded_rect(
            l, dl_make_rect(x + 16, card_y + 56, card_w - 32, 10), dl_uniform_radii(5), dl_rgba(238, 240, 243, 255));
        dl_fill_rounded_rect(
            l, dl_make_rect(x + 16, card_y + 56, (card_w - 32) * bar, 10), dl_uniform_radii(5), accent);
    }

    /* a scrolling list inside a rounded clip */
    float list_y = card_y + 96 + 24, list_h = h - list_y - 24;
    if (list_h < 40)
        return;
    dl_rect panel = dl_make_rect(cx, list_y, cw, list_h);
    dl_fill_rounded_rect(l, panel, dl_uniform_radii(12), card);
    dl_push_clip(l, panel, dl_uniform_radii(12));
    float scroll = (float)fmod(t * 40.0, 48.0 * 40);
    for (int i = 0; i < 40; ++i) {
        float y = list_y + 48.0f * (float)i - scroll;
        if (y + 48 < list_y || y > list_y + list_h)
            continue; /* cheap CPU culling; the encoder would drop them anyway */
        if (i % 2)
            dl_fill_rect(l, dl_make_rect(cx, y, cw, 48), dl_rgba(250, 250, 251, 255));
        dl_fill_rounded_rect(l, dl_make_rect(cx + 16, y + 12, 24, 24), dl_uniform_radii(12),
            dl_rgba((uint8_t)(60 + i * 4), 130, (uint8_t)(200 - i * 3), 255));
        text_bar(l, cx + 52, y + 20, 140 + 7.0f * (float)(i % 9), dark_text);
        dl_border(l, dl_make_rect(cx + cw - 96, y + 12, 72, 24), dl_uniform_edges(1), dl_uniform_radii(12), muted);
        dl_fill_rect(l, dl_make_rect(cx, y + 47, cw, 1), line);
    }
    dl_pop_clip(l);
    dl_border(l, panel, dl_uniform_edges(1), dl_uniform_radii(12), line);
}

static const render_color clear = { 0.98f, 0.98f, 0.99f, 1.0f };

/* --- headless screenshot ------------------------------------------------ */

static int screenshot(const char* path)
{
    render_desc rd = { 0 };
    render* r = NULL;
    dl_list* l = NULL;
    uint8_t* px = malloc((size_t)WIDTH * HEIGHT * 4);
    int ok = 0;
    rd.headless_width = WIDTH;
    rd.headless_height = HEIGHT;
#ifndef NDEBUG
    rd.enable_validation = 1;
#endif
    if (px != NULL && render_create(&rd, &r) == RENDER_OK && dl_create(&l) == DL_OK) {
        build_ui(l, WIDTH, HEIGHT, 1.0);
        if (render_begin_frame(r, clear) == RENDER_OK && render_submit(r, l) == RENDER_OK
            && render_end_frame(r) == RENDER_OK && render_read_pixels(r, px, (size_t)WIDTH * HEIGHT * 4) == RENDER_OK) {
            FILE* f = fopen(path, "wb");
            if (f != NULL) {
                ok = fprintf(f, "P6\n%d %d\n255\n", WIDTH, HEIGHT) > 0;
                for (size_t i = 0; ok && i < (size_t)WIDTH * HEIGHT; ++i)
                    ok = fwrite(&px[i * 4], 1, 3, f) == 3;
                ok = (fclose(f) == 0) && ok;
            }
        }
    }
    dl_destroy(l);
    render_destroy(r);
    free(px);
    fprintf(ok ? stdout : stderr, ok ? "wrote %s\n" : "screenshot failed: %s\n", path);
    return ok ? 0 : 1;
}

/* --- window ------------------------------------------------------------- */

typedef struct app {
    plat_window* window;
    render* renderer;
    dl_list* list;
    double start;
    double cpu_ms; /* smoothed build + submit time */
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

static void on_log(void* ud, render_log_level level, const char* msg)
{
    app* a = ud;
    if (level == RENDER_LOG_INFO) {
        printf("%s\n", msg);
        return;
    }
    a->failed = 1;
    fprintf(stderr, "[vulkan %s] %s\n", level == RENDER_LOG_ERROR ? "error" : "warning", msg);
}

static void draw(app* a)
{
    render_status st = render_begin_frame(a->renderer, clear);
    if (st == RENDER_SKIP)
        return;
    if (st == RENDER_OK) {
        render_stats s;
        render_get_stats(a->renderer, &s);
        double t0 = now_seconds();
        build_ui(a->list, (float)s.width, (float)s.height, t0 - a->start);
        st = render_submit(a->renderer, a->list);
        a->cpu_ms = a->cpu_ms * 0.95 + (now_seconds() - t0) * 1000.0 * 0.05;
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

int main(int argc, char** argv)
{
    if (argc == 3 && strcmp(argv[1], "--screenshot") == 0)
        return screenshot(argv[2]);

    app a = { 0 };
    a.start = now_seconds();
    plat_enable_dpi_awareness();
    if (dl_create(&a.list) != DL_OK)
        return 1;

    plat_window_desc wd = { 0 };
    wd.title = "mock_ui";
    wd.width = WIDTH;
    wd.height = HEIGHT;
    wd.visible = 1;
    wd.resizable = 1;
    wd.on_refresh = on_refresh;
    wd.userdata = &a;
    if (plat_window_create(&wd, &a.window) != PLAT_OK) {
        dl_destroy(a.list);
        return 1;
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
    rd.log = on_log;
    rd.log_userdata = &a;
    render_status st = render_create(&rd, &a.renderer);
    if (st != RENDER_OK) {
        fprintf(stderr, "render_create: %s\n", render_status_str(st));
        plat_window_destroy(a.window);
        dl_destroy(a.list);
        return 1;
    }

    double last_title = a.start;
    uint64_t last_frames = 0;
    while (!plat_should_close(a.window)) {
        plat_event ev;
        plat_poll_events(a.window);
        while (plat_next_event(a.window, &ev))
            if (ev.type == PLAT_EV_RESIZE)
                render_notify_resize(a.renderer);
        if (plat_window_get_state(a.window) == PLAT_WINDOW_MINIMIZED) {
            plat_wait_events(a.window);
            continue;
        }
        draw(&a);

        double t = now_seconds();
        if (t - last_title >= 0.5) {
            render_stats s;
            char title[256];
            render_get_stats(a.renderer, &s);
            snprintf(title, sizeof title,
                "mock_ui \xE2\x80\x94 %.0f fps \xE2\x80\x94 %llu boxes \xE2\x80"
                "\x94 %.3f ms CPU/frame",
                (double)(s.frames_presented - last_frames) / (t - last_title), (unsigned long long)s.instances_drawn,
                a.cpu_ms);
            plat_window_set_title(a.window, title);
            last_frames = s.frames_presented;
            last_title = t;
        }
    }

    render_stats s;
    render_get_stats(a.renderer, &s);
    printf("frames presented: %llu, boxes in last frame: %llu, CPU per frame: "
           "%.3f ms, validation errors: %u, warnings: %u\n",
        (unsigned long long)s.frames_presented, (unsigned long long)s.instances_drawn, a.cpu_ms, s.validation_errors,
        s.validation_warnings);
    fflush(stdout);

    render_destroy(a.renderer);
    plat_window_destroy(a.window);
    dl_destroy(a.list);
    return a.failed ? 1 : 0;
}
