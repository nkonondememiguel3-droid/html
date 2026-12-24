# html - an HTML/CSS desktop UI framework in C

Plain HTML and CSS files describe the UI, application logic is written in C,
and a Vulkan 1.3 renderer draws it in a native window, on Windows and Linux.
There is no browser inside and no JavaScript.

## An application

An application is a folder with an `index.html`, its CSS and, when it needs
one, a C file. The page says by name what it shows and what it does. The C
file has the data and the actions with those names. The library does the
rest: after each action it changes what the page shows where the data
differs.

```html
<!doctype html>
<title>Counter</title>
<h1 data-text="clicks">0</h1>
<button data-do="add 1" data-key="+">Add one</button>
<button data-do="add -1" data-key="-">Take one away</button>
<p data-show="clicks: 10">Ten!</p>
```

```c
#include "html.h"

static struct { int clicks; } app;
HTML_STATE(app, clicks)

HTML_ACTION(add) { app.clicks += (int)html_arg(); }
```

There is no `main()`, nothing to connect and nothing to redraw. The page
stays ordinary HTML: it opens in a browser as well, and shows there what is
written in it.

```sh
htmlui dev counter      # run it; saved HTML, CSS and C show at once
htmlui build counter    # make one program: counter/dist/counter
```

- **`htmlui dev`** watches the folder. The C code is compiled again when it
  is saved and goes on with the data it had (all that is in `HTML_STATE` and
  `HTML_LIST`; other variables start again). What does not compile is
  shown over the page, and the old code goes on. So are mistakes in the page:
  *index.html:4:9: data-do: there is no action "ad"; did you mean "add"?*
- **`htmlui build`** puts the page, its CSS, its pictures and the compiled
  code into one program. Other files, such as music, go beside it. It is to
  be built on each system it is for.
- A folder without C is an application too: menus, dialogs, tabs and forms
  work from the HTML alone. It needs no compiler. With C the compiler is
  `$CC`, or the first of `cc`, `gcc` and `clang` (`cl` first on Windows);
  `$CFLAGS` and `$LDFLAGS` are passed on. All `*.c` files directly in the
  folder are compiled.
- Both work on pictures too: `htmlui dev counter --screenshot c.ppm 800 600`
  draws it without a window.

To get `htmlui`:

```sh
cmake --preset linux && cmake --build --preset linux-release --target htmlui_tool
cmake --install build/linux --config Release --component htmlui --prefix ~/.local
```

(`msvc` and `release` on Windows.) In a CMake project,
`html_add_app(counter app.c)` makes a program with the library inside.

### The page's attributes

| Attribute | What it does |
| --- | --- |
| `data-text="name"` | the element's text |
| `data-show="name"`, `data-hide="name"` | whether it is there; `"name: value"` compares |
| `data-class="on: name, dark"` | has the class `on` while `name` is true; `dark` alone stands for `dark: dark` |
| `data-bind="src: name, --level: name"` | an attribute or a CSS variable; `volume`, `speed` and `muted` of `<audio>` and `<video>` |
| `data-value="name"` | a control's value, both ways |
| `data-as="clock"` | how a number is written: `clock`, `percent`, `size`, `fixed0` to `fixed9` |
| `data-each="list"` | its first child once for each item; names inside are the item's fields |
| `data-select="name"` | the number of the item clicked last, from 0 |
| `data-do="add 1"` | runs an action on a click, on a control's change, or on a form's submit |
| `data-on="ended: next, wheel: add 5"` | runs actions on other events |
| `data-key="Ctrl+O, F2"` | keys that click the element, shown or not |
| `data-toggle="name"`, `data-set="name: value"` | a click changes the value; the element has the class `on` while it is so |

The events of `data-on`: `click dblclick wheel enter leave down up move
scroll input change submit focus blur loaded error play pause ended time`.

Names the library has: `list.count`, `list.row` (from 1); for an `<audio>`
or `<video>` with the id `player`, `player.time duration left position
playing ready ended has_video volume muted speed title artist name error`;
`window.fullscreen` and `window.idle` (the pointer has rested for two
seconds). Actions it has: `player.play pause toggle stop jump mute`,
`window.close fullscreen minimize maximize`.

A name that is not in the C code belongs to the page if the page changes it
(`data-toggle`, `data-set`, `data-value`). So `data-toggle="dark"` on a button
and `data-class="dark"` on `<body>` are a dark mode without C.

`<meta name="window" content="width=860, height=560">` is the window's size
and `<title>` its title. Not yet: a `data-each` inside another.

### From C

`src/app/include/html.h` describes all of it. In short:

