// c++ -std=c++17 -O2 draw_init.cpp ; repeat with -DVGX_NO_NEON on ARM.
#include "../src/vgx_cmd.h"
#include <cassert>
#include <type_traits>

using namespace vgx;

static void CheckCopy(unsigned n, unsigned srcOffset, unsigned dstOffset) {
    uint8_t src[4 * 384 + 16], dst[sizeof src], expected[sizeof src];
    for (unsigned i = 0; i < sizeof src; ++i) src[i] = static_cast<uint8_t>(i * 17 + n);
    std::memset(dst, 0xAA, sizeof dst);
    std::memset(expected, 0xAA, sizeof expected);
    std::memcpy(expected + dstOffset, src + srcOffset, 4 * n);
    CopyWords(dst + dstOffset, src + srcOffset, n);
    assert(std::memcmp(dst, expected, sizeof dst) == 0);
    std::memset(dst, 0xAA, sizeof dst);
    CopyUniform(dst + dstOffset, src + srcOffset, n * 4);
    assert(std::memcmp(dst, expected, sizeof dst) == 0);
    assert(SameWords(dst + dstOffset, src + srcOffset, n));
    for (unsigned i = 0; i < 4 * n; ++i) {
        dst[dstOffset + i] ^= 1;
        assert(!SameWords(dst + dstOffset, src + srcOffset, n));
        dst[dstOffset + i] ^= 1;
    }
}

int main() {
    static_assert(std::is_trivially_copyable<DrawRec>::value);
    uint32_t blocks[UB_COUNT] = {17, 29, kNoBlock, 47, 51, 63};
    RenderState state;
    state.blend = 1;
    state.vpX = -3.5f;
    state.scW = 123;
    TexBind bindings[8];
    for (unsigned i = 0; i < 8; ++i) {
        bindings[i].texId = 100 + i;
        bindings[i].wrapS = i % 3;
        bindings[i].minFilter = i % 6;
    }
    std::vector<DrawRec> draws;
    for (int i = 0; i < 16; ++i) draws.emplace_back(blocks, state, bindings);
    for (const auto& d : draws) {
        assert(std::memcmp(d.ublock, blocks, sizeof blocks) == 0);
        assert(std::memcmp(&d.rs, &state, sizeof state) == 0);
        assert(std::memcmp(d.tex, bindings, sizeof bindings) == 0);
        assert(!d.vbuf && !d.vtxOffset && !d.vtxCount && !d.idxOffset && !d.idxCount && !d.vtxFirst && !d.vchunk);
        assert(!d.vsId && !d.fsId && !d.texMask && !d.layoutMask && d.prim == PRIM_TRIANGLES);
        assert(d.skinBlock == kNoBlock && !d.cls && !d.layer && !d.fx);
    }
    const DrawRec empty{};
    for (auto off : empty.ublock) assert(off == kNoBlock);
    for (auto t : empty.tex) assert(!t.texId && t.minFilter == FILT_LINEAR);
    for (unsigned off = 0; off < 16; ++off) {
        for (unsigned n = 0; n < 68; ++n) CheckCopy(n, off, 15 - off);
        for (auto n : kUbSize) CheckCopy(n, off, off);
    }
    std::puts("draw_init: draw records, copies, and comparisons passed");
}
