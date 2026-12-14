#!/bin/bash
set -euo pipefail
if [[ $# -ne 3 ]]; then
  echo "usage: $0 <seed-dir-with-catalogue33-master.shl> <874a13e0.pack> <out.csv>" >&2
  exit 2
fi
R=$(cd "$(dirname "$0")/.." && pwd)
SEED=$1
PACK=$2
OUT=$3
source "$R/native/tools/seed/env_player.sh"

# vita_plan.cpp installs these defaults unless an owner setting already exists.
for kv in MSC_VGX_FS_TRIM=1 MSC_VGX_VS_TRIM=1 MSC_VGX_TEV_CANON=2 MSC_VGX_FINCLAMP=3 \
          MSC_VGX_TEX2D=1 MSC_VGX_LEANVARY=1 MSC_VGX_FS_PROJ=1 MSC_VGX_VS_NOBRANCH=1; do
  name=${kv%%=*}
  [[ -n ${!name+x} ]] || export "$kv"
done

BIN=${TMPDIR:-/tmp}/tevcompact-catalog-$$
trap 'rm -f "$BIN"' EXIT
"${CXX:-clang++}" -std=c++17 -O2 -I"$R/renderer/src" -I"$R/renderer/third_party" \
  "$R/tools/tevcompact_catalog.cpp" "$R/renderer/src/vgx_shadergen.cpp" -o "$BIN"
"$BIN" "$SEED" "$PACK" "$OUT"