| | |
| --- | --- |
| `HTML_STATE(app, a, b)` | the fields of a struct variable that the page may use |
| `HTML_LIST(tracks, count, title)` | an array of structs, or a pointer to one, and how many are in use |
| `HTML_ACTION(add) { }`, `HTML_START { }` | what `data-do="add"` runs; what runs first |
| `html_arg()`, `html_arg_text()`, `html_row()` | what follows the action's name; the item it happened in |
| `html_number("player.time")`, `html_text`, `html_set_number`, `html_set_text` | any name of the page |
| `html_flash("message", "%d saved", n)` | shows a message and starts its CSS animation |
| `html_show("about")`, `html_hide` | a `<dialog>` or a popover, by id |
| `html_after(500, "save")` | an action later; from any thread |
| `html_play`, `html_pause`, `html_seek`, `html_media_of`, `html_probe` | sound and video |
| `html_pick_files`, `html_folder`, `html_each_argument` | files |
| `html_app()` | the `ui_app` underneath, for everything else in this file |

`examples/hello_world_app` is the smallest one and `examples/media_player`
(Reel) a whole player, with 244 lines of C.

### Elements that open and close

They work as the HTML standard says, without code, in every page:
`<details>`; `popover` with `popovertarget`; `<dialog>` with
`command="show-modal"` and `commandfor`, `<form method="dialog">` and
`::backdrop`; `<select>`; `<input type="range">`. `position-area` places a
popover at its button and it turns over where there is no room;
`accent-color` colours the controls. As native menus do, a popover with
`role="menu"` closes when something in it is chosen, and those of a
`role="menubar"` follow the pointer while one is open.

## Requirements

- CMake 3.28+ and the Vulkan SDK (validation layers are used in debug
  builds)
- Windows: Visual Studio 2026 (MSVC) with the C++ desktop workload
- Linux: GCC or Clang, Ninja, and the development files of X11 and
  fontconfig (Debian and Ubuntu: `sudo apt install build-essential
  ninja-build git libx11-dev libfontconfig-dev`; instead of the SDK,
  `libvulkan-dev glslc vulkan-validationlayers` also do)
- Optional: a JDK 22 or newer for the Java example (`java_notes`) and its
  test; JAVA_HOME or the usual install folders are searched
