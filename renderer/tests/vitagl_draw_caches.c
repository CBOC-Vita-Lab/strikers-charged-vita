// 1.3 vglSetDrawCaches (dependencies/vitaGL/source, patch 0018): the macros and helpers are taken from the source by run_vitagl_draw_caches_test.sh (not copies), over a model
// of sceGxm: a random stream of program switches, blend changes, uniform writes (to any program), scene ends and ring wraps is played with the caches off and on. At every
// draw the program the GPU would use and the bytes it would read from both default uniform buffers must be the same; the on run must also make fewer patcher calls and copies.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

typedef unsigned char GLboolean;
#define GL_FALSE 0
#define GL_TRUE 1
#define VGL_DIRECT_MRU 4
#define VGL_FRAG_MEMO 8
#define vgl_fast_memcpy memcpy
#define vgl_memset memset
#define FP(i) ((SceGxmFragmentProgram *)(uintptr_t)(0x1000u + (i)))
typedef struct { int unused; } SceGxmFragmentProgram;
typedef struct { int unused; } SceGxmVertexProgram;
typedef struct { int unused; } SceGxmContext;
typedef int SceGxmMultisampleMode, SceGxmParameterType, SceGxmOutputRegisterFormat;
typedef union { uint32_t raw; } blend_config;
enum { SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_OUTPUT_REGISTER_FORMAT_HALF4 };
#define UNIF_N 16
static uint32_t vgl_uni_stat[7], vgl_uni_hist_cap;
static void *vglMalloc(uint32_t n) { return malloc(n); }
#define vgl_free free
#define vgl_wr_copy(d, s, n) memcpy(d, s, n)
typedef struct uniform uniform;
typedef struct {
    struct { uint32_t key; SceGxmVertexProgram *vprog; } direct_mru[VGL_DIRECT_MRU];
    uint64_t direct_mru_extra[VGL_DIRECT_MRU];
    struct { int id; unsigned unif_buf_size; const void *prog; } *vshader, *fshader;
    void *vert_uniforms, *frag_uniforms, *vert_ubos, *frag_ubos;
    blend_config blend_info;
    GLboolean is_fbo_float;
    SceGxmMultisampleMode msaa;
    SceGxmFragmentProgram *fprog;
    uint32_t unif_vsize, unif_fsize;
    void *unif_vbuffer, *unif_fbuffer;
    uint32_t memo_blend[VGL_FRAG_MEMO];
    SceGxmFragmentProgram *memo_fprog[VGL_FRAG_MEMO];
    uint8_t memo_mode[VGL_FRAG_MEMO];
    uint8_t memo_next;
    void *unif_last[2];
    uint32_t unif_gen[2];
    uint8_t unif_changed[2];
    uint16_t hist_ver;
    uniform *frag_texunits[16];
    uniform *vert_texunits[16];
    uint8_t max_frag_texunit_idx;
    uint8_t max_vert_texunit_idx;
    uint32_t frag_texunit_mask;
    uint32_t vert_texunit_mask;
    uint32_t texunit_mask;
    uint8_t direct_tex_identity;
} program;
struct uniform {
    void *fptr, *vptr;
    uint8_t *changed;
    const void *ptr;
    SceGxmParameterType param_type, frag_param_type;
    uint8_t param_comps, frag_param_comps;
    uint8_t sampler_index;
    uint8_t type;
};
typedef struct { void *chain, *alias; int idx, bind; } ubo;
#define NPROG 6
static program progs[NPROG];
static blend_config blend_info;
static GLboolean is_fbo_float, vgl_frag_memo, vgl_uni_reuse, vgl_robust_scenes = 1;
static SceGxmMultisampleMode cur_msaa;
static GLboolean dirty_shader_vert_unifs, dirty_shader_frag_unifs;
static uint32_t vgl_unif_gen = 1;
static SceGxmContext g_ctx_storage;
static SceGxmContext *const gxm_context = &g_ctx_storage;
static uint8_t ring[1 << 16];
static uint32_t ring_at, copies, patcher_calls;
static void *vgl_def_vert_buf, *vgl_def_frag_buf, *gpu_v, *gpu_f;
static uint32_t vgl_def_vert_buf_size, vgl_def_frag_buf_size;
static GLboolean vgl_unif_pool_cached = GL_FALSE;
static void vgl_dcache_flush(const void *p, uint32_t n) { (void)p; (void)n; }
static GLboolean vgl_scene_is_open(void) { return GL_TRUE; }
static SceGxmFragmentProgram *gpu_fp;
static void *reserve(uint32_t n) {
    if (ring_at + n >= sizeof ring) { ring_at = 0; ++vgl_unif_gen; }
    void *r = ring + ring_at;
    ring_at += n;
    ++copies;
    return r;
}
static void *vglReserveVertexUniformBuffer(uint32_t n) { return gpu_v = vgl_def_vert_buf = reserve(n); }
static void *vglReserveFragmentUniformBuffer(uint32_t n) { return gpu_f = vgl_def_frag_buf = reserve(n); }
static void sceGxmSetVertexDefaultUniformBuffer(SceGxmContext *c, void *b) { (void)c; gpu_v = b; }
static void sceGxmSetFragmentDefaultUniformBuffer(SceGxmContext *c, void *b) { (void)c; gpu_f = b; }
static void sceGxmSetFragmentProgram(SceGxmContext *c, SceGxmFragmentProgram *f) { (void)c; gpu_fp = f; }
static void sceGxmSetVertexUniformBuffer(SceGxmContext *c, int i, void *b) { (void)c; (void)i; (void)b; }
static void sceGxmSetFragmentUniformBuffer(SceGxmContext *c, int i, void *b) { (void)c; (void)i; (void)b; }
static void *ubo_buf_dummy[1];
#define ubo_buf ((struct { void *ptr; uint32_t last_frame; } **)ubo_buf_dummy)
static uint32_t ubo_offset[1], vgl_framecount;
// the patcher: one object per combination
static int patch_fragment_program_model(int id, int fmt, SceGxmFragmentProgram **out) {
    ++patcher_calls;
    *out = FP(((uint32_t)id * 4099u + blend_info.raw * 8u + (uint32_t)fmt * 2u + (uint32_t)cur_msaa) & 0xFFFFu);
    return 0;
}
#define rebuild_frag_shader(x, y, z, w) patch_fragment_program_model(x, w, y)
#include "fixture.inc"

