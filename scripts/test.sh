#!/usr/bin/env bash
# Builds and runs the test suite on Linux.
#
#   ./scripts/test.sh                 # Debug
#   ./scripts/test.sh --asan          # Debug + address, UB and leak sanitizers
#   ./scripts/test.sh --release
#   ./scripts/test.sh --label unit    # only tests labelled "unit"
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

configure=linux preset=linux-debug label=()
while [ $# -gt 0 ]; do
  case "$1" in
    --asan) configure=linux-asan preset=linux-asan ;;
    --release) preset=linux-release ;;
    --label)
      [ $# -ge 2 ] || { echo "--label needs a name" >&2; exit 2; }
      label=(-L "$2")
      shift
      ;;
    *) echo "unknown option: $1 (see the top of $0)" >&2; exit 2 ;;
  esac
  shift
done

cmake --preset "$configure" > /dev/null
cmake --build --preset "$preset"
ctest --preset "$preset" "${label[@]}"
