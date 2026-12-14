// MSC_FX_MODEL_OFFVIEW (nxrain25): the test that leaves a model particle (The Dump's rain) out of the picture when its bounding sphere lies wholly beyond one side plane of the view's clip volume.
// The same homogeneous test as np/fx.h NpFxOffView (clip x or y beyond +-w, with a margin of 2 % of |w|), applied to a sphere. Render only. A header so that a host test can run it.
//   world position p (x, y, z, 1) -> clip x, y, w = clip[0..2][0..2] . p + clip[0..2][3]  (view stored for row vectors, projection for column vectors: clip_r = sum_i p_i * (sum_c P[r][c] * V[i][c]))
//   sphere: centre p, radius r0 * |size| * 1.25 + 0.05, where r0 = (the model's largest vertex distance from its origin) * (upper bound on the coordinate matrix's 2-norm):
//   the particle's matrix is mCoord * scale(size) * rotationZ, whose 3 x 3 part has 2-norm <= |size| * norm(mCoord) (a rotation has 2-norm 1; the 1.25 covers the sin/cos table).
#ifndef NP_FXMODELOV_H
#define NP_FXMODELOV_H
#include <math.h>

struct NpModelOv {
    float clip[3][4];
    float gn[4];   // the length of the gradient (over world x, y, z) of w - x, w + x, w - y, w + y
    float r0;
};

static inline float NpModelOvDot3(const float* a, const float* b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// Once per emitter, not per drop. The largest eigenvalue of M M^T is bounded
// by both its trace (old bound) and its largest absolute row sum. The latter
// is 1 rather than 3 for a rotation, and remains conservative under shear.
static inline float NpModelOvScale(const float m[4][4])
{
    const float xx = NpModelOvDot3(m[0], m[0]), yy = NpModelOvDot3(m[1], m[1]), zz = NpModelOvDot3(m[2], m[2]);
    const float trace = xx + yy + zz;
    if (!(trace > 0.0f && trace < 1e12f)) return 0.0f;
    const float xy = fabsf(NpModelOvDot3(m[0], m[1])), xz = fabsf(NpModelOvDot3(m[0], m[2])), yz = fabsf(NpModelOvDot3(m[1], m[2]));
    const float x = xx + xy + xz, y = yy + xy + yz, z = zz + xz + yz;
    const float maxXY = x > y ? x : y;
    const float bound = (maxXY > z ? maxXY : z) * 1.000002f; // allow for float dot-product rounding
    return sqrtf(bound < trace ? bound : trace);
}

// Match glx_SwitchViews and GXSetProjection: GX perspective uses only these
// two coefficients per axis and w = -viewZ. Never cull an unsupported view.
static inline bool NpModelOvSetup(NpModelOv* o, const float* P, const float* V, float coordScale, float radius)
{
    if (!(radius > 0.0f && radius < 1e6f && coordScale > 0.0f && coordScale < 1e6f)) return false;
    if (P[14] != -1.0f || P[15] != 0.0f) return false;
    for (int i = 0; i < 4; ++i) {
        o->clip[0][i] = P[0] * V[i * 4] + P[2] * V[i * 4 + 2];
        o->clip[1][i] = P[5] * V[i * 4 + 1] + P[6] * V[i * 4 + 2];
        o->clip[2][i] = -V[i * 4 + 2];
    }
    for (int k = 0; k < 4; ++k) {
        float g2 = 0.0f;
        for (int i = 0; i < 3; ++i) {
            const float g = k < 2 ? (k == 0 ? o->clip[2][i] - o->clip[0][i] : o->clip[2][i] + o->clip[0][i]) : (k == 2 ? o->clip[2][i] - o->clip[1][i] : o->clip[2][i] + o->clip[1][i]);
            g2 += g * g;
        }
        o->gn[k] = sqrtf(g2);
        if (!(o->gn[k] < 1e6f)) return false;
    }
    o->r0 = radius * coordScale;
    return o->r0 < 1e6f;
}

#ifndef NP_MODELOV_PAD
#define NP_MODELOV_PAD 1.25f   /* the test's mutant lowers it */
#endif
#ifndef NP_MODELOV_MARGIN
#define NP_MODELOV_MARGIN 1.0f
#endif

// true: nothing of the drop can be drawn
static inline bool NpModelOvOff(const NpModelOv& o, float px, float py, float pz, float size)
{
    const float cx = o.clip[0][0] * px + o.clip[0][1] * py + o.clip[0][2] * pz + o.clip[0][3];
    const float cy = o.clip[1][0] * px + o.clip[1][1] * py + o.clip[1][2] * pz + o.clip[1][3];
    const float cw = o.clip[2][0] * px + o.clip[2][1] * py + o.clip[2][2] * pz + o.clip[2][3];
    const float r = o.r0 * fabsf(size) * NP_MODELOV_PAD + 0.05f * NP_MODELOV_MARGIN;
    const float m = NP_MODELOV_MARGIN * (0.02f * fabsf(cw) + 0.001f * (fabsf(cx) + fabsf(cy)) + 1e-4f);
    return (cw - cx < -(r * o.gn[0]) - m) || (cw + cx < -(r * o.gn[1]) - m) || (cw - cy < -(r * o.gn[2]) - m) || (cw + cy < -(r * o.gn[3]) - m);
}
#endif
