#!/bin/bash
# 1.3 vglSetDrawCaches: the macros of dependencies/vitaGL/source/custom_shaders.c over a model of sceGxm (a second, no console).
set -euo pipefail
VGX=$(cd "$(dirname "$0")/.." && pwd)
SRC=${CUSTOM_SHADERS_C:-$VGX/../dependencies/vitaGL/source/custom_shaders.c}
GXM=$(dirname "$SRC")/gxm.c
UT=$(dirname "$SRC")/utils/gxm_utils.c
GXC=$(dirname "$SRC")/utils/gxm_cache.h
BUILD=${TEST_BUILD:-$(mktemp -d)}
mkdir -p "$BUILD"
python3 - "$SRC" "$BUILD" "$GXM" "$UT" "$GXC" <<'PY'
import re, sys
src = open(sys.argv[1]).read()
def macro(start):
    i = src.index(start)
    j = i
    while True:
        e = src.index('\n', j)
        if src[e - 1] != '\\': return src[i:e + 1]
        j = e + 1
def func_in(text_src, sig):
    i = text_src.index(sig); j = text_src.index('{', i); d = 0; k = j
    while True:
        if text_src[k] == '{': d += 1
        elif text_src[k] == '}':
            d -= 1
            if d == 0: return text_src[i:k + 1] + '\n'
        k += 1
def func(sig):
    return func_in(src, sig)
up = src[src.index('#ifndef HAVE_FFP_SHADER_SUPPORT\n'):]
up = up[up.index('#define upload_uniforms()'):]
e = up.index('#else')
hist_start = src.index('#define VGL_UNI_HIST_BUDGET (512u * 1024u)')
hist_end = src.index('void vglSetDrawCaches(')
text = up[:e] + macro('#define setup_frag_program_tx(failed)') + macro('#define setup_frag_program()') + macro('#define vgl_fill_uniform_data(p, type, size, count)')
text += func('static inline __attribute__((always_inline)) SceGxmFragmentProgram *frag_memo_find(')
text += func('static inline __attribute__((always_inline)) void frag_memo_add(')
text += func('static __attribute__((noinline)) GLboolean vgl_patch_frag_program_slow(')
text += src[hist_start:hist_end]
text += func('static __attribute__((noinline)) void vgl_upload_vert_unifs_slow(')
text += func('static inline __attribute__((always_inline)) void vgl_upload_vert_unifs(')
text += func('static __attribute__((noinline)) void vgl_upload_frag_unifs_slow(')
text += func('static inline __attribute__((always_inline)) void vgl_upload_frag_unifs(')
assert '#define VGL_UNI_HIST_BUDGET (512u * 1024u)' in src and '#define VGL_UNI_HIST_SLOTS 1024u' in src and '#define VGL_UNI_HIST_BUCKETS 2048u' in src, 'the model\'s constants differ from the source'
assert 'uint32_t vgl_uni_hist_cap = 256u;' in src, 'default vgl_uni_hist_cap must be 256u'
open(sys.argv[2] + '/fixture.inc', 'w').write(text)
# Carbon #2: extract real vgl_gxc_t, vgl_gxc_reset, vgl_gxc_SetVertexProgram, vgl_gxc_SetVertexStream,
# vgl_gxc_DrawPrecomputed, vgl_gxs_VertexDefaultUBuf, vgl_gxs_FragmentDefaultUBuf from utils/gxm_cache.h
gxc = open(sys.argv[5]).read()
t_start = gxc.index('typedef struct {')
t_end = gxc.index('} vgl_gxc_t;') + len('} vgl_gxc_t;')
e_start = gxc.index('enum {\n\tGXS_FDEPTHFUNC')
e_end = gxc.index('#define GXS_GROUP_UBUF 0x20') + len('#define GXS_GROUP_UBUF 0x20')
gxc_text = gxc[t_start:t_end] + '\n' + gxc[e_start:e_end] + '\n'
gxc_funcs = ''.join([
    func_in(gxc, 'static inline __attribute__((always_inline)) void vgl_gxc_reset('),
    func_in(gxc, 'static inline __attribute__((always_inline)) void vgl_gxc_SetVertexProgram('),
    func_in(gxc, 'static inline __attribute__((always_inline)) int vgl_gxc_SetVertexStream('),
    func_in(gxc, 'static inline __attribute__((always_inline)) int vgl_gxc_DrawPrecomputed('),
    func_in(gxc, 'static inline __attribute__((always_inline)) int vgl_gxs_VertexDefaultUBuf('),
    func_in(gxc, 'static inline __attribute__((always_inline)) int vgl_gxs_FragmentDefaultUBuf('),
])
for sym in ('sceGxmSetVertexProgram', 'sceGxmSetVertexStream', 'sceGxmDrawPrecomputed',
            'sceGxmSetVertexDefaultUniformBuffer', 'sceGxmSetFragmentDefaultUniformBuffer'):
    gxc_funcs = gxc_funcs.replace(sym + '(', 'gxc_real_' + sym + '(')