- Third-party libraries are fetched by CMake and pinned: lexbor v3.0.1
  (with `cmake/patches/lexbor-3.0.1-oom.patch`, out-of-memory fixes);
  vmbla (miguel's virtual-memory-backed linear arena, at commit 7d89319);
  for text FreeType 2.13.3, HarfBuzz 10.1.0, SheenBidi 2.8, libunibreak
  6.1; for images zlib 1.3.1, libpng 1.6.47, libjpeg-turbo 3.1.0, libwebp
  1.5.0 and stb_image 2.34; for sound miniaudio 0.11.26 (archives checked by SHA-256 and cached in
  `.deps/`; all built static from source; the tests also fetch the DejaVu
  2.37 fonts)
- To play videos, and audio other than WAV, FLAC and MP3: FFmpeg's shared
  libraries, version 6.1, 7 or 8, when the program runs (see "Audio and
  video"). Building needs only their headers, which are fetched too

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
./scripts/run-example.ps1 text_viewer                    # Latin, Arabic, Hebrew, CJK
./scripts/run-example.ps1 text_viewer arabic.html        # an all right-to-left page
./scripts/run-example.ps1 text_viewer --screenshot t.ppm 1200 900 hebrew.html
./scripts/run-example.ps1 hot_reload                     # edit app.css / index.html live
./scripts/run-example.ps1 hot_reload --selftest          # timed saves, headless
./scripts/run-example.ps1 todo                           # events, focus, scrolling
./scripts/run-example.ps1 todo --selftest                # injected input, headless
./scripts/run-example.ps1 todo --screenshot todo.ppm     # the self-test's last frame
./scripts/run-example.ps1 profile                        # images and forms
./scripts/run-example.ps1 profile --selftest             # typing, clicks, submit, headless
./scripts/run-example.ps1 profile --screenshot p.ppm     # the self-test's last frame
./scripts/run-example.ps1 dashboard                      # grid, var(), @media, transitions
./scripts/run-example.ps1 media_player                   # a player in the manner of VLC
./scripts/run-example.ps1 media_player --screenshot r.ppm   # the same, headless
./scripts/run-example.ps1 media_player --dev             # its HTML and CSS reload when saved
./scripts/run-example.ps1 java_notes                     # htmlui.dll driven from Java
./scripts/run-example.ps1 java_notes --selftest          # the same, headless
./scripts/run-example.ps1 conc_pages -Config Release     # parallel layout of 400 pages
./scripts/run-example.ps1 conc_pages --pages 1000 --threads 4
```

Or with CMake directly: `cmake --preset msvc`, `cmake --build --preset debug`,
`ctest --preset debug`.

On Linux the same through two shell scripts (this script's options go
before the example's name, the example's own after it):

```sh
./scripts/test.sh                        # Debug
./scripts/test.sh --asan                 # address, UB and leak sanitizers
./scripts/run-example.sh --list
./scripts/run-example.sh hello_world_app
./scripts/run-example.sh todo --selftest
./scripts/run-example.sh --release conc_pages --pages 1000
```

Or directly: `cmake --preset linux`, `cmake --build --preset linux-debug`,
`ctest --preset linux-debug` (also `linux-release`, `linux-asan`).

## Layout

| Path | What |
| --- | --- |
| `src/core/` | the allocator every part of the library uses, replaceable by an embedder (`ui_mem.h`); `ui_arena.h`, bulk allocation over vmbla for memory with one lifetime; `ui_os.h`, the operating system calls the library shares (locks, threads, clock, files) for Win32 and POSIX |
| `src/app/` | applications of a page, data and actions (`html.h`), and the `htmlui` program that runs, reloads and builds them |
| `src/embed/` | `htmlui.dll` / `libhtmlui.so`: the whole library behind one frozen C ABI (`htmlui.h`, exports in `htmlui.def`) |
| `src/dom/` | document tree over lexbor (`dom.h`, no lexbor types exposed): parsing, navigation, attributes, classes, id/class lookup, edits, dirty flags |
| `src/style/` | CSS tokenizer, properties and shorthands, selectors, stylesheet parser, and the cascade engine (`style.h`): computed styles with incremental restyling |
| `src/layout/` | box tree, block flow with margin collapsing, line breaking, inline-block, flexbox, grid, positioning, paint order, hit testing (`layout.h`) |
| `src/text/` | fonts (files and the installed ones: the Windows font folder, fontconfig on Linux; CSS weight matching, per-character fallback), HarfBuzz shaping, bidi and line breaks, glyph atlas (`text.h`) |
| `src/text_layout/` | plugs the text system into layout (measurer, bidi, UAX #14) and painting (`text_layout.h`) |
| `src/watch/` | folder watcher for hot reload: ReadDirectoryChangesW or inotify on its own thread, debounced (`watch.h`) |
| `src/image/` | decoding (PNG: libpng; JPEG: libjpeg-turbo; WebP: libwebp; GIF, BMP, TGA: stb_image), downscaling, the RGBA image atlas (`image.h`) |
| `src/media/` | audio and video players: decoding (miniaudio, FFmpeg) and mixing (`media.h`) |
| `src/page/` | an HTML file with its stylesheets, styled and laid out, reloaded as its files change; selector bindings (`page.h`) |
| `src/ui/` | interactive pages: DOM events from input, selector-bound handlers, hover / active / focus, Tab, scrolling, form controls (`ui.h`); in a window or offscreen with rendering, text, images and hot reload (`ui_app.h`) |
| `src/conc/` | Go-style concurrency: thread pool (`conc_go`), `conc_parallel_for`, wait groups, mutexes, channels, `conc_select` (`conc.h`) |
| `src/platform/` | Win32 and X11 windows, events (mouse, wheel, keys, text), cursors, clipboard, the file dialog, Vulkan surface hook (`plat.h`) |
| `src/display_list/` | drawing commands (`display_list.h`) and their GPU encoding |
| `src/render/` | Vulkan renderer (`render.h`, no Vulkan types exposed); headless mode for tests and screenshots |
| `tests/` | CTest suites; `tests/support/ut.h` is the test framework |
| `examples/<name>/` | one folder per example, built as `example_<name>` |
| `scripts/` | helpers to test and to run examples: PowerShell on Windows, `.sh` on Linux |

## Memory checking

On Windows every test runs between two CRT debug-heap snapshots; any block still
allocated after a passing test fails it and is dumped with its allocation
number. The debug heap is also validated every 64 allocations and after
each test. On Linux the `linux-asan` preset has that part: LeakSanitizer
looks for leaks after every test. The ASan presets build everything with
AddressSanitizer (on Linux UndefinedBehaviorSanitizer too), and the
`asan_canary` test must crash, which proves the sanitizer is active. Vulkan
tests run with `VK_LAYER_KHRONOS_validation` and synchronization validation,
and fail on any validation error or warning.

`mem_test` installs its own allocator before anything else runs and drives
the whole pipeline: HTML, CSS, layout, real text (FreeType, HarfBuzz,
SheenBidi, libunibreak), images, events, form editing and a CSS reload.
It checks three things: every allocation goes through the hook (the debug
CRT, or a replaced `malloc` on Linux, sees none); everything is given back; and with allocation 1, 2, 3, ...
failing in turn (all of them, about 2,000 runs), nothing crashes and
nothing leaks. That sweep found four bugs in lexbor's error paths, fixed
by the pinned patch. Arena memory comes from the OS rather than the
allocator, so a second sweep refuses each arena reserve and commit in
turn, and counts live arenas as well as blocks. Under ASan, arena memory
not handed out (all of it after a reset) is poisoned, so a stale pointer
into an arena is reported like a use after free.

The image decoders are tested against the reference encoders (libpng,
libjpeg-turbo, libwebp) and with damaged files: every prefix of a PNG,
JPEG and WebP file must be refused, and every single-byte corruption must
decode or fail without a crash or a leak (with ASan in the asan preset).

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
style_engine_destroy(styles);                 /* before dom_destroy */
```

Supported: type, class, id, attribute and universal selectors, all four
combinators, `:hover :active :focus :focus-within :checked :disabled
:enabled :link :visited :root :empty`, the `:nth-*`, `:first-*`, `:last-*` and `:only-*`
families, `:not() :is() :where()`, and `!important`. The cascade orders
user-agent, author and inline declarations, applies inheritance and the
`inherit`/`initial`/`unset` keywords, and resolves `em rem vw vh vmin vmax`
and `currentColor`. Not yet: at-rules other than `@media` and
`@keyframes`, pseudo-elements other than `::before` and `::after`, CSS nesting, `env()`, `attr()`. They are skipped and reported to the log.

- **Custom properties** (`--accent: teal`, `var(--accent, fallback)`)
  cascade and inherit like any property, may refer to each other, and work
  in shorthands, in math and in grid templates. Changing one, by class,
  `style=""` or an `@media` block, restyles what is below it. Names are
  case-sensitive, and those that refer to themselves in a circle have no
  value.
- **Math:** `calc()`, `min()`, `max()` and `clamp()`, nested as you like,
  wherever a length, percentage or number goes. Percentages mixed with
  lengths wait for layout: `style_length` then has the unit
  `STYLE_UNIT_CALC`, and `style_length_px` gives the pixels for a base.
- **`@media`:** width, height, aspect-ratio (with `min-`/`max-`, or as
  `400px <= width < 800px`), orientation, hover, pointer,
  `prefers-color-scheme` (always light for now) and
  `prefers-reduced-motion`, with `and`, `or`, `not` and lists; blocks can be
  nested. They are looked at again when the window changes size.
- **`::before` and `::after`** with `content`: strings, `attr()`,
  `open-quote`, `close-quote`. They are boxes like others: positioned, flex
  or grid items, with transitions of their own. Input on them goes to their
  element.
- **`box-shadow`**: any number up to 16, outer and `inset`, blurred on the
  GPU without textures.
- **`transition`** for colours, opacity, shadows, sizes, margins, padding,
  borders, radii, offsets, gaps, flex factors and font size, with the
  `ease` family, `cubic-bezier()` and `steps()`. Lengths move between two
  values of one unit; from `auto` or to a `calc()` with percentages they
  jump. Turning round halfway takes only as long as it got. `ui_app` runs
  the clock; with the layers below, call `style_set_time` (or
  `page_set_time`, `ui_set_time`) for each frame while `style_animating`.
  Changes that only affect paint do not lay the page out again.
- **`transform`** in two dimensions: `translate`, `scale`, `rotate`, `skew`
  (and their `X`/`Y` forms), `matrix`, `translate3d` with the depth
  ignored, about `transform-origin`. Nested transforms, clips inside and
  outside them and hit testing all follow; text is drawn sharp when
  enlarged. Not yet: 3D rotation and `perspective`, and the separate
  `translate`, `rotate` and `scale` properties.
- **`@keyframes`** and the `animation` properties: several at once, delays,
  iteration counts, directions, fill modes, pausing, a timing function per
  step. They mix the properties that transitions do, and `transform`; others
  change halfway between two steps. Like transitions they need the clock.
- **`border-radius`** with different radii along the two axes
  (`20px / 10px`, `50%` on any box is an ellipse).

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
`gap`, `order`, auto margins), grid (below), `position` relative/absolute/fixed, overflow
clipping and scrolling, `z-index`, opacity, list markers, `direction` with bidi
reordering per line. As in browsers, the root's background (or body's, if
the root has none) fills the whole window. Text is measured through a callback
(`layout_set_measurer`); `text_layout.h` provides one with real fonts. Not yet:
floats, tables, baseline alignment in flex and grid, `vertical-align`,
incremental relayout (each change relays out the
whole page).

