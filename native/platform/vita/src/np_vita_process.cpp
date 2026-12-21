// Process-level parameters of a Vita executable of the native port: heap size, main-thread stack
// and name, the stack size of threads created through pthread without attributes, the title
// identity, and the game's memory arenas.
//
// Differences from the recompiled build's vita_process.cpp (one/vita/src): no guest address space
// to reserve before the C heap exists (the game runs on native pointers: the _init_vita_heap wrap
// and kubridge's fixed mappings are gone), a smaller C heap (the game allocates from its own
// arenas, NpAllocArena), the same three wraps for VitaSDK's runtime (std::mutex before its
// constructor, remove() on directories, thread stacks).
#if defined(__vita__)

#include "np_vita.h"
#include "np_vita_internal.h"

#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/stat.h>
#include <bits/gthr.h>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <malloc.h>
#include <new>
#include <typeinfo>
#include <cxxabi.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {

// newlib's heap is ONE memory block that the C runtime takes before main() and it is committed
// in full: every MiB here is a MiB of the application's budget whether malloc ever hands it out
// or not. What lives in it: libstdc++/newlib, the SDK layer's tables, the renderer's CPU-side
// data (decoded textures in flight, command buffers, shader sources: vitaGL's own pools are
// separate blocks), thread bookkeeping. The game's own allocations are NOT here: they go to the
// Wii-style arenas (NpAllocArena).
#ifndef NP_VITA_HEAP_MIB
#define NP_VITA_HEAP_MIB 96u   // 1.3: was 64: 16 MiB for the larger vertex arenas (vgx_arena.h) and room against fragmentation. Console logs show 75+ MiB of system memory free in play at 64
#endif
unsigned int _newlib_heap_size_user = NP_VITA_HEAP_MIB * 1024u * 1024u;

// Which executable this is, in one word, and the title id its package is built with (lab builds
// report both; vita_lab.cpp). MSCN00001 until the native port replaces the recompiled app
// (MSCH00002): build with -DNP_TITLE_ID='"MSCH00002"'.
#if defined(NP_VITA_TAG)
extern const char kMscVitaVariantTag[] = NP_VITA_TAG;
#else
extern const char kMscVitaVariantTag[] = "np";
#endif
#if defined(NP_TITLE_ID)
extern const char kMscVitaTitleId[] = NP_TITLE_ID;
#else
extern const char kMscVitaTitleId[] = "MSCN00001";
#endif

// The main thread runs the whole game frame (simulation, animation, frame building): the Wii's
// call chains plus the SDK layer underneath. The default main stack is 256 KiB; the game's own
// stack was 64 KiB-class on the Wii, 4 MiB leaves a wide margin for code compiled at -O2 with
// larger frames. vita-elf-create looks these symbols up by name.
// The game objects are linked with --gc-sections (np/Makefile OPT has -ffunction-sections -fdata-sections) and nothing in the
// program refers to these two variables: the linker dropped them and the main thread ran on the default 256 KiB stack (first
// Vita3K run of the full game, 9 Oct 22:33; this SDK's GCC ignores the `retain` attribute). Makefile.vpk therefore links
// with -Wl,-u,sceUserMainThreadStackSize -Wl,-u,sceUserMainThreadName, which makes them link roots.
unsigned int sceUserMainThreadStackSize = 4u * 1024u * 1024u;
extern const char sceUserMainThreadName[] = "np_game";   // extern: a const has internal linkage otherwise

