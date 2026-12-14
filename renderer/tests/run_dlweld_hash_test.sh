#!/bin/sh
set -eu
VGX=$(cd "$(dirname "$0")/.." && pwd)
BUILD=${BUILD:-${TMPDIR:-/tmp}}
CXX=${CXX:-g++}
"$CXX" -std=c++17 -O1 -Wall -Wextra -fsanitize=address,undefined -I"$VGX/third_party" \
    "$VGX/tests/dlweld_hash.cpp" -o "$BUILD/dlweld_hash"
"$BUILD/dlweld_hash"
