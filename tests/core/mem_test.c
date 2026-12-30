/*
 * mem_test.c - the allocator hook.
 *
 * main installs a counting allocator (on a heap where the C runtime's
 * hooks never see its blocks) before anything else allocates. The
 * pipeline below touches every module and every third-party library:
 * lexbor (HTML, CSS, selectors), FreeType, HarfBuzz, SheenBidi,
 * libunibreak, libpng and zlib, libjpeg-turbo, libwebp and stb_image
 * (BMP). It must allocate only through the hook, give everything back,
 * and survive any allocation failing.
 */
#include "display_list.h"
#include "dom.h"
#include "encoders.h"
#include "image.h"
#include "layout.h"
#include "page.h"
#include "text.h"
#include "text_layout.h"
#include "ui.h"
#include "ui_arena.h"
#include "ui_mem.h"
#include "ui_os.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_feature)
    #if __has_feature(address_sanitizer) && !defined(__SANITIZE_ADDRESS__)
        #define __SANITIZE_ADDRESS__ 1 /* clang */
    #endif
#endif
#if defined(_DEBUG) && !defined(__SANITIZE_ADDRESS__)
    #include <crtdbg.h>
    #define CRT_HOOK 1
#else
    #define CRT_HOOK 0
#endif
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
    #define LIBC_HOOK 1 /* this file replaces malloc itself, below */
#else
    #define LIBC_HOOK 0
#endif

/* --- the heap under it --------------------------------------------------- */

#if defined(_WIN32)
static void *
raw_alloc (size_t n)
{
    return HeapAlloc (GetProcessHeap (), 0, n);
}
static void *
raw_realloc (void *p, size_t n)
{
    return HeapReAlloc (GetProcessHeap (), 0, p, n);
}
static void
raw_free (void *p)
{
    HeapFree (GetProcessHeap (), 0, p);
}
#elif LIBC_HOOK
extern void *__libc_malloc (size_t n);
extern void *__libc_calloc (size_t n, size_t size);
extern void *__libc_realloc (void *p, size_t n);
extern void __libc_free (void *p);
static void *
raw_alloc (size_t n)
{
    return __libc_malloc (n);
}
static void *
raw_realloc (void *p, size_t n)
{
    return __libc_realloc (p, n);
}
static void
raw_free (void *p)
{
    __libc_free (p);
}
#else
static void *
raw_alloc (size_t n)
{
    return malloc (n);
}
static void *
raw_realloc (void *p, size_t n)
{
    return realloc (p, n);
}
static void
raw_free (void *p)
{
    free (p);
}
#endif

/* --- the counting allocator --------------------------------------------- */

static struct
{
    long long calls;   /* allocations and reallocations asked for */
    long long live;    /* blocks not freed */
    long long fail_at; /* the call that fails (1-based); 0: none */
    long long failed;
} g;

static void *
count_alloc (void *ud, size_t size)
{
    (void)ud;
    if (++g.calls == g.fail_at)
        {
            ++g.failed;
            return NULL;
        }
    void *p = raw_alloc (size);
    if (p != NULL)
        ++g.live;
    return p;
}

static void *
count_realloc (void *ud, void *p, size_t size)
{
    (void)ud;
    if (++g.calls == g.fail_at)
        {
            ++g.failed;
            return NULL;
        }
    return raw_realloc (p, size);
}

static void
count_free (void *ud, void *p)
{
    (void)ud;
    --g.live;
    raw_free (p);
}

static const ui_allocator counting
    = { count_alloc, count_realloc, count_free, NULL };

/* --- the CRT must see nothing ------------------------------------------- */

#if CRT_HOOK
static long g_crt;
static int
crt_hook (int type, void *data, size_t size, int use, long req,
          const unsigned char *file, int line)
{
    (void)data, (void)size, (void)req, (void)file, (void)line;
    if (use == _NORMAL_BLOCK && type != _HOOK_FREE)
        ++g_crt;
    return 1;
}
#elif LIBC_HOOK
static volatile long g_crt;
void *
malloc (size_t n)
{
    os_atomic_add (&g_crt, 1);
    return __libc_malloc (n);
}
void *
calloc (size_t n, size_t size)
{
    os_atomic_add (&g_crt, 1);
    return __libc_calloc (n, size);
}
void *
realloc (void *p, size_t n)
{
    os_atomic_add (&g_crt, 1);
    return __libc_realloc (p, n);
}
void
free (void *p)
{
    __libc_free (p);
}
#endif

