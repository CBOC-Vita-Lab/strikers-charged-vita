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
 * gxm_utils.c:
 * Utilities for GXM api usage
 */
#include "../shared.h"
#include <stdio.h>
#include <stddef.h>

#define XXH_INLINE_ALL
#define XXH_memcpy vgl_fast_memcpy
#define XXH_memset sceClibMemset
#include "xxhash_utils.h"

#define UNIFORM_CIRCULAR_POOL_SIZE (2 * 1024 * 1024)

void *vgl_def_frag_buf = NULL;
void *vgl_def_vert_buf = NULL;
uint32_t vgl_def_frag_buf_size = 0;
uint32_t vgl_def_vert_buf_size = 0;
GLboolean vgl_unif_pool_cached = GL_FALSE;
static uint8_t *unif_pool = NULL;
static uint32_t unif_idx = 0;
static uint32_t unif_rollovers = 0;

#define VERTEX_PROGRAM_CACHE_WAYS 4
#define VERTEX_PROGRAM_CACHE_SETS 64

typedef struct {
	uint64_t key;
	SceGxmShaderPatcherId id;
	SceGxmVertexProgram *prog;
} vertex_program_cache_entry;

typedef struct {
	SceGxmShaderPatcherId id;
	SceGxmVertexProgram *prog;
	uint8_t attr_num;
	uint8_t stream_num;
	SceGxmVertexAttribute attr[SCE_GXM_MAX_VERTEX_ATTRIBUTES];
	SceGxmVertexStream stream[SCE_GXM_MAX_VERTEX_STREAMS];
} vertex_program_cache_mru_entry;

typedef struct {
	uint64_t key;
	SceGxmShaderPatcherId id;
} vertex_program_cache_last_entry;

typedef struct {
	uint32_t id;
	uint32_t attr_num;
	uint32_t stream_num;
	uint8_t data[SCE_GXM_MAX_VERTEX_ATTRIBUTES * sizeof(SceGxmVertexAttribute) + SCE_GXM_MAX_VERTEX_STREAMS * sizeof(SceGxmVertexStream)];
} vertex_program_cache_key;

static vertex_program_cache_entry vertex_program_cache[VERTEX_PROGRAM_CACHE_SETS][VERTEX_PROGRAM_CACHE_WAYS] = {};
static vertex_program_cache_mru_entry vertex_program_cache_mru = {};
static vertex_program_cache_last_entry vertex_program_cache_last = {};
static GLboolean vertex_program_cache_mru_valid = GL_FALSE;
static uint8_t vertex_program_cache_next[VERTEX_PROGRAM_CACHE_SETS] = {};

#ifdef HAVE_PROFILING
vgl_vertex_program_cache_stats vgl_vcache_stats;

static inline __attribute__((always_inline)) void vertex_program_cache_profile_end(uint32_t start, uint32_t *bucket) {
	uint32_t elapsed = sceKernelGetProcessTimeLow() - start;
	vgl_vcache_stats.total_us += elapsed;
	*bucket += elapsed;
}
#endif

static inline __attribute__((always_inline)) GLboolean vgl_fast_memcmp(const void *a, const void *b, uint32_t size) {
	switch (size) {
	case 4: {
		uint32_t x, y;
		__builtin_memcpy(&x, a, 4);
		__builtin_memcpy(&y, b, 4);
		return x == y;
	}
	case 8: {
		uint32_t x[2], y[2];
		__builtin_memcpy(x, a, 8);
		__builtin_memcpy(y, b, 8);
		return x[0] == y[0] && x[1] == y[1];
	}
	case 16: {
		uint32_t x[4], y[4];
		__builtin_memcpy(x, a, 16);
		__builtin_memcpy(y, b, 16);
		return x[0] == y[0] && x[1] == y[1] && x[2] == y[2] && x[3] == y[3];
	}
	default:
		return sceClibMemcmp(a, b, size) == 0;
	}
}

