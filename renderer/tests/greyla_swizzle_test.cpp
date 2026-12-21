// Unit & integration test for vgx_greyla.h (IsGrey, PackLA, ExpandLA, Classify),
// MSC_VGX_GREY_LA88=0|1|2 (including MSC_VGX_TEX16 TF_RGBA8 guard), and TexMemo2
// 1024-entry O(1) CI/TLUT memoization with g_tlutLoadGen invalidation.
#include "vgx_greyla.h"
#include "vgx_guestmem.h"
#include "vgx_hle.h"
#include "vgx_state.h"
#include "vgx_texdecode.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace vgx {
State g;
uint32_t g_gxd = kGxdDefault;
void GxdInit() {}
bool LogEnabled() { return false; }
namespace {
CmdBuf g_buf;
uint64_t g_frame = 1;
} // namespace
CmdBuf& Pending() { return g_buf; }
uint64_t CurrentFrame() { return g_frame; }
const char* ShaderListPath() { return ""; }
namespace stats {
Frame g_f;
Frame& Cur() { return g_f; }
void TexFormat(uint32_t, uint16_t, uint16_t, bool) {}
void TexLive(int32_t, int64_t) {}
void Note(const char*) {}
} // namespace stats
namespace cutlearn {
std::atomic<uint32_t> g_phase{0}, g_stadium{0xFFFFFFFFu}, g_matchIdx{0};
} // namespace cutlearn
} // namespace vgx

