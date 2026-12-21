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
 * framebuffers.c:
 * Implementation for framebuffers related functions
 */

#include "shared.h"

static framebuffer framebuffers[BUFFERS_NUM]; // Framebuffers array
static renderbuffer renderbuffers[BUFFERS_NUM]; // Renderbuffers array

static GLenum display_read_mode = GL_BACK;
framebuffer *active_read_fb = NULL; // Current readback framebuffer in use
framebuffer *active_write_fb = NULL; // Current write framebuffer in use
renderbuffer *active_rb = NULL; // Current renderbuffer in use

uint32_t get_alpha_channel_size(SceGxmColorFormat type) {
	switch (type) {
	case SCE_GXM_COLOR_FORMAT_U8_R:
	case SCE_GXM_COLOR_FORMAT_U8U8U8_BGR:
	case SCE_GXM_COLOR_FORMAT_U5U6U5_RGB:
		return 0;
	case SCE_GXM_COLOR_FORMAT_U4U4U4U4_ABGR:
	case SCE_GXM_COLOR_FORMAT_U4U4U4U4_RGBA:
		return 4;
	case SCE_GXM_COLOR_FORMAT_U1U5U5U5_ABGR:
		return 1;
	case SCE_GXM_COLOR_FORMAT_F16F16F16F16_RGBA:
		return 16;
	default:
		return 8;
	}
}

// glReadPixels variant that uses sceGxmTransfer
GLboolean _glReadPixels_gpu(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid *data, GLboolean is_mapped) {
	SceGxmTransferFormat dst_fmt;
	int dst_bpp;
	switch (format) {
	case GL_RGBA:
	case GL_RGBA8:
		switch (type) {
		case GL_UNSIGNED_BYTE:
			dst_fmt = SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR;
			dst_bpp = 4;
			break;
		case GL_UNSIGNED_SHORT_4_4_4_4:
			dst_fmt = SCE_GXM_TRANSFER_FORMAT_U4U4U4U4_ABGR;
			dst_bpp = 2;
			break;
		case GL_UNSIGNED_SHORT_5_5_5_1:
		case GL_UNSIGNED_SHORT_1_5_5_5_REV:
			dst_fmt = SCE_GXM_TRANSFER_FORMAT_U1U5U5U5_ABGR;
			dst_bpp = 2;
			break;
		default:
			return GL_FALSE;
		}
		break;
	case GL_RGB:
	case GL_RGB8:
		switch (type) {
		case GL_UNSIGNED_BYTE:
			dst_fmt = SCE_GXM_TRANSFER_FORMAT_U8U8U8_BGR;
			dst_bpp = 3;
			break;
		case GL_UNSIGNED_SHORT_5_6_5:
			dst_fmt = SCE_GXM_TRANSFER_FORMAT_U5U6U5_BGR;
			dst_bpp = 2;
			break;
		default:
			return GL_FALSE;
		}
		break;
	case GL_R8:
	case GL_RED:
		switch (type) {
		case GL_UNSIGNED_BYTE:
			dst_fmt = SCE_GXM_TRANSFER_FORMAT_U8_R;
			dst_bpp = 1;
			break;
		default:
			return GL_FALSE;
		}
		break;
	default:
		return GL_FALSE;
	}
	
	void *dst;
	if (active_read_fb) {
		if (!active_read_fb->tex || !active_read_fb->data) {
			return GL_FALSE;
		}
		SceGxmTransferFormat src_fmt = tex_format_to_transfer(active_read_fb->format);
		if (src_fmt == 0xFFFFFFFF) {
			return GL_FALSE;
		}
		dst = is_mapped ? data : gpu_alloc_mapped_temp(width * height * dst_bpp);
#ifndef HAVE_UNFLIPPED_FBOS
		uint8_t *src = (uint8_t *)active_read_fb->data;
		int stride = active_read_fb->stride;
		sceGxmTransferCopy(width, height, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
			tex_format_to_transfer(active_read_fb->format), SCE_GXM_TRANSFER_LINEAR, src, x, y, stride, 
			dst_fmt, SCE_GXM_TRANSFER_LINEAR, dst, x, y, width * dst_bpp, NULL, 0, NULL);
#else
		uint8_t *src = (uint8_t *)active_read_fb->data + active_read_fb->stride * (active_read_fb->height - y - 1);
		int stride = -(int)active_read_fb->stride;
		sceGxmTransferCopy(width, height, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
			tex_format_to_transfer(active_read_fb->format), SCE_GXM_TRANSFER_LINEAR, src, x, 0, stride, 
			dst_fmt, SCE_GXM_TRANSFER_LINEAR, dst, x, y, width * dst_bpp, NULL, 0, NULL);
#endif
	} else {
		dst = is_mapped ? data : gpu_alloc_mapped_temp(width * height * dst_bpp);
		uint8_t *src;
		if (display_read_mode == GL_BACK) {
			src = (uint8_t *)gxm_color_surfaces_addr[gxm_back_buffer_index];
		} else {
			src = (uint8_t *)gxm_color_surfaces_addr[gxm_front_buffer_index];
		}
		src += DISPLAY_STRIDE * 4 * (DISPLAY_HEIGHT - y - 1);
		sceGxmTransferCopy(width, height, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
			SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, src, x, 0, -DISPLAY_STRIDE * 4, 
			dst_fmt, SCE_GXM_TRANSFER_LINEAR, dst, x, y, width * dst_bpp, NULL, 0, NULL);
	}
	sceGxmTransferFinish();
	
	if (!is_mapped) {
		vgl_fast_memcpy(data, dst, width * height * dst_bpp);
	}
	
	// Reswizzle the final buffer where necessary
	#define reswizzle_5551(x) ((x & 0x1F) << 11) | (((x >> 5) & 0x1F) << 6) | (((x >> 10) & 0x1F) << 1) | (x >> 15)
	#define reswizzle_4444(x) ((x & 0x0F) << 12) | (((x >> 4) & 0x0F) << 8) | (((x >> 8) & 0x0F) << 4) | ((x >> 12) & 0xF)
	#define reswizzle_565(x) ((x & 0x1F) << 11) | (x & 0x7E0) | ((x >> 11) & 0x1F)
	switch (dst_fmt) {
	case SCE_GXM_TRANSFER_FORMAT_U1U5U5U5_ABGR:
		if (type == GL_UNSIGNED_SHORT_5_5_5_1) {
			uint16_t *p = (uint16_t *)data;
			for (int i = 0; i < width * height; i++) {
				uint16_t clr = p[i];
				p[i] = reswizzle_5551(clr);
			}
		}
		break;
	case SCE_GXM_TRANSFER_FORMAT_U4U4U4U4_ABGR:
		{
			uint16_t *p = (uint16_t *)data;
			for (int i = 0; i < width * height; i++) {
				uint16_t clr = p[i];
				p[i] = reswizzle_4444(clr);
			}
		}
		break;
	case SCE_GXM_TRANSFER_FORMAT_U5U6U5_BGR:
		{
			uint16_t *p = (uint16_t *)data;
			for (int i = 0; i < width * height; i++) {
				uint16_t clr = p[i];
				p[i] = reswizzle_565(clr);
			}
		}
		break;
	case SCE_GXM_TRANSFER_FORMAT_U8U8U8_BGR:
		{
			uint8_t *p = (uint8_t *)data;
			for (int i = 0; i < width * height * 3; i += 3) {
				uint8_t clr = p[i];
				p[i] = p[i + 2];
				p[i + 2] = clr;
			}
		}
		break;
	default:
		break;
	}
	
	return GL_TRUE;
}

