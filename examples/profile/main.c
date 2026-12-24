/*
 * profile - module 9 example: images and forms.
 *
 * A profile editor. The avatars are PNG files shown with <img> (scaled,
 * cut round by border-radius); clicking one picks it. The form has text
 * fields, a password, a textarea, a checkbox and two radio buttons; Save
 * (or Enter in a field) submits it, and the C code checks the values and
 * shows them on the card. What you type is kept in C, so it survives a
 * reload of index.html; saving an avatar PNG reloads that image.
 *
 *   profile                        open the window
 *   profile --selftest             drive it headless with injected input
 *   profile --screenshot out.ppm   the self-test's last frame, as an image
 */
#include "dom.h"
#include "layout.h"
#include "page.h"
#include "text.h"
#include "ui_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct profile {
    ui_app* app;
    char avatar[32];
    char name[128], email[128], password[128], bio[1024];
    int news, dark;
    /* what the card shows: the last saved values */
    char shown_name[128], shown_email[128], shown_bio[1024];
    int shown_news;
    char status[200];
    const char* status_class; /* "", "ok", "error" */
} profile;

static ui* ui_of(profile* p) { return ui_app_ui(p->app); }
static dom_document* doc_of(profile* p) { return ui_document(ui_of(p)); }
static dom_node* by_id(profile* p, const char* id) { return dom_get_by_id(doc_of(p), id); }

static void set_text(profile* p, const char* id, const char* text)
{
    dom_node* n = by_id(p, id);
    if (n != NULL)
        dom_set_text(n, text, strlen(text));
}

static void copy(char* dst, size_t size, const char* src) { snprintf(dst, size, "%s", src ? src : ""); }

/* --- the view ------------------------------------------------------------ */

static void show_status(profile* p, const char* cls, const char* msg)
{
    copy(p->status, sizeof p->status, msg);
    p->status_class = cls;
    dom_node* s = by_id(p, "status");
    if (s == NULL)
        return;
    dom_set_text(s, p->status, strlen(p->status));
    dom_remove_class(s, "ok");
    dom_remove_class(s, "error");
    if (cls[0])
        dom_add_class(s, cls);
}

static void show_count(profile* p)
{
    size_t chars = 0;
    for (const char* c = p->bio; *c; ++c)
        chars += ((unsigned char)*c & 0xC0) != 0x80;
    char buf[48];
    snprintf(buf, sizeof buf, "%zu character%s", chars, chars == 1 ? "" : "s");
    set_text(p, "count", buf);
}

static void show_theme(profile* p)
{
    dom_node* html = dom_html(doc_of(p));
    if (html == NULL)
        return;
    if (p->dark)
        dom_add_class(html, "dark");
    else
        dom_remove_class(html, "dark");
}

static void show_card(profile* p)
{
    char src[64];
    snprintf(src, sizeof src, "avatars/%s.png", p->avatar);
    dom_node* img = by_id(p, "avatar");
    if (img != NULL)
        dom_set_attr(img, "src", src);
    set_text(p, "shown-name", p->shown_name[0] ? p->shown_name : "(no name)");
    set_text(p, "shown-email", p->shown_email);
    set_text(p, "shown-bio", p->shown_bio);
    set_text(p, "shown-news", p->shown_news ? "Gets the newsletter" : "No newsletter");
}

static void show_gallery(profile* p)
{
    dom_node* picks[16];
    size_t n = dom_get_by_class(doc_of(p), "pick", picks, 16);
    for (size_t i = 0; i < n && i < 16; ++i) {
        size_t len = 0;
        const char* name = dom_attr(picks[i], "data-name", &len);
        int chosen = name != NULL && len == strlen(p->avatar) && memcmp(name, p->avatar, len) == 0;
        if (chosen)
            dom_add_class(picks[i], "chosen");
        else
            dom_remove_class(picks[i], "chosen");
    }
}

/* Bindings: at start and after each reload of index.html. */
static void bind_form(page* pg, dom_node* el, void* ud)
{
    (void)pg;
    (void)el;
    profile* p = ud;
    ui* u = ui_of(p);
    ui_set_value(u, by_id(p, "name"), p->name);
    ui_set_value(u, by_id(p, "email"), p->email);
    ui_set_value(u, by_id(p, "password"), p->password);
    ui_set_value(u, by_id(p, "bio"), p->bio);
    ui_set_checked(u, by_id(p, "news"), p->news);
    ui_set_checked(u, by_id(p, p->dark ? "dark" : "light"), 1);
    show_count(p);
    show_theme(p);
    show_gallery(p);
    show_card(p);
}

static void bind_status(page* pg, dom_node* el, void* ud)
{
    (void)pg;
    (void)el;
    profile* p = ud;
    show_status(p, p->status_class, p->status);
}

/* --- handlers ------------------------------------------------------------ */

