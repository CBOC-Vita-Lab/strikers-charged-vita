#!/bin/bash
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"
source native/tools/seed/env_player.sh
export MSC_VGX_TEV_CANON=2 MSC_VGX_FINCLAMP=3 MSC_VGX_TEX2D=1 MSC_VGX_LEANVARY=1 MSC_VGX_FS_PROJ=1
export EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1
tmp=$(mktemp -d)
trap 'rm -f "$tmp/check"; rmdir "$tmp"' EXIT
"${CXX:-g++}" -std=c++17 -O2 -Irenderer/src -Irenderer/third_party renderer/tests/tev_pixels.cpp \
    renderer/src/vgx_shadergen.cpp -o "$tmp/check" -lEGL -lGLESv2
for list in "$@"; do
    "$tmp/check" "$list"
done
