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
    // 7. 0-volume shadow pass: refused when initialAlphaZero=false and no in-buffer full-EFB zero-alpha clear.
    {
        CmdBuf b{};
        DrawRec opaque{};
        opaque.layer = 6;
        opaque.rs.colorWrite = 1;
        opaque.rs.alphaWrite = 0;
        b.draws.push_back(opaque);
        b.cmds.push_back({CMD_DRAW, 0});
        b.copyTex.push_back(MakeAlphaCopy(42));
        b.cmds.push_back({CMD_COPY_TEX, 0});
        b.draws.push_back(MakeBlendDraw(42, 0));
        b.cmds.push_back({CMD_DRAW, 1});
        CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p, nullptr, false),
              "0-vol must refuse when initialAlphaZero=false");
        CHECK(svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p, nullptr, true),
              "0-vol must allow when initialAlphaZero=true");
        CHECK(p.active && p.volDraws == 0 && p.firstVolCmd == -1 && p.lastVolCmd == -1 && p.copyCmd == 1 && p.blendCmd == 2,
              "0-vol plan fields");
    }
    // 8. 0-volume shadow pass: explicit full-EFB alpha=0 clear (after an earlier alpha write) enables elision; partial or elided-only refuses.
    {
        CmdBuf b{};
        DrawRec alphaDraw{};
        alphaDraw.layer = 6;
        alphaDraw.rs.colorWrite = 1;
        alphaDraw.rs.alphaWrite = 1;
        b.draws.push_back(alphaDraw);
        b.cmds.push_back({CMD_DRAW, 0});

        CopyTexCmd clr{};
        clr.skip = true;
        clr.src = {0, 0, 640, 448};
        clr.clear.enable = true;
        clr.clear.alpha = true;
        clr.clear.rgba[3] = 0.0f;
        b.copyTex.push_back(clr);
        b.cmds.push_back({CMD_COPY_TEX, 0});

        b.copyTex.push_back(MakeAlphaCopy(42));
        b.cmds.push_back({CMD_COPY_TEX, 1});
        b.draws.push_back(MakeBlendDraw(42, 0));
        b.cmds.push_back({CMD_DRAW, 1});
        CHECK(svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p, nullptr, false),
              "0-vol must allow after full-EFB clearA=0");
        CHECK(p.active && p.volDraws == 0 && p.copyCmd == 2 && p.blendCmd == 3, "0-vol after clear fields");

        // Partial rect clear must refuse:
        b.copyTex[0].src = {0, 0, 320, 448};
        CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p, nullptr, false),
              "0-vol must refuse after partial-EFB clearA=0");

        // Elided clear (clear.enable=false) without initialAlphaZero must refuse:
        b.copyTex[0].src = {0, 0, 640, 448};
        b.copyTex[0].clear.enable = false;
        b.copyTex[0].clearElided = true;
        CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p, nullptr, false),
              "0-vol must refuse when clear is elided without initialAlphaZero");
    }
    // 9. 0-volume shadow pass: fromPass CopyTex EFB clear (non-zero alpha) invalidates initialAlphaZero=true; fromPass full clearA=0 proves alpha=0.
    {
        CmdBuf b{};
        PassCmd pass{};
        pass.rect = {0, 0, 320, 224};
        b.passes.push_back(pass);
        b.cmds.push_back({CMD_PASS_BEGIN, 0});

        CopyTexCmd endPass{};
        endPass.texId = 77;
        endPass.fromPass = true;
        endPass.src = {0, 0, 640, 448};
        endPass.clear.enable = true;
        endPass.clear.alpha = true;
        endPass.clear.rgba[3] = 1.0f;
        b.copyTex.push_back(endPass);
        b.cmds.push_back({CMD_COPY_TEX, 0});

        b.copyTex.push_back(MakeAlphaCopy(42));
        b.cmds.push_back({CMD_COPY_TEX, 1});
        b.draws.push_back(MakeBlendDraw(42, 0));
        b.cmds.push_back({CMD_DRAW, 0});
        CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p, nullptr, true),
              "0-vol must refuse when fromPass CopyTex clears EFB alpha to 1.0");

        // Switching fromPass clear to alpha=0 proves EFB alpha is zero even with initialAlphaZero=false:
        b.copyTex[0].clear.rgba[3] = 0.0f;
        CHECK(svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p, nullptr, false),
              "0-vol must allow when fromPass CopyTex clears full EFB alpha to 0.0");
    }
    // 10. CMD_VARIANT / CMD_SHADER / CMD_PROGRAM inside [firstVolCmd, blendCmd] or [zeroCopy, zeroBlend] must refuse.
    {
        const CmdType forbidden[3] = {CMD_VARIANT, CMD_SHADER, CMD_PROGRAM};
        for (CmdType bad : forbidden) {
            // Between volume draws (inside [firstVolCmd, copyCmd])
            CmdBuf b = BuildValid(false);
            b.cmds.insert(b.cmds.begin() + 2, Cmd{bad, 0});
            CHECK(!svol::PlanBuffer(b, b.draws.data(), 640, 448, true, p), "forbidden cmd between volumes must refuse");

            // Between copyCmd and blendCmd (inside [copyCmd, blendCmd])
            CmdBuf b2 = BuildValid(false);
            b2.cmds.insert(b2.cmds.begin() + 4, Cmd{bad, 0});
            CHECK(!svol::PlanBuffer(b2, b2.draws.data(), 640, 448, true, p), "forbidden cmd before blend must refuse");

            // Between zeroCopy and zeroBlend (0-vol pass)
            CmdBuf b3{};
            b3.copyTex.push_back(MakeAlphaCopy(42));
            b3.cmds.push_back({CMD_COPY_TEX, 0});
            b3.cmds.push_back({bad, 0});
            b3.draws.push_back(MakeBlendDraw(42, 0));
            b3.cmds.push_back({CMD_DRAW, 0});
            CHECK(!svol::PlanBuffer(b3, b3.draws.data(), 640, 448, true, p, nullptr, true),
                  "forbidden cmd between 0-vol copy and blend must refuse");
        }
    }
    std::printf("PASS svol_stencil (all 10 invariant suites)\n");
    return 0;
}