// Carbon #2: real utils/gxm_cache.h wrappers extracted into gxm_cache_fixture.inc
#define GXM_STATE_CACHE
#define SCE_GXM_MAX_VERTEX_STREAMS 16
#define SCE_GXM_MAX_TEXTURE_UNITS 16
enum { UNIFORM_DATA = 0, UNIFORM_SAMPLER = 1, UNIFORM_CUBE_SAMPLER = 2 };
typedef struct { uint32_t control_words[4]; } SceGxmTexture;
typedef SceGxmTexture SceGxmTextureInternal;
typedef struct {
    SceGxmTexture gxm_tex;
    uint32_t gxm_tex_ver;
    uint32_t last_frame;
    GLboolean overridden;
    uint32_t min_filter, mip_filter, mag_filter, u_mode, v_mode, use_mips, mip_count, lod_bias;
} texture;
typedef struct {
    uint32_t min_filter, mip_filter, mag_filter, u_mode, v_mode, use_mips, lod_bias;
} sampler;
typedef struct { uint32_t tex_id[3]; } texture_unit;
typedef struct { int unused; } SceGxmPrecomputedDraw;
static uint32_t vgl_tex_unit_dirty = ~0u;
static uint32_t vgl_tex_unit_stale = ~0u;
static void *vgl_direct_tex_prog;
static uint8_t vgl_direct_tex_prev_ident;
static uint32_t vgl_samplers_active_mask;
static uint8_t tex2d_override;
static texture_unit texture_units[16];
static texture texture_slots[32];
static sampler *samplers[16];
static const texture *gxm_bound_ftex[16];
static uint32_t gxm_ftex_bind_calls;
static void vgl_gxc_set_ftex_tex(unsigned int idx, const texture *t) {
    assert(idx < 16u);
    gxm_bound_ftex[idx] = t;
    ++gxm_ftex_bind_calls;
}
static void sceGxmSetVertexTexture(SceGxmContext *c, unsigned int i, const SceGxmTexture *t) { (void)c; (void)i; (void)t; }
#define vglSetTexMinFilter(t, v) ((void)(t), (void)(v))
#define vglSetTexMipFilter(t, v) ((void)(t), (void)(v))
#define vglSetTexMagFilter(t, v) ((void)(t), (void)(v))
#define vglSetTexUMode(t, v) ((void)(t), (void)(v))
#define vglSetTexVMode(t, v) ((void)(t), (void)(v))
#define vglSetTexMipmapCount(t, v) ((void)(t), (void)(v))
#define vglSetTexLodBias(t, v) ((void)(t), (void)(v))
static GLboolean vgl_gxc_enabled;
static uint32_t vgl_gxc_calls[4], vgl_gxc_skipped[4];
static uint32_t vgl_gxs_valid, vgl_gxs_mask;
static uint32_t vgl_gxs_val[32][8], vgl_gxs_calls[32], vgl_gxs_skipped[32];
static uint32_t gxc_fwd_vp, gxc_fwd_vs, gxc_fwd_precomp, gxc_fwd_vubuf, gxc_fwd_fubuf;
static int gxc_err_vs, gxc_err_vubuf, gxc_err_fubuf;
static void gxc_real_sceGxmSetVertexProgram(SceGxmContext *c, const SceGxmVertexProgram *p) { (void)c; (void)p; ++gxc_fwd_vp; }
static int gxc_real_sceGxmSetVertexStream(SceGxmContext *c, uint32_t i, const void *p) { (void)c; (void)i; (void)p; ++gxc_fwd_vs; return gxc_err_vs; }
static int gxc_real_sceGxmDrawPrecomputed(SceGxmContext *c, const SceGxmPrecomputedDraw *d) { (void)c; (void)d; ++gxc_fwd_precomp; return 0; }
static int gxc_real_sceGxmSetVertexDefaultUniformBuffer(SceGxmContext *c, const void *b) { (void)c; (void)b; ++gxc_fwd_vubuf; return gxc_err_vubuf; }
static int gxc_real_sceGxmSetFragmentDefaultUniformBuffer(SceGxmContext *c, const void *b) { (void)c; (void)b; ++gxc_fwd_fubuf; return gxc_err_fubuf; }
#include "gxm_cache_fixture.inc"
#include "tex_sync_fixture.inc"

