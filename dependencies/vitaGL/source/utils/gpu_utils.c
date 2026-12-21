/*
 * This file is part of vitaGL
 * Copyright 2017, 2018, 2019, 2020 Rinnegatamante
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation, version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

/* 
 * gpu_utils.c:
 * Utilities for GPU usage
 */

#include "../shared.h"

#include "texture_swizzler.h"
#include "geom_fix.h" // 0058

#ifdef HAVE_TEX_CACHE
#define XXH_STATIC_LINKING_ONLY
#define XXH_NAMESPACE VITAGL_
#include "xxhash_utils.h"
#endif

#define STB_DXT_IMPLEMENTATION
#include "stb_dxt.h"

#ifdef HAVE_TEX_CACHE
uint32_t vgl_tex_cache_freq = 3600; // Number of frames prior a texture becomes cacheable if not used
#endif

#define vgl_alloc_attempt(alignment, size, type) \
	res = vgl_memalign(alignment, size, type); \
	if (res) { \
		return res; \
	}

// VRAM usage setting
uint8_t use_vram_for_usse = GL_FALSE;

// Newlib mempool usage setting
GLboolean use_extra_mem = GL_TRUE;

/* MEMSITES BEGIN */
// 0041 MSC_VGL_MEMSITES (mem_utils.c): the allocation routines name their caller and their kind for the table of who holds each pool; with the switch off each costs one branch.
typedef struct {
	void *site;
	uint8_t kind;
} ms_ctx_t;
extern int vgl_ms_on;
ms_ctx_t vgl_ms_enter(uint8_t kind, void *ra);
void vgl_ms_leave(ms_ctx_t *old);
void vgl_ms_note_spill(void *ptr, size_t size);
void vgl_ms_recovery(size_t size);
static inline __attribute__((always_inline)) ms_ctx_t ms_enter_if_on(uint8_t kind, void *ra) {
	ms_ctx_t o = { NULL, 0 };
	if (__builtin_expect(vgl_ms_on, 0))
		o = vgl_ms_enter(kind, ra);
	return o;
}
static inline __attribute__((always_inline)) void ms_leave_if_on(ms_ctx_t *o) {
	if (__builtin_expect(vgl_ms_on, 0))
		vgl_ms_leave(o);
}
#define MS_ENTER(kind) ms_ctx_t ms_ctx_var __attribute__((cleanup(ms_leave_if_on))) = ms_enter_if_on(kind, __builtin_return_address(0))
#define MS_SPILL(res, size) \
	if (__builtin_expect(vgl_ms_on, 0)) \
		vgl_ms_note_spill(res, size)
/* MEMSITES END */

static inline __attribute__((always_inline)) uint64_t morton_1(uint64_t x) {
	x = x & 0x5555555555555555;
	x = (x | (x >> 1)) & 0x3333333333333333;
	x = (x | (x >> 2)) & 0x0F0F0F0F0F0F0F0F;
	x = (x | (x >> 4)) & 0x00FF00FF00FF00FF;
	x = (x | (x >> 8)) & 0x0000FFFF0000FFFF;
	x = (x | (x >> 16)) & 0xFFFFFFFFFFFFFFFF;
	return x;
}

static inline __attribute__((always_inline)) void d2xy_morton(uint64_t d, uint64_t *x, uint64_t *y) {
	*x = morton_1(d);
	*y = morton_1(d >> 1);
}

static inline __attribute__((always_inline)) void extract_block(const uint8_t *src, int width, uint8_t *block) {
	for (int j = 0; j < 4; j++) {
		vgl_fast_memcpy(&block[j * 4 * 4], src, 16);
		src += width * 4;
	}
}

void dxt_compress(uint8_t *dst, uint8_t *src, int w, int h, int isdxt5) {
	uint8_t block[64];
	int s = MAX(w, h);
	uint32_t num_blocks = (s * s) / 16;
	uint64_t d, offs_x, offs_y;
	for (d = 0; d < num_blocks; d++) {
		d2xy_morton(d, &offs_x, &offs_y);
		if (offs_x * 4 >= h)
			continue;
		if (offs_y * 4 >= w)
			continue;
		extract_block(src + offs_y * 16 + offs_x * w * 16, w, block);
		stb_compress_dxt_block(dst, block, isdxt5, fast_texture_compression ? STB_DXT_NORMAL : STB_DXT_HIGHQUAL);
		dst += isdxt5 ? 16 : 8;
	}
}

static inline __attribute__((always_inline)) void *gpu_alloc_mapped_aligned_for_cpu_inner(size_t alignment, size_t size) {
	void *res;
	vgl_alloc_attempt(alignment, size, VGL_MEM_RAM)
	vgl_alloc_attempt(alignment, size, VGL_MEM_PHYCONT)
	vgl_alloc_attempt(alignment, size, VGL_MEM_BUDGET)
	vgl_alloc_attempt(alignment, size, VGL_MEM_VRAM)
	if (use_extra_mem) {
		res = vgl_memalign(alignment, size, VGL_MEM_EXTERNAL);
		MS_SPILL(res, size); // 0041
	}
	return res;
}

static inline __attribute__((always_inline)) void *gpu_alloc_mapped_aligned_for_gpu_inner(size_t alignment, size_t size) {
	void *res;
	vgl_alloc_attempt(alignment, size, VGL_MEM_VRAM)
	vgl_alloc_attempt(alignment, size, VGL_MEM_RAM)
	vgl_alloc_attempt(alignment, size, VGL_MEM_PHYCONT)
	vgl_alloc_attempt(alignment, size, VGL_MEM_BUDGET)
	if (use_extra_mem) {
		res = vgl_memalign(alignment, size, VGL_MEM_EXTERNAL);
		MS_SPILL(res, size); // 0041
	}
	return res;
}

#ifdef HAVE_TEX_CACHE
static inline __attribute__((always_inline)) uint32_t vgl_cache_old_textures(size_t size) {
	// Cache any unused texture to free enough space
	uint32_t cached_elements = 0;
	uint32_t cached_bytes = 0;
	while (vgl_uncached_tex_head && cached_bytes < size) {
		texture *tex = vgl_uncached_tex_head; // Just some readability sugar
		if ((tex->last_frame == OBJ_NOT_USED && tex->upload_frame != vgl_framecount) || (vgl_framecount - tex->last_frame > vgl_tex_cache_freq && tex->last_frame < OBJ_CACHED)) {
			if (tex->next) {
				tex->next->prev = NULL;
			}
			tex->last_frame = OBJ_CACHED;
			SceGxmTextureFormat tex_format = vglGetTexFormat(&tex->gxm_tex);
			uint8_t bpp = tex_format_to_bytespp(tex_format);
			uint32_t orig_w, orig_h;
			vglGetTexSizes(&tex->gxm_tex, &orig_w, &orig_h);
			uint32_t size = VGL_ALIGN(orig_w, 8) * bpp * orig_h;
			char fname[256], hash_str[24];
			uint64_t hash = XXH3_64bits(tex->data, size);
			sprintf(hash_str, "%llX", hash);
			sprintf(fname, "%s/%c%c", vgl_file_cache_path, hash_str[0], hash_str[1]);
			sceIoMkdir(fname, 0777);
			sprintf(fname, "%s/%c%c/%s.raw", vgl_file_cache_path, hash_str[0], hash_str[1], hash_str);
			SceUID f = sceIoOpen(fname, SCE_O_CREAT | SCE_O_TRUNC | SCE_O_WRONLY, 0777);
			sceIoWrite(f, tex->data, size);
			sceIoClose(f);
			vgl_free(tex->data);
			tex->hash = hash;
			tex->prev = NULL;
			tex->next = NULL;
			cached_elements++;
			cached_bytes += size;
		} else {
			break;
		}
	}
	vgl_log("%s:%d gpu_alloc_mapped_aligned failed with a requested size of %u bytes, cached %d textures to recover %d bytes.\n", __FILE__, __LINE__, size, cached_elements, cached_bytes);
	return cached_bytes;
}
#endif

int unsafe_allocator_counter = 0;

// 0036: the recovery's wait is bounded (vglSetGcPauseMs, default 16 ms; 1000 = about the 1 s a failed allocation used to stop the thread for) and counted (vglGetGcRecoveryStats).
#include "gc_retry.h"
uint32_t vgl_gc_pause_ms = 16;
static vgl_gc_stats gc_stats;
static uint32_t gc_note_count;