static void on_pick(ui* u, ui_event* ev, void* ud)
{
    (void)u;
    profile* p = ud;
    size_t len = 0;
    const char* name = dom_attr(ev->current, "data-name", &len);
    if (name == NULL || len >= sizeof p->avatar)
        return;
    memcpy(p->avatar, name, len);
    p->avatar[len] = '\0';
    show_gallery(p);
    show_card(p);
    char msg[64];
    snprintf(msg, sizeof msg, "Avatar: %s", p->avatar);
    show_status(p, "", msg);
}

/* Typing: the model follows every field. */
static void on_input(ui* u, ui_event* ev, void* ud)
{
    profile* p = ud;
    dom_node* t = ev->target;
    const char* v = t ? ui_value(u, t) : NULL;
    if (v == NULL)
        return;
    if (t == by_id(p, "name"))
        copy(p->name, sizeof p->name, v);
    else if (t == by_id(p, "email"))
        copy(p->email, sizeof p->email, v);
    else if (t == by_id(p, "password"))
        copy(p->password, sizeof p->password, v);
    else if (t == by_id(p, "bio")) {
        copy(p->bio, sizeof p->bio, v);
        show_count(p);
    }
}

static void on_change(ui* u, ui_event* ev, void* ud)
{
    profile* p = ud;
    dom_node* t = ev->target;
    if (t == by_id(p, "news")) {
        p->news = ui_checked(u, t);
        show_status(p, "", p->news ? "Newsletter: yes" : "Newsletter: no");
    } else if (t == by_id(p, "light") || t == by_id(p, "dark")) {
        p->dark = ui_checked(u, by_id(p, "dark"));
        show_theme(p);
    }
}

static int valid_email(const char* s)
{
    const char* at = strchr(s, '@');
    return at != NULL && at != s && strchr(at, '.') != NULL && at[strlen(at) - 1] != '.';
}

static void on_submit(ui* u, ui_event* ev, void* ud)
{
    (void)ev;
    profile* p = ud;
    const char *problem = NULL, *field = NULL;
    if (p->name[0] == '\0') {
        problem = "Please enter your name.";
        field = "name";
    } else if (!valid_email(p->email)) {
        problem = "That email address does not look right.";
        field = "email";
    } else if (strlen(p->password) < 6) {
        problem = "The password needs at least 6 characters.";
        field = "password";
    }
    if (problem != NULL) {
        show_status(p, "error", problem);
        ui_focus(u, by_id(p, field));
        return;
    }
    copy(p->shown_name, sizeof p->shown_name, p->name);
    copy(p->shown_email, sizeof p->shown_email, p->email);
    copy(p->shown_bio, sizeof p->shown_bio, p->bio);
    p->shown_news = p->news;
    show_card(p);
    char msg[200];
    snprintf(msg, sizeof msg, "Saved. Welcome, %s!", p->name);
    show_status(p, "ok", msg);
}

/* --- setup ----------------------------------------------------------------- */

static int open_app(profile* p, int headless, int w, int h)
{
    ui_app_options o = { 0 };
    o.html_path = "index.html";
    o.title = "profile \xE2\x80\x94 module 9: images and forms";
    o.width = w;
    o.height = h;
    o.headless = headless;
    o.hot_reload = !headless;
    ui_status st = ui_app_create(&o, &p->app);
    if (st != UI_OK) {
        fprintf(stderr, "profile: %s (run it from examples/profile)\n", ui_status_str(st));
        return 0;
    }
    copy(p->avatar, sizeof p->avatar, "sunrise");
    copy(p->name, sizeof p->name, "Ada Lovelace");
    copy(p->email, sizeof p->email, "ada@example.com");
    copy(p->bio, sizeof p->bio, "Writes the first program.");
    p->news = 1;
    copy(p->shown_name, sizeof p->shown_name, p->name);
    copy(p->shown_email, sizeof p->shown_email, p->email);
    copy(p->shown_bio, sizeof p->shown_bio, p->bio);
    p->shown_news = 1;
    copy(p->status, sizeof p->status, "Fill in the form and press Save.");
    p->status_class = "";
    ui* u = ui_of(p);
    page* pg = ui_page(u);
    return page_bind(pg, "#form", bind_form, p) == PAGE_OK && page_bind(pg, "#status", bind_status, p) == PAGE_OK
        && ui_on(u, ".pick", UI_EV_CLICK, on_pick, p) == UI_OK && ui_on(u, "#form", UI_EV_INPUT, on_input, p) == UI_OK
        && ui_on(u, "#form", UI_EV_CHANGE, on_change, p) == UI_OK
        && ui_on(u, "#form", UI_EV_SUBMIT, on_submit, p) == UI_OK;
}

/* --- self test ------------------------------------------------------------- */