static inline __attribute__((always_inline)) GLboolean vertex_program_is_mru(const vertex_program_cache_mru_entry *entry, SceGxmShaderPatcherId id, const SceGxmVertexAttribute *attr, uint32_t attr_num, const SceGxmVertexStream *stream, uint32_t stream_num) {
	if (entry->id != id || entry->attr_num != attr_num || entry->stream_num != stream_num) {
		return GL_FALSE;
	} else if (attr_num && !vgl_fast_memcmp(entry->attr, attr, attr_num * sizeof(SceGxmVertexAttribute))) {
		return GL_FALSE;
	} else if (stream_num && !vgl_fast_memcmp(entry->stream, stream, stream_num * sizeof(SceGxmVertexStream))) {
		return GL_FALSE;
	}
	return GL_TRUE;
}

int vglCreateVertexProgram(SceGxmShaderPatcherId id, const SceGxmVertexAttribute *attr, uint32_t attr_num, const SceGxmVertexStream *stream, uint32_t stream_num, SceGxmVertexProgram **prog) {
#ifdef HAVE_PROFILING
	uint32_t profile_start = sceKernelGetProcessTimeLow();
	vgl_vcache_stats.calls_num++;
#endif

	// First check if last used vertex program matches
	if (vertex_program_cache_mru_valid && vertex_program_is_mru(&vertex_program_cache_mru, id, attr, attr_num, stream, stream_num)) {
		*prog = vertex_program_cache_mru.prog;
#ifdef HAVE_PROFILING
		vgl_vcache_stats.hits++;
		vgl_vcache_stats.mru_hits++;
		vertex_program_cache_profile_end(profile_start, &vgl_vcache_stats.mru_us);
#endif
		return 0;
	}
	vertex_program_cache_mru_valid = GL_FALSE;

	// If program effectively changed, first lookup in our fast cache
	vertex_program_cache_key data;
	data.id = (uint32_t)id;
	data.attr_num = attr_num;
	data.stream_num = stream_num;
	uint8_t *dst = data.data;
	if (attr_num) {
		uint32_t size = attr_num * sizeof(SceGxmVertexAttribute);
		vgl_fast_memcpy(dst, attr, size);
		dst += size;
	}
	if (stream_num) {
		uint32_t size = stream_num * sizeof(SceGxmVertexStream);
		vgl_fast_memcpy(dst, stream, size);
		dst += size;
	}
	uint64_t key = XXH3_64bits(&data, offsetof(vertex_program_cache_key, data) + (dst - data.data));
	uint32_t set = (uint32_t)(key ^ (key >> 32)) & (VERTEX_PROGRAM_CACHE_SETS - 1);
	vertex_program_cache_entry *entries = vertex_program_cache[set];
	for (uint32_t i = 0; i < VERTEX_PROGRAM_CACHE_WAYS; i++) {
		if (entries[i].id == id && entries[i].key == key) {
			*prog = entries[i].prog;
			// Enable mru fast-path only if the vertex program gets requested twice in a row,
			// this might sound counter-intuitive but is more efficient from real use case tests
			if (vertex_program_cache_last.id == id && vertex_program_cache_last.key == key) {
				vertex_program_cache_mru.id = id;
				vertex_program_cache_mru.prog = *prog;
				vertex_program_cache_mru.attr_num = attr_num;
				vertex_program_cache_mru.stream_num = stream_num;
				if (attr_num) {
					vgl_fast_memcpy(vertex_program_cache_mru.attr, attr, attr_num * sizeof(SceGxmVertexAttribute));
				}
				if (stream_num) {
					vgl_fast_memcpy(vertex_program_cache_mru.stream, stream, stream_num * sizeof(SceGxmVertexStream));
				}
				vertex_program_cache_mru_valid = GL_TRUE;
			}
			vertex_program_cache_last.id = id;
			vertex_program_cache_last.key = key;
#ifdef HAVE_PROFILING
			vgl_vcache_stats.hits++;
			vgl_vcache_stats.table_hits++;
			vertex_program_cache_profile_end(profile_start, &vgl_vcache_stats.table_us);
#endif
			return 0;
		}
	}

	// If cache missed, go for the normal internal sceGxm cache or effective patched shader gen
#ifdef HAVE_PROFILING
	vgl_vcache_stats.gen_calls++;
#endif
	int r = sceGxmShaderPatcherCreateVertexProgram(gxm_shader_patcher, id, attr, attr_num, stream, stream_num, prog);
	if (!r) {
		uint32_t slot = VERTEX_PROGRAM_CACHE_WAYS;
		for (uint32_t i = 0; i < VERTEX_PROGRAM_CACHE_WAYS; i++) {
			if (!entries[i].id) {
				slot = i;
				break;
			}
		}
		if (slot == VERTEX_PROGRAM_CACHE_WAYS) {
			slot = vertex_program_cache_next[set];
#ifdef HAVE_PROFILING
			vgl_vcache_stats.evictions++;
#endif
		}
		entries[slot].key = key;
		entries[slot].id = id;
		entries[slot].prog = *prog;
		vertex_program_cache_last.id = id;
		vertex_program_cache_last.key = key;
		vertex_program_cache_next[set] = (slot + 1) & (VERTEX_PROGRAM_CACHE_WAYS - 1);
	}
#ifdef HAVE_PROFILING
	vertex_program_cache_profile_end(profile_start, &vgl_vcache_stats.gen_us);
#endif
	return r;
}