open(sys.argv[2] + '/gxm_cache_fixture.inc', 'w').write(gxc_text + 'static vgl_gxc_t vgl_gxc;\n' + gxc_funcs)
# RND-2: extract real direct_setup_shader_textures + direct_sync_textures from custom_shaders.c
tex_sync = func('static __attribute__((noinline)) void direct_setup_shader_textures(') + func('static inline __attribute__((always_inline)) void direct_sync_textures(')
open(sys.argv[2] + '/tex_sync_fixture.inc', 'w').write(tex_sync)
assert 'vgl_tex_unit_stale' in tex_sync, 'direct_sync_textures must track vgl_tex_unit_stale (RND-2)'
open(sys.argv[2] + '/tex_sync_mutant.inc', 'w').write(tex_sync.replace('(vgl_tex_unit_dirty | vgl_tex_unit_stale)', 'vgl_tex_unit_dirty'))
# the mutant: the history compares only half the buffer (the test must see a different picture)
assert 'uint32_t w = n >> 2;' in text
open(sys.argv[2] + '/fixture_mutant.inc', 'w').write(text.replace('uint32_t w = n >> 2;', 'uint32_t w = n >> 3;', 1))
# what the model cannot see: every program start/delete/link resets the caches, every value write marks, the generation moves at scene end and at a wrap
for name in ('GLuint glCreateProgram(', 'void glDeleteProgram(', 'static void link_program_untimed('):
    assert 'program_caches_reset(' in func(name), name
fill = macro('#define vgl_fill_uniform_data(p, type, size, count)')
assert fill.count('u->changed[0] = 1') == 5 and fill.count('u->changed[1] = 1') == 5
assert fill.count('vgl_words_eq(') == 4
assert len(re.findall(r'__builtin_memcpy\(u->|vglSetUniformData\(u->', src)) == 8, 'unexpected write of a value outside vgl_fill_uniform_data'
assert src.count('u->changed = p->unif_changed') == 4
gxm = open(sys.argv[3]).read()
se = gxm[gxm.index('void scene_end(void)'):]; se = se[:se.index('\n}\n')]
assert 'vgl_unif_gen' in se
ut = open(sys.argv[4]).read()
fn = ut[ut.index('void *vglReserveUniformCircularPoolBuffer('):]; fn = fn[:fn.index('\n}\n')]
ro = ut[ut.index('GLboolean vglRolloverUniformPool('):]; ro = ro[:ro.index('\n}\n')]
assert 'vglRolloverUniformPool(' in fn and 'vgl_unif_gen' in ro
PY
${CC:-clang} -std=gnu11 -O1 -g -w -fsanitize=address,undefined -I"$BUILD" "$VGX/tests/vitagl_draw_caches.c" -o "$BUILD/vitagl_draw_caches"
"$BUILD/vitagl_draw_caches"
# the mutant must be caught (an equality test that ignores half of the bytes names a wrong copy)
mkdir -p "$BUILD/m" && cp "$BUILD/fixture_mutant.inc" "$BUILD/m/fixture.inc" && cp "$BUILD/gxm_cache_fixture.inc" "$BUILD/m/gxm_cache_fixture.inc" && cp "$BUILD/tex_sync_fixture.inc" "$BUILD/m/tex_sync_fixture.inc"
${CC:-clang} -std=gnu11 -O1 -g -w -fsanitize=address,undefined -I"$BUILD/m" "$VGX/tests/vitagl_draw_caches.c" -o "$BUILD/vitagl_draw_caches_mutant"
if "$BUILD/vitagl_draw_caches_mutant" >/dev/null 2>&1; then echo "MUTANT NOT CAUGHT: a half-buffer compare went unseen"; exit 1; fi
echo "vitaGL draw caches: the half-buffer-compare mutant is caught"
mkdir -p "$BUILD/m2" && cp "$BUILD/fixture.inc" "$BUILD/m2/fixture.inc" && cp "$BUILD/gxm_cache_fixture.inc" "$BUILD/m2/gxm_cache_fixture.inc" && cp "$BUILD/tex_sync_mutant.inc" "$BUILD/m2/tex_sync_fixture.inc"
${CC:-clang} -std=gnu11 -O1 -g -w -fsanitize=address,undefined -I"$BUILD/m2" "$VGX/tests/vitagl_draw_caches.c" -o "$BUILD/vitagl_draw_caches_rnd2_mutant"
if "$BUILD/vitagl_draw_caches_rnd2_mutant" >/dev/null 2>&1; then echo "MUTANT NOT CAUGHT: RND-2 stale texture unit went unseen"; exit 1; fi
echo "vitaGL draw caches: the RND-2 stale-unit mutant is caught"