void vglSetGcPauseMs(int ms) {
	vgl_gc_pause_ms = ms < 0 ? 0 : (ms > 5000 ? 5000 : (uint32_t)ms);
}

void vglGetGcRecoveryStats(uint32_t *recoveries, uint32_t *resolved, uint32_t *failed, uint32_t *pauses, uint32_t *legacy, uint32_t *cycles, uint32_t *max_us, uint64_t *total_us, uint64_t *pause_us, uint64_t *bytes) {
	if (recoveries) *recoveries = __atomic_load_n(&gc_stats.recoveries, __ATOMIC_RELAXED);
	if (resolved) *resolved = __atomic_load_n(&gc_stats.resolved, __ATOMIC_RELAXED);
	if (failed) *failed = __atomic_load_n(&gc_stats.failed, __ATOMIC_RELAXED);
	if (pauses) *pauses = __atomic_load_n(&gc_stats.pauses, __ATOMIC_RELAXED);
	if (legacy) *legacy = __atomic_load_n(&gc_stats.legacy, __ATOMIC_RELAXED);
	if (cycles) *cycles = __atomic_load_n(&gc_stats.cycles, __ATOMIC_RELAXED);
	if (max_us) *max_us = __atomic_load_n(&gc_stats.max_us, __ATOMIC_RELAXED);
	if (total_us) *total_us = __atomic_load_n(&gc_stats.total_us, __ATOMIC_RELAXED);
	if (pause_us) *pause_us = __atomic_load_n(&gc_stats.pause_us, __ATOMIC_RELAXED);
	if (bytes) *bytes = __atomic_load_n(&gc_stats.bytes, __ATOMIC_RELAXED);
}

// 0036 test knob (default off): every `every`-th GPU allocation of 64 KiB or more is treated as refused by every pool, and the following `fails` tries of its recovery are refused too, so the
// recovery runs (finish, collector cycles, timed wait when fails > 4) in an emulator that has memory to spare. vglSetGcTestInject(0, 0) = off.
static uint32_t gc_inject_every, gc_inject_fails, gc_inject_count, gc_inject_hits;
static int gc_inject_left;
void vglSetGcTestInject(int every, int fails) {
	gc_inject_every = every < 0 ? 0 : (uint32_t)every;
	gc_inject_fails = fails < 0 ? 0 : (uint32_t)fails;
}
static int gc_inject_hit(size_t size) {
	if (!gc_inject_every || size < 65536) return 0;
	if (__atomic_add_fetch(&gc_inject_count, 1, __ATOMIC_RELAXED) % gc_inject_every) return 0;
	__atomic_add_fetch(&gc_inject_hits, 1, __ATOMIC_RELAXED);
	__atomic_store_n(&gc_inject_left, (int)gc_inject_fails, __ATOMIC_RELAXED);
	return 1;
}
uint32_t vglGetGcTestInjectHits(void) {
	return __atomic_load_n(&gc_inject_hits, __ATOMIC_RELAXED);
}

void vgl_gc_note_legacy(void) {
	__atomic_add_fetch(&gc_stats.legacy, 1, __ATOMIC_RELAXED);
}

typedef struct gc_rec_ctx {
	size_t alignment, size;
	GLboolean for_gpu;
} gc_rec_ctx;

static void gc_rec_finish(void *c) {
	if (((gc_rec_ctx *)c)->for_gpu) {
		// glFinish can recursively allocate the depth surface being recovered.
		sceGxmFinish(gxm_context);
	} else {
		glFinish();
	}
	if (vgl_fg_on)
		vgl_fg_flush_all(); // 0050: the free guard's held deletes go to the collector that the next step runs
}

static int gc_rec_cycle(void *c) {
	// A nested depth allocation may have failed through the void glFinish call.
	if (vgl_gc_failed()) return 0;
	unsafe_allocator_counter++;
#if defined(HAVE_SINGLE_THREADED_GC) && !defined(HAVE_PTHREAD)
	garbage_collector(0, NULL);
	return 1;
#else
	return vgl_gc_recover();
#endif
}

static void *gc_rec_attempt(void *c) {
	if (vgl_gc_failed()) return NULL;
	const gc_rec_ctx *r = (const gc_rec_ctx *)c;
	if (__atomic_load_n(&gc_inject_left, __ATOMIC_RELAXED) > 0 && __atomic_sub_fetch(&gc_inject_left, 1, __ATOMIC_RELAXED) >= 0) return NULL; // test knob
	return r->for_gpu ? gpu_alloc_mapped_aligned_for_gpu_inner(r->alignment, r->size) : gpu_alloc_mapped_aligned_for_cpu_inner(r->alignment, r->size);
}

static void gc_rec_delay(void *c, uint32_t us) {
	sceKernelDelayThread(us);
}

static uint64_t gc_rec_now(void *c) {
	return sceKernelGetSystemTimeWide();
}

static void *gpu_alloc_mapped_aligned_recover(size_t alignment, size_t size, GLboolean for_gpu) {
	if (vgl_gc_failed()) return NULL;
	gc_rec_ctx ctx = {alignment, size, for_gpu};
	const vgl_gc_ops ops = {&ctx, gc_rec_finish, gc_rec_cycle, gc_rec_attempt, gc_rec_delay, gc_rec_now};
	const uint32_t before_pauses = __atomic_load_n(&gc_stats.pauses, __ATOMIC_RELAXED);
	const uint64_t t0 = sceKernelGetSystemTimeWide();
	void *res = vgl_gc_retry(&ops, &gc_stats, size, FRAME_PURGE_FREQ, vgl_gc_pause_ms * 1000u, 2000);
	const uint32_t n = __atomic_add_fetch(&gc_note_count, 1, __ATOMIC_RELAXED);
	if (n <= 8 || (n & 63) == 0) // one line per recovery for the first eight, then one in 64
		vgl_log("%s:%d GPU memory recovery #%u: %u bytes asked, %s after %u us (%s, limit %u ms)\n", __FILE__, __LINE__, n, (unsigned)size, res ? "obtained" : "NOT obtained",
		        (unsigned)(sceKernelGetSystemTimeWide() - t0), __atomic_load_n(&gc_stats.pauses, __ATOMIC_RELAXED) != before_pauses ? "timed wait used" : "no timed wait", (unsigned)vgl_gc_pause_ms);
	return res;
}

void *gpu_alloc_mapped_aligned_unsafe_for_cpu(size_t alignment, size_t size) {
	MS_ENTER(2); // 0041
	return gpu_alloc_mapped_aligned_recover(alignment, size, GL_FALSE);
}

void *gpu_alloc_mapped_aligned_unsafe_for_gpu(size_t alignment, size_t size) {
	MS_ENTER(1); // 0041
	return gpu_alloc_mapped_aligned_recover(alignment, size, GL_TRUE);
}

void *gpu_alloc_mapped_aligned_for_cpu(size_t alignment, size_t size) {
	MS_ENTER(2); // 0041
	void *res = gc_inject_hit(size) ? NULL : gpu_alloc_mapped_aligned_for_cpu_inner(alignment, size);
	if (res) {
		return res;
	}
	
#ifdef HAVE_TEX_CACHE
	if (vgl_cache_old_textures(size) >= size) {
		return gpu_alloc_mapped_aligned_for_cpu(alignment, size);
	}
#endif

	// Attempt to force garbage collector in order to try to free some mem in an unsafe way
#ifdef LOG_ERRORS
	vgl_log("%s:%d gpu_alloc_mapped_aligned_for_cpu failed with a requested size of %u bytes, attempting to forcefully free required memory.\n", __FILE__, __LINE__, size);
#endif
	if (__builtin_expect(vgl_ms_on, 0))
		vgl_ms_recovery(size); // 0041
	unsafe_allocator_counter = 0;
	res = gpu_alloc_mapped_aligned_unsafe_for_cpu(alignment, size);

#ifdef LOG_ERRORS
	if (!res) {
		vgl_log("%s:%d gpu_alloc_mapped_aligned_unsafe_for_cpu failed with a requested size of %u bytes.\n", __FILE__, __LINE__, size);
	} else {
		vgl_log("%s:%d gpu_alloc_mapped_aligned_unsafe_for_cpu successfully allocated the requested memory after forcing %d garbage collection cycles.\n", __FILE__, __LINE__, unsafe_allocator_counter);
	}
#endif

	return res;
}

