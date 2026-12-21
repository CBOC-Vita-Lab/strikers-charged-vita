// MSC_VGX_STENCIL_SVOL (v2.1 Domino #1): Hardware 8-bit S8 stencil shadow volumes.
//
// On GameCube/Wii, Strikers emulates Z-pass stencil shadow volumes in EFB alpha:
//   - eCLV_ShadowVolume (layer 20): front faces add +4 (BE_ADD ONE/ONE), back faces subtract 4 (BE_REVSUB),
//     colorWrite=0, alphaWrite=1, depthTest=1, depthWrite=0.
//   - Immediately followed by CMD_COPY_TEX target/shadowvolume (A8 copy from EFB alpha, no clear),
//     which splits the 960x544 EFB scene in half (4.18 MiB color + 2-4 MiB depth store+load) and
//     blocks MSC_VGX_MASKFULL=1 (keeping EFB alpha live for all preceding stadium walls).
//   - Immediately followed by eCLV_ShadowVolumeBlend (layer 21): a single fullscreen ortho quad
//     blending C0/A0 (UB_TEV REG0) wherever target/shadowvolume alpha > 0.
//
// On PS Vita's SGX543, DF32M_S8 provides a hardware 8-bit saturating stencil plane completely
// orthogonal to vitaGL's 1-bit scissor mask (tests.c uses writeMask=0). Because layers 20 and 21
// are back-to-back in the same EFB scene, S8 stays 100% in on-chip tile memory (0 bytes CDRAM
// load/store), eliminates the EFB split, unlocks MSC_VGX_MASKFULL=1 TBDR HSR, skips ShqScan CPU,
// and lets SGX543 ISP reject ~95% of blend quad pixels before any fragment shader runs.
//
// Fail-closed: if ANY invariant below does not hold for a buffer, PlanBuffer() returns false and the
// original EFB-alpha copy path executes unchanged.
#pragma once
#include "vgx_cmd.h"
#include "vgx_copyguard.h"
#include "vgx_gpudiag13.h"
#include <cstdint>