namespace {

int g_failures = 0;

void Check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

alignas(4096) uint8_t g_ram[65536];

// Encode an RGBA8 4x4 tiled GX texture (format 6) where every texel has (r, g, b, a).
void FillGxRgba8(uint8_t* dst, uint32_t w, uint32_t h, bool grey) {
    // GX RGBA8 tile = 4x4 texels: 32 bytes AR pairs, then 32 bytes GB pairs.
    const uint32_t tilesX = (w + 3) / 4, tilesY = (h + 3) / 4;
    uint8_t* out = dst;
    for (uint32_t ty = 0; ty < tilesY; ++ty) {
        for (uint32_t tx = 0; tx < tilesX; ++tx) {
            uint8_t* ar = out;
            uint8_t* gb = out + 32;
            for (uint32_t y = 0; y < 4; ++y) {
                for (uint32_t x = 0; x < 4; ++x) {
                    const uint32_t px = tx * 4 + x, py = ty * 4 + y;
                    const uint8_t l = static_cast<uint8_t>((px * 13 + py * 29) & 0xFFu);
                    const uint8_t a = static_cast<uint8_t>((px * 7 + py * 11 + 64) & 0xFFu);
                    const uint8_t r = l;
                    const uint8_t g = grey ? l : static_cast<uint8_t>(l ^ 0x55u);
                    const uint8_t b = grey ? l : static_cast<uint8_t>(l ^ 0xAAu);
                    const uint32_t idx = (y * 4 + x) * 2;
                    ar[idx] = a;
                    ar[idx + 1] = r;
                    gb[idx] = g;
                    gb[idx + 1] = b;
                }
            }
            out += 64;
        }
    }
}

// Fill a C8 (format 9) 8x4-tiled texture (each byte is palette index 0..255).
void FillGxC8(uint8_t* dst, uint32_t w, uint32_t h) {
    const uint32_t n = vgx::TexLevelSize(w, h, 9);
    for (uint32_t i = 0; i < n; ++i) dst[i] = static_cast<uint8_t>((i * 37u + 13u) & 0xFFu);
}

// Fill an IA8 TLUT (format 0, 256 big-endian 16-bit entries: hi=alpha, lo=intensity).
void FillIa8Tlut(uint8_t* dst, uint8_t salt) {
    for (uint32_t i = 0; i < 256; ++i) {
        dst[i * 2] = static_cast<uint8_t>((i ^ salt) & 0xFFu);         // alpha
        dst[i * 2 + 1] = static_cast<uint8_t>((i + salt * 3) & 0xFFu); // intensity
    }
}

vgx::TexObj MakeTex(const void* data, uint16_t w, uint16_t h, uint32_t fmt, uint32_t tlut = 0, bool mip = false) {
    vgx::TexObj o{};
    o.data = data;
    o.width = w;
    o.height = h;
    o.format = fmt;
    o.wrapS = 0;
    o.wrapT = 0;
    o.minFilter = mip ? vgx::FILT_LIN_MIP_LIN : vgx::FILT_LINEAR;
    o.magFilter = vgx::FILT_LINEAR;
    o.mipmap = mip ? 1 : 0;
    o.maxLod = mip ? 3.0f : 0.0f;
    o.tlut = tlut;
    o.dataVersion = 1;
    o.magic = 0x76677854u;
    return o;
}

void TestGreyLaPure() {
    using namespace vgx::greyla;
    for (size_t n : {size_t(1), size_t(7), size_t(16), size_t(257), size_t(4096)}) {
        std::vector<uint8_t> rgba(n * 4), la(n * 2), back(n * 4);
        for (size_t i = 0; i < n; ++i) {
            const uint8_t l = static_cast<uint8_t>((i * 73u + 19u) & 0xFFu);
            const uint8_t a = static_cast<uint8_t>((i * 41u + 7u) & 0xFFu);
            rgba[i * 4 + 0] = l;
            rgba[i * 4 + 1] = l;
            rgba[i * 4 + 2] = l;
            rgba[i * 4 + 3] = a;
        }
        Check(IsGrey(rgba.data(), n), "pure grey buffer detected");
        PackLA(rgba.data(), n, la.data());
        ExpandLA(la.data(), n, back.data());
        Check(back == rgba, "ExpandLA(PackLA(rgba)) is bit-identical to rgba");

        // Mutate first, middle, and last pixel's G or B channel -> IsGrey must return false!
        for (size_t pos : {size_t(0), n / 2, n - 1}) {
            rgba[pos * 4 + 1] ^= 1u;
            Check(!IsGrey(rgba.data(), n), "mutated G channel rejected by IsGrey");
            rgba[pos * 4 + 1] ^= 1u;
            rgba[pos * 4 + 2] ^= 1u;
            Check(!IsGrey(rgba.data(), n), "mutated B channel rejected by IsGrey");
            rgba[pos * 4 + 2] ^= 1u;
        }
    }

    // Verify Classify() on uniform opaque 565-compatible grey vs translucent color
    const uint8_t greyOpaque565[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const Residue r1 = Classify(greyOpaque565, 2);
    Check(r1.grey && r1.opaque && r1.fits565 && r1.uniform, "Classify white opaque");
    const uint8_t colorTrans[8] = {10, 20, 30, 128, 10, 20, 30, 128};
    const Residue r2 = Classify(colorTrans, 2);
    Check(!r2.grey && !r2.opaque && !r2.fits565 && r2.uniform, "Classify translucent color");
}

void TestCacheAndCiMemo(int greyMode) {
    using namespace vgx;
    g_buf.clear();

    uint8_t* texGrey = g_ram + 0;      // 16x16 RGBA8 = 1024 B
    uint8_t* texColor = g_ram + 4096;  // 16x16 RGBA8 = 1024 B
    uint8_t* texMip = g_ram + 8192;    // 16x16 RGBA8 mipmapped (~1364 B)
    uint8_t* texCi = g_ram + 16384;    // 16x16 C8 = 256 B
    uint8_t* tlutA = g_ram + 20480;    // 256 * 2 = 512 B (IA8 grey palette!)
    uint8_t* tlutB = g_ram + 24576;    // 256 * 2 = 512 B (different IA8 palette!)

    FillGxRgba8(texGrey, 16, 16, true);
    FillGxRgba8(texColor, 16, 16, false);
    FillGxRgba8(texMip, 16, 16, true);
    FillGxRgba8(texMip + 1024, 8, 8, true);
    FillGxRgba8(texMip + 1280, 4, 4, true);
    FillGxC8(texCi, 16, 16);
    FillIa8Tlut(tlutA, 0x11);
    FillIa8Tlut(tlutB, 0x77);
    hle::NotifyGuestWrite(g_ram, sizeof g_ram);

    // 1. Grey non-mipmapped RGBA8
    g.tex[0].obj = MakeTex(texGrey, 16, 16, 6);
    g.tex[0].valid = true;
    TexBind b{};
    uint16_t w = 0, h = 0;
    Check(ResolveTexture(0, b, w, h), "ResolveTexture grey RGBA8");
    Check(g_buf.uploads.size() == 1, "grey RGBA8 queued 1 upload");
    {
        const TexUpload& up = g_buf.uploads.back();
        if (greyMode == 0) {
            Check(up.format == TF_RGBA8 && up.levels[0].size() == 16u * 16u * 4u, "mode=0 keeps grey RGBA8 as TF_RGBA8");
        } else {
            Check(up.format == TF_LA88 && up.levels[0].size() == 16u * 16u * 2u, "mode=1/2 packs grey RGBA8 as TF_LA88 (and TEX16 guard preserves it)");
            // Verify expanded LA88 matches fresh RGBA8 decode byte-for-byte!
            std::vector<uint8_t> ref(16u * 16u * 4u), expanded(16u * 16u * 4u);
            DecodeTexture(texGrey, 16, 16, 6, nullptr, 0, 0, ref.data());
            greyla::ExpandLA(up.levels[0].data(), 16u * 16u, expanded.data());
            Check(expanded == ref, "uploaded TF_LA88 expands bit-identically to RGBA8 decode");
        }
    }

    // 2. Color non-mipmapped RGBA8 stays non-LA88
    g.tex[0].obj = MakeTex(texColor, 16, 16, 6);
    g.tex[0].valid = true;
    Check(ResolveTexture(0, b, w, h), "ResolveTexture color RGBA8");
    Check(g_buf.uploads.size() == 2, "color RGBA8 queued upload");
    Check(g_buf.uploads.back().format != TF_LA88, "color RGBA8 never converted to TF_LA88");

    // 2b. Opaque 565-compatible pure grey (all 0xFF): fits BOTH LA88 and RGB565.
    // With MSC_VGX_TEX16=1 + MSC_VGX_GREY_LA88=1/2, GREY_LA88 runs first and TEX16 guard (up.format == TF_RGBA8)
    // must NOT overwrite TF_LA88 or read out-of-bounds on the 2-byte LA88 buffer!
    uint8_t* texWhite = g_ram + 32768;
    std::memset(texWhite, 0xFF, 1024);
    hle::NotifyGuestWrite(texWhite, 1024);
    g.tex[0].obj = MakeTex(texWhite, 16, 16, 6);
    g.tex[0].valid = true;
    Check(ResolveTexture(0, b, w, h), "ResolveTexture white 565-compatible RGBA8");
    Check(g_buf.uploads.size() == 3, "white RGBA8 queued upload");
    if (greyMode == 0) {
        Check(g_buf.uploads.back().format == TF_RGB565, "mode=0 lets MSC_VGX_TEX16 pack white RGBA8 as TF_RGB565");
    } else {
        Check(g_buf.uploads.back().format == TF_LA88 && g_buf.uploads.back().levels[0].size() == 16u * 16u * 2u,
              "mode=1/2 packs white RGBA8 as TF_LA88 and TEX16 guard leaves it untouched");
    }

    // 3. Mipmapped grey RGBA8 stays RGBA8 (not converted to TF_LA88)
    g.tex[0].obj = MakeTex(texMip, 16, 16, 6, 0, true);
    g.tex[0].valid = true;
    Check(ResolveTexture(0, b, w, h), "ResolveTexture mipmapped grey RGBA8");
    Check(g_buf.uploads.size() == 4, "mipmapped grey RGBA8 queued upload");
    Check(g_buf.uploads.back().format == TF_RGBA8, "mipmapped grey RGBA8 stays TF_RGBA8");

    // 4. CI8 texture with IA8 TLUT -> tests BOTH grey LA88 conversion AND O(1) TexMemo2 CI/TLUT path!
    g.tlut[0].obj = TlutObj{tlutA, 0 /* IA8 */, 256, 0, 1};
    g.tlut[0].valid = true;
    ++g_tlutLoadGen;
    g.tex[1].obj = MakeTex(texCi, 16, 16, 9, 0);
    g.tex[1].valid = true;
    TexBind bCi1{};
    Check(ResolveTexture(1, bCi1, w, h), "ResolveTexture CI8 + TLUT A");
    Check(g_buf.uploads.size() == 5, "CI8 + TLUT A uploaded");
    if (greyMode != 0) {
        Check(g_buf.uploads.back().format == TF_LA88, "CI8 with IA8 palette packs as TF_LA88 under MSC_VGX_GREY_LA88");
    }

    // Repeat bind -> must hit TexMemo2 (verified against ResolveTextureImpl under MSC_VGX_TEXMEMO=2!)
    TexBind bCi1Again{};
    Check(ResolveTexture(1, bCi1Again, w, h), "ResolveTexture CI8 repeat hit");
    Check(bCi1Again.texId == bCi1.texId, "CI8 repeat returns same texId");

    // Change TLUT 0 (simulating R_TLUT bumping g_tlutLoadGen) -> TexMemo2 MUST invalidate and resolve new texId!
    g.tlut[0].obj = TlutObj{tlutB, 0 /* IA8 */, 256, 0, 2};
    g.tlut[0].valid = true;
    ++g_tlutLoadGen;
    TexBind bCi2{};
    Check(ResolveTexture(1, bCi2, w, h), "ResolveTexture CI8 + TLUT B");
    Check(bCi2.texId != bCi1.texId, "TLUT change invalidates TexMemo2 and yields distinct texId");
    Check(g_buf.uploads.size() == 6, "CI8 + TLUT B uploaded");

    // Repeat bind with TLUT B -> hits TexMemo2 cleanly
    TexBind bCi2Again{};
    Check(ResolveTexture(1, bCi2Again, w, h), "ResolveTexture CI8 + TLUT B repeat");
    Check(bCi2Again.texId == bCi2.texId, "CI8 + TLUT B repeat returns same texId");

    // InvalidateAllTextures() bumps g_tlutLoadGen -> next bind re-validates without mismatch
    const uint32_t genBefore = g_tlutLoadGen;
    InvalidateAllTextures();
    Check(g_tlutLoadGen != genBefore, "InvalidateAllTextures bumps g_tlutLoadGen");
    TexBind bCi2PostInv{};
    Check(ResolveTexture(1, bCi2PostInv, w, h), "ResolveTexture CI8 post-InvalidateAllTextures");
    Check(bCi2PostInv.texId == bCi2.texId, "CI8 post-InvalidateAllTextures keeps valid texId");

    TexCacheReport(stdout);
}

} // namespace

int main(int argc, char** argv) {
    const int greyMode = argc > 1 ? std::atoi(argv[1]) : 0;
    char buf[8];
    std::snprintf(buf, sizeof buf, "%d", greyMode);
    setenv("MSC_VGX_GREY_LA88", buf, 1);
    setenv("MSC_VGX_LA88", "1", 1);
    setenv("MSC_VGX_TEX16", "1", 1);
    setenv("MSC_VGX_TEX16_MIN", "0", 1); // exercise TEX16 right after GREY_LA88 even on 16x16 textures!
    setenv("MSC_VGX_TEXMEMO", "2", 1);   // verify mode: every memo hit checked against full path!

    vgx::hle::RegisterGuestRam(g_ram, sizeof g_ram);
    TestGreyLaPure();
    TestCacheAndCiMemo(greyMode);

    if (g_failures) {
        std::fprintf(stderr, "greyla_swizzle_test (mode=%d): %d FAILURES\n", greyMode, g_failures);
        return 1;
    }
    std::printf("greyla_swizzle_test (mode=%d): ALL PASSED\n", greyMode);
    return 0;
}