enum { SW = 1000, SH = 700 };
static uint8_t g_px[SW * SH * 4];
static int g_fail;

#define CHECK(cond, what)                                                                                              \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "selftest: FAILED: %s\n", what);                                                           \
            g_fail = 1;                                                                                                \
        } else {                                                                                                       \
            printf("  ok  %s\n", what);                                                                                \
        }                                                                                                              \
    } while (0)

static void send(profile* p, plat_event_type type, float x, float y, int key, unsigned mods, uint32_t cp)
{
    plat_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.x = (int32_t)x;
    e.y = (int32_t)y;
    e.key = key;
    e.mods = mods;
    e.codepoint = cp;
    e.button = PLAT_BUTTON_LEFT;
    ui_app_inject(p->app, &e);
    ui_app_step(p->app, 0);
}

static int centre(profile* p, const char* id, float* x, float* y)
{
    layout_box_info bi;
    ui* u = ui_of(p);
    dom_node* el = by_id(p, id);
    if (el == NULL || !layout_box(page_layout(ui_page(u)), el, &bi))
        return 0;
    *x = bi.border_box.x + bi.border_box.w / 2;
    *y = bi.border_box.y + bi.border_box.h / 2 - ui_scroll_y(u);
    return 1;
}

static int click(profile* p, const char* id)
{
    float x, y;
    if (!centre(p, id, &x, &y))
        return 0;
    send(p, PLAT_EV_MOUSE_MOVE, x, y, 0, 0, 0);
    send(p, PLAT_EV_MOUSE_DOWN, x, y, 0, 0, 0);
    send(p, PLAT_EV_MOUSE_UP, x, y, 0, 0, 0);
    return 1;
}

static void key(profile* p, int k, unsigned mods)
{
    send(p, PLAT_EV_KEY_DOWN, 0, 0, k, mods, 0);
    send(p, PLAT_EV_KEY_UP, 0, 0, k, mods, 0);
}

static void type(profile* p, const char* s)
{
    for (; *s; ++s)
        send(p, PLAT_EV_TEXT, 0, 0, 0, 0, (unsigned char)*s);
}

static const char* value(profile* p, const char* id)
{
    const char* v = ui_value(ui_of(p), by_id(p, id));
    return v ? v : "";
}

static uint32_t pixel(int x, int y)
{
    const uint8_t* q = &g_px[((size_t)y * SW + (size_t)x) * 4];
    return (uint32_t)q[0] << 16 | (uint32_t)q[1] << 8 | q[2];
}

static int brightness(uint32_t c) { return (int)((c >> 16 & 0xFF) + (c >> 8 & 0xFF) + (c & 0xFF)) / 3; }

static int text_is(profile* p, const char* id, const char* want)
{
    char* t = NULL;
    size_t len = 0;
    dom_node* n = by_id(p, id);
    int same = n != NULL && dom_text_content(n, &t, &len) == DOM_OK && t && strcmp(t, want) == 0;
    dom_free(t);
    return same;
}

static int write_ppm(const char* path)
{
    FILE* f = fopen(path, "wb");
    if (f == NULL)
        return 0;
    int ok = fprintf(f, "P6\n%d %d\n255\n", SW, SH) > 0;
    for (size_t i = 0; ok && i < (size_t)SW * SH; ++i)
        ok = fwrite(&g_px[i * 4], 1, 3, f) == 3;
    return (fclose(f) == 0) && ok;
}