void *gpu_alloc_mapped_aligned_for_gpu(size_t alignment, size_t size) {
	MS_ENTER(1); // 0041
	void *res = gc_inject_hit(size) ? NULL : gpu_alloc_mapped_aligned_for_gpu_inner(alignment, size);
	if (res) {
		return res;
	}
	
#ifdef HAVE_TEX_CACHE
	if (vgl_cache_old_textures(size) >= size) {
		return gpu_alloc_mapped_aligned_for_gpu(alignment, size);
	}
#endif

	// Attempt to force garbage collector in order to try to free some mem in an unsafe way
#ifdef LOG_ERRORS
	vgl_log("%s:%d gpu_alloc_mapped_aligned_for_gpu failed with a requested size of %u bytes, attempting to forcefully free required memory.\n", __FILE__, __LINE__, size);
#endif
	if (__builtin_expect(vgl_ms_on, 0))
		vgl_ms_recovery(size); // 0041
	unsafe_allocator_counter = 0;
	res = gpu_alloc_mapped_aligned_unsafe_for_gpu(alignment, size);

#ifdef LOG_ERRORS
	if (!res) {
		vgl_log("%s:%d gpu_alloc_mapped_aligned_unsafe_for_gpu failed with a requested size of %u bytes.\n", __FILE__, __LINE__, size);
	} else {
		vgl_log("%s:%d gpu_alloc_mapped_aligned_unsafe_for_gpu successfully allocated the requested memory after forcing %d garbage collection cycles.\n", __FILE__, __LINE__, unsafe_allocator_counter);
	}
#endif

	return res;
}

void *gpu_vertex_usse_alloc_mapped(size_t size, unsigned int *usse_offset) {
	MS_ENTER(6); // 0041
	// Allocating memblock
	void *addr;
	if (use_vram_for_usse) {
		addr = gpu_alloc_mapped_aligned_for_gpu(4096, size);
	} else {
		addr = gpu_alloc_mapped_aligned_for_cpu(4096, size);
	}

	// Mapping memblock into sceGxm as vertex USSE memory
	sceGxmMapVertexUsseMemory(addr, size, usse_offset);

	// Returning memblock starting address
	return addr;
}

void gpu_vertex_usse_free_mapped(void *addr) {
	// Unmapping memblock from sceGxm as vertex USSE memory
	sceGxmUnmapVertexUsseMemory(addr);

	// Deallocating memblock
	vgl_free(addr);
}

void *gpu_fragment_usse_alloc_mapped(size_t size, unsigned int *usse_offset) {
	MS_ENTER(6); // 0041
	// Allocating memblock
	void *addr;
	if (use_vram_for_usse) {
		addr = gpu_alloc_mapped_aligned_for_gpu(4096, size);
	} else {
		addr = gpu_alloc_mapped_aligned_for_cpu(4096, size);
	}

	// Mapping memblock into sceGxm as fragment USSE memory
	sceGxmMapFragmentUsseMemory(addr, size, usse_offset);

	// Returning memblock starting address
	return addr;
}

void gpu_fragment_usse_free_mapped(void *addr) {
	// Unmapping memblock from sceGxm as fragment USSE memory
	sceGxmUnmapFragmentUsseMemory(addr);

	// Deallocating memblock
	vgl_free(addr);
}

static inline __attribute__((always_inline)) int tex_format_to_alignment(SceGxmTextureFormat format) {
	switch (format & 0x9F000000) {
	case SCE_GXM_TEXTURE_BASE_FORMAT_UBC2:
	case SCE_GXM_TEXTURE_BASE_FORMAT_UBC3:
		return 16;
	default:
		return 8;
	}
}

void *gpu_alloc_palette(const void *data, uint32_t w, uint32_t bpe) {
	MS_ENTER(5); // 0041
	// Allocating palette data buffer
	void *texture_palette = gpu_alloc_mapped_aligned_for_gpu(SCE_GXM_PALETTE_ALIGNMENT, 256 * sizeof(uint32_t));

	// Initializing palette
	if (data == NULL) {
		vgl_memset(texture_palette, 0, 256 * sizeof(uint32_t));
	} else if (bpe == 4) {
		vgl_fast_memcpy(texture_palette, data, w * sizeof(uint32_t));
	}

	// Returning palette
	return texture_palette;
}

void gpu_alloc_cube_texture(uint32_t w, uint32_t h, SceGxmTextureFormat format, SceGxmTransferFormat src_format, const void *data, texture *tex, uint8_t src_bpp, int index) {
	MS_ENTER(3); // 0041
	// If there's already a texture in passed texture object we first dealloc it
	if (tex->status == TEX_VALID && tex->faces_counter >= 6) {
		gpu_free_texture_data(tex);
		tex->faces_counter = 1;
	} else {
		tex->faces_counter++;
	}

	// Getting texture format bpp
	uint8_t bpp = tex_format_to_bytespp(format);

	// Allocating texture data buffer
	const int face_size = VGL_ALIGN(w, 8) * h * bpp;
	void *base_texture_data = tex->faces_counter == 1 ? gpu_alloc_mapped_for_gpu(face_size * 6) : tex->data;

	if (base_texture_data) {
		// Calculating face texture data pointer
		uint8_t *texture_data = (uint8_t *)base_texture_data + face_size * index;

		if (data) {
			const int tex_size = w * h * bpp;
			void *mapped_data = gpu_alloc_mapped_temp(tex_size);
			vgl_fast_memcpy(mapped_data, data, tex_size);
			SceGxmTransferFormat dst_fmt = tex_format_to_transfer(format);
			sceGxmTransferCopy(
				w, h, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
				src_format, SCE_GXM_TRANSFER_LINEAR,
				mapped_data, 0, 0, w * src_bpp,
				dst_fmt, SCE_GXM_TRANSFER_SWIZZLED,
				texture_data, 0, 0, VGL_ALIGN(w, 8) * bpp,
				NULL, 0, NULL);
		} else {
			vgl_memset(texture_data, 0, face_size);
		}

		// Initializing texture and validating it
		tex->mip_count = 0;
		vglInitCubeTexture(&tex->gxm_tex, base_texture_data, format, w, h, tex->mip_count);
		tex->palette_data = NULL;
		tex->status = TEX_VALID;
		tex->data = base_texture_data;
#ifndef TEXTURES_SPEEDHACK
		tex->last_frame = OBJ_NOT_USED;
#endif
#ifdef HAVE_TEX_CACHE
		mark_as_cacheable(tex)
#endif
	}
}

void gpu_alloc_texture(uint32_t w, uint32_t h, SceGxmTextureFormat format, const void *data, texture *tex, uint8_t src_bpp, uint32_t (*read_cb)(void *), void (*write_cb)(void *, uint32_t), GLboolean fast_store) {
	MS_ENTER(3); // 0041
	// If there's already a texture in passed texture object we first dealloc it
	if (tex->status == TEX_VALID) {
		gpu_free_texture_data(tex);
	}

	// Getting texture format bpp
	uint8_t bpp = tex_format_to_bytespp(format);

	// Allocating texture data buffer
	const int aligned_w = VGL_ALIGN(w, 8);
	const int tex_size = aligned_w * h * bpp;
	void *texture_data = gpu_alloc_mapped_for_gpu(tex_size);

	if (texture_data) {
		// Initializing texture data buffer
		if (data) {
			uint8_t *src = (uint8_t *)data;
			uint8_t *dst;
			if (fast_store) { // Internal Format and Data Format are the same, we can just use vgl_fast_memcpy for better performance
				if (aligned_w == w) // Texture size is already aligned, we can use a single vgl_fast_memcpy for better performance
					vgl_tex_copy(texture_data, src, tex_size); // 0051
				else {
					uint32_t line_size = w * bpp;
					for (int i = 0; i < h; i++) {
						dst = ((uint8_t *)texture_data) + (aligned_w * bpp) * i;
						vgl_fast_memcpy(dst, src, line_size);
						src += line_size;
					}
					if (__builtin_expect(vgl_addr_needs_dcache_flush(texture_data), 0))
						vgl_dcache_flush(texture_data, tex_size);
				}
			} else { // Different internal and data formats, we need to go with slower callbacks system
				for (int i = 0; i < h; i++) {
					dst = ((uint8_t *)texture_data) + (aligned_w * bpp) * i;
					for (int j = 0; j < w; j++) {
						uint32_t clr = read_cb(src);
						write_cb(dst, clr);
						src += src_bpp;
						dst += bpp;
					}
				}
				if (__builtin_expect(vgl_addr_needs_dcache_flush(texture_data), 0))
					vgl_dcache_flush(texture_data, tex_size);
			}
		} else {
			vgl_memset(texture_data, 0, tex_size);
			if (__builtin_expect(vgl_addr_needs_dcache_flush(texture_data), 0))
				vgl_dcache_flush(texture_data, tex_size);
		}

		// Initializing texture and validating it
		tex->mip_count = 1;
		vglInitLinearTexture(&tex->gxm_tex, texture_data, format, w, h, tex->mip_count);
		if ((format & 0x9F000000U) == SCE_GXM_TEXTURE_BASE_FORMAT_P8) {
			tex->palette_data = color_table;
		} else {
			tex->palette_data = NULL;
		}
		tex->status = TEX_VALID;
		tex->data = texture_data;
#ifndef TEXTURES_SPEEDHACK
		tex->last_frame = OBJ_NOT_USED;
#endif
#ifdef HAVE_TEX_CACHE
		mark_as_cacheable(tex)
#endif
	}
}