// VitaSDK's pthread layer gives a thread created without attributes a 32 KiB stack and std::thread
// never passes attributes. The link wraps pthread_create (-Wl,--wrap=pthread_create) so that:
//  - attribute-less threads (the SDK layer's std::thread helpers) get 1 MiB and move to the helper role's core;
//  - threads passing explicit attributes with < 128 KiB stack (and no custom stack buffer) get a 128 KiB floor (v2.2, Galaxy hardening).
static constexpr size_t kMinPthreadStackBytes = 128u * 1024u;
int __real_pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*entry)(void*), void* arg) {
    if (attr != nullptr) {
        void* stackAddr = nullptr;
        if (pthread_attr_getstackaddr(attr, &stackAddr) == 0 && stackAddr != nullptr) {
            return __real_pthread_create(thread, attr, entry, arg);
        }
        size_t stackSz = 0u;
        if (pthread_attr_getstacksize(attr, &stackSz) == 0 && stackSz >= kMinPthreadStackBytes) {
            return __real_pthread_create(thread, attr, entry, arg);
        }
        pthread_attr_t localAttr;
        if (pthread_attr_init(&localAttr) != 0) {
            return __real_pthread_create(thread, attr, entry, arg);
        }
        int val = 0;
        if (pthread_attr_getdetachstate(attr, &val) == 0) pthread_attr_setdetachstate(&localAttr, val);
        sched_param sp{};
        if (pthread_attr_getschedparam(attr, &sp) == 0) pthread_attr_setschedparam(&localAttr, &sp);
        pthread_attr_t* mutAttr = const_cast<pthread_attr_t*>(attr);
        if (pthread_attr_getschedpolicy(mutAttr, &val) == 0) pthread_attr_setschedpolicy(&localAttr, val);
        if (pthread_attr_getinheritsched(mutAttr, &val) == 0) pthread_attr_setinheritsched(&localAttr, val);
        if (pthread_attr_getscope(attr, &val) == 0) pthread_attr_setscope(&localAttr, val);
        pthread_attr_setstacksize(&localAttr, kMinPthreadStackBytes);
        const int result = __real_pthread_create(thread, &localAttr, entry, arg);
        pthread_attr_destroy(&localAttr);
        return result;
    }
    const bool wrapped = VitaThreads::WrapHelperThread(&entry, &arg);
    pthread_attr_t sized;
    pthread_attr_init(&sized);
    pthread_attr_setstacksize(&sized, 1024 * 1024);
    const int result = __real_pthread_create(thread, &sized, entry, arg);
    pthread_attr_destroy(&sized);
    if (result != 0 && wrapped) std::free(arg);   // (the trampoline's start record)
    return result;
}

// v2.2: route C++17 aligned and nothrow operator new/delete through nlMemory.cpp (weak fallback for np-smoke.elf).
void* NpMemAlignedNew(size_t size, size_t alignment, int nothrowFlag) __attribute__((weak));
void NpMemAlignedDelete(void* ptr) __attribute__((weak));

