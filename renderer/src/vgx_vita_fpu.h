// Off-Core-0 VFP Flush-to-Zero (FZ, bit 24) + Default-NaN (DN, bit 25) for PS Vita
// render/decode threads. Eliminates slow Cortex-A9 VFP denormal traps without ever
// touching Core 0 (preserves exact PowerPC/IEEE denormal determinism for lockstep).
// Opt-out: MSC_VITA_RENDER_FZ=0.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace vgx {

inline void VitaRenderFpuInit() {
#if defined(__vita__) && defined(__ARM_FP)
    const char* e = std::getenv("MSC_VITA_RENDER_FZ");
    if (e && std::strcmp(e, "0") == 0) return;
    uint32_t v;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(v));
    v |= (1u << 24) | (1u << 25);
    __asm__ volatile("vmsr fpscr, %0" : : "r"(v));
#endif
}

} // namespace vgx
