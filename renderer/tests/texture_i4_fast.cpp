#include "vgx_texdecode.h"

#include <chrono>
#include <cstdio>
#include <vector>

namespace vgx { uint32_t g_gxd = 0x3FFFFFFFu; }

static void Reference(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* dst) {
    for (uint32_t ty = 0; ty < h; ty += 8)
        for (uint32_t tx = 0; tx < w; tx += 8)
            for (uint32_t y = 0; y < 8; ++y)
                for (uint32_t x = 0; x < 8; x += 2, ++src) {
                    const uint8_t values[2] = {static_cast<uint8_t>((*src >> 4) * 17), static_cast<uint8_t>((*src & 15) * 17)};
                    for (uint32_t i = 0; i < 2; ++i) {
                        const uint32_t px = tx + x + i, py = ty + y;
                        if (px >= w || py >= h) continue;
                        for (uint32_t c = 0; c < 4; ++c) dst[(static_cast<size_t>(py) * w + px) * 4 + c] = values[i];
                    }
                }
}

int main() {
    uint32_t seed = 0x9e3779b9u;
    for (uint32_t fmt : {0u, 1u}) for (uint32_t h = 1; h <= 33; ++h) for (uint32_t w = 1; w <= 33; ++w) {
        std::vector<uint8_t> src(vgx::TexLevelSize(w, h, fmt) + 1), la(w * h * 2), gray(w * h + 2, 0xCA);
        for (uint8_t& v : src) { seed = seed * 1664525u + 1013904223u; v = seed >> 24; }
        if (!vgx::DecodeTextureLA88(src.data() + 1, w, h, fmt, la.data()) ||
            !vgx::DecodeIntensity(src.data() + 1, w, h, fmt, gray.data() + 1)) return 2;
        for (size_t i = 0; i < w * h; ++i)
            if (gray[i + 1] != la[i * 2] || gray[i + 1] != la[i * 2 + 1]) return 3;
        if (gray.front() != 0xCA || gray.back() != 0xCA) return 4;
    }
    std::puts("I4/I8 direct vs LA88: 2178 whole and clipped cases match");
    const uint32_t sizes[][2] = {{8, 8}, {16, 24}, {256, 256}, {15, 17}, {1, 1}, {33, 9}};
    unsigned checked = 0;
    for (const auto& size : sizes) {
        const uint32_t w = size[0], h = size[1];
        std::vector<uint8_t> src(vgx::TexLevelSize(w, h, 0));
        for (uint8_t& b : src) { seed = seed * 1664525u + 1013904223u; b = static_cast<uint8_t>(seed >> 24); }
        std::vector<uint8_t> expected(static_cast<size_t>(w) * h * 4 + 16, 0xA5), actual(expected.size(), 0xA5);
        Reference(src.data(), w, h, expected.data());
        vgx::DecodeTexture(src.data(), w, h, 0, nullptr, 0, 0, actual.data());
        if (actual != expected) { std::fprintf(stderr, "I4 mismatch %ux%u\n", w, h); return 1; }
        ++checked;
    }

    const uint32_t w = 256, h = 256;
    std::vector<uint8_t> src(vgx::TexLevelSize(w, h, 0)), dst(static_cast<size_t>(w) * h * 4);
    for (uint8_t& b : src) { seed = seed * 1664525u + 1013904223u; b = static_cast<uint8_t>(seed >> 24); }
    constexpr unsigned iterations = 300;
    auto run = [&](bool fast) {
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < iterations; ++i) {
            if (fast) vgx::DecodeTexture(src.data(), w, h, 0, nullptr, 0, 0, dst.data());
            else Reference(src.data(), w, h, dst.data());
        }
        return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    };
    const auto fastUs = run(true), refUs = run(false);
    std::printf("I4 fast path: %u exact dimensions; 256x256 x%u: optimized %lld us, reference %lld us\n",
                checked, iterations, static_cast<long long>(fastUs), static_cast<long long>(refUs));
    return 0;
}