// ---------------------------------------------------------------------------
// Three places where VitaSDK's C/C++ runtime is not what portable code expects.
// All found by the first runs in Vita3K (5 Oct); none is specific to the
// emulator. The link redirects the named functions here (-Wl,--wrap=...).
//
// 1. std::mutex and std::condition_variable are not usable before their
//    constructors have run. VitaSDK's <pthread.h> defines
//    _GTHREAD_USE_MUTEX_INIT_FUNC, so std::mutex is not the constant-initialised
//    object the C++ standard describes: its constructor calls
//    pthread_mutex_init, and until then the object is all zero, which
//    pthread-embedded answers with EINVAL from lock/trylock (std::mutex::lock
//    then throws std::system_error) and with a null dereference in unlock.
//    The runtime was written for platforms where a mutex of static storage
//    duration works from the first instruction of the program: its thousands of
//    registration constructors, and this layer's early boot (init_priority 101,
//    vita_main.cpp), lock mutexes that belong to translation units initialised
//    later. So an all-zero mutex or condition variable is given the value of the
//    static initialiser here, which pthread-embedded turns into a real object on
//    first use. When the owner's constructor runs later it replaces that object
//    with a fresh one; the first is leaked (once per such mutex; never while
//    locked, because static initialisation is single-threaded and no lock is
//    held across another translation unit's constructors).
namespace {
inline void AdoptMutex(pthread_mutex_t* mutex) {
    if (mutex && *mutex == nullptr) __sync_bool_compare_and_swap(mutex, static_cast<pthread_mutex_t>(nullptr), PTHREAD_MUTEX_INITIALIZER);
}
inline void AdoptCond(pthread_cond_t* cond) {
    if (cond && *cond == nullptr) __sync_bool_compare_and_swap(cond, static_cast<pthread_cond_t>(nullptr), PTHREAD_COND_INITIALIZER);
}
// v2.2: race-free no-waiter coalescing for pthread_cond_signal / pthread_cond_broadcast.
// Every caller of pthread_cond_wait / pthread_cond_timedwait (including libstdc++ and libpthread
// rwlocks) goes through our --wrap wrappers, incrementing the bucket BEFORE releasing the mutex
// inside __real_pthread_cond_*wait and decrementing AFTER re-acquiring it. Hash collisions only
// over-count (conservative fallback to __real_pthread_cond_signal/broadcast), never skip a waiter.
constexpr size_t kCondBucketCount = 256;
std::atomic<uint32_t> g_condWaiters[kCondBucketCount]{};
inline std::atomic<uint32_t>& CondWaiters(const pthread_cond_t* cond) {
    uintptr_t h = reinterpret_cast<uintptr_t>(cond);
    h ^= h >> 12;
    h *= 0x9E3779B1u;
    return g_condWaiters[(h >> 24) & (kCondBucketCount - 1u)];
}
} // namespace
int __real_pthread_mutex_lock(pthread_mutex_t*);
int __wrap_pthread_mutex_lock(pthread_mutex_t* mutex) {
    AdoptMutex(mutex);
    return __real_pthread_mutex_lock(mutex);
}
int __real_pthread_mutex_trylock(pthread_mutex_t*);
int __wrap_pthread_mutex_trylock(pthread_mutex_t* mutex) {
    AdoptMutex(mutex);
    return __real_pthread_mutex_trylock(mutex);
}
int __real_pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
int __wrap_pthread_cond_wait(pthread_cond_t* cond, pthread_mutex_t* mutex) {
    if (!cond || !mutex) return __real_pthread_cond_wait(cond, mutex);
    AdoptCond(cond);
    AdoptMutex(mutex);
    auto& waiters = CondWaiters(cond);
    waiters.fetch_add(1u, std::memory_order_seq_cst);
    const int rc = __real_pthread_cond_wait(cond, mutex);
    waiters.fetch_sub(1u, std::memory_order_acq_rel);
    return rc;
}
int __real_pthread_cond_timedwait(pthread_cond_t*, pthread_mutex_t*, const struct timespec*);
int __wrap_pthread_cond_timedwait(pthread_cond_t* cond, pthread_mutex_t* mutex, const struct timespec* until) {
    if (!cond || !mutex) return __real_pthread_cond_timedwait(cond, mutex, until);
    AdoptCond(cond);
    AdoptMutex(mutex);
    auto& waiters = CondWaiters(cond);
    waiters.fetch_add(1u, std::memory_order_seq_cst);
    const int rc = __real_pthread_cond_timedwait(cond, mutex, until);
    waiters.fetch_sub(1u, std::memory_order_acq_rel);
    return rc;
}
int __real_pthread_cond_signal(pthread_cond_t*);
int __wrap_pthread_cond_signal(pthread_cond_t* cond) {
    if (!cond) return EINVAL;
    AdoptCond(cond);
    if (CondWaiters(cond).load(std::memory_order_seq_cst) == 0u) return 0;
    return __real_pthread_cond_signal(cond);
}
int __real_pthread_cond_broadcast(pthread_cond_t*);
int __wrap_pthread_cond_broadcast(pthread_cond_t* cond) {
    if (!cond) return EINVAL;
    AdoptCond(cond);
    if (CondWaiters(cond).load(std::memory_order_seq_cst) == 0u) return 0;
    return __real_pthread_cond_broadcast(cond);
}