static int selftest(const char* screenshot)
{
    static profile p;
    memset(&p, 0, sizeof p);
    text_global_init();
    if (!open_app(&p, 1, SW, SH)) {
        ui_app_destroy(p.app);
        return 1;
    }
    ui_app_step(p.app, 0);
    ui* u = ui_of(&p);
    CHECK(strcmp(value(&p, "name"), "Ada Lovelace") == 0 && ui_checked(u, by_id(&p, "news"))
            && ui_checked(u, by_id(&p, "light")),
        "the form starts from the model");

    /* the avatar on the card is the sunrise PNG: warm, not white */
    float ax, ay;
    centre(&p, "avatar", &ax, &ay);
    ui_app_read_pixels(p.app, g_px, sizeof g_px);
    uint32_t c = pixel((int)ax, (int)ay - 30); /* above the sun */
    CHECK((c >> 16) > 200 && (c & 0xFF) < 200, "the avatar image is drawn");

    /* pick the night avatar */
    dom_node* picks[8];
    dom_get_by_class(doc_of(&p), "pick", picks, 8);
    dom_set_attr(picks[3], "id", "pick-night");
    click(&p, "pick-night");
    ui_app_read_pixels(p.app, g_px, sizeof g_px);
    c = pixel((int)ax, (int)ay - 30);
    CHECK(strcmp(p.avatar, "night") == 0 && dom_has_class(picks[3], "chosen") && brightness(c) < 110,
        "clicking an avatar picks it; the card shows it");

    /* the name: select all, type a new one */
    click(&p, "name");
    key(&p, 'A', PLAT_MOD_CTRL);
    type(&p, "Grace Hopper");
    CHECK(strcmp(value(&p, "name"), "Grace Hopper") == 0 && strcmp(p.name, "Grace Hopper") == 0,
        "typing replaces the selected name");

    /* Tab to the email field; a bad address is refused on Enter */
    key(&p, PLAT_KEY_TAB, 0);
    CHECK(ui_focused(u) == by_id(&p, "email"), "Tab moves to the email field");
    key(&p, 'A', PLAT_MOD_CTRL);
    type(&p, "grace-at-navy");
    key(&p, PLAT_KEY_ENTER, 0);
    CHECK(strstr(p.status, "email") != NULL && strcmp(p.status_class, "error") == 0,
        "Enter submits; a bad email is reported");

    key(&p, 'A', PLAT_MOD_CTRL);
    type(&p, "grace@navy.mil");
    click(&p, "password");
    type(&p, "abc");
    click(&p, "save");
    CHECK(strstr(p.status, "6 characters") != NULL && ui_focused(u) == by_id(&p, "password"),
        "a short password is refused and focused");
    type(&p, "defg");
    click(&p, "save");
    CHECK(strcmp(p.status_class, "ok") == 0 && text_is(&p, "shown-name", "Grace Hopper")
            && text_is(&p, "shown-email", "grace@navy.mil"),
        "Save checks the form and updates the card");

    click(&p, "bio");
    key(&p, PLAT_KEY_END, PLAT_MOD_CTRL);
    key(&p, PLAT_KEY_ENTER, 0);
    type(&p, "Found a moth in the relay.");
    CHECK(strstr(value(&p, "bio"), "program.\nFound a moth") != NULL && text_is(&p, "count", "52 characters"),
        "the textarea takes new lines; the counter follows");

    click(&p, "news"); /* the checkbox itself */
    CHECK(!p.news, "clicking the checkbox unticks it");
    dom_node* root = dom_root(doc_of(&p));
    for (dom_node* n = root; n != NULL; n = dom_next_in_tree(root, n)) {
        size_t len = 0;
        const char* f = dom_attr(n, "for", &len);
        if (f != NULL && len == 4 && memcmp(f, "dark", 4) == 0)
            dom_set_attr(n, "id", "dark-label");
    }
    click(&p, "dark-label");
    ui_app_read_pixels(p.app, g_px, sizeof g_px);
    CHECK(p.dark && ui_checked(u, by_id(&p, "dark")) && !ui_checked(u, by_id(&p, "light"))
            && brightness(pixel(SW - 5, SH - 5)) < 60,
        "the Dark label checks its radio; the page turns dark");

    key(&p, PLAT_KEY_TAB, PLAT_MOD_SHIFT); /* the Light radio */
    key(&p, PLAT_KEY_TAB, PLAT_MOD_SHIFT);
    CHECK(ui_focused(u) == by_id(&p, "news"), "Shift+Tab goes back");
    key(&p, PLAT_KEY_SPACE, 0);
    CHECK(p.news, "Space ticks the focused checkbox");

    /* a frame worth looking at: light theme, the bio focused */
    click(&p, "light");
    click(&p, "save");
    click(&p, "bio");
    ui_app_read_pixels(p.app, g_px, sizeof g_px);
    if (screenshot != NULL)
        CHECK(write_ppm(screenshot), "screenshot written");

    ui_app_stats s;
    ui_app_get_stats(p.app, &s);
    CHECK(s.validation_errors == 0, "no Vulkan validation errors");
    printf("frames drawn: %llu\n", (unsigned long long)s.frames);
    ui_app_destroy(p.app);
    printf(g_fail ? "selftest FAILED\n" : "selftest passed\n");
    return g_fail;
}

/* --- main -------------------------------------------------------------------- */

int main(int argc, char** argv)
{
    if (argc >= 2 && strcmp(argv[1], "--selftest") == 0)
        return selftest(NULL);
    if (argc >= 3 && strcmp(argv[1], "--screenshot") == 0)
        return selftest(argv[2]);
    static profile p;
    if (!open_app(&p, 0, 1000, 700)) {
        ui_app_destroy(p.app);
        return 1;
    }
    printf("profile: watching %s for saves\n", page_folder(ui_page(ui_of(&p))));
    ui_status st = ui_app_run(p.app);
    ui_app_stats s;
    ui_app_get_stats(p.app, &s);
    printf("frames: %llu, reloads: %u, validation errors: %u\n", (unsigned long long)s.frames, s.reloads,
        s.validation_errors);
    ui_app_destroy(p.app);
    return st == UI_OK ? 0 : 1;
}