/* --- the pipeline -------------------------------------------------------- */

static char dir[OS_PATH_MAX], page_path[OS_PATH_MAX];

static void
write_file (const char *name, const char *text)
{
    char path[OS_PATH_MAX];
    snprintf (path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen (path, "wb");
    if (f != NULL)
        {
            fputs (text, f);
            fclose (f);
        }
}

static void
quiet (const char *file, unsigned line, unsigned col, const char *message,
       void *ud)
{
    (void)file, (void)line, (void)col, (void)message, (void)ud;
}

/* A 2x2 24-bit BMP, bottom-up. */
static const unsigned char bmp[] = {
    'B', 'M', 70, 0,   0,   0,   0, 0, 0,   0, 54,  0, 0, 0, /* file header */
    40,  0,   0,  0,   2,   0,   0, 0, 2,   0, 0,   0, 1, 0, 24, 0, 0,
    0,   0,   0,  16,  0,   0,   0, 0, 0,   0, 0,   0, 0, 0, 0,  0, 0,
    0,   0,   0,  0,   0,   0,   0, 0, 255, 0, 255, 0, 0, 0, /* red, green,
                                                                padding */
    255, 0,   0,  255, 255, 255, 0, 0
}; /* blue, white, padding */

static void
inject (ui *u, plat_event_type type, int x, int y, uint32_t cp)
{
    plat_event e;
    memset (&e, 0, sizeof e);
    e.type = type;
    e.x = x;
    e.y = y;
    e.codepoint = cp;
    e.button = PLAT_BUTTON_LEFT;
    ui_handle (u, &e);
}

/* Runs everything once; 1 if every step worked. Frees all it made either
 * way. `text` adds the real text stack (FreeType, HarfBuzz). */
/* PNG, JPEG and WebP files, encoded once in main (outside the counts). */
static struct
{
    uint8_t *data;
    size_t size;
} g_files[3];

static int
decode_files (void)
{
    for (size_t i = 0; i < 3; ++i)
        {
            image im;
            if (image_decode (g_files[i].data, g_files[i].size, &im)
                != IMAGE_OK)
                return 0;
            int ok = im.width == 16 && im.height == 12;
            image_free (&im);
            if (!ok)
                return 0;
        }
    return 1;
}

static int
pipeline (int text)
{
    int ok = 0;
    text_system *ts = NULL;
    ui *u = NULL;
    dl_list *dl = NULL;
    image img = { 0 };
    char *content = NULL;
    text_layout tl;
    layout_text_measurer m;
    page_options po = { 0 };
    po.log = quiet;
    if (text)
        {
            if (text_create (NULL, &ts) != TEXT_OK
                || text_add_font_file (ts, UI_TEST_FONT_DIR "/DejaVuSans.ttf")
                       != TEXT_OK)
                goto done;
            text_layout_init (&tl, ts);
            text_layout_measurer (&tl, &m);
            po.measurer = &m;
        }
    if (ui_create (page_path, &po, &u) != UI_OK)
        goto done;
    ui_set_time (u, 0);
    if (ui_update (u, 400, 300, NULL) != UI_OK)
        goto done;
    if (text
        && text_layout_prepare (&tl, page_layout (ui_page (u))) != TEXT_OK)
        goto done;
    if (dl_create (&dl) != DL_OK
        || ui_paint (u, dl, text ? text_layout_paint : NULL, text ? &tl : NULL)
               != UI_OK)
        goto done;
    /* click the field, type, check the value */
    inject (u, PLAT_EV_MOUSE_MOVE, 50, 70, 0);
    inject (u, PLAT_EV_MOUSE_DOWN, 50, 70, 0);
    inject (u, PLAT_EV_MOUSE_UP, 50, 70, 0);
    inject (u, PLAT_EV_TEXT, 0, 0, 'h');
    inject (u, PLAT_EV_TEXT, 0, 0, 'i');
    dom_node *field = dom_get_by_id (ui_document (u), "f");
    const char *v = field ? ui_value (u, field) : NULL;
    if (v == NULL || strcmp (v, "hi") != 0)
        goto done;
    size_t len = 0;
    if (dom_text_content (dom_get_by_id (ui_document (u), "t"), &content, &len)
        != DOM_OK)
        goto done;
    if (ui_file_changed (u, "app.css") == 0) /* a CSS reload */
        goto done;
    /* the items' text changes colour, halfway through its transition */
    dom_set_attr (dom_body (ui_document (u)), "style", "color:rgb(9,99,9)");
    if (ui_update (u, 300, 300, NULL) != UI_OK)
        goto done;
    ui_set_time (u, 500);
    if (ui_update (u, 300, 300, NULL) != UI_OK || !ui_animating (u))
        goto done;
    if (image_decode (bmp, sizeof bmp, &img) != IMAGE_OK || img.width != 2)
        goto done;
    if (!decode_files ())
        goto done;
    const char mixed[] = "abc \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D def";
    uint8_t levels[sizeof mixed], brk[sizeof mixed];
    if (text_bidi_levels (mixed, sizeof mixed - 1, -1, levels, NULL) != TEXT_OK
        || text_line_breaks (mixed, sizeof mixed - 1, brk) != TEXT_OK)
        goto done;
    ok = 1;
done:
    ui_mem_free (content);
    image_free (&img);
    dl_destroy (dl);
    ui_destroy (u);
    text_destroy (ts);
    return ok;
}

/* --- tests -----------------------------------------------------------------
 */

UT_TEST (everything_allocates_through_the_hook)
{
    long long calls = g.calls, live = g.live;
#if CRT_HOOK
    g_crt = 0;
    _CRT_ALLOC_HOOK old = _CrtSetAllocHook (crt_hook);
#elif LIBC_HOOK
    g_crt = 0;
#endif
    int ok = pipeline (1);
#if CRT_HOOK
    _CrtSetAllocHook (old);
#endif
#if CRT_HOOK || LIBC_HOOK
    UT_ASSERT_EQ_INT (0, g_crt); /* nothing went around the hook */
#endif
    UT_ASSERT (ok);
    UT_ASSERT (g.calls - calls > 100);
    UT_ASSERT_EQ_INT (live, g.live); /* and all of it came back */
}

UT_TEST (the_allocator_is_fixed_once_used)
{
    UT_ASSERT_EQ_INT (UI_MEM_IN_USE, ui_set_allocator (&counting));
    UT_ASSERT_EQ_INT (UI_MEM_IN_USE, ui_set_allocator (NULL));
}

UT_TEST (the_helpers_follow_c)
{
    char *s = ui_mem_strdup ("hello");
    UT_ASSERT_EQ_STR ("hello", s);
    s = ui_mem_realloc (s, 64);
    UT_ASSERT_EQ_STR ("hello", s);
    ui_mem_free (s);
    ui_mem_free (NULL);
    UT_ASSERT (ui_mem_calloc ((size_t)-1 / 2, 4) == NULL); /* overflow */
    int *z = ui_mem_calloc (8, sizeof *z);
    UT_ASSERT_NOT_NULL (z);
    for (int i = 0; i < 8; ++i)
        UT_ASSERT_EQ_INT (0, z[i]);
    ui_mem_free (z);
    void *p = ui_mem_malloc (0); /* a real block, freed like any other */
    UT_ASSERT_NOT_NULL (p);
    ui_mem_free (p);
    UT_ASSERT (ui_mem_strdup (NULL) == NULL);
}

/* Fails allocation 1, 2, 3, ... of the pipeline in turn: each run must
 * end without a crash and without a leak. */
static void
sweep (int text)
{
    long long base_live = g.live, start = g.calls;
    g.fail_at = 0;
    UT_ASSERT (pipeline (text));
    long long total = g.calls - start, runs = 0, failures = 0;
    UT_ASSERT_EQ_INT (base_live, g.live);
    for (long long n = 1; n <= total; ++n)
        {
            g.failed = 0;
            if (getenv ("MEM_TRACE"))
                fprintf (stderr, "fail %lld/%lld\n", n, total);
            g.fail_at = g.calls + n;
            int ok = pipeline (text);
            g.fail_at = 0;
            ++runs;
            failures += !ok;
            if (g.live != base_live)
                {
                    fprintf (
                        stderr,
                        "  leak of %lld block(s) when allocation %lld of %lld "
                        "failed\n",
                        g.live - base_live, n, total);
                    UT_ASSERT_EQ_INT (base_live, g.live);
                }
        }
    printf ("  %lld allocations, %lld runs, %lld reported the failure\n",
            total, runs, failures);
    UT_ASSERT (failures
               > runs / 2); /* most failures are reported, not hidden */
}

UT_TEST (out_of_memory_fails_cleanly) { sweep (0); }

UT_TEST (out_of_memory_fails_cleanly_with_real_text) { sweep (1); }

/* The same for arena memory, which comes from the OS: every reserve and
 * every fresh commit (the only points where an arena can run out) is
 * refused in turn. */
static long long g_commits, g_commit_fail_at;

static int
refuse_commit (void *ud)
{
    (void)ud;
    return ++g_commits == g_commit_fail_at;
}

UT_TEST (arena_exhaustion_fails_cleanly)
{
    long long base_live = g.live;
    long base_arenas = ui_arena_live ();
    g_commits = 0;
    g_commit_fail_at = 0;
    ui_arena_set_fail_hook (refuse_commit, NULL);
    UT_ASSERT (pipeline (1));
    long long total = g_commits, failures = 0;
    UT_ASSERT (total > 0);
    for (long long n = 1; n <= total; ++n)
        {
            g_commits = 0;
            g_commit_fail_at = n;
            failures += !pipeline (1);
            if (g.live != base_live || ui_arena_live () != base_arenas)
                {
                    fprintf (
                        stderr,
                        "  leak (%lld block(s), %ld arena(s)) when reserve or "
                        "commit %lld of %lld failed\n",
                        g.live - base_live, ui_arena_live () - base_arenas, n,
                        total);
                    UT_ASSERT_EQ_INT (base_live, g.live);
                    UT_ASSERT_EQ_INT (base_arenas, ui_arena_live ());
                }
        }
    ui_arena_set_fail_hook (NULL, NULL);
    printf ("  %lld reserves and commits, %lld reported the failure\n", total,
            failures);
    UT_ASSERT (failures > total / 2);
}

int
main (void)
{
    /* first, before anything can allocate */
    if (ui_set_allocator (&counting) != UI_MEM_OK)
        {
            fprintf (stderr, "mem_test: the allocator could not be set\n");
            return 1;
        }
    text_global_init (); /* HarfBuzz's tables, freed at exit */
    if (!os_make_temp_dir ("ui_mem", dir, sizeof dir))
        return 1;
    snprintf (page_path, sizeof page_path, "%s/index.html", dir);
    write_file (
        "index.html",
        "<!doctype html><link rel=stylesheet href=app.css>"
        "<h1 id=t>Hello <b>world</b> \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D</h1>"
        "<form><input id=f><input type=checkbox checked>"
        "<button>Go</button></form><ul><li class=a>one<li>two</ul>"
        "<img src=missing.png>");
    write_file ("app.css",
                "body{margin:0;font:16px DejaVu Sans}h1{margin:0;height:50px}"
                "#f{display:block;width:200px;height:30px}"
                ".a:hover,li:nth-child(2){color:red}"
                ":root{--gap:4px;--wide:calc(100% - var(--gap))}"
                "@media (min-width:350px){ul{width:var(--wide)}}"
                "h1::before{content:attr(id) '>'}li{box-shadow:0 1px 2px red;"
                "transition:color 1s;transform:rotate(1deg)}"
                "@keyframes k{to{transform:scale(2);margin:1px}}"
                "h1{animation:k 1s infinite}"
                "form{display:grid;grid:[x] 'a a' 'b c' / repeat(auto-fit,"
                "minmax(90px,1fr))}button{grid-area:c;justify-self:end}"
                "ul{display:flex;gap:var(--gap);margin:var(--none,2px 3px)}");
    {
        uint8_t src[16 * 12 * 4];
        test_pattern (src, 16, 12);
        g_files[0].size = encode_png (src, 16, 12, &g_files[0].data);
        g_files[1].size = encode_jpeg (src, 16, 12, 90, &g_files[1].data);
        g_files[2].size = encode_webp (src, 16, 12, 0, &g_files[2].data);
        if (!g_files[0].size || !g_files[1].size || !g_files[2].size)
            {
                fprintf (stderr,
                         "mem_test: the test images could not be encoded\n");
                return 1;
            }
    }
    static const ut_case cases[] = {
        UT_CASE (everything_allocates_through_the_hook),
        UT_CASE (the_allocator_is_fixed_once_used),
        UT_CASE (the_helpers_follow_c),
        UT_CASE (out_of_memory_fails_cleanly),
        UT_CASE (out_of_memory_fails_cleanly_with_real_text),
        UT_CASE (arena_exhaustion_fails_cleanly),
    };
    int rc = ut_run ("mem", cases, UT_COUNT (cases));
    for (size_t i = 0; i < 3; ++i)
        ui_mem_free (g_files[i].data);
    os_remove_tree (dir);
    return rc;
}