/*
 * ------------------------------
 * - IMPLEMENTATION STARTS HERE -
 * ------------------------------
 */

// 0062 (MSC_VITA_FBO_KEEP): see _glFramebufferTexture2D (shared.h). Off (default in the library): the detach drops the render target as before.
GLboolean vgl_fb_detach_keep = GL_FALSE;
void vglSetFramebufferDetachKeep(GLboolean on) {
	vgl_fb_detach_keep = on ? GL_TRUE : GL_FALSE;
}
GLboolean vglGetFramebufferDetachKeep(void) {
	return vgl_fb_detach_keep;
}

inline __attribute__((always_inline)) void glGenFramebuffers(GLsizei n, GLuint *ids) {
	THREAD_SAFE()

	int i, j = 0;
#ifndef SKIP_ERROR_HANDLING
	if (n < 0) {
		SET_GL_ERROR(GL_INVALID_VALUE)
	} else if (n == 0) {
		return;
	}
#endif
	for (i = 0; i < BUFFERS_NUM; i++) {
		if (!framebuffers[i].active) {
			ids[j++] = (GLuint)&framebuffers[i];
			framebuffers[i].active = GL_TRUE;
			framebuffers[i].depth_sampled = GL_FALSE;
			framebuffers[i].depth_tiled = GL_FALSE;
			framebuffers[i].depthbuffer_state = DEPTHBUFFER_MISSING;
			framebuffers[i].depthbuffer_ptr = NULL;
			framebuffers[i].target = NULL;
			framebuffers[i].target2 = NULL; // 0063
			framebuffers[i].dual_rt = 0;
			framebuffers[i].tex = NULL;
			framebuffers[i].msaa = msaa_mode;
			framebuffers[i].nodepth = 0;
			framebuffers[i].depth_share_w = framebuffers[i].depth_share_h = 0; // 0044
			framebuffers[i].depth_row_w = 0;
		}
		if (j >= n)
			break;
	}
}

void glCreateFramebuffers(GLsizei n, GLuint *ids) {
	glGenFramebuffers(n, ids);
}

void glGenRenderbuffers(GLsizei n, GLuint *ids) {
	THREAD_SAFE()

	int i, j = 0;
#ifndef SKIP_ERROR_HANDLING
	if (n < 0) {
		SET_GL_ERROR(GL_INVALID_VALUE)
	} else if (n == 0) {
		return;
	}
#endif
	for (i = 0; i < BUFFERS_NUM; i++) {
		if (!renderbuffers[i].active) {
			ids[j++] = (GLuint)&renderbuffers[i];
			renderbuffers[i].active = GL_TRUE;
			renderbuffers[i].wants_stencil = GL_FALSE;
		}
		if (j >= n)
			break;
	}
}

void glDeleteFramebuffers(GLsizei n, const GLuint *ids) {
	THREAD_SAFE()
	if (vgl_fg_on && !vgl_fg_flushing && vgl_fg_delete(1, n, ids, __builtin_return_address(0)))
		return; // 0034: the guard took the names and deletes them some presents later
	VGL_LC_SYNC(); // (the restore reads the framebuffer in use)

#ifndef SKIP_ERROR_HANDLING
	if (n < 0) {
		SET_GL_ERROR(GL_INVALID_VALUE)
	}
#endif
	while (n > 0) {
		framebuffer *fb = (framebuffer *)ids[--n];
		// 0032: a framebuffer that is not active was deleted already (a stale or repeated name): its render target and depth surface went to the
		// garbage collector then, and a second delete queued both again (a double free when the collector ran)
		if (fb && fb->active) {
			// Check if the framebuffer is currently bound
			if (fb == active_read_fb) {
				active_read_fb = NULL;
			}
			if (fb == active_write_fb) {
				active_write_fb = NULL;
			}

			fb->active = GL_FALSE;
			if (fb->tex) {
				fb->tex->ref_counter--;
				if (fb->tex->dirty && fb->tex->ref_counter == 0) {
					gpu_free_texture(fb->tex);
				}
				fb->tex = NULL;
			}
			if (fb->target) {
				mark_rt_as_dirty(fb->target);
			}
			VGL_FB_DROP_RT2(fb); // 0063
#ifndef DEPTH_STENCIL_HACK
			if (fb->depthbuffer_ptr) {
				mark_depth_stencil_as_dirty(fb->depthbuffer_ptr);
			}
#endif
			fb->target = NULL;
			fb->depthbuffer_ptr = NULL;
			fb->depthbuffer_state = DEPTHBUFFER_MISSING;
			fb->depth_tiled = GL_FALSE;
			fb->depth_sampled = GL_FALSE;
		}
	}
}