// RND-2: A (6 identity) -> G (0x2F gap: GL 0,1,2,3,5 -> GXM 0..4) -> S (4 identity) -> A must re-bind GXM unit 4 (and unit 5 if G cleared its dirty bit).
static void TestDirectTexIdentityStale(void) {
    program progA, progG, progS;
    uniform uA[6], uG[5], uS[4];
    memset(&progA, 0, sizeof progA);
    memset(&progG, 0, sizeof progG);
    memset(&progS, 0, sizeof progS);
    memset(uA, 0, sizeof uA);
    memset(uG, 0, sizeof uG);
    memset(uS, 0, sizeof uS);
    memset(texture_slots, 0, sizeof texture_slots);
    memset(texture_units, 0, sizeof texture_units);
    memset(samplers, 0, sizeof samplers);
    memset(gxm_bound_ftex, 0, sizeof gxm_bound_ftex);
    gxm_ftex_bind_calls = 0;
    vgl_samplers_active_mask = 0;
    tex2d_override = 0;
    vgl_gxc_reset();

    // Distinct textures bound on GL units 0..5 (slots 1..6; slot 10 for updated GL unit 5)
    for (int i = 0; i < 6; ++i) {
        texture_units[i].tex_id[0] = (uint32_t)(i + 1);
        texture_slots[i + 1].gxm_tex.control_words[0] = (uint32_t)(0x100 + i);
    }
    texture_slots[10].gxm_tex.control_words[0] = 0x999u;

    // A: identity, 6 samplers (GL 0..5 -> GXM 0..5, mask 0x3F)
    progA.max_frag_texunit_idx = 6;
    progA.direct_tex_identity = 1;
    progA.texunit_mask = progA.frag_texunit_mask = 0x3Fu;
    for (int i = 0; i < 6; ++i) {
        uA[i].sampler_index = (uint8_t)i;
        uA[i].type = UNIFORM_SAMPLER;
        progA.frag_texunits[i] = &uA[i];
    }

    // G: gap program 0x2F (GL 0,1,2,3,5 -> GXM 0,1,2,3,4; non-identity!)
    const uint8_t gMap[5] = {0, 1, 2, 3, 5};
    progG.max_frag_texunit_idx = 5;
    progG.direct_tex_identity = 0;
    progG.texunit_mask = progG.frag_texunit_mask = 0x2Fu;
    for (int i = 0; i < 5; ++i) {
        uG[i].sampler_index = gMap[i];
        uG[i].type = UNIFORM_SAMPLER;
        progG.frag_texunits[i] = &uG[i];
    }

    // S: identity, 4 samplers (GL 0..3 -> GXM 0..3, mask 0x0F)
    progS.max_frag_texunit_idx = 4;
    progS.direct_tex_identity = 1;
    progS.texunit_mask = progS.frag_texunit_mask = 0x0Fu;
    for (int i = 0; i < 4; ++i) {
        uS[i].sampler_index = (uint8_t)i;
        uS[i].type = UNIFORM_SAMPLER;
        progS.frag_texunits[i] = &uS[i];
    }

    // 1. Exact RND-2 sequence: A -> G (0x2F) -> S -> A with GL unit 4 untouched
    direct_sync_textures(&progA);
    for (int i = 0; i < 6; ++i) assert(gxm_bound_ftex[i] == &texture_slots[i + 1]);
    direct_sync_textures(&progG);
    assert(gxm_bound_ftex[4] == &texture_slots[6]); // G overwrote GXM unit 4 with GL unit 5's texture
    direct_sync_textures(&progS);
    assert(vgl_direct_tex_prev_ident == 1);
    assert(gxm_bound_ftex[4] == &texture_slots[6]); // S only touched GXM 0..3; unit 4 is still stale!
    direct_sync_textures(&progA);
    // RND-2 invariant: A MUST have rebound GXM unit 4 back to GL unit 4 (slot 5), NOT left slot 6!
    for (int i = 0; i < 6; ++i) assert(gxm_bound_ftex[i] == &texture_slots[i + 1]);

    // 2. Clean identity fast-path still skips redundant binds on A -> S -> A
    const uint32_t callsBefore = gxm_ftex_bind_calls;
    direct_sync_textures(&progS);
    direct_sync_textures(&progA);
    assert(gxm_ftex_bind_calls == callsBefore);

    // 3. Same non-identity program G -> G skips redundant binds when clean
    direct_sync_textures(&progG);
    const uint32_t callsAfterG = gxm_ftex_bind_calls;
    direct_sync_textures(&progG);
    assert(gxm_ftex_bind_calls == callsAfterG);

    // 4. Subtle RND-2 variant: A -> dirty(GL 5) -> G (0x2F, clears dirty bit 5 while writing GXM4!) -> S -> A
    direct_sync_textures(&progA);
    texture_units[5].tex_id[0] = 10;
    vgl_tex_unit_dirty |= (1u << 5);
    direct_sync_textures(&progG);
    assert(gxm_bound_ftex[4] == &texture_slots[10]);
    assert(gxm_bound_ftex[5] == &texture_slots[6]); // GXM unit 5 still holds old texture!
    direct_sync_textures(&progS);
    direct_sync_textures(&progA);
    assert(gxm_bound_ftex[4] == &texture_slots[5]);
    assert(gxm_bound_ftex[5] == &texture_slots[10]); // A MUST also rebind GXM unit 5 to new slot 10!
    puts("vitaGL RND-2: A -> G(0x2F) -> S -> A stale texture unit re-bound OK");
}

