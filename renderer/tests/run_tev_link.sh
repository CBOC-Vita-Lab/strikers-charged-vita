#!/bin/bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
build=${TEST_BUILD:-$root/build/tests/tev-link}
mkdir -p "$build"
awk '/^extern "C" int vgx_vita_load_packed_shader\(/,/^}/' "$root/vita/vgx_host_vita.cpp" > "$build/picture_pack_loader.inc"
flags=(-std=c++20 -O2 -ffunction-sections -fdata-sections -I"$root/src" -I"$root/src/glstub" -I"$root/third_party" -I"$build")
if [[ $(uname -s) == Darwin ]]; then flags+=(-Wl,-dead_strip); else flags+=(-Wl,--gc-sections); fi
for name in tev_link fx_measure; do
    if [[ $name == tev_link ]]; then def=-D__VGX_VITA__; else def=; fi
    "${CXX:-clang++}" "${flags[@]}" $def "$root/tests/$name.cpp" "$root/src/vgx_shadergen.cpp" -o "$build/$name"
done
for mode in off bake packed absent bad link; do "$build/tev_link" "$mode"; done
"$build/fx_measure"