void glDeleteRenderbuffers(GLsizei n, const GLuint *ids) {
	THREAD_SAFE()

#ifndef SKIP_ERROR_HANDLING
	if (n < 0) {
		SET_GL_ERROR(GL_INVALID_VALUE)
	}
#endif
	while (n > 0) {
		renderbuffer *rb = (renderbuffer *)ids[--n];
		if (rb) {
			rb->active = GL_FALSE;
		}
	}
}

void glBindFramebuffer(GLenum target, GLuint fb) {
	THREAD_SAFE()

	switch (target) {
	case GL_DRAW_FRAMEBUFFER:
		active_write_fb = (framebuffer *)fb;
		break;
	case GL_READ_FRAMEBUFFER:
		active_read_fb = (framebuffer *)fb;
		break;
	case GL_FRAMEBUFFER:
		active_write_fb = active_read_fb = (framebuffer *)fb;
		break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, target)
	}
}

void glBindRenderbuffer(GLenum target, GLuint rb) {
	THREAD_SAFE()

#ifndef SKIP_ERROR_HANDLING
	if (target != GL_RENDERBUFFER) {
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, target)
	}
#endif

	active_rb = (renderbuffer *)rb;
}

void glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint rb) {
	THREAD_SAFE()

#ifndef SKIP_ERROR_HANDLING
	if (renderbuffertarget != GL_RENDERBUFFER) {
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, renderbuffertarget)
	}
#endif

	framebuffer *fb;
	switch (target) {
	case GL_FRAMEBUFFER:
	case GL_DRAW_FRAMEBUFFER:
		fb = active_write_fb;
		break;
	case GL_READ_FRAMEBUFFER:
		fb = active_read_fb;
		break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, target)
	}

#ifndef SKIP_ERROR_HANDLING
	if (!fb) {
		SET_GL_ERROR(GL_INVALID_OPERATION)
	}
#endif

	// Discarding any previously bound hidden depth buffers
	if (fb->depthbuffer_ptr) {
#ifndef DEPTH_STENCIL_HACK
		mark_depth_stencil_as_dirty(fb->depthbuffer_ptr);
#endif
	}
	fb->depthbuffer_ptr = NULL;
	fb->depth_tiled = GL_FALSE;

	switch (attachment) {
	case GL_DEPTH_STENCIL_ATTACHMENT:
	case GL_DEPTH_ATTACHMENT:
	case GL_STENCIL_ATTACHMENT:
		fb->depthbuffer_state = (rb && ((renderbuffer *)rb)->wants_stencil) ? DEPTHBUFFER_WANTS_STENCIL : DEPTHBUFFER_MISSING;
		break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, attachment)
	}
}

void glNamedFramebufferRenderbuffer(GLuint target, GLenum attachment, GLenum renderbuffertarget, GLuint rb) {
	THREAD_SAFE()

#ifndef SKIP_ERROR_HANDLING
	if (renderbuffertarget != GL_RENDERBUFFER) {
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, renderbuffertarget)
	} else if (target == 0) {
		SET_GL_ERROR(GL_INVALID_OPERATION);
	}
#endif

	framebuffer *fb = (framebuffer *)target;

	// Discarding any previously bound hidden depth buffers
	if (fb->depthbuffer_ptr) {
#ifndef DEPTH_STENCIL_HACK
		mark_depth_stencil_as_dirty(fb->depthbuffer_ptr);
#endif
		fb->depthbuffer_ptr = NULL;
	}
	fb->depth_tiled = GL_FALSE;

	switch (attachment) {
	case GL_DEPTH_STENCIL_ATTACHMENT:
	case GL_DEPTH_ATTACHMENT:
	case GL_STENCIL_ATTACHMENT:
		fb->depthbuffer_state = (rb && ((renderbuffer *)rb)->wants_stencil) ? DEPTHBUFFER_WANTS_STENCIL : DEPTHBUFFER_MISSING;
		break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, attachment)
	}
}

void glRenderbufferStorage(GLenum target, GLenum internalformat, GLsizei width, GLsizei height) {
	THREAD_SAFE()

#ifndef SKIP_ERROR_HANDLING
	if (target != GL_RENDERBUFFER) {
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, target)
	}
	if (width < 0 || height < 0) {
		SET_GL_ERROR(GL_INVALID_VALUE)
	}
#endif

	switch (internalformat) {
	case GL_STENCIL_INDEX8:
	case GL_DEPTH24_STENCIL8:
	case GL_DEPTH32F_STENCIL8:
		active_rb->wants_stencil = GL_TRUE;
		break;
	case GL_DEPTH_COMPONENT:
	case GL_DEPTH_COMPONENT16:
	case GL_DEPTH_COMPONENT24:
	case GL_DEPTH_COMPONENT32:
	case GL_DEPTH_COMPONENT32F:
		active_rb->wants_stencil = GL_FALSE;
		break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, internalformat)
	}
}

void glNamedRenderbufferStorage(GLuint target, GLenum internalformat, GLsizei width, GLsizei height) {
	THREAD_SAFE()

	renderbuffer *rb = (renderbuffer *)target;
	switch (internalformat) {
	case GL_DEPTH24_STENCIL8:
	case GL_DEPTH32F_STENCIL8:
		rb->wants_stencil = GL_TRUE;
		break;
	case GL_DEPTH_COMPONENT:
	case GL_DEPTH_COMPONENT16:
	case GL_DEPTH_COMPONENT24:
	case GL_DEPTH_COMPONENT32:
	case GL_DEPTH_COMPONENT32F:
		rb->wants_stencil = GL_FALSE;
		break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, internalformat)
	}
}

inline void glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint tex_id, GLint level) {
	THREAD_SAFE()

	// Detecting requested framebuffer
	framebuffer *fb = NULL;
	switch (target) {
	case GL_DRAW_FRAMEBUFFER:
	case GL_FRAMEBUFFER:
		fb = active_write_fb;
		break;
	case GL_READ_FRAMEBUFFER:
		fb = active_read_fb;
		break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, target)
	}

#ifndef SKIP_ERROR_HANDLING
	if (!fb) {
		SET_GL_ERROR(GL_INVALID_OPERATION)
	} else if (textarget != GL_TEXTURE_2D) {
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, textarget)
	} else if (tex_id >= TEXTURES_NUM) {
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_VALUE, tex_id)
	}