void vglVertexProgramCacheReset(void) {
	vgl_precomp_direct_flush();
	sceClibMemset(vertex_program_cache, 0, sizeof(vertex_program_cache));
	sceClibMemset(&vertex_program_cache_mru, 0, sizeof(vertex_program_cache_mru));
	sceClibMemset(&vertex_program_cache_last, 0, sizeof(vertex_program_cache_last));
	vertex_program_cache_mru_valid = GL_FALSE;
	sceClibMemset(vertex_program_cache_next, 0, sizeof(vertex_program_cache_next));
}

void vglVertexProgramCacheInvalidate(SceGxmShaderPatcherId id) {
	vgl_precomp_direct_flush();
	if (vertex_program_cache_mru.id == id) {
		sceClibMemset(&vertex_program_cache_mru, 0, sizeof(vertex_program_cache_mru));
		vertex_program_cache_mru_valid = GL_FALSE;
	}
	if (vertex_program_cache_last.id == id) {
		sceClibMemset(&vertex_program_cache_last, 0, sizeof(vertex_program_cache_last));
	}
	for (uint32_t set = 0; set < VERTEX_PROGRAM_CACHE_SETS; set++) {
		for (uint32_t way = 0; way < VERTEX_PROGRAM_CACHE_WAYS; way++) {
			if (vertex_program_cache[set][way].id == id) {
				vertex_program_cache[set][way].key = 0;
				vertex_program_cache[set][way].id = NULL;
				vertex_program_cache[set][way].prog = NULL;
			}
		}
	}
	sceGxmShaderPatcherForceUnregisterProgram(gxm_shader_patcher, id);
}

// GLB: the uniform ring may live in CDRAM (write-combined) instead of the uncached RAM of the CPU-visible pool (vglSetUniformRingMem, off by default):
// the ring takes ~330 KB of whole-buffer copies per open-play frame.
GLboolean vgl_glb_ring_cdram_req = GL_FALSE, vgl_glb_ring_cdram = GL_FALSE;
void vglSetupUniformCircularPool() {
	if (!unif_pool && vgl_glb_ring_cdram_req) {
		const uint32_t size = (UNIFORM_CIRCULAR_POOL_SIZE + 0x3FFFFu) & ~0x3FFFFu; // CDRAM blocks are multiples of 256 KiB
		SceUID uid = sceKernelAllocMemBlock("vgl_uring", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, size, NULL);
		void *base = NULL;
		if (uid >= 0 && sceKernelGetMemBlockBase(uid, &base) >= 0 && base) {
			sceGxmMapMemory(base, size, SCE_GXM_MEMORY_ATTRIB_READ);
			unif_pool = (uint8_t *)base;
			vgl_glb_ring_cdram = GL_TRUE;
		} else {
			vgl_log("%s:%d Uniform ring in CDRAM not available (0x%08X): it stays in the pool memory.\n", __FILE__, __LINE__, uid);
		}
	}
	if (!unif_pool) {
		unif_pool = gpu_alloc_mapped_for_cpu(UNIFORM_CIRCULAR_POOL_SIZE);
	}
	vgl_unif_pool_cached = unif_pool ? vgl_addr_needs_dcache_flush(unif_pool) : GL_FALSE;
}