void gpu_alloc_paletted_texture(int32_t level, uint32_t w, uint32_t h, SceGxmTextureFormat format, const void *data, texture *tex, uint8_t src_bpp, uint32_t (*read_cb)(void *)) {
	MS_ENTER(3); // 0041
	// If there's already a texture in passed texture object we first dealloc it
	if (tex->status == TEX_VALID) {
		gpu_free_texture_data(tex);
	}

	// Check if the texture is P8
	uint8_t is_p8 = tex_format_to_bytespp(format);
	uint32_t orig_w = w;
	uint32_t orig_h = h;

	// Calculating texture data buffer size
	uint32_t tex_size = 0;
	for (int j = 0; j <= level; j++) {
		uint32_t aligned_w = VGL_ALIGN(w, 8);
		tex_size += (is_p8 ? aligned_w : aligned_w / 2) * h;
		if (w > 1) {
			w /= 2;
		}
		if (h > 1) {
			h /= 2;
		}
	}

	// Allocating texture and palette data buffers
	int num_entries = is_p8 ? 256 : 16;
	tex->palette_data = gpu_alloc_mapped_aligned_for_gpu(SCE_GXM_PALETTE_ALIGNMENT, num_entries * sizeof(uint32_t));
	tex->data = gpu_alloc_mapped_for_gpu(tex_size);

	// Populating palette data
	uint32_t *palette_data = (uint32_t *)tex->palette_data;
	if (data) {
		uint8_t *src = (uint8_t *)data;
		for (int i = 0; i < num_entries; i++) {
			palette_data[i] = read_cb(src);
			src += src_bpp;
		}

		// Populating texture data
		uint8_t *dst = (uint8_t *)tex->data;
		uint32_t mip_w = orig_w;
		uint32_t mip_h = orig_h;
		for (int j = 0; j <= level; j++) {
			uint32_t aligned_w = VGL_ALIGN(mip_w, 8);
			uint32_t src_row_size = is_p8 ? mip_w : (mip_w + 1) / 2;
			uint32_t dst_row_size = is_p8 ? aligned_w : aligned_w / 2;
			for (uint32_t y = 0; y < mip_h; y++) {
				if (is_p8) {
					vgl_fast_memcpy(dst, src, src_row_size);
				} else {
					for (uint32_t x = 0; x < src_row_size; x++) {
						dst[x] = ((src[x] & 0x0F) << 4) | (src[x] >> 4);
					}
				}
				src += src_row_size;
				dst += dst_row_size;
			}
			if (mip_w > 1) {
				mip_w /= 2;
			}
			if (mip_h > 1) {
				mip_h /= 2;
			}
		}
	} else {
		vgl_memset(palette_data, 0, num_entries * sizeof(uint32_t));
		vgl_memset(tex->data, 0, tex_size);
	}
	if (__builtin_expect(vgl_addr_needs_dcache_flush(tex->palette_data), 0))
		vgl_dcache_flush(tex->palette_data, num_entries * sizeof(uint32_t));
	if (__builtin_expect(vgl_addr_needs_dcache_flush(tex->data), 0))
		vgl_dcache_flush(tex->data, tex_size);

	// Initializing texture and validating it
	tex->mip_count = level + 1;
	vglInitLinearTexture(&tex->gxm_tex, tex->data, format, orig_w, orig_h, tex->mip_count);
	tex->status = TEX_VALID;
#ifndef TEXTURES_SPEEDHACK
	tex->last_frame = OBJ_NOT_USED;
#endif
#ifdef HAVE_TEX_CACHE
	mark_as_cacheable(tex)
#endif
}

static inline __attribute__((always_inline)) int gpu_get_compressed_mip_size(int level, int width, int height, SceGxmTextureFormat format) {
	switch (format) {
	case SCE_GXM_TEXTURE_FORMAT_PVRT2BPP_1BGR:
	case SCE_GXM_TEXTURE_FORMAT_PVRT2BPP_ABGR:
		return (MAX(width, 16) * MAX(height, 8) * 2 + 7) / 8;
	case SCE_GXM_TEXTURE_FORMAT_PVRT4BPP_1BGR:
	case SCE_GXM_TEXTURE_FORMAT_PVRT4BPP_ABGR:
		return (MAX(width, 8) * MAX(height, 8) * 4 + 7) / 8;
	case SCE_GXM_TEXTURE_FORMAT_PVRTII2BPP_ABGR:
		return ceil(width / 8.0) * ceil(height / 4.0) * 8;
	case SCE_GXM_TEXTURE_FORMAT_PVRTII4BPP_ABGR:
		return ((width + 3) / 4) * ((height + 3) / 4) * 8;
	case SCE_GXM_TEXTURE_FORMAT_UBC1_1BGR:
	case SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR:
	case SCE_GXM_TEXTURE_FORMAT_ETC1_1BGR:
	case SCE_GXM_TEXTURE_FORMAT_UBC4_R:
		return ((width + 3) / 4) * ((height + 3) / 4) * 8;
	case SCE_GXM_TEXTURE_FORMAT_UBC2_ABGR:
	case SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR:
	case SCE_GXM_TEXTURE_FORMAT_UBC5_GR:
		return ((width + 3) / 4) * ((height + 3) / 4) * 16;
	default:
		return 0;
	}
}

static inline __attribute__((always_inline)) int gpu_get_compressed_mipchain_size(int level, int width, int height, SceGxmTextureFormat format) {
	int size = 0;

	for (int currentLevel = 0; currentLevel <= level; currentLevel++) {
		size += gpu_get_compressed_mip_size(currentLevel, width, height, format);
		if (width > 1) {
			width /= 2;
		}
		if (height > 1) {
			height /= 2;
		}
	}

	return size;
}

static inline __attribute__((always_inline)) int gpu_get_compressed_mip_offset(int level, int width, int height, SceGxmTextureFormat format) {
	return gpu_get_compressed_mipchain_size(level - 1, width, height, format);
}

