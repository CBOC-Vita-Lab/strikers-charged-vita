#pragma once
// MSC_VGX_GREY_LA88: a decoded RGBA8 texture whose every texel has R == G == B is stored as LA88 (luminance, alpha) instead.
// Sampling A8L8 returns (L, L, L, A), the exact four bytes of the RGBA8 texel, so the picture is identical; the texture takes half
// the memory and half the texture-fetch bandwidth. Palette textures with an IA8 palette (C4 / C8 / C14X2), grey RGB565 / RGB5A3 /
// RGBA8 textures and decoded CMPR textures all qualify; I4 / I8 / IA4 / IA8 already take the same route from their source bytes
// (MSC_VGX_LA88).
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace vgx::greyla {

// True when every texel of n RGBA8 texels has R == G == B. Colour textures exit at their first non-grey texel.
inline bool IsGrey(const uint8_t* rgba, size_t n) {
    for (size_t i = 0; i < n; ++i, rgba += 4)
        if (rgba[0] != rgba[1] || rgba[0] != rgba[2]) return false;
    return true;
}

// (R, A) pairs of n grey RGBA8 texels.
inline void PackLA(const uint8_t* rgba, size_t n, uint8_t* la) {
    for (size_t i = 0; i < n; ++i, rgba += 4, la += 2) {
        la[0] = rgba[0];
        la[1] = rgba[3];
    }
}

// What the sampler returns for n LA88 texels, as RGBA8 bytes.
inline void ExpandLA(const uint8_t* la, size_t n, uint8_t* rgba) {
    for (size_t i = 0; i < n; ++i, la += 2, rgba += 4) {
        rgba[0] = rgba[1] = rgba[2] = la[0];
        rgba[3] = la[1];
    }
}

// Residue classification of an RGBA8 level.
struct Residue {
    bool grey = true;    // R == G == B (LA88, exact)
    bool opaque = true;  // A == 255 everywhere
    bool fits565 = true; // opaque and every channel is a 5/6-bit replica
    bool uniform = true; // one value everywhere
};

inline Residue Classify(const uint8_t* rgba, size_t n) {
    Residue r;
    if (!n) return r;
    uint32_t first;
    std::memcpy(&first, rgba, 4);
    for (size_t i = 0; i < n; ++i, rgba += 4) {
        uint32_t v;
        std::memcpy(&v, rgba, 4);
        if (v != first) r.uniform = false;
        if (rgba[0] != rgba[1] || rgba[0] != rgba[2]) r.grey = false;
        if (rgba[3] != 255) {
            r.opaque = false;
            r.fits565 = false;
        } else if (r.fits565) {
            const uint32_t rr = rgba[0], gg = rgba[1], bb = rgba[2];
            if ((((rr >> 3) << 3) | (rr >> 5)) != rr || (((gg >> 2) << 2) | (gg >> 6)) != gg || (((bb >> 3) << 3) | (bb >> 5)) != bb) r.fits565 = false;
        }
        if (!r.grey && !r.fits565 && !r.uniform) break;
    }
    return r;
}

} // namespace vgx::greyla
