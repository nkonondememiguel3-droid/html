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
```

Or with CMake directly: `cmake --preset msvc`, `cmake --build --preset debug`,
`ctest --preset debug`.

## Layout

| Path | What |
| --- | --- |
| `parser/` | HTML parsing (lexbor, hidden behind `html_parser.h`) |
| `src/platform/` | Win32 window, events, Vulkan surface hook (`plat.h`) |
| `src/display_list/` | drawing commands (`display_list.h`) and their GPU encoding |
| `src/render/` | Vulkan renderer (`render.h`, no Vulkan types exposed); headless mode for tests and screenshots |
| `tests/` | CTest suites; `tests/support/ut.h` is the test framework |
| `examples/<name>/` | one folder per example, built as `example_<name>` |
| `scripts/` | PowerShell helpers |

## Memory checking

Every test runs between two CRT debug-heap snapshots; any block still
allocated after a passing test fails it and is dumped with its allocation
number. The ASan preset builds everything with `/fsanitize=address`, and the
`asan_canary` test must crash, which proves the sanitizer is active. Vulkan
tests run with `VK_LAYER_KHRONOS_validation` and synchronization validation,
and fail on any validation error or warning.
