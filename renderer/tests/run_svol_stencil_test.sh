#!/bin/bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${TMPDIR:-/tmp}/svol_stencil_test"
mkdir -p "$OUT"
${CXX:-clang++} -std=c++17 -O2 -Wall -Wextra -Werror -I"$ROOT/renderer/src" "$ROOT/renderer/tests/svol_stencil.cpp" -o "$OUT/svol_stencil"
"$OUT/svol_stencil"