#endif
	
	_glFramebufferTexture2D(fb, attachment, &texture_slots[tex_id], tex_id);
}

inline void glNamedFramebufferTexture2D(GLuint target, GLenum attachment, GLenum textarget, GLuint tex_id, GLint level) {
	THREAD_SAFE()

	framebuffer *fb = (framebuffer *)target;

#ifndef SKIP_ERROR_HANDLING
	if (!fb) {
		SET_GL_ERROR(GL_INVALID_OPERATION)
	} else if (textarget != GL_TEXTURE_2D) {
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, textarget)
	} else if (tex_id >= TEXTURES_NUM) {
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_VALUE, tex_id)
	}
#endif
	
	_glFramebufferTexture2D(fb, attachment, &texture_slots[tex_id], tex_id);
}

void glFramebufferTexture(GLenum target, GLenum attachment, GLuint tex_id, GLint level) {
	glFramebufferTexture2D(target, attachment, GL_TEXTURE_2D, tex_id, level);
}

void glNamedFramebufferTexture(GLuint target, GLenum attachment, GLuint tex_id, GLint level) {
	glNamedFramebufferTexture2D(target, attachment, GL_TEXTURE_2D, tex_id, level);
}

GLenum glCheckFramebufferStatus(GLenum target) {
	// Detecting requested framebuffer
	framebuffer *fb = NULL;
	switch (target) {
	case GL_DRAW_FRAMEBUFFER:
	case GL_FRAMEBUFFER:
		fb = active_write_fb;
		break;
	case GL_READ_FRAMEBUFFER:
		fb = active_read_fb;
		break;
	default:
		SET_GL_ERROR_WITH_RET(GL_INVALID_ENUM, GL_FRAMEBUFFER_COMPLETE)
	}

	return (!fb || fb->tex) ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
}

GLenum glCheckNamedFramebufferStatus(GLuint target, GLenum dummy) {
	framebuffer *fb = (framebuffer *)target;

	return (!fb || fb->tex) ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
}

void glGetFramebufferAttachmentParameteriv(GLenum target, GLenum attachment, GLenum pname, GLint *params) {
	// Detecting requested framebuffer
	framebuffer *fb = NULL;
	switch (target) {
	case GL_DRAW_FRAMEBUFFER:
	case GL_FRAMEBUFFER:
		fb = active_write_fb;
		break;
	case GL_READ_FRAMEBUFFER:
		fb = active_read_fb;
		break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, target)
	}

	// Detecting requested attachment
	switch (attachment) {
	case GL_COLOR_ATTACHMENT0:
		switch (pname) {
		case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME:
			*params = (GLint)fb;
			break;
		case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE:
			if (!fb || !fb->tex)
				*params = GL_NONE;
			else
				*params = GL_TEXTURE;
			break;
		default:
			SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, pname)
		}
		break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_OPERATION, attachment)
	}
}

