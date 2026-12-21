// MSC_VGX_CULL: is a box of stored positions wholly outside a draw's scissor rectangle? (header-only so a test can run it on its own)
#pragma once
#include "vgx_zfreeze.h"
#include <cmath>
#include <cstdint>

namespace vgx {

using zfreeze::Viewport;

// The four sides of the scissor, as a running "every corner so far is outside this side" state. Several position matrices (the rows of a matrix palette a draw's
// vertices may name) are tested into the same state: the box is outside only when every corner under every matrix is outside the same side.
struct CullSides {
    bool left = true, right = true, top = true, bottom = true;
    bool Any() const { return left | right | top | bottom; }
};

// box: min xyz, max xyz in the space the position matrix takes. mtx: the position matrix as GX holds it (3 rows of 4). proj: the six projection
// parameters of XF registers 0x20..0x25; ortho: register 0x26 bit 0. vp*: the viewport as BuildRenderState gives it (x, y of its top-left corner, width, height),
// sc*: the scissor rectangle (x, y, width, height), both in the pixels of the EFB. margin: pixels added to the scissor on every side.
// A box is wholly outside when no point of any triangle with a vertex in the box can lie inside the widened scissor, whatever the triangles are. Proof: a pixel of a
// draw is inside the scissor, so the point it is drawn from has its screen position (cx + hs * x/w, cy - vh * y/w) there with w > 0 (a point with w <= 0 is
// clipped away). That is the half-space `hs*x + (cx - Left)*w >= 0` (and its three siblings) of the clip coordinates (x, y, w), which are affine in the
// stored position, so the set of points that satisfy it is convex and its complement (what the test needs all 8 corners of the box to lie in) contains the
// box's hull when it contains the corners. NaN fails every comparison, so a box whose numbers are not finite is kept.
// Returns false as soon as no side is left (the box is not outside).
inline bool CullBoxSides(CullSides& sd, const float* box, const float* mtx, const float* proj, bool ortho, float vpX, float vpY, float vpW, float vpH, float scX,
                         float scY, float scW, float scH, float margin) {
    const float* m0 = mtx;
    const float* m1 = mtx + 4;
    const float* m2 = mtx + 8;
    const float hs = vpW * 0.5f, vh = vpH * 0.5f;
    const float cxp = vpX + hs, cyp = vpY + vh;
    const float L = scX - margin, R = scX + scW + margin;
    const float T = scY - margin, B = scY + scH + margin;
    for (int c = 0; c < 8; ++c) {
        const float x = box[(c & 1) ? 3 : 0], y = box[(c & 2) ? 4 : 1], z = box[(c & 4) ? 5 : 2];
        const float xe = m0[0] * x + m0[1] * y + m0[2] * z + m0[3];
        const float ye = m1[0] * x + m1[1] * y + m1[2] * z + m1[3];
        const float ze = m2[0] * x + m2[1] * y + m2[2] * z + m2[3];
        float xc, yc, w;
        if (!ortho) { xc = proj[0] * xe + proj[1] * ze; yc = proj[2] * ye + proj[3] * ze; w = -ze; }
        else { xc = proj[0] * xe + proj[1]; yc = proj[2] * ye + proj[3]; w = 1.0f; }
        const float fx = hs * xc, fy = -vh * yc;
        sd.left = sd.left && (fx + (cxp - L) * w < 0.0f);
        sd.right = sd.right && (fx + (cxp - R) * w > 0.0f);
        sd.top = sd.top && (fy + (cyp - T) * w < 0.0f);
        sd.bottom = sd.bottom && (fy + (cyp - B) * w > 0.0f);
        if (!sd.Any()) return false;
    }
    return true;
}

// One position matrix (a draw whose vertices name none).
inline bool CullBoxOutsideScissor(const float* box, const float* mtx, const float* proj, bool ortho, float vpX, float vpY, float vpW, float vpH, float scX, float scY,
                                  float scW, float scH, float margin) {
    CullSides sd;
    return CullBoxSides(sd, box, mtx, proj, ortho, vpX, vpY, vpW, vpH, scX, scY, scW, scH, margin);
}

// Plane-major affine P-vertex box-outside-scissor test with temporal plane coherence.
// b: min xyz, max xyz in object space. mv: 3x4 row-major position matrix (UB_MV).
// p: 4x4 column-major projection matrix (UB_PROJ, with Y flip folded in, matching zfreeze::ModelToClip).
// vp: viewport in EFB pixels (top-left origin). scX/scY/scW/scH: scissor rectangle in EFB pixels (widened by 4 px margin).
// planeHint: optional cached culling plane (0:left, 1:right, 2:top, 3:bottom, 4:behind-eye w<=0, 7:visible/none).
// Tests *planeHint first when < 5; writes the winning culling plane (0..4) or 7 (visible) into *planeHint.
// NaN-safe: any NaN or inverted/non-finite box leaves !(maxVal < 0.0f) and keeps the box visible.
inline bool CullBoxCoherent(const float b[6], const float mv[12], const float p[16], const Viewport& vp, int scX, int scY, int scW, int scH, uint8_t* planeHint) {
    const float cx = 0.5f * b[0] + 0.5f * b[3];
    const float cy = 0.5f * b[1] + 0.5f * b[4];
    const float cz = 0.5f * b[2] + 0.5f * b[5];
    const float ex = 0.5f * b[3] - 0.5f * b[0];
    const float ey = 0.5f * b[4] - 0.5f * b[1];
    const float ez = 0.5f * b[5] - 0.5f * b[2];
    if (!(ex >= 0.0f && ey >= 0.0f && ez >= 0.0f)) {
        if (planeHint) *planeHint = 7;
        return false;
    }

    // Clip-space W = row3(p) * mv * (x, y, z, 1) (used by all 5 planes).
    const float w0 = p[3] * mv[0] + p[7] * mv[4] + p[11] * mv[8];
    const float w1 = p[3] * mv[1] + p[7] * mv[5] + p[11] * mv[9];
    const float w2 = p[3] * mv[2] + p[7] * mv[6] + p[11] * mv[10];
    const float w3 = p[3] * mv[3] + p[7] * mv[7] + p[11] * mv[11] + p[15];

    const float hs = vp.w * 0.5f, vh = vp.h * 0.5f;
    const float cxp = vp.x + hs, cyp = vp.y + vh;
    constexpr float kMargin = 4.0f;
    const float L = static_cast<float>(scX) - kMargin;
    const float R = static_cast<float>(scX + scW) + kMargin;
    const float T = static_cast<float>(scY) - kMargin;
    const float B = static_cast<float>(scY + scH) + kMargin;

    bool haveX = false, haveY = false;
    float x0 = 0.0f, x1 = 0.0f, x2 = 0.0f, x3 = 0.0f;
    float y0 = 0.0f, y1 = 0.0f, y2 = 0.0f, y3 = 0.0f;

    auto ensureX = [&]() {
        if (haveX) return;
        haveX = true;
        x0 = p[0] * mv[0] + p[4] * mv[4] + p[8] * mv[8];
        x1 = p[0] * mv[1] + p[4] * mv[5] + p[8] * mv[9];
        x2 = p[0] * mv[2] + p[4] * mv[6] + p[8] * mv[10];
        x3 = p[0] * mv[3] + p[4] * mv[7] + p[8] * mv[11] + p[12];
    };
    auto ensureY = [&]() {
        if (haveY) return;
        haveY = true;
        y0 = p[1] * mv[0] + p[5] * mv[4] + p[9] * mv[8];
        y1 = p[1] * mv[1] + p[5] * mv[5] + p[9] * mv[9];
        y2 = p[1] * mv[2] + p[5] * mv[6] + p[9] * mv[10];
        y3 = p[1] * mv[3] + p[5] * mv[7] + p[9] * mv[11] + p[13];
    };

    auto testPlane = [&](uint8_t pl) -> bool {
        float ax, ay, az, d;
        switch (pl) {
        case 0: { // left: hs * clip_x + (cxp - L) * w < 0
            ensureX();
            const float kw = cxp - L;
            ax = hs * x0 + kw * w0;
            ay = hs * x1 + kw * w1;
            az = hs * x2 + kw * w2;
            d = hs * x3 + kw * w3;
            break;
        }
        case 1: { // right: -hs * clip_x + (R - cxp) * w < 0
            ensureX();
            const float kw = R - cxp;
            ax = -hs * x0 + kw * w0;
            ay = -hs * x1 + kw * w1;
            az = -hs * x2 + kw * w2;
            d = -hs * x3 + kw * w3;
            break;
        }
        case 2: { // top: vh * clip_y + (cyp - T) * w < 0 (UB_PROJ flips Y so clip_y = -yc)
            ensureY();
            const float kw = cyp - T;
            ax = vh * y0 + kw * w0;
            ay = vh * y1 + kw * w1;
            az = vh * y2 + kw * w2;
            d = vh * y3 + kw * w3;
            break;
        }
        case 3: { // bottom: -vh * clip_y + (B - cyp) * w < 0
            ensureY();
            const float kw = B - cyp;
            ax = -vh * y0 + kw * w0;
            ay = -vh * y1 + kw * w1;
            az = -vh * y2 + kw * w2;
            d = -vh * y3 + kw * w3;
            break;
        }
        default: { // 4: behind-eye (w <= 0)
            ax = w0;
            ay = w1;
            az = w2;
            d = w3;
            break;
        }
        }
        const float maxVal = (ax * cx + std::fabs(ax) * ex) + (ay * cy + std::fabs(ay) * ey) + (az * cz + std::fabs(az) * ez) + d;
        if (!(maxVal < 0.0f)) return false;
        return true;
    };

    const uint8_t hint = (planeHint && *planeHint < 5) ? *planeHint : 7;
    if (hint < 5 && testPlane(hint)) return true;
    for (uint8_t pl = 0; pl < 5; ++pl) {
        if (pl == hint) continue;
        if (testPlane(pl)) {
            if (planeHint) *planeHint = pl;
            return true;
        }
    }
    if (planeHint) *planeHint = 7;
    return false;
}

} // namespace vgx
