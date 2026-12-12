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
```

Or with CMake directly: `cmake --preset msvc`, `cmake --build --preset debug`,
`ctest --preset debug`.

## Layout

| Path | What |
| --- | --- |
| `src/dom/` | document tree over lexbor (`dom.h`, no lexbor types exposed): parsing, navigation, attributes, classes, id/class lookup, edits, dirty flags |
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