**Grid.** `grid-template-columns` / `-rows` with lengths, percentages, `fr`,
`auto`, `min-content`, `max-content`, `minmax()`, `fit-content()`,
`repeat()` with a number, `auto-fill` or `auto-fit`, and named lines;
`grid-template-areas`; `grid-auto-rows` / `-columns` / `-flow` (`dense`
too); items placed by line, name, area or `span`; the shorthands `grid`,
`grid-template`, `grid-area`, `grid-row`, `grid-column` and `place-*`;
`justify-*` and `align-*`, gaps, `order`, right-to-left. Not yet:
`subgrid`, baseline alignment, and grid areas as the containing block of
absolutely positioned children. `examples/dashboard` has it all: grid,
variables, math and `@media`, and shadows and transitions besides.

Transforms do not move anything in the layout, as in CSS: `layout_box` gives
the box before them, `layout_bounding_box` where it shows, and
`layout_to_local` takes a point on screen back into the box.

The engine follows two layout libraries' designs. From Clay: all memory of
a run in arenas, reset rather than freed; boxes in one flat array in
document order; measured words cached by font and bytes across runs (a
measurer must depend only on the text and the font properties: family,
size, weight, style, letter-spacing; setting a measurer drops the cache).
From Taffy: a layout tree of its own, separate from the DOM and the
styles; one dispatch point choosing the algorithm that lays out a box's
children (flow, inline, flex, grid); and a per-box cache
of inline layout keyed on the available width, so measuring and then
placing a flex item lays its lines out once.