// GLB: ring statistics (the size is the compile-time constant UNIFORM_CIRCULAR_POOL_SIZE, 8 MiB in our builds: Makefile.vitadeps VGL_UNIFORM_RING_MIB)
uint32_t vgl_glb_ring_frame_bytes = 0, vgl_glb_ring_frame_peak = 0, vgl_glb_ring_peak = 0, vgl_glb_ring_wraps = 0, vgl_glb_ring_size = UNIFORM_CIRCULAR_POOL_SIZE;

uint32_t vgl_unif_gen = 1; // 1.3 vglSetDrawCaches: moves at every scene end (gxm.c) and every wrap of the ring

// v2.2: half-ring frame fence tracks the last frame that wrote into [0, H) vs [H, cap).
// In normal play each half holds multiple frames (> gxm_display_buffer_count), so wrapping at
// scene boundaries and crossing H require zero sceGxmFinish() GPU stalls; extreme bursts still
// fence cleanly before overwriting potentially in-flight uniforms.
static uint32_t unif_half_frame[2] = { 0, 0 };
static GLboolean unif_half_used[2] = { GL_FALSE, GL_FALSE };
static GLboolean unif_in_half1 = GL_FALSE;

static inline GLboolean vgl_unif_half_busy(int half) {
	return unif_half_used[half] && ((uint32_t)(vgl_framecount - unif_half_frame[half]) <= (uint32_t)gxm_display_buffer_count);
}

void vglMaybeRolloverUniformPoolAtSceneBoundary(void) {
	if (!unif_pool)
		return;
	const uint32_t reserve = (UNIFORM_CIRCULAR_POOL_SIZE > (4u * 1024u * 1024u)) ? (2u * 1024u * 1024u) : (UNIFORM_CIRCULAR_POOL_SIZE >> 1);
	if (UNIFORM_CIRCULAR_POOL_SIZE - unif_idx >= reserve)
		return;
	if (vgl_unif_half_busy(0)) {
		sceGxmFinish(gxm_context);
		unif_half_used[0] = GL_FALSE;
		unif_half_used[1] = GL_FALSE;
	} else {
		unif_half_used[0] = GL_FALSE;
	}
	unif_idx = 0;
	unif_in_half1 = GL_FALSE;
	vgl_def_vert_buf = NULL;
	vgl_def_vert_buf_size = 0;
	vgl_def_frag_buf = NULL;
	vgl_def_frag_buf_size = 0;
	vgl_glb_ring_wraps++;
	if (++vgl_unif_gen == 0)
		vgl_unif_gen = 1;
	dirty_shader_vert_unifs = GL_TRUE;
	dirty_shader_frag_unifs = GL_TRUE;
}

