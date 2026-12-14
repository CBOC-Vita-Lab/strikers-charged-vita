#ifndef VGL_SHADER_CACHE_IO_H
#define VGL_SHADER_CACHE_IO_H

/* Called by the GL-owning thread or async cache worker after successful compilation (under vgl_compiler_lock). */
static GLboolean vgl_cache_compiled_shader(shader *s, GLboolean save_bindings, const char *filename) {
	static char last_dir[256];
	char parent[256], temporary[260], backup[260];
	if (!filename || !s->prog || s->size < sizeof(uint32_t))
		return GL_FALSE;
	size_t length = strlen(filename);
	const char *slash = strrchr(filename, '/');
	if (length >= sizeof(parent) || !slash || slash == filename || !slash[1])
		return GL_FALSE;
	memcpy(parent, filename, slash - filename);
	parent[slash - filename] = 0;
	int n = snprintf(temporary, sizeof(temporary), "%s.tmp", filename);
	int nb = snprintf(backup, sizeof(backup), "%s.bak", filename);
	if (n < 0 || (size_t)n >= sizeof(temporary) || nb < 0 || (size_t)nb >= sizeof(backup))
		return GL_FALSE;

	/* Parents exist from initialization; only the bucket is created on a miss. */
	if (strcmp(last_dir, parent) != 0) {
		int mk = sceIoMkdir(parent, 0777);
		if (mk >= 0 || mk == (int)0x80010011) /* SCE_ERROR_ERRNO_EEXIST */
			strcpy(last_dir, parent);
	}
	SceUID f = sceIoOpen(temporary, SCE_O_CREAT | SCE_O_WRONLY | SCE_O_TRUNC, 0777);
	if (f < 0) {
		/* Directory may have been removed externally; invalidate cache and retry once. */
		last_dir[0] = 0;
		int mk = sceIoMkdir(parent, 0777);
		if (mk >= 0 || mk == (int)0x80010011)
			strcpy(last_dir, parent);
		f = sceIoOpen(temporary, SCE_O_CREAT | SCE_O_WRONLY | SCE_O_TRUNC, 0777);
		if (f < 0)
			return GL_FALSE;
	}
	size_t size = 0;
	void *data = serialize_shader(NULL, &size, s, save_bindings);
	GLboolean complete = data && size >= sizeof(uint32_t) + s->size;
	for (size_t written = 0; complete && written < size;) {
		int count = sceIoWrite(f, (uint8_t *)data + written, size - written);
		if (count <= 0 || (size_t)count > size - written)
			complete = GL_FALSE;
		else
			written += count;
	}
	if (complete)
		(void)sceIoSyncByFd(f, 0);
	if (sceIoClose(f) < 0)
		complete = GL_FALSE;
	vgl_free(data);
	/* Keep a .bak copy across replacement so a crash or failed rename never loses both. */
	if (complete) {
		GLboolean backed_up = GL_FALSE;
		SceUID existing = sceIoOpen(filename, SCE_O_RDONLY, 0777);
		if (existing >= 0) {
			sceIoClose(existing);
			sceIoRemove(backup);
			if (sceIoRename(filename, backup) >= 0)
				backed_up = GL_TRUE;
			else
				sceIoRemove(filename);
		}
		if (sceIoRename(temporary, filename) < 0) {
			complete = GL_FALSE;
			if (backed_up)
				sceIoRename(backup, filename);
		} else if (backed_up) {
			sceIoRemove(backup);
		}
	}
	if (!complete)
		sceIoRemove(temporary);
	return complete;
}

#endif