void gpu_alloc_compressed_cube_texture(uint32_t w, uint32_t h, SceGxmTextureFormat format, uint32_t image_size, const void *data, texture *tex, uint8_t src_bpp, GLboolean uncompressed, int index) {
	MS_ENTER(3); // 0041
	// If there's already a texture in passed texture object we first dealloc it
	if (tex->status == TEX_VALID && tex->faces_counter >= 6) {
		gpu_free_texture_data(tex);
		tex->faces_counter = 1;
	} else
		tex->faces_counter++;

	// Calculating swizzled compressed texture size on memory
	if (!image_size)
		image_size = gpu_get_compressed_mip_size(0, w, h, format);

	const uint32_t aligned_width = nearest_po2(w);
	const uint32_t aligned_height = nearest_po2(h);
	uint32_t max_width, max_height, aligned_max_width, aligned_max_height;
	max_width = w;
	max_height = h;
	aligned_max_width = aligned_width;
	aligned_max_height = aligned_height;

	// Allocating texture data buffer
	const int mip_offset = gpu_get_compressed_mip_offset(0, aligned_max_width, aligned_max_height, format);
	const int face_size = gpu_get_compressed_mipchain_size(0, aligned_max_width, aligned_max_height, format);
	const int mip_size = face_size - mip_offset;
	void *base_texture_data = tex->faces_counter == 1 ? gpu_alloc_mapped_for_gpu(face_size * 6) : tex->data;
	void *texture_data = (uint8_t *)base_texture_data + face_size * index;

	// Initializing texture data buffer
	if (texture_data) {
		void *mip_data = (void *)((uint8_t *)texture_data + mip_offset);
		GLboolean used_transfer = GL_FALSE;
		if (data) {
			if (uncompressed) {
				// Performing swizzling and DXT compression
				uint8_t alignment = tex_format_to_alignment(format);
				dxt_compress(mip_data, (uint8_t *)data, aligned_width, aligned_height, alignment == 16);
			} else {
				// Perform swizzling if necessary.
				switch (format) {
				case SCE_GXM_TEXTURE_FORMAT_PVRT2BPP_1BGR:
				case SCE_GXM_TEXTURE_FORMAT_PVRT2BPP_ABGR:
				case SCE_GXM_TEXTURE_FORMAT_PVRT4BPP_1BGR:
				case SCE_GXM_TEXTURE_FORMAT_PVRT4BPP_ABGR:
					vgl_fast_memcpy(mip_data, data, image_size);
					break;
				case SCE_GXM_TEXTURE_FORMAT_UBC2_ABGR:
				case SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR:
				case SCE_GXM_TEXTURE_FORMAT_UBC5_GR:
					if (aligned_width == w && aligned_height == h && w >= 4 && h >= 4 && h <= 2048 && w <= 2048) {
#ifdef TEXTURE_UPLOADS_SPEEDHACK
						void *mapped_src = data;
#else
						void *mapped_src = gpu_alloc_mapped_temp(image_size);
						vgl_fast_memcpy(mapped_src, data, image_size);
#endif
						sceGxmTransferCopy(w / 4, h / 4, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
							SCE_GXM_TRANSFER_FORMAT_RAW128, SCE_GXM_TRANSFER_LINEAR, mapped_src, 0, 0, w * 4,
							SCE_GXM_TRANSFER_FORMAT_RAW128, SCE_GXM_TRANSFER_SWIZZLED, mip_data, 0, 0, w * 4, NULL, 0, NULL);
						used_transfer = GL_TRUE;
					} else {
						SwizzleTexData128Bpp((uint8_t *)mip_data, (uint8_t *)data, 0, 0, ALIGNBLOCK(w, 4), ALIGNBLOCK(h, 4), ALIGNBLOCK(w, 4), ALIGNBLOCK(MIN(aligned_width, aligned_height), 4));
					}
					break;
				case SCE_GXM_TEXTURE_FORMAT_ETC1_1BGR:
					SwizzleTexDataETC1((uint8_t *)mip_data, (uint8_t *)data, 0, 0, ALIGNBLOCK(w, 4), ALIGNBLOCK(h, 4), ALIGNBLOCK(w, 4), ALIGNBLOCK(MIN(aligned_width, aligned_height), 4));
					break;
				case SCE_GXM_TEXTURE_FORMAT_PVRTII2BPP_ABGR:
					if (aligned_width == w && aligned_height == h && w >= 8 && h >= 4 && h <= 2048 && w <= 2048) {
#ifdef TEXTURE_UPLOADS_SPEEDHACK
						void *mapped_src = data;
#else
						void *mapped_src = gpu_alloc_mapped_temp(image_size);
						vgl_fast_memcpy(mapped_src, data, image_size);
#endif
						sceGxmTransferCopy(w / 8, h / 4, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
							SCE_GXM_TRANSFER_FORMAT_RAW64, SCE_GXM_TRANSFER_LINEAR, mapped_src, 0, 0, w,
							SCE_GXM_TRANSFER_FORMAT_RAW64, SCE_GXM_TRANSFER_SWIZZLED, mip_data, 0, 0, w, NULL, 0, NULL);
						used_transfer = GL_TRUE;
					} else {
						SwizzleTexData64Bpp((uint8_t *)mip_data, (uint8_t *)data, 0, 0, ALIGNBLOCK(w, 8), ALIGNBLOCK(h, 4), ALIGNBLOCK(w, 8), MIN(ALIGNBLOCK(aligned_width, 8), ALIGNBLOCK(aligned_height, 4)));
					}
					break;
				default:
					if (aligned_width == w && aligned_height == h && w >= 4 && h >= 4 && h <= 2048 && w <= 2048) {
#ifdef TEXTURE_UPLOADS_SPEEDHACK
						void *mapped_src = data;
#else
						void *mapped_src = gpu_alloc_mapped_temp(image_size);
						vgl_fast_memcpy(mapped_src, data, image_size);
#endif
						sceGxmTransferCopy(w / 4, h / 4, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
							SCE_GXM_TRANSFER_FORMAT_RAW64, SCE_GXM_TRANSFER_LINEAR, mapped_src, 0, 0, w * 2,
							SCE_GXM_TRANSFER_FORMAT_RAW64, SCE_GXM_TRANSFER_SWIZZLED, mip_data, 0, 0, w * 2, NULL, 0, NULL);
						used_transfer = GL_TRUE;
					} else {
						SwizzleTexData64Bpp((uint8_t *)mip_data, (uint8_t *)data, 0, 0, ALIGNBLOCK(w, 4), ALIGNBLOCK(h, 4), ALIGNBLOCK(w, 4), ALIGNBLOCK(MIN(aligned_width, aligned_height), 4));
					}
					break;
				}
			}
		} else
			vgl_memset(mip_data, 0, mip_size);
		if (!used_transfer && __builtin_expect(vgl_addr_needs_dcache_flush(mip_data), 0))
			vgl_dcache_flush(mip_data, mip_size);

		// Initializing texture and validating it
		tex->mip_count = 0;
		vglInitCubeTexture(&tex->gxm_tex, base_texture_data, format, w, h, tex->mip_count);
		tex->palette_data = NULL;
		tex->status = TEX_VALID;
		tex->data = base_texture_data;
#ifndef TEXTURES_SPEEDHACK
		tex->last_frame = used_transfer ? vgl_framecount : OBJ_NOT_USED;
#endif
#ifdef HAVE_TEX_CACHE
		mark_as_cacheable(tex)
#endif
	}
}

GLboolean vgl_reserve_compressed_mips = GL_FALSE;
void vglReserveCompressedMips(GLboolean enable) {
	vgl_reserve_compressed_mips = enable ? GL_TRUE : GL_FALSE;
}
GLboolean vglGetReserveCompressedMips(void) {
	return vgl_reserve_compressed_mips;
}