`layout_viewer --bench 2000` (2,000 flex cards, Release, best of five):

| | before | after |
| --- | --- | --- |
| layout | 45.2 ms | 28.1 ms |
| relayout after a resize | 41.0 ms | 15.2 ms |

## Text

```c
text_global_init();                           /* once, at startup */
text_options o = {0};
o.use_system_fonts = 1;                       /* the installed fonts */
o.pool = pool;                                /* optional: parallel rasterizing */
text_system *ts;
text_create(&o, &ts);
text_add_font_file(ts, "fonts/Inter.ttf");    /* app fonts come first */

text_layout tl;
text_layout_init(&tl, ts);
layout_text_measurer m;
text_layout_measurer(&tl, &m);
layout_set_measurer(layout, &m);

/* each frame, before render_begin_frame: */
tl.scale = dpi_scale;
text_layout_prepare(&tl, layout);             /* rasterize new glyphs */
layout_paint(layout, list, scroll_y, dpi_scale, text_layout_paint, &tl);
if (text_atlas_dirty(ts, &px, &w, &h, &y0, &y1)) {
  render_update_atlas(renderer, px, w, h, y0, y1);
  text_atlas_mark_clean(ts);
}
```

- **Fonts.** `font-family` lists are matched against fonts added with
  `text_add_font_file`, then the installed ones (on Windows the font
  folder, read from the registry, opened on first use). Weight and style follow the CSS Fonts 4
  matching rules. On Windows generic families map to Times New Roman, Arial, Consolas
  and Segoe UI. A character missing from the chosen font comes from the
  next font in the list that has it, then from a fallback list (Segoe UI,
  Arial, Segoe UI Symbol, Segoe UI Emoji, Microsoft YaHei, Yu Gothic,
  Malgun Gothic, Nirmala UI, ...). On Linux fontconfig lists the fonts,
  says what the generic families are, and picks the fallback font for a
  character; where Arial, Times New Roman, Courier New, Calibri or Cambria
  is missing, the free font with the same metrics (Liberation, Carlito,
  Caladea) stands in, as in browsers. Combining marks stay with their base character's font.
- **Shaping.** HarfBuzz, per run of one font and one script, so Arabic
  joins, Indic scripts reorder, and kerning and ligatures apply. Shaped
  runs are cached.
