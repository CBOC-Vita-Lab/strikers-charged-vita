// Runs the real collector and gc_enqueue snippets with a delayed pthread worker.
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_PURGE_FREQ 4
#define FRAME_PURGE_SLOTS 7
#define GC_MAX_PENDING 3
#define GC_JOB_CREDITS GC_MAX_PENDING
#define FRAME_PURGE_LIST_SIZE 1
#define FRAME_PURGE_RENDERTARGETS_LIST_SIZE 1
#define SCE_KERNEL_ERROR_WAIT_TIMEOUT ((int)0x80028005)
#define vgl_memset memset
#define vgl_free free
typedef int SceUID;

static pthread_mutex_t sema_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sema_changed = PTHREAD_COND_INITIALIZER;
static int requests, credits = GC_JOB_CREDITS, release_worker, worker_ready;
static pthread_t worker_thread;
static unsigned worker_job;
static int failed;
static SceUID gc_mutex[2] = {10, 11};
static uint32_t vgl_gc_pause_ms = 16;
static void vgl_gc_note_legacy(void) {}
static uint32_t sceKernelGetProcessTimeLow(void) { return 0; }
static int sceKernelDelayThread(unsigned us) { (void)us; return 0; }
static void sceKernelExitProcess(int status) { fprintf(stderr, "unexpected GC failure %d\n", status); abort(); }
static int sceKernelExitDeleteThread(int status) { return status; }

static int sceKernelWaitSema(SceUID sema, int count, unsigned *timeout) {
	(void)timeout;
	pthread_mutex_lock(&sema_lock);
	if (sema == gc_mutex[0]) {
		if (pthread_equal(pthread_self(), worker_thread)) {
			worker_ready = 1;
			pthread_cond_broadcast(&sema_changed);
			while (!release_worker) pthread_cond_wait(&sema_changed, &sema_lock);
		}
		while (requests < count) pthread_cond_wait(&sema_changed, &sema_lock);
		requests -= count;
		++worker_job;
	} else {
		while (credits < count) pthread_cond_wait(&sema_changed, &sema_lock);
		credits -= count;
	}
	pthread_mutex_unlock(&sema_lock);
	return 0;
}

static int sceKernelSignalSema(SceUID sema, int count) {
	pthread_mutex_lock(&sema_lock);
	if (sema == gc_mutex[0]) requests += count;
	else credits += count;
	pthread_cond_broadcast(&sema_changed);
	pthread_mutex_unlock(&sema_lock);
	return 0;
}

typedef struct { unsigned submitted; } gc_token;
void *frame_purge_list[FRAME_PURGE_SLOTS][FRAME_PURGE_LIST_SIZE];
void *frame_rt_purge_list[FRAME_PURGE_SLOTS][FRAME_PURGE_RENDERTARGETS_LIST_SIZE];
int frame_purge_idx, frame_elem_purge_idx, frame_rt_purge_idx;
static int frame_purge_clean_idx = FRAME_PURGE_SLOTS - FRAME_PURGE_FREQ + 1;
static void vgl_rtp_release(void *ptr) {
	gc_token *token = ptr;
	if (worker_job != token->submitted + FRAME_PURGE_FREQ - 1) __atomic_store_n(&failed, 1, __ATOMIC_RELAXED);
	free(token);
}

#include "counters.inc"
#include "utils/gc_recovery.h"
#include "collector.inc"

static void *worker_main(void *arg) {
	(void)arg;
	garbage_collector(0, NULL);
	return NULL;
}

#define FRAME_COUNT 80
static void *producer_main(void *arg) {
	(void)arg;
	for (unsigned n = 1; n <= FRAME_COUNT; ++n) {
		gc_token *token = malloc(sizeof(*token));
		assert(token);
		token->submitted = n;
		const int slot = frame_purge_idx;
		if (frame_rt_purge_list[slot][0]) __atomic_store_n(&failed, 1, __ATOMIC_RELAXED);
		frame_rt_purge_list[slot][0] = token;
		assert(gc_enqueue(NULL));
	}
	return NULL;
}

int main(void) {
	pthread_create(&worker_thread, NULL, worker_main, NULL);
	pthread_mutex_lock(&sema_lock);
	while (!worker_ready) pthread_cond_wait(&sema_changed, &sema_lock);
	pthread_mutex_unlock(&sema_lock);
	pthread_t producer;
	pthread_create(&producer, NULL, producer_main, NULL);
	pthread_mutex_lock(&sema_lock);
	while (requests < GC_JOB_CREDITS) pthread_cond_wait(&sema_changed, &sema_lock);
	if (frame_purge_idx != GC_JOB_CREDITS) __atomic_store_n(&failed, 1, __ATOMIC_RELAXED);
	for (int i = 0; i < GC_JOB_CREDITS; ++i)
		if (!frame_rt_purge_list[i][0]) __atomic_store_n(&failed, 1, __ATOMIC_RELAXED);
	release_worker = 1;
	pthread_cond_broadcast(&sema_changed);
	pthread_mutex_unlock(&sema_lock);
	pthread_join(producer, NULL);
	// Submit the three empty tail jobs too, so every token must retire.
	const int total = FRAME_COUNT + FRAME_PURGE_FREQ - 1;
	for (int i = FRAME_COUNT; i < total; ++i) assert(gc_enqueue(NULL));
	pthread_mutex_lock(&sema_lock);
	while (requests || worker_job < total || credits != GC_JOB_CREDITS)
		pthread_cond_wait(&sema_changed, &sema_lock);
	pthread_mutex_unlock(&sema_lock);
	pthread_cancel(worker_thread);
	pthread_join(worker_thread, NULL);
	for (int i = 0; i < FRAME_PURGE_SLOTS; ++i) assert(frame_rt_purge_list[i][0] == NULL);
	if (__atomic_load_n(&failed, __ATOMIC_RELAXED) || worker_job != total || frame_purge_idx != total % FRAME_PURGE_SLOTS) {
		fprintf(stderr, "GC ring failed: failed=%d jobs=%u producer=%d\n", __atomic_load_n(&failed, __ATOMIC_RELAXED), worker_job, frame_purge_idx);
		return 1;
	}
	puts("GC ring: delayed worker, three outstanding requests, four-frame retire age, and repeated seven-slot wrap passed");
	return 0;
}