static void TestGxmCacheInvariants(void) {
    SceGxmVertexProgram vp = {1};
    SceGxmPrecomputedDraw pd = {0};
    SceGxmContext other_ctx = {99};
    uint8_t s0[16], s1[16], s5[16], ub0[16], ub1[16];

    // 1. Multi-stream vstream_valid invalidation on vgl_gxc_DrawPrecomputed (Carbon #2 Item 1)
    memset(&vgl_gxc, 0, sizeof vgl_gxc);
    memset(vgl_gxc_calls, 0, sizeof vgl_gxc_calls);
    memset(vgl_gxc_skipped, 0, sizeof vgl_gxc_skipped);
    gxc_fwd_vp = gxc_fwd_vs = gxc_fwd_precomp = 0;
    gxc_err_vs = 0;
    vgl_gxc_reset();
    vgl_gxc_enabled = GL_TRUE;
    vgl_gxc_SetVertexProgram(gxm_context, &vp);
    assert(vgl_gxc_SetVertexStream(gxm_context, 0, s0) == 0);
    assert(vgl_gxc_SetVertexStream(gxm_context, 1, s1) == 0);
    assert(vgl_gxc_SetVertexStream(gxm_context, 5, s5) == 0);
    assert(gxc_fwd_vs == 3 && vgl_gxc_skipped[2] == 0);
    assert(vgl_gxc.vstream_valid == ((1u << 0) | (1u << 1) | (1u << 5)));
    // Duplicate binds hit cache
    assert(vgl_gxc_SetVertexStream(gxm_context, 0, s0) == 0);
    assert(vgl_gxc_SetVertexStream(gxm_context, 1, s1) == 0);
    assert(vgl_gxc_SetVertexStream(gxm_context, 5, s5) == 0);
    assert(gxc_fwd_vs == 3 && vgl_gxc_skipped[2] == 3);
    // DrawPrecomputed on other_ctx must NOT invalidate main context
    assert(vgl_gxc_DrawPrecomputed(&other_ctx, &pd) == 0);
    assert(vgl_gxc.vstream_valid == ((1u << 0) | (1u << 1) | (1u << 5)));
    // DrawPrecomputed on main context MUST invalidate ALL streams (including 1 and 5, not just 0!)
    assert(vgl_gxc_DrawPrecomputed(gxm_context, &pd) == 0);
    assert(vgl_gxc.vstream_valid == 0);
    assert(vgl_gxc_SetVertexStream(gxm_context, 1, s1) == 0);
    assert(vgl_gxc_SetVertexStream(gxm_context, 5, s5) == 0);
    assert(vgl_gxc_SetVertexStream(gxm_context, 0, s0) == 0);
    assert(gxc_fwd_vs == 6 && vgl_gxc_skipped[2] == 3);
    // Error on sceGxmSetVertexStream clears that bit so retry forwards
    gxc_err_vs = -1;
    assert(vgl_gxc_SetVertexStream(gxm_context, 2, s1) == -1);
    assert((vgl_gxc.vstream_valid & (1u << 2)) == 0);
    gxc_err_vs = 0;
    assert(vgl_gxc_SetVertexStream(gxm_context, 2, s1) == 0);
    assert(gxc_fwd_vs == 8 && (vgl_gxc.vstream_valid & (1u << 2)) != 0);

    // 2. GXS_GROUP_UBUF mask gating in vgl_gxs_VertexDefaultUBuf / FragmentDefaultUBuf (Carbon #2 Item 7)
    vgl_gxc_reset();
    memset(vgl_gxs_calls, 0, sizeof vgl_gxs_calls);
    memset(vgl_gxs_skipped, 0, sizeof vgl_gxs_skipped);
    gxc_fwd_vubuf = gxc_fwd_fubuf = 0;
    gxc_err_vubuf = gxc_err_fubuf = 0;
    vgl_gxc_enabled = GL_TRUE;
    vgl_gxs_mask = 0; // GXS_GROUP_UBUF is OFF even though vgl_gxc_enabled is ON!
    assert(vgl_gxs_VertexDefaultUBuf(gxm_context, ub0) == 0);
    assert(vgl_gxs_VertexDefaultUBuf(gxm_context, ub0) == 0);
    assert(vgl_gxs_FragmentDefaultUBuf(gxm_context, ub1) == 0);
    assert(vgl_gxs_FragmentDefaultUBuf(gxm_context, ub1) == 0);
    assert(gxc_fwd_vubuf == 2 && gxc_fwd_fubuf == 2);
    assert(vgl_gxs_skipped[GXS_VDEFUBUF] == 0 && vgl_gxs_skipped[GXS_FDEFUBUF] == 0);
    assert(vgl_gxc.vunif_ptr == NULL && vgl_gxc.funif_ptr == NULL);
    assert((vgl_gxs_valid & ((1u << GXS_VDEFUBUF) | (1u << GXS_FDEFUBUF))) == 0);
    // Now enable GXS_GROUP_UBUF (even with vgl_gxc_enabled == GL_FALSE): duplicate binds MUST skip
    vgl_gxc_enabled = GL_FALSE;
    vgl_gxs_mask = GXS_GROUP_UBUF;
    assert(vgl_gxs_VertexDefaultUBuf(gxm_context, ub0) == 0);
    assert(vgl_gxs_VertexDefaultUBuf(gxm_context, ub0) == 0);
    assert(vgl_gxs_FragmentDefaultUBuf(gxm_context, ub1) == 0);
    assert(vgl_gxs_FragmentDefaultUBuf(gxm_context, ub1) == 0);
    assert(gxc_fwd_vubuf == 3 && gxc_fwd_fubuf == 3);
    assert(vgl_gxs_skipped[GXS_VDEFUBUF] == 1 && vgl_gxs_skipped[GXS_FDEFUBUF] == 1);
    // Error clears cached pointer and valid bit so retry forwards
    gxc_err_vubuf = -1;
    assert(vgl_gxs_VertexDefaultUBuf(gxm_context, ub1) == -1);
    assert(vgl_gxc.vunif_ptr == NULL && (vgl_gxs_valid & (1u << GXS_VDEFUBUF)) == 0);
    gxc_err_vubuf = 0;
    assert(vgl_gxs_VertexDefaultUBuf(gxm_context, ub1) == 0);
    assert(gxc_fwd_vubuf == 5 && vgl_gxc.vunif_ptr == ub1);
    puts("vitaGL gxm_cache: multi-stream vstream_valid invalidation + GXS_GROUP_UBUF mask gating OK");
}