static __attribute__((noinline, cold)) GLboolean vglRolloverUniformPool(uint32_t size, uint32_t reserved_size) {
	uint32_t vert_bytes = vgl_def_vert_buf ? vgl_def_vert_buf_size : 0;
	uint32_t frag_bytes = vgl_def_frag_buf ? vgl_def_frag_buf_size : 0;
	uint32_t vert_size = vert_bytes ? VGL_ALIGN(vert_bytes, 16) : 0;
	uint32_t frag_size = frag_bytes ? VGL_ALIGN(frag_bytes, 16) : 0;
	if (vert_size > UNIFORM_CIRCULAR_POOL_SIZE - reserved_size ||
		frag_size > UNIFORM_CIRCULAR_POOL_SIZE - reserved_size - vert_size) {
		sceClibPrintf("[VGL_UNIFORM_LIFETIME] error: cache/request exceed backing capacity (vert=%u frag=%u req=%u cap=%u)\n",
			vert_size, frag_size, reserved_size, (unsigned)UNIFORM_CIRCULAR_POOL_SIZE);
		if (!vgl_robust_scenes)
			abort();
		vert_bytes = frag_bytes = vert_size = frag_size = 0;
		vgl_def_vert_buf = NULL;
		vgl_def_vert_buf_size = 0;
		vgl_def_frag_buf = NULL;
		vgl_def_frag_buf_size = 0;
		dirty_shader_vert_unifs = GL_TRUE;
		dirty_shader_frag_unifs = GL_TRUE;
	}
	// Retire any open scene and wait for GPU completion before reusing the uniform ring in place.
	const int finish_rc = vglFinishUniformPoolScene();
	unif_half_used[0] = GL_FALSE;
	unif_half_used[1] = GL_FALSE;
	const uint32_t old_idx = unif_idx;
	(void)old_idx;
	if (finish_rc < 0) {
		unif_idx = 0;
		unif_in_half1 = GL_FALSE;
		vgl_def_vert_buf = NULL;
		vgl_def_vert_buf_size = 0;
		vgl_def_frag_buf = NULL;
		vgl_def_frag_buf_size = 0;
		vgl_glb_ring_wraps++;
		if (++vgl_unif_gen == 0)
			vgl_unif_gen = 1;
		dirty_shader_vert_unifs = GL_TRUE;
		dirty_shader_frag_unifs = GL_TRUE;
		unif_rollovers++;
		return GL_FALSE;
	}
	const GLboolean resume = (finish_rc > 0) ? GL_TRUE : GL_FALSE;
	if (!resume) {
		vert_bytes = frag_bytes = vert_size = frag_size = 0;
	}
	uint32_t next_idx = 0;
	// Clean stages may still reference vgl_def_vert_buf / vgl_def_frag_buf after rollover; stage and migrate them safely without overlap.
	const uint32_t total_keep = vert_size + frag_size;
	uint8_t stack_stage[4096];
	uint8_t *stage = stack_stage;
	GLboolean heap_stage = GL_FALSE;
	if (total_keep > sizeof(stack_stage)) {
		stage = (uint8_t *)vglMalloc(total_keep);
		if (!stage) {
			sceClibPrintf("[VGL_UNIFORM_LIFETIME] error: staging alloc of %u bytes failed\n", total_keep);
			if (!vgl_robust_scenes)
				abort();
			vert_bytes = frag_bytes = vert_size = frag_size = 0;
			vgl_def_vert_buf = NULL;
			vgl_def_vert_buf_size = 0;
			vgl_def_frag_buf = NULL;
			vgl_def_frag_buf_size = 0;
			dirty_shader_vert_unifs = GL_TRUE;
			dirty_shader_frag_unifs = GL_TRUE;
		} else {
			heap_stage = GL_TRUE;
		}
	}
	if (vert_bytes)
		vgl_fast_memcpy(stage, vgl_def_vert_buf, vert_bytes);
	if (frag_bytes)
		vgl_fast_memcpy(stage + vert_size, vgl_def_frag_buf, frag_bytes);
	const GLboolean pool_cached = vgl_unif_pool_cached;
	if (vert_bytes) {
		if (pool_cached)
			vgl_fast_memcpy(unif_pool, stage, vert_bytes);
		else
			vgl_wr_copy(unif_pool, stage, vert_bytes);
		vgl_def_vert_buf = unif_pool;
		next_idx = vert_size;
	} else {
		vgl_def_vert_buf = NULL;
		vgl_def_vert_buf_size = 0;
	}
	if (frag_bytes) {
		if (pool_cached)
			vgl_fast_memcpy(unif_pool + next_idx, stage + vert_size, frag_bytes);
		else
			vgl_wr_copy(unif_pool + next_idx, stage + vert_size, frag_bytes);
		vgl_def_frag_buf = unif_pool + next_idx;
		next_idx += frag_size;
	} else {
		vgl_def_frag_buf = NULL;
		vgl_def_frag_buf_size = 0;
	}
	if (heap_stage)
		vgl_free(stage);
	if (next_idx && pool_cached)
		vgl_dcache_flush(unif_pool, next_idx);
	const uint32_t half_size = UNIFORM_CIRCULAR_POOL_SIZE >> 1;
	unif_idx = next_idx;
	unif_in_half1 = (next_idx > half_size) ? GL_TRUE : GL_FALSE;
	if (next_idx > 0) {
		unif_half_used[0] = GL_TRUE;
		unif_half_frame[0] = vgl_framecount;
		if (next_idx > half_size) {
			unif_half_used[1] = GL_TRUE;
			unif_half_frame[1] = vgl_framecount;
		}
	}
	vgl_glb_ring_wraps++;
	if (++vgl_unif_gen == 0)
		vgl_unif_gen = 1;
	GLboolean resumed = vglResumeUniformPoolScene(resume);
	if (resume && !resumed) {
		vgl_def_vert_buf = NULL;
		vgl_def_vert_buf_size = 0;
		vgl_def_frag_buf = NULL;
		vgl_def_frag_buf_size = 0;
		dirty_shader_vert_unifs = GL_TRUE;
		dirty_shader_frag_unifs = GL_TRUE;
	} else if (resumed) {
		vglRestoreVertexUniformBuffer();
		vglRestoreFragmentUniformBuffer();
	}
	unif_rollovers++;
	if (unif_rollovers <= 8 || unif_rollovers % 600 == 0) {
		vgl_log("[VGL_UNIFORM_LIFETIME] rollover=%u frame=%u old_bytes=%u cached_bytes=%u request=%u resumed=%u\n",
			unif_rollovers, vgl_framecount, old_idx, next_idx, size, resumed);
	}
	return (!resume || resumed) ? GL_TRUE : GL_FALSE;
}