void gpu_alloc_compressed_texture(int32_t mip_level, uint32_t w, uint32_t h, SceGxmTextureFormat format, uint32_t image_size, const void *data, texture *tex, uint8_t src_bpp, GLboolean uncompressed) {
	MS_ENTER(3); // 0041
	// If there's already a texture in passed texture object we first dealloc it
	if (tex->status == TEX_VALID && !mip_level)
		gpu_free_texture_data(tex);

	// Calculating swizzled compressed texture size on memory
	if (!image_size)
		image_size = gpu_get_compressed_mip_size(mip_level, w, h, format);

	const uint32_t aligned_width = nearest_po2(w);
	const uint32_t aligned_height = nearest_po2(h);
	uint32_t max_width, max_height, aligned_max_width, aligned_max_height;
	if (!mip_level) {
		max_width = w;
		max_height = h;
		aligned_max_width = aligned_width;
		aligned_max_height = aligned_height;
	} else {
		vglGetTexSizes(&tex->gxm_tex, &max_width, &max_height);
		aligned_max_width = nearest_po2(max_width);
		aligned_max_height = nearest_po2(max_height);
	}

	// Allocating texture data buffer
	const int mip_offset = gpu_get_compressed_mip_offset(mip_level, aligned_max_width, aligned_max_height, format);
	const int tex_size = gpu_get_compressed_mipchain_size(mip_level, aligned_max_width, aligned_max_height, format);
	const int mip_size = tex_size - mip_offset;

	int mip_count, tex_width, tex_height;
	void *texture_data;
	if (mip_level) {
		mip_count = tex->mip_count - 1;
		tex_width = max_width;
		tex_height = max_height;

		if (mip_count >= mip_level)
			texture_data = tex->data;
		else if (tex->data && (unsigned)vgl_mem_get_type_by_addr(tex->data) < VGL_MEM_EXTERNAL && vgl_malloc_usable_size(tex->data) >= (size_t)tex_size) {
			// Wave 7 (vglReserveCompressedMips): chain already fits in place without moving or fencing.
			texture_data = tex->data;
			mip_count = mip_level;
		} else {
			// Flush any in-flight sceGxmTransferCopy BEFORE vgl_realloc may relocate or free tex->data.
			sceGxmTransferFinish();
			texture_data = vgl_realloc(tex->data, tex_size);
			if (!texture_data) {
				// Reallocation in the same mspace failed, try manually.
				texture_data = gpu_alloc_mapped_for_gpu(tex_size);
				if (texture_data) {
					const int old_data_size = gpu_get_compressed_mipchain_size(mip_count, aligned_max_width, aligned_max_height, format);
					vgl_memcpy(texture_data, tex->data, old_data_size);
					gpu_free_texture_data(tex);
				}
			}

			// Set new mip count.
			if (texture_data) {
				if (mip_offset > 0 && __builtin_expect(vgl_addr_needs_dcache_flush(texture_data), 0))
					vgl_dcache_flush(texture_data, mip_offset);
				mip_count = mip_level;
			}
		}
	} else {
		mip_count = mip_level;
		tex_width = w;
		tex_height = h;
		int alloc_size = tex_size;
		if (vgl_reserve_compressed_mips) {
			int top = 0;
			for (uint32_t d = MAX(aligned_max_width, aligned_max_height); d > 1; d >>= 1)
				top++;
			alloc_size = gpu_get_compressed_mipchain_size(top, aligned_max_width, aligned_max_height, format);
		}
		texture_data = gpu_alloc_mapped_for_gpu(alloc_size);
	}

	// Initializing texture data buffer
	if (texture_data) {
		void *mip_data = (void *)((uint8_t *)texture_data + mip_offset);
		GLboolean used_transfer = GL_FALSE;
		if (data) {
			if (uncompressed) {
				// Performing swizzling and DXT compression
				uint8_t alignment = tex_format_to_alignment(format);
				dxt_compress(mip_data, (uint8_t *)data, aligned_width, aligned_height, alignment == 16);
			} else {
				// Perform swizzling if necessary.
				switch (format) {
				case SCE_GXM_TEXTURE_FORMAT_PVRT2BPP_1BGR:
				case SCE_GXM_TEXTURE_FORMAT_PVRT2BPP_ABGR:
				case SCE_GXM_TEXTURE_FORMAT_PVRT4BPP_1BGR:
				case SCE_GXM_TEXTURE_FORMAT_PVRT4BPP_ABGR:
					vgl_fast_memcpy(mip_data, data, image_size);
					break;
				case SCE_GXM_TEXTURE_FORMAT_UBC2_ABGR:
				case SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR:
				case SCE_GXM_TEXTURE_FORMAT_UBC5_GR:
					if (aligned_width == w && aligned_height == h && w >= 4 && h >= 4 && h <= 2048 && w <= 2048) {
#ifdef TEXTURE_UPLOADS_SPEEDHACK
						void *mapped_src = data;
#else
						void *mapped_src = gpu_alloc_mapped_temp(image_size);
						vgl_fast_memcpy(mapped_src, data, image_size);
#endif
						sceGxmTransferCopy(w / 4, h / 4, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
							SCE_GXM_TRANSFER_FORMAT_RAW128, SCE_GXM_TRANSFER_LINEAR, mapped_src, 0, 0, w * 4,
							SCE_GXM_TRANSFER_FORMAT_RAW128, SCE_GXM_TRANSFER_SWIZZLED, mip_data, 0, 0, w * 4, NULL, 0, NULL);
						used_transfer = GL_TRUE;
					} else {
						SwizzleTexData128Bpp((uint8_t *)mip_data, (uint8_t *)data, 0, 0, ALIGNBLOCK(w, 4), ALIGNBLOCK(h, 4), ALIGNBLOCK(w, 4), ALIGNBLOCK(MIN(aligned_width, aligned_height), 4));
					}
					break;
				case SCE_GXM_TEXTURE_FORMAT_ETC1_1BGR:
					SwizzleTexDataETC1((uint8_t *)mip_data, (uint8_t *)data, 0, 0, ALIGNBLOCK(w, 4), ALIGNBLOCK(h, 4), ALIGNBLOCK(w, 4), ALIGNBLOCK(MIN(aligned_width, aligned_height), 4));
					break;
				case SCE_GXM_TEXTURE_FORMAT_PVRTII2BPP_ABGR:
					if (aligned_width == w && aligned_height == h && w >= 8 && h >= 4 && h <= 2048 && w <= 2048) {
#ifdef TEXTURE_UPLOADS_SPEEDHACK
						void *mapped_src = data;
#else
						void *mapped_src = gpu_alloc_mapped_temp(image_size);
						vgl_fast_memcpy(mapped_src, data, image_size);
#endif
						sceGxmTransferCopy(w / 8, h / 4, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
							SCE_GXM_TRANSFER_FORMAT_RAW64, SCE_GXM_TRANSFER_LINEAR, mapped_src, 0, 0, w,
							SCE_GXM_TRANSFER_FORMAT_RAW64, SCE_GXM_TRANSFER_SWIZZLED, mip_data, 0, 0, w, NULL, 0, NULL);
						used_transfer = GL_TRUE;
					} else {
						SwizzleTexData64Bpp((uint8_t *)mip_data, (uint8_t *)data, 0, 0, ALIGNBLOCK(w, 8), ALIGNBLOCK(h, 4), ALIGNBLOCK(w, 8), MIN(ALIGNBLOCK(aligned_width, 8), ALIGNBLOCK(aligned_height, 4)));
					}
					break;
				default:
					if (aligned_width == w && aligned_height == h && w >= 4 && h >= 4 && h <= 2048 && w <= 2048) {
#ifdef TEXTURE_UPLOADS_SPEEDHACK
						void *mapped_src = data;
#else
						void *mapped_src = gpu_alloc_mapped_temp(image_size);
						vgl_fast_memcpy(mapped_src, data, image_size);
#endif
						sceGxmTransferCopy(w / 4, h / 4, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
							SCE_GXM_TRANSFER_FORMAT_RAW64, SCE_GXM_TRANSFER_LINEAR, mapped_src, 0, 0, w * 2,
							SCE_GXM_TRANSFER_FORMAT_RAW64, SCE_GXM_TRANSFER_SWIZZLED, mip_data, 0, 0, w * 2, NULL, 0, NULL);
						used_transfer = GL_TRUE;
					} else {
						SwizzleTexData64Bpp((uint8_t *)mip_data, (uint8_t *)data, 0, 0, ALIGNBLOCK(w, 4), ALIGNBLOCK(h, 4), ALIGNBLOCK(w, 4), MIN(ALIGNBLOCK(aligned_width, 4), ALIGNBLOCK(aligned_height, 4)));
					}
					break;
				}
			}
		} else {
			vgl_memset(mip_data, 0, mip_size);
		}
		if (!used_transfer && __builtin_expect(vgl_addr_needs_dcache_flush(mip_data), 0))
			vgl_dcache_flush(mip_data, mip_size);

		// Initializing texture and validating it
		tex->mip_count = mip_count + 1;
		vglInitSwizzledTexture(&tex->gxm_tex, texture_data, format, tex_width, tex_height, tex->use_mips ? tex->mip_count : 0);
		tex->palette_data = NULL;
		tex->status = TEX_VALID;
		tex->data = texture_data;
#ifndef TEXTURES_SPEEDHACK
		if (used_transfer || (mip_level && tex->last_frame != OBJ_NOT_USED))
			tex->last_frame = vgl_framecount;
		else if (!mip_level)
			tex->last_frame = OBJ_NOT_USED;
#endif
#ifdef HAVE_TEX_CACHE
		mark_as_cacheable(tex)
#endif
	}
}