static uint8_t vb[NPROG][64], fb[NPROG][48];
static uniform uni[NPROG][5]; // 0, 1 vertex (1 also fragment), 2, 3 fragment, 4 vertex 32-byte array (2 x vec4)
static struct { int id; unsigned unif_buf_size; const void *prog; } vs[NPROG], fs[NPROG];

static void Reset(int run) {
    (void)run;
    uni_hist_clear();
    vgl_uni_hist_gen = 0;
    memset(progs, 0, sizeof progs);
    memset(vb, 0, sizeof vb);
    memset(fb, 0, sizeof fb);
    for (int i = 0; i < NPROG; ++i) {
        program *p = &progs[i];
        vs[i].unif_buf_size = 64; fs[i].unif_buf_size = 48; vs[i].id = i; fs[i].id = 100 + i;
        p->vshader = (void *)&vs[i]; p->fshader = (void *)&fs[i];
        p->vert_uniforms = p->frag_uniforms = p;
        p->unif_vsize = 64; p->unif_fsize = 48;
        p->unif_vbuffer = vb[i]; p->unif_fbuffer = fb[i];
        p->blend_info.raw = ~0u;
        program_caches_reset(p);
        uni[i][0] = (uniform){NULL, vb[i], p->unif_changed, 0, 0, 0, 2, 2};
        uni[i][1] = (uniform){fb[i] + 16, vb[i] + 16, p->unif_changed, 0, 0, 0, 2, 2};
        uni[i][2] = (uniform){fb[i] + 32, NULL, p->unif_changed, 0, 0, 0, 2, 2};
        uni[i][3] = (uniform){fb[i] + 40, NULL, p->unif_changed, 0, 0, 0, 2, 2};
        uni[i][4] = (uniform){NULL, vb[i] + 32, p->unif_changed, 0, 0, 0, 4, 4};
    }
}
static GLboolean Draw(program *p) {
    setup_frag_program();
    upload_uniforms();
    return GL_TRUE;
}
#define sceGxmProgramParameterGetType(x) 0
#define vglSetUniformData(...) abort()
#define SCE_GXM_PARAMETER_TYPE_F32 0
#define SCE_GXM_PARAMETER_TYPE_S32 1
static void Write(uniform *u, const uint32_t *data) {
    const int offs = 0, size = 2, count = 1, type = SCE_GXM_PARAMETER_TYPE_F32;
    (void)count;
    vgl_fill_uniform_data(data, type, size, count);
}
static void WriteVec4x2(uniform *u, const uint32_t *data) {
    const int offs = 0, size = 4, count = 2, type = SCE_GXM_PARAMETER_TYPE_F32;
    vgl_fill_uniform_data(data, type, size, count);
}