- **Bidi.** The `direction` property (and `dir=rtl`/`dir=ltr`) sets the
  paragraph direction. Each inline formatting context gets embedding
  levels from SheenBidi (UAX #9); runs are split where the level changes,
  lines are broken in logical order and then reordered (rule L2). Atomic
  inlines and inline boxes take part in the reordering; `text-align:
  start`/`end` and outside list markers follow the direction.
- **Line breaking.** libunibreak (UAX #14) finds break opportunities
  inside words: after hyphens and slashes, between CJK characters.
- **Glyphs.** FreeType rasterizes glyphs at quarter-pixel horizontal
  positions into one 8-bit atlas (2048x2048 by default), packed in
  shelves. `text_prepare` rasterizes a frame's new glyphs in parallel on a
  `conc` pool, with one FreeType library per worker. A full atlas is
  cleared and rebuilt with the glyphs of the current frame. Only the
  changed rows are uploaded, in a submission ahead of the frame.

Not yet: colour emoji (drawn as outlines), `unicode-bidi` and `dir=auto`,
hyphenation, `text-transform`, `word-break`/`overflow-wrap`, vertical
text, `font-variant` and OpenType feature settings, sub-pixel (LCD)
antialiasing, justification. An inline box that bidi reordering splits
into pieces within one line is drawn as one fragment spanning them.

## Hot reload

```c
page_options po = {0};
po.log = show_problem;              /* CSS/IO problems; the page keeps going */
po.measurer = &measurer;            /* from text_layout_measurer */
po.on_reload = forget_old_nodes;    /* the document was replaced */
page *pg;
page_open("ui/index.html", &po, &pg);           /* + <link rel=stylesheet> */
page_bind(pg, "#count", show_count, &app);      /* re-run after HTML reloads */

static void wake(void *window) { plat_wake(window); }
watch *w;                                       /* 30 ms debounce */
watch_create(page_folder(pg), 30, wake, window, &w);

/* UI loop: */
plat_wait_events(window);
while (plat_next_event(window, &ev))
  if (ev.type == PLAT_EV_WAKE) {
    const char *const *paths;
    size_t n = watch_take(w, &paths);
    for (size_t i = 0; i < n; ++i)
      page_file_changed(pg, paths[i]);
  }
page_update(pg, width, height, &changed);       /* restyle + relayout */
```

- A watcher thread waits on `ReadDirectoryChangesW` (inotify on Linux) for the page's folder
  tree and collects changes until none has come for the debounce delay
  (editors often save in several writes, or write a temporary file and
  rename it). Then it calls back once; `plat_wake` makes the UI thread's
  `plat_wait_events` return with a `PLAT_EV_WAKE` event.
- A changed stylesheet replaces its rules in place
  (`style_replace_sheet`): the document, element states and node pointers
  survive, and only restyling and layout run.
- A changed HTML file is parsed into a new document with its own style
  engine and layout. Hover, focus and checked states move to elements with
  the same id, linked stylesheets are re-read (added or removed links are
  followed), and bindings run again so the application's state, which
  lives in C, shows in the new document. `on_reload` comes first, to drop
  pointers into the old document.
- Errors never take the window down: an unreadable file keeps the previous
  version, CSS problems go to the log with file, line and column, and the
  valid rules still apply.
- `style_query(styles, root, "selector", out, cap, &count)` finds elements
  by CSS selector, interaction states included; bindings use it.

`hot_reload --selftest` copies the example page, edits it while timing,
and checks the result on screen. A saved CSS file is drawn 48-58 ms after
the save (Release; about 37 ms of that is the debounce and the
notification), within the 100 ms goal; an HTML save takes about 45 ms.

## Events, focus and scrolling

```c
ui_app_options o = {0};
o.html_path = "app/index.html";
o.title = "My app";
o.hot_reload = 1;                                /* save a file: it reloads */
ui_app *app;
ui_app_create(&o, &app);
ui *u = ui_app_ui(app);
ui_on(u, ".task", UI_EV_CLICK, on_task, &state);     /* bound by selector */
ui_on(u, ".delete", UI_EV_CLICK, on_delete, &state);
page_bind(ui_page(u), "#list", show_list, &state);   /* after HTML reloads */
ui_app_run(app);                                     /* until closed */
ui_app_destroy(app);

static void on_delete(ui *u, ui_event *ev, void *ud) {
  dom_node *row = dom_parent(ev->current);   /* current: the .delete */
  ui_stop_propagation(ev);                   /* the row's click: not now */
  dom_remove(row);                           /* safe during dispatch */
}
```

- Platform input (`PLAT_EV_MOUSE_*`, `PLAT_EV_WHEEL`, `PLAT_EV_KEY_*`,
  `PLAT_EV_TEXT`) becomes DOM events. An event starts at the element under
  the pointer (keys: the focused element, else `<body>`) and bubbles up;
  every handler whose selector matches the element it has reached runs.
  Selectors are matched when the event happens, so handlers serve elements
  added later and survive HTML reloads. Enter / leave, focus / blur and
  scroll do not bubble.
- Clicks go to the nearest common ancestor of where the button went down
  and came up. Built-in behaviour, unless a handler calls
  `ui_prevent_default`: a press focuses the nearest focusable element
  (`tabindex`, `a[href]`, form controls); Tab and Shift+Tab move the focus
  in tab order (positive `tabindex` first); Enter clicks the focused
  element, Space too for buttons; the wheel, arrows, Page Up/Down, Home,
  End and Space scroll the nearest scroll container that can still move
  that way, else the page.
- `:hover` and `:active` cover the element and its ancestors; `:focus`
  follows the focus. The cursor comes from the hovered element's `cursor`.
- Every element with `overflow` other than `visible` is a scroll container
  (`layout_scroll_get` / `layout_scroll_set`). Scrolling moves boxes
  without reflowing; `auto` and `scroll` draw a thumb. The page itself
  scrolls through `ui_scroll_to`; fixed boxes stay put.
- Handlers may change or remove anything, the element being dispatched to
  included: the ui drops its pointers to an element the moment the
  document frees it, and lays out again before every hit test.
- `ui_app` sleeps until something happens and draws only when something
  may have changed (a key release with no handler draws nothing). Headless
  mode renders
  offscreen: `ui_app_inject` feeds events, `ui_app_read_pixels` reads the
  frame. The `ui` core alone needs no window or GPU (`tests/ui/ui_test.c`).

## Images and forms

```html
<img src="avatars/night.png" style="width:128px;border-radius:50%">
<form id="signup">
  <input id="name" placeholder="Your name" maxlength="40">
  <input id="pw" type="password">
  <textarea id="bio" rows="4"></textarea>
  <label><input id="news" type="checkbox" checked> Newsletter</label>
  <input type="radio" name="theme" value="light" checked>
  <input type="radio" name="theme" value="dark">
  <button>Save</button>
</form>
```

```c
ui_on(u, "#signup", UI_EV_INPUT, on_typing, &model);   /* every edit */
ui_on(u, "#signup", UI_EV_SUBMIT, on_save, &model);    /* button or Enter */

static void on_save(ui *u, ui_event *ev, void *ud) {
  const char *name = ui_value(u, dom_get_by_id(ui_document(u), "name"));
  int news = ui_checked(u, dom_get_by_id(ui_document(u), "news"));
  ...
}
ui_set_value(u, field, "Ada");                         /* no events */
```

- `<img src>` is read relative to the page's folder (PNG, JPEG, WebP, GIF
  first frame, BMP, TGA; the format comes from the file's signature),
  decoded once and kept in an RGBA atlas at about the size it is
  drawn, so a large photo shown small costs little. Decoded pictures share
  256 MB; those not drawn for longest go first and are read again when
  needed. Images size like a
  browser's: natural size, `width` / `height` attributes, CSS sizes and
  min / max keep the aspect ratio; `border-radius` and `opacity` apply. A
  frame that needs more than the atlas holds empties it and paints again.
  Saving an image file reloads it (hot reload).
- Form controls are drawn and edited by the ui: text fields (text,
  password, email, ...), textareas (wrapping, Up / Down by line),
  checkboxes, radio groups (same `name` in the same form), `<label>`
  (`for=`, or wrapping the control), submit buttons. Editing: caret and
  selection with the mouse or Shift+arrows, Ctrl for words, Home / End,
  Ctrl+A / C / X / V (the system clipboard in a window), Backspace /
  Delete, `maxlength`, `readonly`, `disabled`, `placeholder`.
- `UI_EV_INPUT` fires on each edit, `UI_EV_CHANGE` when a checkbox or radio
  is toggled or a changed text field loses focus (or Enter),
  `UI_EV_SUBMIT` at the `<form>` on Enter in a text field or a click on its
  submit button. `ui_prevent_default` in a click handler keeps a checkbox
  as it was.
- Values live in the ui, not the DOM (`ui_value`, `ui_set_value`); checked
  state is the `checked` attribute, so `:checked` styles follow. Keep what
  matters in your own state: values do not survive an HTML reload (the
  profile example restores them in a `page_bind`).
- Not yet: undo, IME composition, blinking caret, a radio
  group as one Tab stop.
- Layout knows replaced elements through `layout_set_replaced`: a size
  callback (natural size, with or without an aspect ratio) and a paint
  callback for the content box; the ui and `ui_app` install theirs.

## Audio and video

```html
<video src="film.mp4" controls poster="film.jpg"></video>
<audio id="tune" loop><source src="tune.ogg"><source src="tune.mp3"></audio>
```

```c
ui_on(u, "#tune", UI_EV_MEDIA_ENDED, on_ended, &app);
ui_media_play(u, dom_get_by_id(ui_document(u), "tune"));
ui_media_state s;
ui_media_get(u, element, &s);   /* time, duration, playing, title... */
```

`ui_app` plays `<audio>` and `<video>` with `src` or `<source>`, `controls`,
`autoplay`, `loop`, `muted`, `poster` and `object-fit`. From C there are
`ui_media_play`, `_pause`, `_seek`, `_set_volume`, `_set_speed` (0.25 to 4
times, at the same pitch) and `_get`, and the events
`UI_EV_MEDIA_LOADED`, `ERROR`, `PLAY`, `PAUSE`, `ENDED` and `TIME`. Files are
local ones, from the page's folder or by absolute path. Up to eight videos
show at once. Not yet: streaming from the network, subtitles, hardware
decoding.

Two libraries do the work:

- **miniaudio** (public domain or MIT-0) is built in. It plays sound on
  Windows and Linux without further libraries, and decodes WAV, FLAC and MP3.
- **FFmpeg** (LGPL 2.1 or later) decodes all video and the other audio
  formats: MP4, WebM, MKV, OGG, AAC, Opus and more. It is not linked: its
  shared libraries are looked for when the first file is opened. Most Linux
  desktops have them (Debian and Ubuntu: `sudo apt install ffmpeg`). On
  Windows put the DLLs of an "LGPL shared" build (`avformat-62.dll`,
  `avcodec-62.dll`, `avutil-60.dll`, `swresample-6.dll`, `swscale-9.dll` for
  version 8) next to your program. If you ship them, ship FFmpeg's licence
  and say where its source is; see <https://ffmpeg.org/legal.html>. Without
  FFmpeg those files report an error and the rest works.

The library is written for FFmpeg 6.1, 7 and 8; the tests have run with 8.

`ui_app_set_fullscreen` gives the window the whole screen, `cursor: none`
hides the pointer, and `<link rel="icon">` is the window's icon.

`ui_app_pick_files` opens the system's file dialog without stopping the page:
Explorer's on Windows, the desktop's own on Linux (through its portal, or else
zenity or kdialog).

`examples/media_player` puts this together: Reel, a player laid out like VLC,
in HTML and CSS and 244 lines of C, with menus, a playlist with a search field, speed, loop,
random order, full screen with controls that hide themselves, and VLC's keys
(Space, S, N, P, M, F, L, R, T, C, `+ - =`, Ctrl+O, Ctrl+L, Ctrl+Q; the arrows
jump 10 seconds, with Shift 3, with Ctrl a minute). It lists the files of its
`media` folder and opens others through the file dialog. Its icons, two tunes
and clip were made for it and may be used freely.

It finds its files next to the program, so it can be put anywhere:

```sh
cmake --build --preset linux-release --target example_media_player
cmake --install build/linux --config Release --component player --prefix ~/apps/reel
~/apps/reel/media_player
```

## Linux notes

- Windows are X11 windows. They work on X.Org and, through Xwayland, on
  Wayland desktops; there, with fractional scaling, the compositor may
  stretch them, which looks slightly soft. A native Wayland backend would
  fit behind `plat.h`.
- The scale comes from `Xft.dpi`, which desktops set, and follows changes.
- Shortcuts go by the letter on the key, so Ctrl+A is where the layout has
  A (French included); dead keys and input methods (XIM: IBus, Fcitx) give
  text.
- The wheel moves in whole notches (no smooth touchpad scrolling yet).
- File names are case-sensitive: `href="App.css"` does not find `app.css`.

## Embedding: htmlui.dll, libhtmlui.so

The library also builds as one DLL with a frozen C ABI, for applications
and for other languages (Java FFM, Python ctypes, C#, ...):

```c
#include "htmlui.h"           /* the one header; links htmlui.lib */

static void on_save(ui *u, ui_event *ev, void *state) { ... }

int main(void) {
  ui_set_allocator(&my_allocator);       /* optional, before anything else */
  if ((htmlui_version() >> 16) != HTMLUI_VERSION_MAJOR) return 1;
  ui_app *app;
  if (htmlui_open("ui/index.html", "My app", 900, 600, HTMLUI_HOT_RELOAD,
                  &app) != UI_OK)
    return 1;
  ui_on(ui_app_ui(app), "#save", UI_EV_CLICK, on_save, &state);
  ui_app_run(app);
  ui_app_destroy(app);
}
```

- **Frozen ABI, version 1.** What `htmlui.h` and the headers it includes
  declare keeps its names, signatures, struct layouts and enum values
  through 1.x; new functions may be added in minor versions.
  `tests/embed/abi_test.c` holds the layout of every public struct and the
  value of every public constant (`abi_golden.h`). It fails, naming the
  field, if one moves, and it fails if a function declared in a public
  header is not exported. It sees the library the way an application
  does: it includes only `htmlui.h` and links only the DLL.
- **Plain C, FFI-friendly.** Opaque handles, a `void *userdata` on every
  callback, status codes, no `exit()`, nothing global but the allocator.
  The `htmlui_*` helpers take and return handles and scalars only, so a
  binding never builds a struct:
  - `htmlui_open`, to open a page;
  - `htmlui_by_id`, to find an element;
  - `htmlui_event_*`, to read an event;
  - `htmlui_text` / `htmlui_set_text`, for text;
  - `htmlui_click`, `htmlui_type` and `htmlui_key`, to drive the UI from
    tests or automation.
- **Your allocator.** `ui_set_allocator` (before the first call that
  allocates) routes every allocation through your functions: the
  library's own and those of lexbor, FreeType, HarfBuzz, SheenBidi,
  libunibreak, zlib, libpng, libjpeg-turbo, libwebp, stb_image and
  miniaudio. The Vulkan driver and FFmpeg keep their own heaps, and arenas (`ui_arena.h`) take
  address space from the OS directly.
  Strings the library returns are freed with `ui_mem_free`.
- **Threads.** A `ui_app` belongs to the thread that opened it. Handlers
  run on that thread, inside `ui_app_run` / `ui_app_step`. The allocator
  must be thread-safe, because the thread pool and the file watcher use
  it too.
- **From Java.** `examples/java_notes` is a notes app whose logic is Java.
  `HtmlUi.java` is a small binding over `java.lang.foreign` (JDK 22+): a
  `MethodHandle` per function and one upcall stub for all handlers. A
  Java exception never unwinds through C; it is rethrown once control is
  back in Java.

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

## Licence

MIT, see `LICENSE`. The libraries it is built with keep their own licences,
all of them permissive; FFmpeg (LGPL) is not part of it and is only loaded
when it is there.