// 1b. (23 Oct, from the Galaxy port) VitaSDK's pthread library waits for a semaphore "cancellably" by POLLING: every 500 us it
//    wakes to look at the thread's cancel flag (pte_osSemaphoreCancellablePend), and every pthread_cond_wait /
//    std::condition_variable wait goes through it (the renderer's frame hand-over, the audio and loader threads). Nothing in this
//    program cancels threads (no pthread_cancel), so the wait is a plain blocking one: no wake-ups for nothing on the busy cores,
//    and a signalled waiter runs at once instead of at the next 500 us tick. Results are pte_osResult values: 0 OK, 2 failure,
//    3 timeout; the timeout is in milliseconds.
extern "C" int __wrap_pte_osSemaphoreCancellablePend(SceUID semaphore, unsigned int* timeoutMs) {
    int result;
    if (timeoutMs) {
        SceUInt us = *timeoutMs > 4000000u ? 4000000000u : *timeoutMs * 1000u;
        result = sceKernelWaitSema(semaphore, 1, &us);
    } else {
        result = sceKernelWaitSema(semaphore, 1, nullptr);
    }
    if (result >= 0) return 0;
    return result == static_cast<int>(0x80028005) ? 3 : 2;   // SCE_KERNEL_ERROR_WAIT_TIMEOUT
}

// 1c. (1.2) The reason of an abort survives a quiet build. abort() and a failed assert() (newlib's __assert_func) say who called them in the
//    player's basic log (np/fatal.h, ux0:data/mscharged/log.txt) and then do what they did before. std::terminate (an exception nobody
//    caught: a failed std::thread, bad_alloc) names the exception first (InstallFatalHooks below).
extern "C" void NpFatalNote(const char* kind, const void* caller, const char* detail) __attribute__((weak));   // compat/np_fatal.cpp (the smoke package has none)
void __real_abort(void) __attribute__((noreturn));
void __wrap_abort(void) {
    if (NpFatalNote) NpFatalNote("abort", __builtin_return_address(0), nullptr);
    __real_abort();
}
void __real___assert_func(const char*, int, const char*, const char*) __attribute__((noreturn));
void __wrap___assert_func(const char* file, int line, const char* func, const char* expr) {
    char text[300];
    std::snprintf(text, sizeof(text), "%s:%d %s: %s", file ? file : "?", line, func ? func : "?", expr ? expr : "?");
    if (NpFatalNote) NpFatalNote("assert", __builtin_return_address(0), text);
    __real___assert_func(file, line, func, expr);
}

// 2. remove() does not remove directories. POSIX: remove(path) is unlink for a
//    file and rmdir for a directory. VitaSDK's newlib only calls sceIoRemove,
//    which fails on a directory, so std::filesystem::remove(directory) fails,
//    and std::filesystem::remove_all cannot work at all: on this target
//    libstdc++ has neither unlinkat nor a file type from readdir, so it removes
//    every entry with remove() and only treats the entry as a directory when
//    that fails with EPERM or EISDIR. With any other error it reports failure;
//    with ENOENT (which is what Vita3K's sceIoRemove returns for a directory
//    that is not empty) its loop never ends. The runtime uses remove_all at
//    start-up (pruning Logs/ folders older than four days) and remove on
//    directories in the NAND layer.
//    Here: an empty directory is removed; one that is not empty fails with
//    EISDIR, which is the answer libstdc++ recurses on.
int __real_remove(const char*);
int __wrap_remove(const char* path) {
    if (__real_remove(path) == 0) return 0;
    const int error = errno;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        errno = error;
        return -1;
    }
    if (rmdir(path) == 0) return 0;
    errno = EISDIR;
    return -1;
}

} // extern "C"

// ---- arenas ---------------------------------------------------------------------------------
// A USER_RW block of its own: counted in the memory report, outside the C heap, 4 KiB aligned
// (the system's granularity); a larger alignment is served by over-allocating. The block is not
// zeroed by the system: the game's allocator writes its own fill.
extern "C" void* NpAllocArena(size_t bytes, size_t alignment, const char* name) {
    if (alignment < 4096) alignment = 4096;
    const size_t request = (bytes + alignment - 1) & ~(alignment - 1);
    const SceUID uid = sceKernelAllocMemBlock(name ? name : "np_arena", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, static_cast<SceSize>(request), nullptr);
    if (uid < 0) {
        std::fprintf(stderr, "[vita] arena \"%s\" (%u KiB): sceKernelAllocMemBlock failed 0x%08X\n", name ? name : "?",
                     static_cast<unsigned>(bytes / 1024u), static_cast<unsigned>(uid));
        return nullptr;
    }
    void* base = nullptr;
    if (sceKernelGetMemBlockBase(uid, &base) < 0 || !base) {
        sceKernelFreeMemBlock(uid);
        return nullptr;
    }
    std::fprintf(stderr, "[vita] arena \"%s\": %u KiB at %p\n", name ? name : "?", static_cast<unsigned>(request / 1024u), base);
    if (VitaMem::RegisterArena) VitaMem::RegisterArena(name, base, request);
    return base;
}