void *vglReserveUniformCircularPoolBuffer(uint32_t size) {
	if (!unif_pool || size > UNIFORM_CIRCULAR_POOL_SIZE) {
		sceClibPrintf("[VGL_UNIFORM_LIFETIME] error: invalid/oversized request=%u (pool=%p cap=%u)\n",
			size, (void *)unif_pool, (unsigned)UNIFORM_CIRCULAR_POOL_SIZE);
		if (!vgl_robust_scenes)
			abort();
		return NULL;
	}
	uint32_t alloc_size = VGL_ALIGN(size, 16);
	vgl_glb_ring_frame_bytes += alloc_size;
	if (alloc_size > UNIFORM_CIRCULAR_POOL_SIZE - unif_idx) {
		if (!vglRolloverUniformPool(size, alloc_size))
			return NULL;
	}
	const uint32_t half_size = UNIFORM_CIRCULAR_POOL_SIZE >> 1;
	if (!unif_in_half1 && unif_idx + alloc_size > half_size) {
		if (vgl_unif_half_busy(1)) {
			if (!vglRolloverUniformPool(size, alloc_size))
				return NULL;
		}
		if (unif_idx + alloc_size > half_size)
			unif_in_half1 = GL_TRUE;
	}
	const uint32_t start_idx = unif_idx;
	const uint32_t end_idx = start_idx + alloc_size;
	void *r = (unif_pool + start_idx);
	unif_idx = end_idx;
	if (start_idx < half_size) {
		unif_half_used[0] = GL_TRUE;
		unif_half_frame[0] = vgl_framecount;
	}
	if (end_idx > half_size) {
		unif_half_used[1] = GL_TRUE;
		unif_half_frame[1] = vgl_framecount;
		unif_in_half1 = GL_TRUE;
	}
	return r;
}

#define decode_unif_component_simple(dst_stride, src_type, dst_type) \
	const uint32_t align_size = dst_stride; \
	const src_type *src = (const src_type *)sourceData; \
	dst_type *dst = (dst_type *)uniformBuffer; \
	for (int i = 0; i < count; i++) { \
		for (int j = 0; j < componentCount; j++) { \
			dst[j] = src[j]; \
		} \
		src += componentCount; \
		dst += align_size; \
	}

