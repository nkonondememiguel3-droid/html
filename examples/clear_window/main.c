/*
 * clear_window - milestone 1: a Win32 window that Vulkan clears every frame.
 *
 * Resize it (the colour keeps updating while you drag the border), minimize
 * and restore it, then close it. Validation layers are on in debug builds;
 * any validation message is printed and makes the program exit with 1.
 */
#include "plat.h"
#include "render.h"

#include <math.h>
#include <stdio.h>
#include <time.h>

typedef struct app {
    plat_window* window;
    render* renderer;
    double start;
    int failed;
} app;

static double now_seconds(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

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
    double t = now_seconds() - a->start;
    render_color c = {
        (float)(0.5 + 0.5 * sin(t * 0.7)),
        (float)(0.5 + 0.5 * sin(t * 0.9 + 2.0)),
        (float)(0.5 + 0.5 * sin(t * 1.1 + 4.0)),
        1.0f,
    };
    render_status st = render_begin_frame(a->renderer, c);
    if (st == RENDER_SKIP)
        return;
    if (st == RENDER_OK)
        st = render_end_frame(a->renderer);
    if (st != RENDER_OK) {
        fprintf(stderr, "render: %s\n", render_status_str(st));
        a->failed = 1;
        plat_request_close(a->window);
    }
}

/* Called while the user drags the window border. */
static void on_refresh(plat_window* w, void* ud)
{
    (void)w;
    draw(ud);
}

int main(void)
{
    app a = { 0 };
    a.start = now_seconds();
    plat_enable_dpi_awareness();

    plat_window_desc wd = { 0 };
    wd.title = "clear_window \xE2\x80\x94 Vulkan";
    wd.width = 960;
    wd.height = 600;
    wd.visible = 1;
    wd.resizable = 1;
    wd.on_refresh = on_refresh;
    wd.userdata = &a;
    if (plat_window_create(&wd, &a.window) != PLAT_OK) {
        fprintf(stderr, "could not create the window\n");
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
        return 1;
    }

    double last_title = a.start;
    uint64_t last_frames = 0;
    while (!plat_should_close(a.window)) {
        plat_event ev;
        plat_poll_events(a.window);
        while (plat_next_event(a.window, &ev)) {
            if (ev.type == PLAT_EV_RESIZE)
                render_notify_resize(a.renderer);
        }
        if (plat_window_get_state(a.window) == PLAT_WINDOW_MINIMIZED) {
            plat_wait_events(a.window); /* no busy loop while minimized */
            continue;
        }
        draw(&a);

        double t = now_seconds();
        if (t - last_title >= 0.5) {
            render_stats s;
            char title[256];
            render_get_stats(a.renderer, &s);
            snprintf(title, sizeof title,
                "clear_window \xE2\x80\x94 %s \xE2\x80\x94 %ux%u \xE2\x80\x94 "
                "%.0f fps",
                s.device_name, s.width, s.height, (double)(s.frames_presented - last_frames) / (t - last_title));
            plat_window_set_title(a.window, title);
            last_frames = s.frames_presented;
            last_title = t;
        }
    }

    render_stats s;
    render_get_stats(a.renderer, &s);
    printf("frames presented: %llu, swapchain recreations: %llu, validation "
           "errors: %u, warnings: %u\n",
        (unsigned long long)s.frames_presented, (unsigned long long)s.swapchain_recreations, s.validation_errors,
        s.validation_warnings);
    fflush(stdout);

    render_destroy(a.renderer);
    plat_window_destroy(a.window);
    return a.failed ? 1 : 0;
}