namespace svol {

constexpr uint8_t kLayerShadowVolume = 20;      // RLView.h eCLV_ShadowVolume
constexpr uint8_t kLayerShadowVolumeBlend = 21; // RLView.h eCLV_ShadowVolumeBlend

struct Plan {
    bool active = false;
    bool needPreClear = false;   // true if an earlier EFB scene break occurred before firstVolCmd
    int firstVolCmd = -1;        // first CMD_DRAW in layer 20
    int lastVolCmd = -1;         // last CMD_DRAW in layer 20
    int copyCmd = -1;            // CMD_COPY_TEX target/shadowvolume to skip
    int blendCmd = -1;           // single CMD_DRAW in layer 21 to replace with stencil-tested solid quad
    uint32_t svolTex = 0;        // target/shadowvolume texture id
    int volDraws = 0;            // number of shadow volume draws matched
    float col[4] = {0, 0, 0, 0}; // C0/A0 color from blendCmd's UB_TEV REG0 (clamped [0, 1])
};

inline bool IsNeutralCmd(vgx::CmdType t) {
    // Reject CMD_SHADER / CMD_PROGRAM / CMD_VARIANT: shader work can invoke ShowProgress(),
    // and WarmVariant issues dummy draws while S8 stencil is active.
    return t == vgx::CMD_TEX_UPLOAD || t == vgx::CMD_BUF_UPLOAD || t == vgx::CMD_TEX_FREE || t == vgx::CMD_BUF_FREE;
}

inline bool IsSvolDraw(const vgx::DrawRec& dr) {
    if (dr.layer != kLayerShadowVolume) return false;
    const vgx::RenderState& rs = dr.rs;
    if (rs.colorWrite || !rs.alphaWrite || !rs.depthTest || rs.depthWrite || !rs.blend || rs.dstAlphaPass) return false;
    if (rs.blendEq == vgx::BE_ADD) return rs.blendSrc == vgx::BF_ONE && rs.blendDst == vgx::BF_ONE;
    return rs.blendEq == vgx::BE_REVSUB;
}

inline bool IsSvolBlendDraw(const vgx::DrawRec& dr, uint32_t svolTex) {
    if (dr.layer != kLayerShadowVolumeBlend) return false;
    const vgx::RenderState& rs = dr.rs;
    if (!rs.colorWrite || rs.depthTest || rs.depthWrite || !rs.blend || rs.dstAlphaPass) return false;
    if (rs.blendEq != vgx::BE_ADD || rs.blendSrc != vgx::BF_SRC_ALPHA || rs.blendDst != vgx::BF_INV_SRC_ALPHA) return false;
    if (svolTex == 0 || dr.tex[0].texId != svolTex) return false;
    if ((dr.texMask & ~1u) != 0) return false;
    return true;
}

inline bool IsSvolCopy(const vgx::CopyTexCmd& ct, int efbW, int efbH, const char** whyOut = nullptr) {
    auto fail = [&](const char* w) { if (whyOut) *whyOut = w; return false; };
    if (ct.skip || ct.srcTex != 0 || ct.depth || ct.fromPass || ct.clear.enable || ct.texId == 0) return fail("copy flags");
    if (ct.src.x != 0 || ct.src.y != 0 || ct.src.w != efbW || ct.src.h != efbH) return fail("copy rect");
    if (!gd13::CopyReadsAlpha(ct.mat)) return fail("copy no alpha");
    if (ct.add[3] != 0.0f) return fail("copy alpha bias");
    // Must read alpha only (no RGB channels mixed into alpha/output).
    for (int r = 0; r < 4; ++r) {
        for (int col = 0; col < 3; ++col) {
            if (ct.mat[r][col] != 0.0f) return fail("copy reads rgb");
        }
    }
    return true;
}

inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

// Strictly fail-closed buffer scan. `allow` must be false when MSAA > 1 or EFB lacks stencil.
// `initialAlphaZero` must be true ONLY when a full-EFB alpha=0 deferred clear is guaranteed to run before any draw/copy in this buffer.
inline bool PlanBuffer(const vgx::CmdBuf& buf, const vgx::DrawRec* drawRecs, int efbW, int efbH, bool allow, Plan& out, const char** whyOut = nullptr, bool initialAlphaZero = false) {
    auto fail = [&](const char* w) { if (whyOut) *whyOut = w; return false; };
    out = Plan{};
    if (whyOut) *whyOut = nullptr;
    if (!allow || !drawRecs || buf.cmds.empty()) return false;
    const int n = static_cast<int>(buf.cmds.size());
    bool inPass = false;
    bool sawEfbBreak = false;
    bool alphaZeroProven = initialAlphaZero;
    bool sawAlphaWrite = false;
    int firstVol = -1;
    int lastMainCopy = -1;
    bool alphaZeroAtCopy = false;
    bool cleanSinceCopy = false;
    int zeroCopy = -1;
    int zeroBlend = -1;

    auto noteEfbClear = [&](const vgx::ClearSpec& cl, const vgx::EfbRect& rc, bool elided) {
        if (!cl.alpha) return;
        const bool full = rc.x <= 0 && rc.y <= 0 && rc.x + rc.w >= efbW && rc.y + rc.h >= efbH;
        if (cl.enable) {
            if (full && cl.rgba[3] == 0.0f) {
                alphaZeroProven = true;
                sawAlphaWrite = false;
            } else {
                alphaZeroProven = false;
                sawAlphaWrite = true;
            }
        } else if (elided && cl.rgba[3] != 0.0f) {
            alphaZeroProven = false;
            sawAlphaWrite = true;
        }
    };

    // 1. Find the first layer-20 draw on the main EFB, or a 0-volume empty shadow pass
    //    (full-EFB alpha-only copy + immediate layer-21 blend with proven-zero EFB alpha and no prior un-cleared alpha writes).
    for (int i = 0; i < n; ++i) {
        const vgx::Cmd& c = buf.cmds[static_cast<size_t>(i)];
        if (c.type == vgx::CMD_PASS_BEGIN) {
            inPass = true;
            sawEfbBreak = true;
            cleanSinceCopy = false;
            continue;
        }
        if (c.type == vgx::CMD_COPY_TEX) {
            const vgx::CopyTexCmd& ct = vgx::copyguard::At(buf, c.arg);
            const bool wasInPass = inPass;
            if (!ct.skip) sawEfbBreak = true;
            if (ct.skip ? ct.fromPass : !ct.srcTex) inPass = false;
            if (!wasInPass && !ct.fromPass && IsSvolCopy(ct, efbW, efbH)) {
                lastMainCopy = i;
                alphaZeroAtCopy = alphaZeroProven && !sawAlphaWrite;
                cleanSinceCopy = true;
            } else {
                cleanSinceCopy = false;
                // CopyTex clears the main EFB (after EndPass if fromPass) whenever ct.skip || !ct.srcTex.
                if (ct.skip || !ct.srcTex) noteEfbClear(ct.clear, ct.src, ct.clearElided);
            }
            continue;
        }
        if (c.type == vgx::CMD_SET_TARGET) {
            sawEfbBreak = true;
            cleanSinceCopy = false;
            alphaZeroProven = false;
            sawAlphaWrite = true;
            continue;
        }
        if (c.type == vgx::CMD_COPY_DISP) {
            cleanSinceCopy = false;
            if (c.arg < buf.copyDisp.size()) {
                const vgx::CopyDispCmd& cd = buf.copyDisp[c.arg];
                noteEfbClear(cd.clear, cd.src, cd.clearElided);
            }
            continue;
        }
        if (c.type == vgx::CMD_DRAW && !inPass) {
            const vgx::DrawRec& dr = drawRecs[c.arg];
            if (dr.layer == kLayerShadowVolume) {
                firstVol = i;
                break;
            }
            if (dr.layer == kLayerShadowVolumeBlend) {
                if (lastMainCopy >= 0 && cleanSinceCopy) {
                    if (!alphaZeroAtCopy) return fail("zero-vol alpha not proven zero");
                    const vgx::CopyTexCmd& zct = vgx::copyguard::At(buf, buf.cmds[static_cast<size_t>(lastMainCopy)].arg);
                    if (!IsSvolBlendDraw(dr, zct.texId)) return fail("blend draw mismatch");
                    zeroCopy = lastMainCopy;
                    zeroBlend = i;
                    break;
                }
                return fail("blend before volume");
            }
            cleanSinceCopy = false;
            if (dr.rs.alphaWrite || dr.rs.dstAlphaPass) {
                alphaZeroProven = false;
                sawAlphaWrite = true;
            }
            continue;
        }
        if (!IsNeutralCmd(c.type)) cleanSinceCopy = false;
    }

    // 0-volume empty shadow pass: EFB alpha is 0 everywhere, so both the alpha-only copy and
    // the SRC_ALPHA blend quad are exact no-ops. Skip both to eliminate the EFB split and unlock MASKFULL HSR.
    if (zeroCopy >= 0) {
        const vgx::CopyTexCmd& ct = vgx::copyguard::At(buf, buf.cmds[static_cast<size_t>(zeroCopy)].arg);
        for (int i = zeroBlend + 1; i < n; ++i) {
            const vgx::Cmd& c = buf.cmds[static_cast<size_t>(i)];
            if (c.type == vgx::CMD_DRAW) {
                const vgx::DrawRec& dr = drawRecs[c.arg];
                if (dr.layer == kLayerShadowVolume || dr.layer == kLayerShadowVolumeBlend) return fail("second svol pass");
                for (int s = 0; s < 8; ++s) {
                    if ((dr.texMask & (1u << s)) && dr.tex[s].texId == ct.texId) return fail("later draw reads svolTex");
                }
            } else if (c.type == vgx::CMD_COPY_TEX) {
                const vgx::CopyTexCmd& later = vgx::copyguard::At(buf, c.arg);
                if (!later.skip && later.srcTex == ct.texId) return fail("later copy reads svolTex");
            }
        }
        out.active = true;
        out.needPreClear = false;
        out.firstVolCmd = -1;
        out.lastVolCmd = -1;
        out.copyCmd = zeroCopy;
        out.blendCmd = zeroBlend;
        out.svolTex = ct.texId;
        out.volDraws = 0;
        return true;
    }
    if (firstVol < 0) return false;

    // 2. Consume consecutive layer-20 volume draws (plus neutral cmds) until CMD_COPY_TEX.
    int lastVol = -1;
    int volDraws = 0;
    int copyIdx = -1;
    for (int i = firstVol; i < n; ++i) {
        const vgx::Cmd& c = buf.cmds[static_cast<size_t>(i)];
        if (IsNeutralCmd(c.type)) continue;
        if (c.type == vgx::CMD_DRAW) {
            const vgx::DrawRec& dr = drawRecs[c.arg];
            if (!IsSvolDraw(dr)) return fail("non-svol draw before copy");
            lastVol = i;
            ++volDraws;
            continue;
        }
        if (c.type == vgx::CMD_COPY_TEX) {
            copyIdx = i;
            break;
        }
        return fail("non-neutral cmd before copy");
    }
    if (volDraws == 0 || copyIdx < 0) return fail("no copy after volumes");

    const vgx::CopyTexCmd& ct = vgx::copyguard::At(buf, buf.cmds[static_cast<size_t>(copyIdx)].arg);
    if (!IsSvolCopy(ct, efbW, efbH, whyOut)) return false;

    // 3. Immediately find the single layer-21 ShadowVolumeBlend draw after copyIdx.
    int blendIdx = -1;
    for (int i = copyIdx + 1; i < n; ++i) {
        const vgx::Cmd& c = buf.cmds[static_cast<size_t>(i)];
        if (IsNeutralCmd(c.type)) continue;
        if (c.type == vgx::CMD_DRAW) {
            const vgx::DrawRec& dr = drawRecs[c.arg];
            if (!IsSvolBlendDraw(dr, ct.texId)) return fail("blend draw mismatch");
            if (dr.ublock[vgx::UB_TEV] == vgx::kNoBlock || dr.ublock[vgx::UB_TEV] + vgx::TEV_REG + 8u > buf.uni.size()) return fail("blend no tev ublock");
            blendIdx = i;
            break;
        }
        return fail("non-neutral cmd before blend");
    }
    if (blendIdx < 0) return fail("no blend draw");

    // 4. Verify nothing later in the buffer reads ct.texId or emits another layer 20/21 draw.
    for (int i = blendIdx + 1; i < n; ++i) {
        const vgx::Cmd& c = buf.cmds[static_cast<size_t>(i)];
        if (c.type == vgx::CMD_DRAW) {
            const vgx::DrawRec& dr = drawRecs[c.arg];
            if (dr.layer == kLayerShadowVolume || dr.layer == kLayerShadowVolumeBlend) return fail("second svol pass");
            for (int s = 0; s < 8; ++s) {
                if ((dr.texMask & (1u << s)) && dr.tex[s].texId == ct.texId) return fail("later draw reads svolTex");
            }
        } else if (c.type == vgx::CMD_COPY_TEX) {
            const vgx::CopyTexCmd& later = vgx::copyguard::At(buf, c.arg);
            if (!later.skip && later.srcTex == ct.texId) return fail("later copy reads svolTex");
        }
    }

    const vgx::DrawRec& bdr = drawRecs[buf.cmds[static_cast<size_t>(blendIdx)].arg];
    const float* reg0 = buf.uni.data() + bdr.ublock[vgx::UB_TEV] + vgx::TEV_REG + 4u; // GX_TEVREG0 = C0/A0
    out.active = true;
    out.needPreClear = sawEfbBreak;
    out.firstVolCmd = firstVol;
    out.lastVolCmd = lastVol;
    out.copyCmd = copyIdx;
    out.blendCmd = blendIdx;
    out.svolTex = ct.texId;
    out.volDraws = volDraws;
    for (int k = 0; k < 4; ++k) out.col[k] = Clamp01(reg0[k]);
    return true;
}

} // namespace svol
