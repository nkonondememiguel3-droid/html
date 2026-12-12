# html — an HTML/CSS desktop UI framework in C

Plain HTML and CSS files describe the UI, application logic is written in C,
and a Vulkan 1.3 renderer draws it in a native window. Windows only for v1.

## Requirements

- Visual Studio 2026 (MSVC) with the C++ desktop workload, CMake 3.28+
- Vulkan SDK (validation layers are used in debug builds)
- Third-party libraries are fetched by CMake and pinned (lexbor v3.0.1)

## Build, test, run

```powershell
./scripts/test.ps1                       # Debug: tests with CRT leak checks
./scripts/test.ps1 -Asan                 # Debug + AddressSanitizer
./scripts/run-example.ps1 -List          # list examples
./scripts/run-example.ps1 clear_window   # build and launch one
./scripts/run-example.ps1 mock_ui --screenshot ui.ppm   # headless render
./scripts/run-example.ps1 dom_tree                       # document tree demo
./scripts/run-example.ps1 dom_tree --bench 20000         # parse/lookup timing
./scripts/run-example.ps1 style_inspector                # cascade demo
./scripts/run-example.ps1 style_inspector --bench 5000   # restyle timing
./scripts/run-example.ps1 layout_viewer                  # HTML/CSS drawn with Vulkan
./scripts/run-example.ps1 layout_viewer --dump 800       # element boxes at 800px
./scripts/run-example.ps1 layout_viewer --screenshot out.ppm 1100 720
./scripts/run-example.ps1 conc_pages -Config Release     # parallel layout of 400 pages
./scripts/run-example.ps1 conc_pages --pages 1000 --threads 4
```

Or with CMake directly: `cmake --preset msvc`, `cmake --build --preset debug`,
`ctest --preset debug`.

## Layout

| Path | What |
| --- | --- |
| `src/dom/` | document tree over lexbor (`dom.h`, no lexbor types exposed): parsing, navigation, attributes, classes, id/class lookup, edits, dirty flags |
| `src/style/` | CSS tokenizer, properties and shorthands, selectors, stylesheet parser, and the cascade engine (`style.h`): computed styles with incremental restyling |
| `src/layout/` | box tree, block flow with margin collapsing, line breaking, inline-block, flexbox, positioning, paint order, hit testing (`layout.h`) |
| `src/conc/` | Go-style concurrency: thread pool (`conc_go`), `conc_parallel_for`, wait groups, mutexes, channels, `conc_select` (`conc.h`) |
| `src/platform/` | Win32 window, events, Vulkan surface hook (`plat.h`) |
| `src/display_list/` | drawing commands (`display_list.h`) and their GPU encoding |
| `src/render/` | Vulkan renderer (`render.h`, no Vulkan types exposed); headless mode for tests and screenshots |
| `tests/` | CTest suites; `tests/support/ut.h` is the test framework |
| `examples/<name>/` | one folder per example, built as `example_<name>` |
| `scripts/` | PowerShell helpers |

## Memory checking

Every test runs between two CRT debug-heap snapshots; any block still
allocated after a passing test fails it and is dumped with its allocation
number. The debug heap is also validated every 64 allocations and after
each test. The ASan preset builds everything with `/fsanitize=address`, and the
`asan_canary` test must crash, which proves the sanitizer is active. Vulkan
tests run with `VK_LAYER_KHRONOS_validation` and synchronization validation,
and fail on any validation error or warning.

## Using the document tree

```c
dom_document *doc = NULL;
if (dom_load_file("index.html", &doc) != DOM_OK) { /* report */ }

dom_node *status = dom_get_by_id(doc, "status");
dom_set_text(status, "Saved", 5);          /* marks it dirty */
dom_add_class(dom_get_by_id(doc, "save"), "done");

for (dom_node *n = dom_body(doc); n; n = dom_next_in_tree(dom_body(doc), n))
  if (dom_dirty(n)) { /* restyle or relayout only these */ }
dom_clear_dirty_subtree(dom_root(doc));
dom_destroy(doc);
```

Strings come back as UTF-8 and stay owned by the document. Lookups by id and
class use hash indexes rebuilt only after a change that affects them (about
165 ns per id lookup on a 20,000-element page in Release).

## Styling a document