// nxboot25 R2-9 (renderer vgx_cmd.h NoInitAlloc, MSC_VGX_VTX_BLOCK=1, default off): the frame buffers' vertex arenas (2 x 16 MiB) as memory blocks of their own, outside the 96 MiB C heap.
// NpHostBlockNew returns a 4 KiB aligned USER_RW block (null when the system refuses: the caller takes the heap); NpHostBlockFree frees it and says true, or says false for a pointer that is not one
// of these blocks (a heap pointer). A USER_RW block is a CACHED address at 0x88400000 and above on this system (the MEM1/MEM2 arenas, 6122.log:58-60), so wrcopy's DMA rule (both addresses below 0x81000000)
// is NOT met by it: only the C heap's pressure changes, not the copy path.
namespace {
struct VtxBlock { SceUID uid; void* base; };
VtxBlock g_vtxBlock[8];
volatile int g_vtxBlockLock = 0;
void VtxBlockLock() { while (__sync_lock_test_and_set(&g_vtxBlockLock, 1)) sceKernelDelayThread(50); }
void VtxBlockUnlock() { __sync_lock_release(&g_vtxBlockLock); }
}
extern "C" void* NpHostBlockNew(size_t bytes) {
    const size_t request = (bytes + 4095u) & ~static_cast<size_t>(4095u);
    const SceUID uid = sceKernelAllocMemBlock("vgx_vtx", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, static_cast<SceSize>(request), nullptr);
    if (uid < 0) {
        std::fprintf(stderr, "[mem] vertex arena block of %u KiB refused (0x%08X): the C heap is used\n", static_cast<unsigned>(request / 1024u), static_cast<unsigned>(uid));
        return nullptr;
    }
    void* base = nullptr;
    if (sceKernelGetMemBlockBase(uid, &base) < 0 || !base) { sceKernelFreeMemBlock(uid); return nullptr; }
    bool kept = false;
    VtxBlockLock();
    for (VtxBlock& b : g_vtxBlock) if (!b.base) { b.uid = uid; b.base = base; kept = true; break; }
    VtxBlockUnlock();
    if (!kept) { sceKernelFreeMemBlock(uid); return nullptr; }
    std::fprintf(stderr, "[mem] vertex arena block: %u KiB at %p, outside the C heap (MSC_VGX_VTX_BLOCK=1); wrcopy DMA needs addresses below 0x81000000: %s\n", static_cast<unsigned>(request / 1024u), base,
                 reinterpret_cast<uintptr_t>(base) < 0x81000000u ? "this one qualifies" : "this one does not");
    return base;
}
extern "C" int NpHostBlockFree(void* p) {
    SceUID uid = -1;
    VtxBlockLock();
    for (VtxBlock& b : g_vtxBlock) if (b.base && b.base == p) { uid = b.uid; b.base = nullptr; b.uid = 0; break; }
    VtxBlockUnlock();
    if (uid < 0) return 0;
    sceKernelFreeMemBlock(uid);
    return 1;
}

// ---- fatal hooks and the threading runtime (1.2) -----------------------------------------------------------------------------------
namespace {
[[noreturn]] void OnTerminate() {
    char text[260] = "no exception is active";
    if (const std::type_info* type = abi::__cxa_current_exception_type()) {
        const char* name = type->name();
        try {
            throw;
        } catch (const std::exception& e) {
            std::snprintf(text, sizeof(text), "%s: %s", name, e.what());
        } catch (...) {
            std::snprintf(text, sizeof(text), "%s", name);
        }
    }
    if (NpFatalNote) NpFatalNote("std::terminate", __builtin_return_address(0), text);
    std::abort();
}
} // namespace

