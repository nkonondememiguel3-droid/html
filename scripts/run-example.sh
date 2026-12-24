#!/usr/bin/env bash
# Builds and launches an example from examples/<name> on Linux, from its own
# folder so it finds its HTML/CSS files.
#
#   ./scripts/run-example.sh --list
#   ./scripts/run-example.sh hello_world_app
#   ./scripts/run-example.sh --release conc_pages --pages 1000
#   ./scripts/run-example.sh --asan todo --selftest
#
# Options for this script come before the name, the example's own after it.
# A folder with a Main.java runs with JDK 22 or newer (JAVA_HOME, then
# /usr/lib/jvm and /opt).
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

is_example() {
  [ -f "$root/examples/$1/main.c" ] || [ -f "$root/examples/$1/app.c" ] || [ -f "$root/examples/$1/CMakeLists.txt" ]
}

list() {
  for dir in "$root"/examples/*/; do
    dir="$(basename "$dir")"
    if is_example "$dir"; then echo "  $dir"; fi
  done
}

configure=linux preset=linux-debug config=Debug
while [ $# -gt 0 ]; do
  case "$1" in
    --asan) configure=linux-asan preset=linux-asan ;;
    --release) preset=linux-release config=Release ;;
    --list) echo "Available examples:"; list; exit 0 ;;
    -*) echo "unknown option: $1 (see the top of $0)" >&2; exit 2 ;;
    *) break ;;
  esac
  shift
done
name="${1:-}"
if [ -z "$name" ] || ! is_example "$name"; then
  echo "Usage: $0 [--release | --asan] <example> [its options]" >&2
  echo "Available examples:" >&2
  list >&2
  exit 1
fi
shift

cd "$root"
# Configuring again picks up newly added example folders.
cmake --preset "$configure" > /dev/null
cmake --build --preset "$preset" --target "example_$name"

# The validation layer of a Vulkan SDK whose setup-env.sh was not run.
glslc="$(sed -n 's/^Vulkan_GLSLC_EXECUTABLE:FILEPATH=//p' "build/$configure/CMakeCache.txt")"
layers="$(realpath -m "$(dirname "$glslc")/../share/vulkan/explicit_layer.d")"
if [ -d "$layers" ] && [[ ":${VK_ADD_LAYER_PATH:-}:" != *":$layers:"* ]]; then
  export VK_ADD_LAYER_PATH="${VK_ADD_LAYER_PATH:+$VK_ADD_LAYER_PATH:}$layers"
fi

cd "$root/examples/$name"
if [ -f Main.java ]; then
  if [ "$configure" = linux-asan ]; then
    echo "Java examples cannot use --asan" >&2
    exit 1
  fi
  best= best_major=21
  for dir in "${JAVA_HOME:-}" /usr/lib/jvm/* /opt/*; do
    [ -f "$dir/release" ] && [ -x "$dir/bin/java" ] || continue
    major="$(sed -n 's/^JAVA_VERSION="\([0-9]*\).*/\1/p' "$dir/release")"
    if [ -n "$major" ] && [ "$major" -gt "$best_major" ]; then
      best="$dir/bin/java" best_major="$major"
    fi
  done
  if [ -z "$best" ]; then
    echo "No JDK 22 or newer found (set JAVA_HOME)." >&2
    exit 1
  fi
  exec "$best" --enable-native-access=ALL-UNNAMED \
    "-Dhtmlui.dll=$root/build/$configure/bin/$config/libhtmlui.so" Main.java "$@"
fi
exec "$root/build/$configure/examples/$config/$name" "$@"