typedef struct { uint32_t copies, patcher; uint64_t hash; uint32_t bad; } Result;
static uint64_t Mix(uint64_t h, const void *d, size_t n) {
    const uint8_t *b = d;
    while (n--) h = (h ^ *b++) * 1099511628211ull;
    return h;
}
// one stream; uses `seed` so both runs see the same operations
static Result Play(int run, GLboolean memo, GLboolean reuse, uint32_t seed, uint8_t bug) {
    const uint32_t mod = seed > 20 ? 3u : 0u;   // seeds above 20: values from {0,1,2}, so states repeat and the history has something to find
    Reset(run);
    memset(vgl_uni_stat, 0, sizeof vgl_uni_stat);
    vgl_frag_memo = memo; vgl_uni_reuse = reuse;
    dirty_shader_vert_unifs = dirty_shader_frag_unifs = 1;
    ring_at = 0; copies = 0; patcher_calls = 0; vgl_unif_gen = 1; blend_info.raw = 0; is_fbo_float = 0; cur_msaa = 0;
    gpu_v = gpu_f = NULL; gpu_fp = NULL;
    srand(seed);
    int cur = 0;
    uint64_t h = 14695981039346656037ull;
    for (int i = 0; i < 40000; ++i) {
        const int r = rand() % 100;
        if (r < 30) {   // glUseProgram (same id: nothing)
            const int n = rand() % NPROG;
            if (n != cur) { cur = n; dirty_shader_vert_unifs = dirty_shader_frag_unifs = 1; }
        } else if (r < 50) {   // glUniform on any program's location
            const int pi = (rand() % 4) ? cur : rand() % NPROG;
            uint32_t d[2] = {(uint32_t)rand(), (uint32_t)rand()};
            if (mod) { d[0] %= mod; d[1] %= mod; }
            if (!(bug == 1 && pi != cur)) Write(&uni[pi][rand() % 4], d);
            else { uniform *u = &uni[pi][rand() % 4]; if (u->vptr) memcpy(u->vptr, d, 8); if (u->fptr) memcpy(u->fptr, d, 8); }
            if (pi != cur) { dirty_shader_vert_unifs = dirty_shader_frag_unifs = 1; }
        } else if (r < 55) {   // 32-byte vec4[2] uniform write (exercises vgl_words_eq > 16B -> uni_hist_eq)
            const int pi = (rand() % 4) ? cur : rand() % NPROG;
            uint32_t d[8];
            for (int k = 0; k < 8; ++k) d[k] = mod ? ((uint32_t)rand() % mod) : (uint32_t)rand();
            if (!(bug == 1 && pi != cur)) WriteVec4x2(&uni[pi][4], d);
            else memcpy(uni[pi][4].vptr, d, 32);
            if (pi != cur) { dirty_shader_vert_unifs = dirty_shader_frag_unifs = 1; }
        } else if (r < 62) { blend_info.raw = (uint32_t)rand() % 5;
        } else if (r < 64) { is_fbo_float = !is_fbo_float;
        } else if (r < 66) { cur_msaa = rand() % 3;
        } else if (r < 69) {   // scene end
            if (bug != 2) ++vgl_unif_gen;
            dirty_shader_vert_unifs = dirty_shader_frag_unifs = (rand() & 1) ? 1 : dirty_shader_vert_unifs;
        }
        if (Draw(&progs[cur]) != GL_TRUE) abort();
        h = Mix(h, &gpu_fp, sizeof gpu_fp);
        h = Mix(h, gpu_v, 64);
        h = Mix(h, gpu_f, 48);
    }
    Result res = {copies, patcher_calls, h, vgl_uni_stat[6]};
    return res;
}