void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid *data) {
	THREAD_SAFE()

	if (active_read_fb) {
		if (!active_read_fb->tex || !active_read_fb->data) {
			return;
		}
		// 0057: the CPU reads linear rows; a tiled colour surface (vglTexMakeTiledTarget) is not one: nothing is read
		if (sceGxmTextureGetType(&active_read_fb->tex->gxm_tex) == SCE_GXM_TEXTURE_TILED) {
			vgl_tiled_read_refused++;
			return;
		}
	}

	/*
	 * Callbacks are actually used to just perform down/up-sampling
	 * between U8 texture formats. Reads are expected to give as result
	 * an RGBA sample that will be written depending on texture format
	 * by the write callback
	 */
	void (*write_cb)(void *, uint32_t) = NULL;
	uint32_t (*read_cb)(void *) = NULL;

	GLboolean fast_store = GL_FALSE;
	uint8_t *src;
	int stride, src_bpp, dst_bpp;
	if (active_read_fb) {
		// Double check that colorsurface and source texture are synced
		if (active_read_fb->tex->data && sceGxmColorSurfaceGetData(&active_read_fb->colorbuffer) != active_read_fb->tex->data) {
			_glFramebufferTexture2D(active_read_fb, GL_COLOR_ATTACHMENT0, active_read_fb->tex, 1);
		}
		if (!active_read_fb->data) {
			return;
		}
		switch (active_read_fb->format) {
		case SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR:
			if ((format == GL_RGBA || format == GL_RGBA8) && type == GL_UNSIGNED_BYTE) {
				fast_store = GL_TRUE;
			} else {
				read_cb = read_rgba8888;
			}
			src_bpp = 4;
			break;
		case SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ARGB:
			if (format == GL_BGRA && type == GL_UNSIGNED_BYTE)
				fast_store = GL_TRUE;
			else
				read_cb = read_bgra8888;
			src_bpp = 4;
			break;
		case SCE_GXM_TEXTURE_FORMAT_U4U4U4U4_RGBA:
			if (format == GL_BGRA && type == GL_UNSIGNED_SHORT_4_4_4_4)
				fast_store = GL_TRUE;
			else
				read_cb = read_bgra4444;
			src_bpp = 2;
			break;
		case SCE_GXM_TEXTURE_FORMAT_U8_R:
			if ((format == GL_R8 || format == GL_RED) && type == GL_UNSIGNED_BYTE)
				fast_store = GL_TRUE;
			else
				read_cb = read_r8;
			src_bpp = 1;
			break;
		case SCE_GXM_TEXTURE_FORMAT_U8U8U8_BGR:
			if ((format == GL_RGB || format == GL_RGB8) && type == GL_UNSIGNED_BYTE)
				fast_store = GL_TRUE;
			else
				read_cb = read_rgb888;
			src_bpp = 3;
			break;
		case SCE_GXM_TEXTURE_FORMAT_U8U8_GR:
			if ((format == GL_RG || format == GL_RG8) && type == GL_UNSIGNED_BYTE)
				fast_store = GL_TRUE;
			else
				read_cb = read_rg88;
			src_bpp = 2;
			break;
		case SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB:
			if (format == GL_RGB && type == GL_UNSIGNED_SHORT_5_6_5)
				fast_store = GL_TRUE;
			else
				read_cb = read_rgb565;
			src_bpp = 2;
			break;
		case SCE_GXM_TEXTURE_FORMAT_U1U5U5U5_ABGR:
			if ((format == GL_RGBA && type == GL_UNSIGNED_SHORT_5_5_5_1) || format == GL_RGB5_A1)
				fast_store = GL_TRUE;
			else
				read_cb = read_rgba5551;
			src_bpp = 2;
			break;
		case SCE_GXM_TEXTURE_FORMAT_F16F16F16F16_RGBA:
			// FIXME: Add slow path support
			if (format == GL_RGBA && type == GL_RGBA16F)
				fast_store = GL_TRUE;
			src_bpp = 16;
			break;
		default:
			break;
		}
		src = (uint8_t *)active_read_fb->data;
		stride = active_read_fb->stride;
		y = (active_read_fb->height - (height + y)) * stride;
	} else {
		if (display_read_mode == GL_BACK) {
			src = (uint8_t *)gxm_color_surfaces_addr[gxm_back_buffer_index];
		} else {
			src = (uint8_t *)gxm_color_surfaces_addr[gxm_front_buffer_index];
		}
		stride = DISPLAY_STRIDE * 4;
		y = (DISPLAY_HEIGHT - (height + y)) * stride;
		src_bpp = 4;
		if (format == GL_RGBA && type == GL_UNSIGNED_BYTE) {
			fast_store = GL_TRUE;
			dst_bpp = src_bpp;
		} else
			read_cb = read_rgba8888;
	}
	
#ifndef READBACKS_SPEEDHACK
	// If the current active framebuffer is the same of the source one for the read, we force a scene reset so that in-flight draws are executed
	if (in_use_framebuffer == active_read_fb) {
		dirty_framebuffer = GL_TRUE;
		scene_reset();
		sceGxmFinish(gxm_context);
	}
#endif

	if (!fast_store) {
		// Attempt first to use sceGxmTransfer variant since faster
		if (_glReadPixels_gpu(x, y, width, height, format, type, data, GL_FALSE))
			return;
		
		switch (format) {
		case GL_RGBA:
			switch (type) {
			case GL_UNSIGNED_BYTE:
				write_cb = write_rgba8888;
				dst_bpp = 4;
				break;
			case GL_UNSIGNED_SHORT_5_5_5_1:
				write_cb = write_rgba5551;
				dst_bpp = 2;
				break;
			default:
				SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, type)
			}
			break;
		case GL_BGRA:
			switch (type) {
			case GL_UNSIGNED_BYTE:
			case GL_UNSIGNED_INT_8_8_8_8_REV:
				write_cb = write_bgra8888;
				dst_bpp = 4;
				break;
			default:
				SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, type)
			}
			break;
		case GL_RGB:
		case GL_RGB8:
			switch (type) {
			case GL_UNSIGNED_BYTE:
				write_cb = write_rgb888;
				dst_bpp = 3;
				break;
			default:
				SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, type)
			}
			break;
		case GL_BGR:
			switch (type) {
			case GL_UNSIGNED_BYTE:
				write_cb = write_bgr888;
				dst_bpp = 3;
				break;
			default:
				SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, type)
			}
			break;
		case GL_RG:
		case GL_RG8:
			switch (type) {
			case GL_UNSIGNED_BYTE:
				write_cb = write_rg88;
				dst_bpp = 2;
				break;
			default:
				SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, type)
			}
			break;
		default:
			SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, format)
		}
	}

#ifdef HAVE_UNFLIPPED_FBOS
	if (fast_store) {
		dst_bpp = src_bpp;
	}
	uint8_t *data_u8 = (uint8_t *)data + (width * dst_bpp * (height - 1));
#else
	uint8_t *data_u8 = active_read_fb ? (uint8_t *)data : ((uint8_t *)data + (width * dst_bpp * (height - 1)));
#endif
	if (fast_store) {
#ifdef HAVE_UNFLIPPED_FBOS
		int delta = width * src_bpp;
#else
		int delta = (active_read_fb ? -width : width) * src_bpp;
#endif
		for (int i = 0; i < height; i++) {
			vgl_fast_memcpy(data_u8, &src[y + x * src_bpp], width * src_bpp);
			y += stride;
			data_u8 -= delta;
		}
	} else {
#ifdef HAVE_UNFLIPPED_FBOS
		int delta = width * dst_bpp;
#else
		int delta = (active_read_fb ? -width : width) * dst_bpp;
#endif
		for (int i = 0; i < height; i++) {
			uint8_t *line_src = &src[y + i * stride + x * src_bpp];
			uint8_t *line_dst = data_u8;
			for (int j = 0; j < width; j++) {
				uint32_t clr = read_cb(line_src);
				write_cb(line_dst, clr);
				line_src += src_bpp;
				line_dst += dst_bpp;
			}
			data_u8 -= delta;
		}
	}
}

void vglReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid *data) {
	THREAD_SAFE()

	if (active_read_fb) {
		if (!active_read_fb->tex || !active_read_fb->data) {
			return;
		}
		if (sceGxmTextureGetType(&active_read_fb->tex->gxm_tex) == SCE_GXM_TEXTURE_TILED) { // 0057
			vgl_tiled_read_refused++;
			return;
		}
		// Double check that colorsurface and source texture are synced
		if (active_read_fb->tex->data && sceGxmColorSurfaceGetData(&active_read_fb->colorbuffer) != active_read_fb->tex->data) {
			_glFramebufferTexture2D(active_read_fb, GL_COLOR_ATTACHMENT0, active_read_fb->tex, 1);
		}
		if (!active_read_fb->data) {
			return;
		}
	}

	GLboolean res = _glReadPixels_gpu(x, y, width, height, format, type, data, GL_TRUE);
#ifndef SKIP_ERROR_HANDLING
	if (!res) {
		vgl_log("%s:%d %s: Unsupported formats combination.\n", __FILE__, __LINE__, __func__);
	}
#endif
}

