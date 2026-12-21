#!/bin/bash
# Unit & fuzz test for MemoryAllocator TLSF + Legacy modes (native/src/NL/MemAlloc.cpp + native/tools/heapguard/tlsf_unit.cpp).
# Runs on Linux x86_64 with -m32 (checking 24-byte 32-bit ABI and 18-allocator pool overflow) and natively on other hosts.
# Tests TLSF mode (default + MSC_ALLOC_TLSF_CHECK=1 invariant verifier) and Legacy mode (MSC_ALLOC_TLSF=0).
# Then a BREAK=1 mutant (one block leaked in the full drain) must FAIL, proving the drain checks bite.
set -euo pipefail
NATIVE=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${TEST_BUILD:-$(mktemp -d)}
FLAGS=(-std=gnu++11 -O1 -g -w -fno-exceptions -fno-rtti -fno-strict-aliasing -fwrapv -funsigned-char -include np/compat.h
       -DNP_TARGET_HOST32=1 -DNP_NATIVE=1 -DNP_DISC_HOST_ORDER=1 -DBUILD_VERSION=0 -DVERSION_R4QE01 -DNDEBUG=1
       -Iplatform/gx/include -I. -Iinclude -Ilibs/RVL_SDK/include -Iref/RVL_SDK -Ilibs/Runtime/include -Iplatform/sdk/include -idirafter libs/MSL_C/include)
LINK_FLAGS=()
if [ "$(uname -s)" = "Linux" ] && [ "$(uname -m)" = "x86_64" ]; then
  FLAGS=(-m32 "${FLAGS[@]}")
  LINK_FLAGS=(-m32)
fi
# MemAlloc.cpp names StandardAllocator/VirtualAllocator (nlMemory.cpp) and NpFatalNote (platform layer) as weak externs,
# none linked here: ELF resolves an undefined weak to 0; Mach-O needs to be told the symbols may stay undefined.
if [ "$(uname -s)" = "Darwin" ]; then
  LINK_FLAGS+=(-Wl,-U,_StandardAllocator -Wl,-U,_VirtualAllocator -Wl,-U,_NpFatalNote)
fi
if [ -d /usr/include/x86_64-linux-gnu ]; then FLAGS+=(-idirafter /usr/include/x86_64-linux-gnu); fi
cd "$NATIVE"
clang++ "${FLAGS[@]}" -c src/NL/MemAlloc.cpp -o "$OUT/MemAlloc.cpp.o"
clang++ "${FLAGS[@]}" -c tools/heapguard/tlsf_unit.cpp -o "$OUT/tlsf_unit.cpp.o"
clang++ "${FLAGS[@]}" -DBREAK=1 -c tools/heapguard/tlsf_unit.cpp -o "$OUT/tlsf_unit_break.cpp.o"
clang++ ${LINK_FLAGS[@]+"${LINK_FLAGS[@]}"} "$OUT/MemAlloc.cpp.o" "$OUT/tlsf_unit.cpp.o" -o "$OUT/tlsf_unit"
clang++ ${LINK_FLAGS[@]+"${LINK_FLAGS[@]}"} "$OUT/MemAlloc.cpp.o" "$OUT/tlsf_unit_break.cpp.o" -o "$OUT/tlsf_unit_break"
MSC_ALLOC_TLSF=1 "$OUT/tlsf_unit"
MSC_ALLOC_TLSF=1 MSC_ALLOC_TLSF_CHECK=1 "$OUT/tlsf_unit"
MSC_ALLOC_TLSF=0 "$OUT/tlsf_unit"
for mode in "MSC_ALLOC_TLSF=1" "MSC_ALLOC_TLSF=0"; do
  if env "$mode" "$OUT/tlsf_unit_break" >"$OUT/break.log" 2>&1; then
    echo "FAILED: tlsf_unit BREAK=1 mutant passed ($mode); the full-drain checks do not catch a leaked block" >&2
    exit 1
  fi
  grep -q "full drain" "$OUT/break.log" || { echo "FAILED: tlsf_unit BREAK=1 mutant failed for an unexpected reason ($mode)" >&2; cat "$OUT/break.log" >&2; exit 1; }
done
echo "passed: tlsf_unit mutant BREAK=1 is caught (TLSF and Legacy)"
