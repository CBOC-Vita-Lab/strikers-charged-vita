// Host unit test for vgx_svol_stencil.h (v2.1 Domino #1: HW S8 stencil shadow volumes).
#include "../src/vgx_svol_stencil.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" void* NpHostTryNew(size_t n) { return std::malloc(n); }
extern "C" int NpHostBlockFree(void* p) { std::free(p); return 1; }

using namespace vgx;

static DrawRec MakeVolDraw(uint8_t blendEq) {
    DrawRec d{};
    d.layer = svol::kLayerShadowVolume;
    d.rs.colorWrite = 0;
    d.rs.alphaWrite = 1;
    d.rs.depthTest = 1;
    d.rs.depthWrite = 0;
    d.rs.blend = 1;
    d.rs.blendEq = blendEq;
    d.rs.blendSrc = BF_ONE;
    d.rs.blendDst = BF_ONE;
    return d;
}

static DrawRec MakeBlendDraw(uint32_t texId, uint32_t tevOff) {
    DrawRec d{};
    d.layer = svol::kLayerShadowVolumeBlend;
    d.rs.colorWrite = 1;
    d.rs.alphaWrite = 1;
    d.rs.depthTest = 0;
    d.rs.depthWrite = 0;
    d.rs.blend = 1;
    d.rs.blendEq = BE_ADD;
    d.rs.blendSrc = BF_SRC_ALPHA;
    d.rs.blendDst = BF_INV_SRC_ALPHA;
    d.texMask = 1u;
    d.tex[0].texId = texId;
    d.ublock[UB_TEV] = tevOff;
    return d;
}

static CopyTexCmd MakeAlphaCopy(uint32_t dstTex) {
    CopyTexCmd c{};
    c.texId = dstTex;
    c.src = {0, 0, 640, 448};
    c.dstW = 640;
    c.dstH = 448;
    std::memset(c.mat, 0, sizeof c.mat);
    c.mat[3][3] = 1.0f;
    return c;
}

static CmdBuf BuildValid(bool priorBreak) {
    CmdBuf b{};
    b.uni.resize(16, 0.0f);
    // REG0 = {0, 0, 0, 0x9B/255}
    b.uni[4] = 0.0f; b.uni[5] = 0.0f; b.uni[6] = 0.0f; b.uni[7] = 155.0f / 255.0f;
    if (priorBreak) {
        CopyTexCmd pre{};
        pre.texId = 77;
        b.copyTex.push_back(pre);
        b.cmds.push_back({CMD_COPY_TEX, 0});
    }
    DrawRec opaque{};
    opaque.layer = 6;
    b.draws.push_back(opaque);
    b.cmds.push_back({CMD_DRAW, static_cast<uint32_t>(b.draws.size() - 1)});

    b.draws.push_back(MakeVolDraw(BE_ADD));
    b.cmds.push_back({CMD_DRAW, static_cast<uint32_t>(b.draws.size() - 1)});
    b.draws.push_back(MakeVolDraw(BE_REVSUB));
    b.cmds.push_back({CMD_DRAW, static_cast<uint32_t>(b.draws.size() - 1)});

    b.copyTex.push_back(MakeAlphaCopy(42));
    b.cmds.push_back({CMD_COPY_TEX, static_cast<uint32_t>(b.copyTex.size() - 1)});

    b.draws.push_back(MakeBlendDraw(42, 0));
    b.cmds.push_back({CMD_DRAW, static_cast<uint32_t>(b.draws.size() - 1)});
    return b;
}

#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s\n", msg); return 1; } } while (0)

int main() {
    svol::Plan p{};
    {
        CmdBuf b = BuildValid(false);
        CHECK(svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p), "valid sequence must match");
        CHECK(p.active && !p.needPreClear && p.volDraws == 2 && p.svolTex == 42, "valid fields");
        CHECK(p.firstVolCmd == 1 && p.lastVolCmd == 2 && p.copyCmd == 3 && p.blendCmd == 4, "valid indices");
        CHECK(p.col[3] > 0.60f && p.col[3] < 0.61f, "extracted C0 alpha");
        CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, false, p), "allow=false must refuse");
    }
    {
        CmdBuf b = BuildValid(true);
        CHECK(svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p), "prior break still matches");
        CHECK(p.needPreClear, "prior break must arm needPreClear");
    }
    {
        CmdBuf b = BuildValid(false);
        // Add a later reader of texture 42 -> must fail closed!
        DrawRec later{};
        later.layer = 25;
        later.texMask = 2u;
        later.tex[1].texId = 42;
        b.draws.push_back(later);
        b.cmds.push_back({CMD_DRAW, static_cast<uint32_t>(b.draws.size() - 1)});
        CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p), "later consumer must fail closed");
    }
    {
        CmdBuf b = BuildValid(false);
        b.copyTex[0].mat[0][0] = 1.0f; // reads RGB too -> must refuse
        CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p), "non-alpha copy matrix must refuse");
    }
    {
        CmdBuf b = BuildValid(false);
        b.copyTex[0].clear.enable = 1; // copy clears EFB -> must refuse
        CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p), "copy with clear must refuse");
    }
    {
        CmdBuf b = BuildValid(false);
        b.draws[1].rs.colorWrite = 1; // shadow volume writing color -> must refuse
        CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p), "color-writing vol draw must refuse");
    }
    std::printf("PASS svol_stencil (all 6 invariant suites)\n");
    return 0;
}
