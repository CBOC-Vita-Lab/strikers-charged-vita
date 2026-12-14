#!/bin/bash
set -euo pipefail
VGX=$(cd "$(dirname "$0")/.." && pwd)
BUILD=${TEST_BUILD:-/tmp/vgx-tests}
mkdir -p "$BUILD"
clang++ -std=c++20 -O2 -Wall -Wextra -I"$VGX/src" "$VGX/tests/texture_i4_fast.cpp" "$VGX/src/vgx_texdecode.cpp" -o "$BUILD/texture_i4_fast"
"$BUILD/texture_i4_fast"