// Keep common vec2/vec4 copies as direct fast paths, then inline other small sizes.
static inline __attribute__((always_inline)) void vgl_uniform_copy(void *dst, const void *src, size_t size) {
	if (size == 8) {
		__builtin_memcpy(dst, src, 8);
	} else if (size == 16) {
		__builtin_memcpy(dst, src, 16);
	} else if (size <= 16) {
		switch (size) {
		case 1:
			__builtin_memcpy(dst, src, 1);
			break;
		case 2:
			__builtin_memcpy(dst, src, 2);
			break;
		case 3:
			__builtin_memcpy(dst, src, 3);
			break;
		case 4:
			__builtin_memcpy(dst, src, 4);
			break;
		case 6:
			__builtin_memcpy(dst, src, 6);
			break;
		case 12:
			__builtin_memcpy(dst, src, 12);
			break;
		default:
			vgl_fast_memcpy(dst, src, size);
			break;
		}
	} else if (size == 24) {
		__builtin_memcpy(dst, src, 24);
	} else if (size == 48) {
		__builtin_memcpy(dst, src, 48);
	} else {
		vgl_fast_memcpy(dst, src, size);
	}
}

void vglSetUniformData(uint8_t *uniformBuffer, const SceGxmParameterType t, const int offset, const uint32_t count, const uint32_t componentCount, const void *sourceData, const SceGxmParameterType input_type) {
	if (offset != 0) {
		switch (t) {
			case SCE_GXM_PARAMETER_TYPE_F32:
				uniformBuffer += (componentCount < 3 ? 8 : 16) * offset;
				break;
			case SCE_GXM_PARAMETER_TYPE_U32:
			case SCE_GXM_PARAMETER_TYPE_S32:
				uniformBuffer += componentCount * offset;
				break;
			case SCE_GXM_PARAMETER_TYPE_F16:
				uniformBuffer += 8 * offset;
				break;
			case SCE_GXM_PARAMETER_TYPE_U16:
			case SCE_GXM_PARAMETER_TYPE_S16:
				uniformBuffer += (componentCount < 3 ? 4 : 8) * offset;
				break;
			case SCE_GXM_PARAMETER_TYPE_U8:
			case SCE_GXM_PARAMETER_TYPE_S8:
				uniformBuffer += 4 * offset;
				break;
			default:
				break;
		}
	}
	if (t == input_type) { // Input type is ideal, we can go for faster path
		if (count == 1) {
			switch (t) {
			case SCE_GXM_PARAMETER_TYPE_F32:
			case SCE_GXM_PARAMETER_TYPE_U32:
			case SCE_GXM_PARAMETER_TYPE_S32:
				vgl_uniform_copy(uniformBuffer, sourceData, componentCount * 4);
				break;
			case SCE_GXM_PARAMETER_TYPE_F16:
			case SCE_GXM_PARAMETER_TYPE_U16:
			case SCE_GXM_PARAMETER_TYPE_S16:
				vgl_uniform_copy(uniformBuffer, sourceData, componentCount * 2);
				break;
			case SCE_GXM_PARAMETER_TYPE_U8:
			case SCE_GXM_PARAMETER_TYPE_S8:
			default:
				vgl_uniform_copy(uniformBuffer, sourceData, componentCount);
				break;
			}
		} else {
			switch (t) {
			case SCE_GXM_PARAMETER_TYPE_F32:
				if (componentCount == 2 || componentCount == 4) {
					vgl_uniform_copy(uniformBuffer, sourceData, componentCount * 4 * count);
				} else {
					uint32_t align_size = componentCount == 1 ? 8 : 16;
					float *src = (float *)sourceData;
					for (int i = 0; i < count; i++) {
						vgl_uniform_copy(uniformBuffer, src, componentCount * 4);
						src += componentCount;
						uniformBuffer += align_size;
					}
				}
				break;
			case SCE_GXM_PARAMETER_TYPE_F16:
				if (componentCount == 4) {
					vgl_uniform_copy(uniformBuffer, sourceData, componentCount * 2 * count);
				} else {
					uint16_t *src = (uint16_t *)sourceData;
					for (int i = 0; i < count; i++) {
						vgl_uniform_copy(uniformBuffer, src, componentCount * 2);
						src += componentCount;
						uniformBuffer += 8;
					}
				}
				break;
			case SCE_GXM_PARAMETER_TYPE_U32:
			case SCE_GXM_PARAMETER_TYPE_S32:
				vgl_uniform_copy(uniformBuffer, sourceData, componentCount * 4 * count);
				break;
			case SCE_GXM_PARAMETER_TYPE_U16:
			case SCE_GXM_PARAMETER_TYPE_S16:
				if (componentCount == 2 || componentCount == 4) {
					vgl_uniform_copy(uniformBuffer, sourceData, componentCount * 2 * count);
				} else {
					uint32_t align_size = componentCount == 1 ? 4 : 8;
					uint16_t *src = (uint16_t *)sourceData;
					for (int i = 0; i < count; i++) {
						vgl_uniform_copy(uniformBuffer, src, componentCount * 2);
						src += componentCount;
						uniformBuffer += align_size;
					}
				}
				break;
			case SCE_GXM_PARAMETER_TYPE_U8:
			case SCE_GXM_PARAMETER_TYPE_S8:
				if (componentCount == 4) {
					vgl_uniform_copy(uniformBuffer, sourceData, componentCount * count);
				} else {
					
					uint8_t *src = (uint8_t *)sourceData;
					for (int i = 0; i < count; i++) {
						vgl_uniform_copy(uniformBuffer, src, componentCount);
						src += componentCount;
						uniformBuffer += 4;
					}
				}
				break;
			default:
				break;
			}
		}
	} else { // Slow-path, needs to convert type
		switch (t) {
		case SCE_GXM_PARAMETER_TYPE_F32:
			{
				// We support only S32 and F32 as input, so if we fall in slow path, input is surely S32
				decode_unif_component_simple(componentCount < 3 ? 2 : 4, int32_t, float)
			}
			break;
		case SCE_GXM_PARAMETER_TYPE_F16:
			if (input_type == SCE_GXM_PARAMETER_TYPE_F32) {
				decode_unif_component_simple(4, float, __fp16)
			} else {
				decode_unif_component_simple(4, int32_t, __fp16)
			}
			break;
		case SCE_GXM_PARAMETER_TYPE_U32:
			if (input_type == SCE_GXM_PARAMETER_TYPE_F32) {
				decode_unif_component_simple(componentCount, float, uint32_t)
			} else {
				decode_unif_component_simple(componentCount, int32_t, uint32_t)
			}
			break;
		case SCE_GXM_PARAMETER_TYPE_S32:
			{
				// We support only S32 and F32 as input, so if we fall in slow path, input is surely F32
				decode_unif_component_simple(componentCount, float, int32_t)
			}
			break;
		case SCE_GXM_PARAMETER_TYPE_U16:
			if (input_type == SCE_GXM_PARAMETER_TYPE_F32) {
				decode_unif_component_simple(componentCount < 3 ? 2 : 4, float, uint16_t)
			} else {
				decode_unif_component_simple(componentCount < 3 ? 2 : 4, int32_t, uint16_t)
			}
			break;
		case SCE_GXM_PARAMETER_TYPE_S16:
			if (input_type == SCE_GXM_PARAMETER_TYPE_F32) {
				decode_unif_component_simple(componentCount < 3 ? 2 : 4, float, int16_t)
			} else {
				decode_unif_component_simple(componentCount < 3 ? 2 : 4, int32_t, int16_t)
			}
			break;
		case SCE_GXM_PARAMETER_TYPE_U8:
			if (input_type == SCE_GXM_PARAMETER_TYPE_F32) {
				decode_unif_component_simple(4, float, uint8_t)
			} else {
				decode_unif_component_simple(4, int32_t, uint8_t)
			}
			break;
		case SCE_GXM_PARAMETER_TYPE_S8:
			if (input_type == SCE_GXM_PARAMETER_TYPE_F32) {
				decode_unif_component_simple(4, float, int8_t)
			} else {
				decode_unif_component_simple(4, int32_t, int8_t)
			}
			break;
		default:
			break;
		}
	}
}