namespace VitaPlatform {
// Called once, early in main(). libstdc++ locks std::mutex, starts std::thread and guards function-local statics only while
// __gthread_active_p() says the program is multithreaded; on this target that is "the weak reference to pthread_cancel resolved"
// (VitaSDK's pthread-embedded; the GameCube Strikers port found the same: a link that does not pull pthread_cancel runs every std::mutex
// as a no-op). Makefile.vpk forces the symbol with -Wl,-u,pthread_cancel; this says so in the basic log if it ever goes wrong.
void InstallFatalHooks() {
    std::set_terminate(OnTerminate);
    if (!__gthread_active_p())
        VitaLog::Event("libstdc++ treats this program as single-threaded (pthread_cancel is not linked): std::mutex does not lock and std::thread throws");
}
} // namespace VitaPlatform

// v2.2: C++17 aligned and nothrow operator new/delete overloads so over-aligned allocations (alignas(32/64))
// and nothrow allocations share nlMemory.cpp's game-heap/host-heap routing and OOM diagnostics cleanly.
namespace {
inline void* AllocAlignedFallback(size_t size, size_t alignment) noexcept {
    if (alignment <= 8u) return std::malloc(size ? size : 1u);
    return memalign(alignment, size ? size : 1u);
}
} // namespace

void* operator new(size_t size, const std::nothrow_t&) noexcept {
    if (NpMemAlignedNew) return NpMemAlignedNew(size, 8u, 1);
    return std::malloc(size ? size : 1u);
}
void* operator new[](size_t size, const std::nothrow_t&) noexcept {
    if (NpMemAlignedNew) return NpMemAlignedNew(size, 8u, 1);
    return std::malloc(size ? size : 1u);
}
void* operator new(size_t size, std::align_val_t al) {
    if (NpMemAlignedNew) return NpMemAlignedNew(size, static_cast<size_t>(al), 0);
    return AllocAlignedFallback(size, static_cast<size_t>(al));
}
void* operator new[](size_t size, std::align_val_t al) {
    if (NpMemAlignedNew) return NpMemAlignedNew(size, static_cast<size_t>(al), 0);
    return AllocAlignedFallback(size, static_cast<size_t>(al));
}
void* operator new(size_t size, std::align_val_t al, const std::nothrow_t&) noexcept {
    if (NpMemAlignedNew) return NpMemAlignedNew(size, static_cast<size_t>(al), 1);
    return AllocAlignedFallback(size, static_cast<size_t>(al));
}
void* operator new[](size_t size, std::align_val_t al, const std::nothrow_t&) noexcept {
    if (NpMemAlignedNew) return NpMemAlignedNew(size, static_cast<size_t>(al), 1);
    return AllocAlignedFallback(size, static_cast<size_t>(al));
}
void operator delete(void* ptr, const std::nothrow_t&) noexcept {
    if (NpMemAlignedDelete) NpMemAlignedDelete(ptr);
    else std::free(ptr);
}
void operator delete[](void* ptr, const std::nothrow_t&) noexcept {
    if (NpMemAlignedDelete) NpMemAlignedDelete(ptr);
    else std::free(ptr);
}
void operator delete(void* ptr, std::align_val_t) noexcept {
    if (NpMemAlignedDelete) NpMemAlignedDelete(ptr);
    else std::free(ptr);
}
void operator delete[](void* ptr, std::align_val_t) noexcept {
    if (NpMemAlignedDelete) NpMemAlignedDelete(ptr);
    else std::free(ptr);
}
void operator delete(void* ptr, size_t, std::align_val_t) noexcept {
    if (NpMemAlignedDelete) NpMemAlignedDelete(ptr);
    else std::free(ptr);
}
void operator delete[](void* ptr, size_t, std::align_val_t) noexcept {
    if (NpMemAlignedDelete) NpMemAlignedDelete(ptr);
    else std::free(ptr);
}
void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
    if (NpMemAlignedDelete) NpMemAlignedDelete(ptr);
    else std::free(ptr);
}
void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
    if (NpMemAlignedDelete) NpMemAlignedDelete(ptr);
    else std::free(ptr);
}

#endif // __vita__