void gpu_alloc_mipmaps_ex(int level, texture *tex, GLboolean generate) {
	MS_ENTER(4); // 0041
	// Getting current mipmap count in passed texture
	int count = tex->mip_count - 1;

	// Checking if we need at least one more new mipmap level
	if ((level > count) || (level < 0)) { // Note: level < 0 means we will use max possible mipmaps level
		SceGxmTextureFormat format = vglGetTexFormat(&tex->gxm_tex);
		if (tex->status != TEX_VALID || !tex->data || sceGxmTextureGetType(&tex->gxm_tex) != SCE_GXM_TEXTURE_LINEAR || tex->palette_data != NULL ||
			(format & 0x9F000000U) == SCE_GXM_TEXTURE_BASE_FORMAT_P4 || (format & 0x9F000000U) == SCE_GXM_TEXTURE_BASE_FORMAT_P8)
			return;

		// Getting textures info and calculating bpp
		uint32_t bpp = tex_format_to_bytespp(format);
		uint32_t orig_w, orig_h;
		vglGetTexSizes(&tex->gxm_tex, &orig_w, &orig_h);
		uint32_t w = nearest_po2(orig_w);
		uint32_t h = nearest_po2(orig_h);

		// 0058: the block is laid out for a chain that stops where the smaller side reaches 1. A level past it (a full chain of a non-square texture, down to 1x1) has no room:
		// mip_count would name levels the block does not hold, and the sampler, a swizzle of the chain and glTexSubImage2D would read and write past its end.
		if (level >= (int)vgl_mip_chain_levels(w, h)) {
			if (generate)
				return;
			level = (int)vgl_mip_chain_levels(w, h) - 1;
		}

		// Calculating new texture data buffer size
		if (orig_w <= 1 || orig_h <= 1) {
			// Carbon #8: 1xN / Nx1 POT strips cannot run the 2D halving loop; keep a single mip level so mip_count never underflows 0 -> 15 in vglInitLinearTexture.
			tex->mip_count = 1;
			vglInitLinearTexture(&tex->gxm_tex, tex->data, format, orig_w, orig_h, 0);
			tex->palette_data = NULL;
			tex->status = TEX_VALID;
#ifndef TEXTURES_SPEEDHACK
			tex->last_frame = vgl_framecount;
#endif
			return;
		}
		uint32_t jumps[16];
		uint32_t size = 0;
		int max_levels = 1;
		{
			int mips = 0;
			while ((w > 1) && (h > 1)) {
				jumps[mips] = MAX(w, 8) * h * bpp;
				size += jumps[mips];
				w /= 2;
				h /= 2;
				mips++;
			}
			jumps[mips] = MAX(w, 8) * h * bpp;
			size += jumps[mips];
			max_levels = mips + 1;
		}
		const uint32_t full_size = size;
		uint32_t old_chain_bytes = 0;
		for (int j = 0; j < tex->mip_count && j < max_levels; j++)
			old_chain_bytes += jumps[j];

		int target_levels;
		if (!generate) {
			target_levels = (level < 0 || level + 1 > max_levels) ? max_levels : (level + 1);
			if (target_levels <= tex->mip_count)
				return;
			size = 0;
			for (int j = 0; j < target_levels; j++)
				size += jumps[j];
		} else if (level < 0) {
			target_levels = max_levels;
			size = full_size;
		} else {
			target_levels = (level + 1 > max_levels) ? max_levels : (level + 1);
			if (count <= 0) {
				size = full_size;
			} else {
				size = 0;
				for (int j = 0; j < target_levels; j++)
					size += jumps[j];
			}
		}
		level = target_levels;

		// Reallocating texture with requested mipchain size (deferring free if still in-flight;
		// Galaxy 0050 replaces old `void *texture_data = count <= 0 ? vgl_realloc(tex->data, size) : tex->data;` to avoid 8-byte-aligned relocation).
#ifndef TEXTURES_SPEEDHACK
		const GLboolean can_realloc_in_place = (tex->last_frame == OBJ_NOT_USED || (vgl_framecount - tex->last_frame > FRAME_PURGE_FREQ));
#else
		const GLboolean can_realloc_in_place = GL_FALSE;
#endif
		void *old_data = tex->data;
		void *texture_data = old_data;
		const size_t old_usable = (old_data && (unsigned)vgl_mem_get_type_by_addr(old_data) < VGL_MEM_EXTERNAL) ? vgl_malloc_usable_size(old_data) : 0;
		if (size > 0 && !(can_realloc_in_place && old_usable >= size)) {
			texture_data = gpu_alloc_mapped_for_gpu(size);
			if (!texture_data)
				return;
			uint32_t copy_bytes = VGL_ALIGN(orig_w, 8) * orig_h * bpp;
			if (count > 0) {
				size_t usable = old_usable ? old_usable : old_chain_bytes;
				if (usable > copy_bytes)
					copy_bytes = (usable < size) ? (uint32_t)usable : size;
			}
			if (copy_bytes > size)
				copy_bytes = size;
			vgl_memcpy(texture_data, old_data, copy_bytes);
			if (__builtin_expect(vgl_addr_needs_dcache_flush(texture_data), 0))
				vgl_dcache_flush(texture_data, copy_bytes);
			gpu_free_texture_data(tex);
		}

		// Performing a chain downscale process to generate requested mipmaps
		GLboolean pending_transfer = GL_FALSE;
		if (generate) {
			SceGxmTransferFormat fmt = tex_format_to_transfer(format);
			uint8_t *curPtr = (uint8_t *)texture_data;
			uint32_t curWidth = orig_w;
			uint32_t curHeight = orig_h;
			if (curWidth % 2)
				curWidth--;
			if (curHeight % 2)
				curHeight--;
			for (int j = 0; j < level - 1; j++) {
				if (curWidth <= 1 || curHeight <= 1)
					break;
				uint32_t curSrcStride = VGL_ALIGN(curWidth, 8);
				uint32_t curDstStride = VGL_ALIGN(curWidth >> 1, 8);
				uint8_t *dstPtr = curPtr + jumps[j];
				int hw_ok = 0;
				if (curWidth <= 1024 && curHeight <= 1024) {
					hw_ok = (sceGxmTransferDownscale(
						fmt, curPtr, 0, 0,
						curWidth, curHeight,
						curSrcStride * bpp,
						fmt, dstPtr, 0, 0,
						curDstStride * bpp,
						NULL, 0, NULL) == 0);
				}
				if (hw_ok) {
					pending_transfer = GL_TRUE;
				} else { // sceGxmTransferDownscale unsupported size or format rejection: fall back to CPU downscaling
					if (pending_transfer) {
						sceGxmTransferFinish();
						pending_transfer = GL_FALSE;
					}
					for (int y = 0, y2 = 0; y < curHeight; y += 2, y2++) {
						uint8_t *srcLine = curPtr + curSrcStride * bpp * y;
						uint8_t *dstLine = dstPtr + curDstStride * bpp * y2;
						for (int x = 0, x2 = 0; x < curWidth; x += 2, x2++) {
							sceClibMemcpy(dstLine + x2 * bpp, srcLine + x * bpp, bpp);
						}
					}
					if (__builtin_expect(vgl_addr_needs_dcache_flush(dstPtr), 0))
						vgl_dcache_flush(dstPtr, jumps[j + 1]);
				}
				curPtr = dstPtr;
				curWidth /= 2;
				curHeight /= 2;
			}
			// Carbon #5: ensure all async hardware downscale transfers finish before any 3D draw samples mip levels 1..N
			if (pending_transfer) {
				sceGxmTransferFinish();
				pending_transfer = GL_FALSE;
			}
		}

		// Initializing texture in sceGxm (preserving gamma mode)
		SceGxmTextureGammaMode gamma = sceGxmTextureGetGammaMode(&tex->gxm_tex);
		tex->mip_count = level;
		vglInitLinearTexture(&tex->gxm_tex, texture_data, format, orig_w, orig_h, tex->use_mips ? tex->mip_count : 0);
		sceGxmTextureSetGammaMode(&tex->gxm_tex, gamma);
		tex->palette_data = NULL;
		tex->status = TEX_VALID;
		tex->data = texture_data;
#ifndef TEXTURES_SPEEDHACK
		if (texture_data != old_data)
			tex->last_frame = OBJ_NOT_USED;
#endif
#ifdef HAVE_TEX_CACHE
		mark_as_cacheable(tex)
#endif
	}
}

void gpu_alloc_mipmaps(int level, texture *tex) {
	gpu_alloc_mipmaps_ex(level, tex, GL_TRUE);
}