int main(void) {
    // Direct test of uni_hist_eq tail sensitivity and vgl_words_eq dirty gating
    {
        uint32_t a[16], b[16];
        for (int i = 0; i < 16; ++i) a[i] = b[i] = (uint32_t)(i + 1);
        assert(uni_hist_eq(a, b, 64) == 1);
        b[15] ^= 1u;
        assert(uni_hist_eq(a, b, 64) == 0);
        Reset(0);
        uint32_t v0[2] = {0x3F800000u, 0x40000000u};
        Write(&uni[0][0], v0);
        assert(progs[0].unif_changed[0] == 1 && dirty_shader_vert_unifs == 1);
        progs[0].unif_changed[0] = 0;
        dirty_shader_vert_unifs = 0;
        Write(&uni[0][0], v0); // identical value: must NOT dirty
        assert(progs[0].unif_changed[0] == 0 && dirty_shader_vert_unifs == 0);
        v0[1] ^= 1u;
        Write(&uni[0][0], v0); // changed value: MUST dirty
        assert(progs[0].unif_changed[0] == 1 && dirty_shader_vert_unifs == 1);
    }
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        const Result off = Play(0, 0, 0, seed, 0);
        const Result m = Play(1, 1, 0, seed, 0), u = Play(1, 0, 1, seed, 0), both = Play(1, 1, 1, seed, 0), h = Play(1, 0, 2, seed, 0), hb = Play(1, 1, 3, seed, 0);
        if (off.hash != m.hash || off.hash != u.hash || off.hash != both.hash || off.hash != h.hash || off.hash != hb.hash) { printf("seed %u: different output\n", seed); return 1; }
        if (!(m.patcher < off.patcher)) { printf("seed %u: memo saved nothing (%u, %u)\n", seed, m.patcher, off.patcher); return 1; }
        if (!(u.copies < off.copies)) { printf("seed %u: reuse saved nothing\n", seed); return 1; }
        if (hb.bad) { printf("seed %u: verify mode saw %u reuses that differ from the buffer\n", seed, hb.bad); return 1; }
        if (h.copies > u.copies) { printf("seed %u: the history made more copies than the last-copy reuse (%u, %u)\n", seed, h.copies, u.copies); return 1; }
        if (seed > 20 && !(h.copies < u.copies)) { printf("seed %u: the history saved nothing (%u, %u)\n", seed, h.copies, u.copies); return 1; }
        if (seed == 21) printf("history: copies %u (reuse 1) -> %u (reuse 2)\n", u.copies, h.copies);
        if (seed == 1) printf("patcher calls %u -> %u, copies %u -> %u\n", off.patcher, m.patcher, off.copies, u.copies);
    }
    // the test can fail: a write that does not mark, and a scene end that does not move the generation (the second only shows as a buffer across scenes, so it is checked by name)
    { const Result off = Play(0, 0, 0, 7, 0), bad = Play(1, 0, 1, 7, 1); if (off.hash == bad.hash) { puts("a write that does not mark went unseen"); return 1; } }
    // gem2b vglSetUniHistCap: a cap below every buffer's size makes the history act as the last-copy reuse alone, a cap that holds one stage's buffers (fs 48 B, vs 64 B) keeps its hits; the picture never differs
    for (uint32_t seed = 21; seed <= 30; ++seed) {
        const Result u = Play(1, 0, 1, seed, 0), full = Play(1, 0, 2, seed, 0);
        vgl_uni_hist_cap = 32; const Result c0 = Play(1, 0, 2, seed, 0);
        vgl_uni_hist_cap = 48; const Result c48 = Play(1, 0, 2, seed, 0);
        vgl_uni_hist_cap = 64; const Result c64 = Play(1, 0, 3, seed, 0);
        vgl_uni_hist_cap = 0;
        if (c0.hash != full.hash || c48.hash != full.hash || c64.hash != full.hash) { printf("seed %u: the cap changed the picture\n", seed); return 1; }
        if (c0.copies != u.copies) { printf("seed %u: cap 32 should leave only the last-copy reuse (%u, %u)\n", seed, c0.copies, u.copies); return 1; }
        if (!(c48.copies > full.copies && c48.copies < u.copies)) { printf("seed %u: cap 48 should keep the fragment history only (%u, %u, %u)\n", seed, full.copies, c48.copies, u.copies); return 1; }
        if (c64.copies != full.copies || c64.bad) { printf("seed %u: cap 64 should keep everything (%u, %u)\n", seed, c64.copies, full.copies); return 1; }
    }
    // Carbon #2: test gxm_cache multi-stream vstream_valid invalidation + GXS_GROUP_UBUF mask gating
    TestGxmCacheInvariants();
    // RND-2: test direct_sync_textures stale unit tracking after non-identity gap sampler program
    TestDirectTexIdentityStale();
    puts("vitaGL draw caches: the history cap keeps the picture and cuts the history by size");
    puts("vitaGL draw caches: same program and same uniform bytes at every draw");
    free(vgl_uni_hist_slab);
    free(vgl_uni_hist_entries);
    free(vgl_uni_hist_buckets);
    return 0;
}
