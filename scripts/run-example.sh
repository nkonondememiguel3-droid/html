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
# A folder with a Main.java runs with JDK 22 or newer (JAVA_HOME, then /usr/lib/jvm and /opt).
set -eu -o pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# isExample takes one argument ($1).
isExample() {
  [ -f "$root/examples/$1/main.c" ] || [ -f "$root/examples/$1/app.c" ] || [ -f "$root/examples/$1/CMakeLists.txt" ]
}

list() {
  for dir in "$root"/examples/*/; do
    dir="$(basename "$dir")"

    if isExample "$dir";
    then
      echo "  $dir";
    fi
  done
}

configure=linux preset=linux-debug config=Debug

# check if the number of arguments($#) passed to the script is greater than 0.
while [ $# -gt 0 ];
do
  case "$1" in
    --asan)
      configure=linux-asan preset=linux-asan
      ;;

    --release)
      preset=linux-release config=Release
      ;;

    --list)
      echo "Available examples:"; list; exit 0
      ;;

      # in case of an unknown option, we redirect the stdout to stderr file descriptor.
      # $0 is the script filename.
    -*) echo "unknown option: $1 (see the top of $0)" 1>&2; exit 2
      ;;

    *) break
      ;;
  esac

  # advanced to the next argument.
  shift
done

# name takes the second parameter or '-'.
name="${1:-}"

# check if the $name is empty hence the second argument was not set.
if [ -z "$name" ] || ! isExample "$name"; then
  echo "Usage: $0 [--release | --asan] <example> [its options]" 1>&2

  echo "Available examples:" 1>&2
  list 1>&2

  exit 1
fi

# advanced to the next argument.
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

# and we execute the example.
exec "$root/build/$configure/examples/$config/$name" "$@"