// 0020 (Mario Strikers Charged, MSC_VGX_TEXSWIZZLE): the texture bound to the active unit, in the linear layout gpu_alloc_texture and gpu_alloc_mipmaps leave, goes to the swizzled layout the
// sampler's caches are built for. Imagination's SGX OpenGL ES guide: the driver "uses a twiddled layout (i.e. following a plane-filling curve) to greatly improve memory access locality";
// vitaGL leaves every uncompressed texture linear (compressed ones already go through this same transfer). Levels go through the transfer queue, so the layout is the hardware's own, also
// for non-square sizes. Same texels; a level costs one transfer, and the call waits for the queue: the old block is freed here, and a scene must not sample a half-written copy.
// Power-of-two sizes only (an arbitrary size is a different layout). Anything else, or no memory, or a refused transfer: GL_FALSE and the texture stays as it was.
GLboolean gpu_swizzle_texture(texture *tex) {
	if (tex->status != TEX_VALID || !tex->data || tex->palette_data)
		return GL_FALSE;
	SceGxmTextureInternal *ti = (SceGxmTextureInternal *)&tex->gxm_tex;
	if ((ti->control_words[1] & 0xE0000000) != SCE_GXM_TEXTURE_LINEAR)
		return GL_FALSE;
	SceGxmTextureFormat format = vglGetTexFormat(&tex->gxm_tex);
	const uint32_t bpp = tex_format_to_bytespp(format);
	if (bpp != 2 && bpp != 4) // (swz20: no 1 byte a texel, as Galaxy, whose swizzled upload has run on the console without a fallback)
		return GL_FALSE;
	uint32_t w, h;
	vglGetTexSizes(&tex->gxm_tex, &w, &h);
	if (w < 8 || h < 8 || (w & (w - 1)) || (h & (h - 1)) || w > 1024 || h > 1024) // (swz20: 8 to 1024 a side, as Galaxy)
		return GL_FALSE;
	const uint32_t levels = tex->mip_count ? tex->mip_count : 1;
	uint32_t size = 0, lw = w, lh = h;
	for (uint32_t i = 0; i < levels; i++) {
		size += lw * lh * bpp;
		lw = lw > 1 ? lw / 2 : 1;
		lh = lh > 1 ? lh / 2 : 1;
	}
	uint8_t *dst = (uint8_t *)gpu_alloc_mapped_for_gpu(size);
	if (!dst)
		return GL_FALSE;
	const SceGxmTransferFormat raw = bpp == 4 ? SCE_GXM_TRANSFER_FORMAT_RAW32 : bpp == 2 ? SCE_GXM_TRANSFER_FORMAT_RAW16 : SCE_GXM_TRANSFER_FORMAT_U8_R;
	uint8_t *src = (uint8_t *)tex->data, *out = dst;
	int rc = 0;
	lw = w;
	lh = h;
	for (uint32_t i = 0; i < levels && rc >= 0; i++) {
		const uint32_t src_stride = VGL_ALIGN(lw, 8) * bpp; // (as gpu_alloc_texture and gpu_alloc_mipmaps lay a level out)
		rc = sceGxmTransferCopy(lw, lh, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE, raw, SCE_GXM_TRANSFER_LINEAR, src, 0, 0, src_stride, raw, SCE_GXM_TRANSFER_SWIZZLED, out, 0, 0, lw * bpp, NULL, 0, NULL);
		src += src_stride * lh;
		out += lw * lh * bpp;
		lw = lw > 1 ? lw / 2 : 1;
		lh = lh > 1 ? lh / 2 : 1;
	}
	sceGxmTransferFinish();
	if (rc < 0) {
		vgl_free(dst);
		return GL_FALSE;
	}
	SceGxmTexture probe; // (swz20: the SDK's own initialiser must accept it before the descriptor is committed, as Galaxy checks)
	if (sceGxmTextureInitSwizzled(&probe, dst, format, w, h, tex->use_mips ? tex->mip_count : 1) != 0) {
		vgl_free(dst);
		return GL_FALSE;
	}
	SceGxmTexture new_tex;
	vglInitSwizzledTexture(&new_tex, dst, format, w, h, tex->use_mips ? tex->mip_count : 0);
	vglSetTexUMode(&new_tex, tex->u_mode);
	vglSetTexVMode(&new_tex, tex->v_mode);
	vglSetTexMinFilter(&new_tex, tex->min_filter);
	vglSetTexMagFilter(&new_tex, tex->mag_filter);
	vglSetTexMipFilter(&new_tex, tex->mip_filter);
	vglSetTexLodBias(&new_tex, tex->lod_bias);
	void *old = tex->data;
	tex->gxm_tex = new_tex;
	tex->data = dst;
	vgl_free(old); // (no scene has seen it: this is the upload that made it, and the transfers are done)
	return GL_TRUE;
}

void gpu_free_palette(void *pal) {
	// Deallocating palette memblock and object
	if (pal != NULL)
		vgl_free(pal);
}

void gpu_alloc_planar_texture(uint32_t w, uint32_t h, SceGxmTextureFormat format, const void *data, texture *tex) {
	MS_ENTER(3); // 0041
	// If there's already a texture in passed texture object we first dealloc it
	if (tex->status == TEX_VALID)
		gpu_free_texture_data(tex);

	// Allocating texture data buffer
	const int plane_w = MAX(nearest_po2(w), 8);
	const int plane_h = nearest_po2(h);
	const int half_plane_w = MAX(nearest_po2(w / 2), 8);
	const int half_plane_h = MAX(nearest_po2(h / 2), 8);
	const int half_w = w / 2;
	const int half_h = h / 2;
	const int aligned_w = VGL_ALIGN(w, 8);
	const int aligned_half_w = VGL_ALIGN(w / 2, 8);
	const int tex_size = plane_w * plane_h + half_plane_w * half_plane_h * 2;
	void *texture_data = gpu_alloc_mapped_for_gpu(tex_size);

	if (texture_data != NULL) {
		// Initializing texture data buffer
		if (data != NULL) {
			if (plane_w == w && half_plane_w == half_w) // Texture size is already aligned, we can use a single vgl_fast_memcpy for better performance
				vgl_fast_memcpy(texture_data, data, tex_size);
			else if ((format & 0x9F000000) == SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P3) {
				uint8_t *src_y = (uint8_t *)data;
				uint8_t *src_u = src_y + w * h;
				uint8_t *src_v = src_u + half_w * half_h;
				uint8_t *dst_y = (uint8_t *)texture_data;
				uint8_t *dst_u = dst_y + plane_w * plane_h;
				uint8_t *dst_v = dst_u + half_plane_w * half_plane_h;

				if (aligned_w == w && aligned_half_w == half_w) { // Plane size is already aligned, we can use a single vgl_fast_memcpy for better performance
					vgl_fast_memcpy(dst_y, src_y, w * h);
					vgl_fast_memcpy(dst_u, src_u, half_w * half_h);
					vgl_fast_memcpy(dst_v, src_v, half_w * half_h);
				} else {
					// Copy two Y rows and one UV row at a time
					for (int i = 0; i < half_h; i++) {
						vgl_fast_memcpy(dst_y, src_y, w);
						vgl_fast_memcpy(dst_u, src_u, half_w);
						vgl_fast_memcpy(dst_v, src_v, half_w);
						src_y += w;
						src_u += half_w;
						src_v += half_w;
						dst_y += aligned_w;
						dst_u += aligned_half_w;
						dst_v += aligned_half_w;
						vgl_fast_memcpy(dst_y, src_y, w);
						src_y += w;
						dst_y += aligned_w;
					}
				}
			} else {
				uint8_t  *src_y = (uint8_t *)data;
				uint16_t *src_uv = (uint16_t *)(src_y + w * h);
				uint8_t  *dst_y = (uint8_t *)texture_data;
				uint16_t *dst_uv = (uint16_t *)(dst_y + plane_w * plane_h);

				if (aligned_w == w && aligned_half_w == half_w) { // Plane size is already aligned, we can use a single vgl_fast_memcpy for better performance
					vgl_fast_memcpy(dst_y, src_y, w * h);
					vgl_fast_memcpy(dst_uv, src_uv, half_w * half_h * sizeof(uint16_t));
				} else {
					// Copy two Y rows and one UV row at a time
					for (int i = 0; i < half_h; i++) {
						vgl_fast_memcpy(dst_y, src_y, w);
						vgl_fast_memcpy(dst_uv, src_uv, half_w * sizeof(uint16_t));
						src_y += w;
						src_uv += half_w;
						dst_y += aligned_w;
						dst_uv += aligned_half_w;
						vgl_fast_memcpy(dst_y, src_y, w);
						src_y += w;
						dst_y += aligned_w;
					}
				}
			}
		} else
			vgl_memset(texture_data, 0, tex_size);
		if (__builtin_expect(vgl_addr_needs_dcache_flush(texture_data), 0))
			vgl_dcache_flush(texture_data, tex_size);

		// Initializing texture and validating it
		tex->mip_count = 1;
		vglInitLinearTexture(&tex->gxm_tex, texture_data, format, w, h, tex->mip_count);
		tex->palette_data = NULL;
		tex->status = TEX_VALID;
		tex->data = texture_data;
#ifndef TEXTURES_SPEEDHACK
		tex->last_frame = 0xFFFFFFFF;
#endif
#ifdef HAVE_TEX_CACHE
		mark_as_cacheable(tex)
#endif
	}
}