```c
style_engine *styles = NULL;
style_engine_create(doc, &styles);            /* reads <style> and style="" */
style_set_log(styles, print_problem, NULL);   /* file:line:col messages */
style_set_viewport(styles, 1024, 768);        /* for vw/vh */

int app_css;
style_add_sheet(styles, "app.css", css, css_len, &app_css);
style_compute(styles, NULL);                  /* first full pass */

const style_computed *cs = style_get(styles, dom_get_by_id(doc, "save"));
/* cs->display, cs->margin[STYLE_TOP], cs->color, cs->font_size, ... */

style_set_state(styles, button, STYLE_STATE_HOVER);   /* from input events */
size_t restyled;
style_compute(styles, &restyled);             /* only what changed */
style_replace_sheet(styles, app_css, new_css, new_len); /* hot reload */
style_engine_destroy(styles);                 /* before or after dom_destroy */
```

Supported: type, class, id, attribute and universal selectors, all four
combinators, `:hover :active :focus :focus-within :checked :disabled
:enabled :link :visited :root :empty`, the `:nth-*`, `:first-*`, `:last-*` and `:only-*`
families, `:not() :is() :where()`, and `!important`. The cascade orders
user-agent, author and inline declarations, applies inheritance and the
`inherit`/`initial`/`unset` keywords, and resolves `em rem vw vh vmin vmax`
and `currentColor`. Not yet: `@media` and other at-rules, `var()`, `calc()`,
pseudo-elements, CSS nesting. They are skipped and reported to the log.

## Layout and painting

```c
layout_engine *layout = NULL;
layout_create(doc, styles, &layout);

/* every frame, or when something changed: */
style_set_viewport(styles, w, h);
style_compute(styles, NULL);
layout_run(layout, w, h, 0, NULL);       /* no work if nothing changed */
dom_clear_dirty_subtree(dom_root(doc));

dl_reset(list);
layout_paint(layout, list, scroll_y, dpi_scale, draw_text, NULL);
render_submit(renderer, list);

dom_node *under_mouse = layout_hit_test(layout, x, y + scroll_y);
```

Supported: block flow (auto margins, min/max sizes, box-sizing, margin
collapsing), inline formatting (line breaking, `white-space`,
`text-align`, `line-height`, inline boxes with padding and borders,
inline-block), flexbox (direction, wrap, grow/shrink/basis with min/max
clamping, content-based minimum sizes, `justify-content`, `align-*`,
`gap`, `order`, auto margins), `position` relative/absolute/fixed, overflow
clipping, `z-index`, opacity, list markers. Text is measured through a
callback (`layout_set_measurer`); module 6 plugs in real fonts. Not yet:
floats, tables, grid, baseline alignment in flex, `vertical-align`,
scrolling containers, incremental relayout (each change relays out the
whole page: 2000 cards take about 23 ms in Release).

## Concurrency

`conc.h` brings Go's model to C: start work with `conc_go`, wait with a
wait group, talk over channels, and wait on several channels with
`conc_select`.

```c
conc_pool *pool;
conc_pool_create(0, &pool);                   /* one thread per core */

conc_chan *jobs, *results;
conc_chan_create(sizeof(int), 16, &jobs);     /* buffered */
conc_chan_create(sizeof(result), 0, &results); /* unbuffered: a hand-off */

conc_wg wg = {0};                             /* zero value is ready */
conc_wg_add(&wg, 1);
conc_go(pool, worker, &ctx);                  /* worker ends with conc_wg_done */

conc_select_case cases[] = {{jobs, 1, &next}, {results, 0, &r}};
int which = conc_select(cases, 2, 100 /* ms */, &status);

conc_parallel_for(pool, n, 0, process_range, &ctx); /* split [0, n) */
```

Rules: values are copied in and out of channels; receiving from a closed
channel first drains what was sent, then returns `CONC_CLOSED`; a NULL
channel in a select case disables that case; timeouts are milliseconds
(0 = poll, `CONC_FOREVER` = wait). Tasks are OS threads, so a task that
blocks holds its worker. A pool task that waits on a wait group keeps
running queued tasks meanwhile, so nested fork/join cannot deadlock the
pool. The `conc_pages` example lays out hundreds of pages, first one after
another and then with a jobs/results pipeline, and checks that both agree.