void glBlitNamedFramebuffer(GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter) {
	THREAD_SAFE()

	// Invalidate current write framebuffer binding
	framebuffer *real_write_fb = active_write_fb;
	active_write_fb = (framebuffer *)drawFramebuffer;
	
	switch (mask) {
	case GL_COLOR_BUFFER_BIT:
		break;
	default:
		active_write_fb = real_write_fb;
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_OPERATION, mask)
	}

	framebuffer *read_fb = (framebuffer *)readFramebuffer;
	if (readFramebuffer && !read_fb->tex) {
		active_write_fb = real_write_fb;
		return;
	}

	if (!scene_reset()) { // 1.2: no scene could be started: the blit is skipped
		active_write_fb = real_write_fb;
		return;
	}

	// Invalidating viewport and culling
	invalidate_viewport();
	sceGxmSetCullMode(gxm_context, SCE_GXM_CULL_NONE);

	// Invalidate depth test and depth write
	orig_depth_test = depth_test_state;
	invalidate_depth_test();
	change_depth_write(SCE_GXM_DEPTH_WRITE_DISABLED);
	
	// Force polygon fill mode and no depth bias
	sceGxmSetFrontDepthBias(gxm_context, 0, 0);
	sceGxmSetBackDepthBias(gxm_context, 0, 0);
	sceGxmSetFrontPolygonMode(gxm_context, SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
	sceGxmSetBackPolygonMode(gxm_context, SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);

	// Set framebuffer blit shader
	sceGxmSetVertexProgram(gxm_context, blit_vertex_program_patched);
	sceGxmSetFragmentProgram(gxm_context, vgl_msaa_fp(1, is_fbo_float));
	
	// Set fragment texture to read framebuffer bound color attachment
	SceGxmTexture *tex = readFramebuffer ? &read_fb->tex->gxm_tex : &gxm_color_surfaces[display_read_mode == GL_BACK ? gxm_back_buffer_index : gxm_front_buffer_index].backgroundTex;
	SceGxmTexture saved_bg_tex;
	const uint32_t saved_tex_w0 = ((SceGxmTextureInternal *)tex)->control_words[0];
	if (!readFramebuffer)
		saved_bg_tex = *tex;
#ifndef TEXTURES_SPEEDHACK
	if (readFramebuffer && read_fb->tex)
		read_fb->tex->last_frame = vgl_framecount;
#endif
	vglSetTexMipFilter(tex, SCE_GXM_TEXTURE_MIP_FILTER_DISABLED);
	if (filter == GL_LINEAR) {
		vglSetTexMagFilter(tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
		vglSetTexMinFilter(tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
		vglSetTexMipmapCount(tex, 0);
	} else {
		vglSetTexMagFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
		vglSetTexMinFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
		vglSetTexMipmapCount(tex, 0);
	}
	if (readFramebuffer && read_fb->tex)
		read_fb->tex->gxm_tex_ver++;
	vgl_tex_state_gen++;
	vgl_tex_unit_dirty = ~0u;
	vgl_tex_unit_stale = ~0u;
	vgl_direct_tex_prog = NULL;
	vgl_direct_tex_prev_ident = 0;
	sceGxmSetFragmentTexture(gxm_context, 0, tex);
	
	// Set stencil func to keep original data
	sceGxmSetFrontStencilFunc(gxm_context,
		SCE_GXM_STENCIL_FUNC_ALWAYS,
		SCE_GXM_STENCIL_OP_KEEP,
		SCE_GXM_STENCIL_OP_KEEP,
		SCE_GXM_STENCIL_OP_KEEP,
		0xFF, 0xFF);
	sceGxmSetBackStencilFunc(gxm_context,
		SCE_GXM_STENCIL_FUNC_ALWAYS,
		SCE_GXM_STENCIL_OP_KEEP,
		SCE_GXM_STENCIL_OP_KEEP,
		SCE_GXM_STENCIL_OP_KEEP,
		0xFF, 0xFF);
	
	// Filling position and texcoord values
	vector4f position;
	vector4f texcoord;
	vector4f_convert_to_local_space(&position, dstX0, dstY0, dstX1 - dstX0, dstY1 - dstY0);
	texcoord.x = (float)srcX0;
	texcoord.y = (float)srcX1;
	if (readFramebuffer) {
		texcoord.x /= (float)read_fb->width;
		texcoord.y /= (float)read_fb->width;
#ifndef HAVE_UNFLIPPED_FBOS
		texcoord.z = (float)srcY1 / (float)read_fb->height;
		texcoord.w = (float)srcY0 / (float)read_fb->height;
#else
		texcoord.z = ((float)read_fb->height - (float)srcY1) / (float)read_fb->height;
		texcoord.w = ((float)read_fb->height - (float)srcY0) / (float)read_fb->height;
#endif
	} else {
		texcoord.x /= DISPLAY_WIDTH_FLOAT;
		texcoord.y /= DISPLAY_WIDTH_FLOAT;
		texcoord.z = (DISPLAY_HEIGHT_FLOAT - (float)srcY1) / DISPLAY_HEIGHT_FLOAT;
		texcoord.w = (DISPLAY_HEIGHT_FLOAT - (float)srcY0) / DISPLAY_HEIGHT_FLOAT;
	}

	void *vertex_buffer = NULL;
	if (sceGxmReserveVertexDefaultUniformBuffer(gxm_context, &vertex_buffer) >= 0 && vertex_buffer) {
		vglSetUniformData((uint8_t *)vertex_buffer + blit_position_offset, SCE_GXM_PARAMETER_TYPE_F32, 0, 1, 4, &position.x, SCE_GXM_PARAMETER_TYPE_F32);
		vglSetUniformData((uint8_t *)vertex_buffer + blit_texcoord_offset, SCE_GXM_PARAMETER_TYPE_F32, 0, 1, 4, &texcoord.x, SCE_GXM_PARAMETER_TYPE_F32);

		// Draw read framebuffer on top of write framebuffer
		sceGxmDrawPrecomputed(gxm_context, &blit_draw_state);
	}

	// Restore all invalidated configurations (full saved_bg_tex for display readFramebuffer == 0; preserving mip_filter / AF / vglTexAnisoOff bits in control_words[0] for FBO read)
	if (readFramebuffer) {
		((SceGxmTextureInternal *)tex)->control_words[0] = saved_tex_w0;
		if (read_fb->tex)
			read_fb->tex->gxm_tex_ver++;
	} else {
		*tex = saved_bg_tex;
	}
	vgl_tex_state_gen++;
	vgl_tex_unit_dirty = ~0u;
	vgl_tex_unit_stale = ~0u;
	vgl_direct_tex_prog = NULL;
	vgl_direct_tex_prev_ident = 0;
	vglRestoreVertexUniformBuffer();
	validate_depth_test();
	change_depth_write((depth_mask_state && depth_test_state) ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED);
	refresh_stencil_settings();
	sceGxmSetFrontPolygonMode(gxm_context, polygon_mode_front);
	sceGxmSetBackPolygonMode(gxm_context, polygon_mode_back);
	update_polygon_offset();
	validate_viewport();
	change_cull_mode();
	
	// Restoring write framebuffer binding
	active_write_fb = real_write_fb;
}

void glBlitFramebuffer(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter) {
	glBlitNamedFramebuffer((GLuint)active_read_fb, (GLuint)active_write_fb, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

/* vgl* */

void vglTexImageDepthBuffer(GLenum target) {
	THREAD_SAFE()

	// Setting some aliases to make code more readable
	texture_unit *tex_unit = &texture_units[server_texture_unit];
	int texture2d_idx = tex_unit->tex_id[0];
	texture *tex = &texture_slots[texture2d_idx];

	switch (target) {
	case GL_TEXTURE_2D: {
		if (active_read_fb) {
			const GLboolean was_tiled = active_read_fb->depth_tiled;
			vglSetFramebufferDepthSampled((GLuint)active_read_fb, GL_TRUE);
			if (was_tiled)
				return;
			sceGxmDepthStencilSurfaceSetForceStoreMode(active_read_fb->depthbuffer_ptr, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
			sceGxmTextureInitLinear(&tex->gxm_tex, active_read_fb->depthbuffer_ptr->depthData, SCE_GXM_TEXTURE_FORMAT_DF32M, active_read_fb->width, active_read_fb->height, 0);
		} else {
			sceGxmDepthStencilSurfaceSetForceStoreMode(&gxm_depth_stencil_surface, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
			sceGxmTextureInitLinear(&tex->gxm_tex, gxm_depth_stencil_surface.depthData, SCE_GXM_TEXTURE_FORMAT_DF32M, DISPLAY_WIDTH, DISPLAY_HEIGHT, 0);
		}
		tex->status = TEX_VALID;
		tex->gxm_tex_ver++;
		vgl_tex_state_gen++;
		vgl_tex_unit_dirty = ~0u;
		vgl_tex_unit_stale = ~0u;
		vgl_direct_tex_prog = NULL;
		vgl_direct_tex_prev_ident = 0;
	} break;
	default:
		SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, target)
	}
}

/* Strikers 1.1: the depth buffer of framebuffer `fb` (a glGenFramebuffers name) as the texture bound to the active unit, for a shader
 * that reads the scene's depth (vitaGL has no depth textures and attaches colour only). The surface is LINEAR DF32M with rows of
 * VGL_ALIGN(width, SCE_GXM_TILE_SIZEX) samples; the texture is that wide, so a caller maps u to [0, width / returned value].
 * Returns the row width in samples, or 0 when the framebuffer has no depth buffer yet (before its first scene). The texture only
 * points at the surface: it is rebound before every use (the surface moves when the framebuffer is resized) and owns no memory. */
int vglStrikersBindFramebufferDepth(GLuint fb_id) {
	framebuffer *fb = (framebuffer *)fb_id;
	if (!fb || !fb->active || !fb->depthbuffer_ptr || !(fb->depthbuffer_state & DEPTHBUFFER_READY) || !fb->depthbuffer_ptr->depthData)
		return 0;
	if (FB_MSAA(fb) != SCE_GXM_MULTISAMPLE_NONE)
		return 0; // (a multisampled depth buffer is not laid out as a linear texture)
	const GLboolean was_tiled = fb->depth_tiled;
	vglSetFramebufferDepthSampled(fb_id, GL_TRUE);
	if (was_tiled)
		return 0; // (cannot sample a tiled depth buffer as a linear texture; next scene allocates linear)
	texture_unit *tex_unit = &texture_units[server_texture_unit];
	texture *tex = &texture_slots[tex_unit->tex_id[0]];
	if (tex->data)
		return 0; // (a texture with storage of its own is never repointed)
	// 0044 (A1): rows are laid out for the width the surface was made for: the shared block's capacity when it lives in one (a smaller picture is a window onto it), else the object's width
	const int row = VGL_ALIGN(fb->depth_row_w > 0 ? fb->depth_row_w : fb->width, SCE_GXM_TILE_SIZEX);
	// (no store-mode change here: it would alter a surface whose scene may still be open; the caller's scene hints store the depth)
	if (sceGxmTextureInitLinear(&tex->gxm_tex, fb->depthbuffer_ptr->depthData, SCE_GXM_TEXTURE_FORMAT_DF32M, row, fb->height, 0) < 0)
		return 0;
	tex->status = TEX_VALID;
	tex->gxm_tex_ver++;
	vgl_tex_state_gen++;
	vgl_tex_unit_dirty = ~0u;
	vgl_tex_unit_stale = ~0u;
	vgl_direct_tex_prog = NULL;
	vgl_direct_tex_prev_ident = 0;
	return row;
}

GLboolean glIsFramebuffer(GLuint fb) {
	framebuffer *p = (framebuffer *)fb;
	return (p && p->active);
}

GLboolean glIsRenderbuffer(GLuint rb) {
	renderbuffer *p = (renderbuffer *)rb;
	return (p && p->active);
}

void glReadBuffer(GLenum mode) {
	THREAD_SAFE()

	if (!active_read_fb) {
#ifndef SKIP_ERROR_HANDLING
		if (mode != GL_BACK && mode != GL_FRONT) {
			SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, mode)
		}
#endif
		display_read_mode = mode;
	} else {
#ifndef SKIP_ERROR_HANDLING
		if (mode != GL_COLOR_ATTACHMENT0) {
			SET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, mode)
		}
#endif
	}
}

/* Per-framebuffer multisampling: 1, 2 or 4 samples a pixel for the framebuffer object `fb_id` (a glGenFramebuffers name), whatever the global mode
 * (vglInit's msaa) is. Its render target and hidden depth buffer (2x / 4x the samples; DF32M, the 4x one twice as wide) are the object's own and are
 * made for the mode at its next scene; the colour surface is set up again on the same texture with a hardware down-scale when multisampled, so the
 * samples are averaged into the texture when a scene stores it and the texture (what copies sample, what glReadPixels reads) only ever holds the
 * resolved picture. What the texture held stays: the next scene loads it. Every fragment program follows the framebuffer in use (cur_msaa). Best
 * called before the object's first scene (no render target to let go); the old ones are handed to the garbage collector otherwise.
 * Returns GL_FALSE for an unknown object. */
GLboolean vglFramebufferMultisample(GLuint fb_id, GLint samples) {
	THREAD_SAFE()

	framebuffer *fb = (framebuffer *)fb_id;
	if (!fb || !fb->active)
		return GL_FALSE;
	const SceGxmMultisampleMode m = samples >= 4 ? SCE_GXM_MULTISAMPLE_4X : (samples >= 2 ? SCE_GXM_MULTISAMPLE_2X : SCE_GXM_MULTISAMPLE_NONE);
	if (FB_MSAA(fb) == m)
		return GL_TRUE;
	fb->msaa = m;
	if (fb->target) {
		mark_rt_as_dirty(fb->target);
		fb->target = NULL;
	}
	VGL_FB_DROP_RT2(fb); // 0063
	if (fb->depthbuffer_ptr) {
#ifndef DEPTH_STENCIL_HACK
		mark_depth_stencil_as_dirty(fb->depthbuffer_ptr);
#endif
		fb->depthbuffer_ptr = NULL;
	}
	fb->depthbuffer_state &= ~DEPTHBUFFER_READY;
	if (fb->tex)
		_glFramebufferTexture2D(fb, GL_COLOR_ATTACHMENT0, fb->tex, 1);
	if (fb == in_use_framebuffer)
		dirty_framebuffer = GL_TRUE;
	return GL_TRUE;
}

/* 0038: no depth/stencil memory for this framebuffer object. Its scenes run with a depth/stencil surface that has no data (upstream's DEPTH_STENCIL_HACK, for
 * this object alone): depth lives in the tile memory of the scene, nothing is loaded from or stored to memory, and a partial render (parameter buffer full)
 * would have nothing to spill to. For objects whose scenes never test or write depth (copies, blurs, composites), which then cost no 4 bytes a sample.
 * Best called before the object's first scene; a surface it already has is handed to the garbage collector and the next scene begins without one.
 * Returns GL_FALSE for an unknown object. */
GLboolean vglFramebufferNoDepth(GLuint fb_id, GLint on) {
	THREAD_SAFE()

	framebuffer *fb = (framebuffer *)fb_id;
	if (!fb || !fb->active)
		return GL_FALSE;
	const uint8_t want = on ? 1 : 0;
	if (fb->nodepth == want)
		return GL_TRUE;
	fb->nodepth = want;
	if (fb->depthbuffer_ptr) {
#ifndef DEPTH_STENCIL_HACK
		mark_depth_stencil_as_dirty(fb->depthbuffer_ptr);
#endif
		fb->depthbuffer_ptr = NULL;
	}
	fb->depthbuffer_state &= ~DEPTHBUFFER_READY;
	if (fb == in_use_framebuffer)
		dirty_framebuffer = GL_TRUE;
	return GL_TRUE;
}

// 0038: what the live framebuffer objects hold (a read of the table, no counters to keep): KiB of depth (+ stencil) memory, objects with a surface that has memory,
// objects whose surface has none, and the scenes begun on such surfaces since start
void vglFramebufferDepthStats(uint32_t *kib_with, uint32_t *objs_with, uint32_t *objs_without, uint32_t *nodepth_scenes) {
	uint32_t kib = 0, w = 0, wo = 0;
	for (int i = 0; i < BUFFERS_NUM; i++) {
		const framebuffer *fb = &framebuffers[i];
		if (!fb->active || !fb->depthbuffer_ptr || !(fb->depthbuffer_state & DEPTHBUFFER_READY))
			continue;
		if (!fb->depthbuffer_ptr->depthData) {
			wo++;
			continue;
		}
		const uint32_t m = FB_MSAA(fb) == SCE_GXM_MULTISAMPLE_4X ? 4 : (FB_MSAA(fb) == SCE_GXM_MULTISAMPLE_2X ? 2 : 1);
		const uint64_t samples = (uint64_t)VGL_ALIGN(fb->width, SCE_GXM_TILE_SIZEX) * VGL_ALIGN(fb->height, SCE_GXM_TILE_SIZEY) * m;
		kib += (uint32_t)((samples * (fb->depthbuffer_ptr->stencilData ? 5 : 4)) >> 10);
		w++;
	}
	if (kib_with) *kib_with = kib;
	if (objs_with) *objs_with = w;
	if (objs_without) *objs_without = wo;
	if (nodepth_scenes) *nodepth_scenes = vgl_nodepth_scenes;
}

/* 0044 (MSC_VGX_LADDER_ALIAS): the depth surface of this framebuffer object is a window onto one block shared by every object of the same multisample mode that asks for the same
 * capacity (cw x ch pixels, the largest picture size of the ladder): its surface is the same memory with the same stride (cw), used for a smaller picture. Only one picture size
 * is drawn at a time and the GPU runs scenes in order; the caller clears the depth at every size change (nothing reads a depth surface across a size change). The block is made at
 * the first scene of the first user, at capacity size, and freed with its last user. A depth surface that exists is not touched (call before the object's first scene, or after
 * vglFramebufferMultisample); cw = 0 turns it off for this object. An object that does not fit the capacity, or one that wants a stencil, keeps its own surface.
 * Returns GL_FALSE for an unknown object. */
GLboolean vglFramebufferDepthShare(GLuint fb_id, GLint cw, GLint ch) {
	THREAD_SAFE()

	framebuffer *fb = (framebuffer *)fb_id;
	if (!fb || !fb->active)
		return GL_FALSE;
	if (cw < 0 || ch < 0)
		cw = ch = 0;
	fb->depth_share_w = cw;
	fb->depth_share_h = ch;
	return GL_TRUE;
}
