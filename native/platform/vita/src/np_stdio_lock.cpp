// See np_boot_io.h. One lock around every call that takes or gives back a slot of libc's FILE table, and the bounded start-up retry.
#include "np_boot_io.h"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>
#if defined(__vita__)
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <reent.h>
#include <sys/types.h>
#endif

extern "C" {
FILE* __real_fopen(const char*, const char*);
FILE* __real_freopen(const char*, const char*, FILE*);
FILE* __real_fdopen(int, const char*);
FILE* __real_tmpfile(void);
int __real_fclose(FILE*);
#if defined(__vita__)
FILE* __real___sfp(struct _reent*);
#endif
}

namespace {

std::atomic<unsigned> g_calls{0}, g_waits{0}, g_timeouts{0};

unsigned long long NowUs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<unsigned long long>(ts.tv_sec) * 1000000ull + static_cast<unsigned long long>(ts.tv_nsec) / 1000ull;
}

#if defined(__vita__)
// v2.2 (Galaxy vita_runtime_hardening.cpp): pre-constructor-safe recursive SceKernelLwMutexWork backing both
// the fopen/fclose wrappers and newlib's internal __sfp / __sfp_lock_acquire / __sfp_lock_release (prevents
// priority-inversion spin-waits and covers internal newlib stdio calls like tmpfile/fdopen/asprintf).
alignas(8) SceKernelLwMutexWork g_sfpMutex{};
int g_sfpGate = 0;   // 0 = uninit, 1 = initializing, 2 = ready, 3 = failed
int g_sfpOwner = 0;
int g_sfpDepth = 0;
bool g_sfpKernelLocked = false;  // only the owner accesses g_sfpDepth and g_sfpKernelLocked

bool SfpLockReady() noexcept {
    const int s = __atomic_load_n(&g_sfpGate, __ATOMIC_ACQUIRE);
    if (__builtin_expect(s == 2, 1)) return true;
    if (s == 3) return false;
    int zero = 0;
    if (s == 0 && __atomic_compare_exchange_n(&g_sfpGate, &zero, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        // SCE_KERNEL_ATTR_THREAD_PRIO (0x2000): wake highest-priority waiter first to avoid FIFO priority inversion.
        int rc = sceKernelCreateLwMutex(&g_sfpMutex, "np_sfp", SCE_KERNEL_ATTR_THREAD_PRIO, 0, nullptr);
        if (rc < 0) rc = sceKernelCreateLwMutex(&g_sfpMutex, "np_sfp", 0, 0, nullptr);
        __atomic_store_n(&g_sfpGate, rc >= 0 ? 2 : 3, __ATOMIC_RELEASE);
        return rc >= 0;
    }
    while (__atomic_load_n(&g_sfpGate, __ATOMIC_ACQUIRE) == 1) sceKernelDelayThread(100);
    return __atomic_load_n(&g_sfpGate, __ATOMIC_ACQUIRE) == 2;
}

// Bounded 3 s wait (matches the host Guard's 3 s budget): a thread that crashed while holding the stdio lock
// must never deadlock crash logging. Returns true when this call acquired or re-entered the lock.
constexpr SceUInt kStdioLockTimeoutUs = 3000000u;

bool StdioLockAcquire() noexcept {
    g_calls.fetch_add(1, std::memory_order_relaxed);
    const int me = sceKernelGetThreadId();
    if (__atomic_load_n(&g_sfpOwner, __ATOMIC_ACQUIRE) == me) {
        ++g_sfpDepth;
        return true;
    }
    bool locked = false;
    const SceUInt64 startUs = sceKernelGetProcessTimeWide();
    if (SfpLockReady()) {
        if (sceKernelTryLockLwMutex(&g_sfpMutex, 1) >= 0) {
            locked = true;
        } else {
            g_waits.fetch_add(1, std::memory_order_relaxed);
            SceUInt timeout = kStdioLockTimeoutUs;
            if (sceKernelLockLwMutex(&g_sfpMutex, 1, &timeout) >= 0) {
                locked = true;
            } else {
                g_timeouts.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
        }
    }
    // Always claim the single atomic owner CAS word (bounded to 3 s) so a failed kernel lock
    // still serializes against active holders without deadlocking if a holder crashed.
    int none = 0;
    bool claimed = __atomic_compare_exchange_n(&g_sfpOwner, &none, me, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
    if (!claimed) {
        if (!locked) g_waits.fetch_add(1, std::memory_order_relaxed);
        while (!claimed) {
            if (sceKernelGetProcessTimeWide() - startUs >= kStdioLockTimeoutUs) {
                if (locked) sceKernelUnlockLwMutex(&g_sfpMutex, 1);
                g_timeouts.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            sceKernelDelayThread(50);
            none = 0;
            claimed = __atomic_compare_exchange_n(&g_sfpOwner, &none, me, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
        }
    }
    g_sfpKernelLocked = locked;
    g_sfpDepth = 1;
    return true;
}

void StdioLockRelease() noexcept {
    if (__atomic_load_n(&g_sfpOwner, __ATOMIC_RELAXED) != sceKernelGetThreadId()) return;
    if (--g_sfpDepth > 0) return;
    const bool locked = g_sfpKernelLocked;
    g_sfpKernelLocked = false;
    __atomic_store_n(&g_sfpOwner, 0, __ATOMIC_RELEASE);
    if (locked) sceKernelUnlockLwMutex(&g_sfpMutex, 1);
}

struct Guard {
    bool held = false;
    Guard() : held(StdioLockAcquire()) {}
    ~Guard() { if (held) StdioLockRelease(); }
};

std::atomic<int> g_fdGuard{-1};
bool FdGuardEnabled() noexcept {
    int v = g_fdGuard.load(std::memory_order_relaxed);
    if (__builtin_expect(v >= 0, 1)) return v != 0;
    const char* e = std::getenv("MSC_FD_GUARD");
    v = (e && e[0] == '0') ? 0 : 1;
    g_fdGuard.store(v, std::memory_order_relaxed);
    return v != 0;
}
#else
std::atomic<int> g_lock{0};

// A spin that sleeps: the critical section is one open (a few ms on the card), so a waiter naps 0.5 ms at a time. After 3 s (a thread that died inside the call) it goes on
// without the lock: a possible slot race is better than a hang.
struct Guard {
    bool held = false;
    Guard() {
        g_calls.fetch_add(1, std::memory_order_relaxed);
        int expect = 0;
        if (g_lock.compare_exchange_strong(expect, 1, std::memory_order_acquire)) { held = true; return; }
        g_waits.fetch_add(1, std::memory_order_relaxed);
        for (unsigned i = 0; i < 6000; ++i) {
            if (i >= 20) usleep(500);
            expect = 0;
            if (g_lock.compare_exchange_weak(expect, 1, std::memory_order_acquire)) { held = true; return; }
        }
        g_timeouts.fetch_add(1, std::memory_order_relaxed);
    }
    ~Guard() { if (held) g_lock.store(0, std::memory_order_release); }
};
#endif

} // namespace

extern "C" {

FILE* __wrap_fopen(const char* path, const char* mode) { Guard g; return __real_fopen(path, mode); }
FILE* __wrap_freopen(const char* path, const char* mode, FILE* stream) { Guard g; return __real_freopen(path, mode, stream); }
FILE* __wrap_fdopen(int fd, const char* mode) { Guard g; return __real_fdopen(fd, mode); }
FILE* __wrap_tmpfile(void) { Guard g; return __real_tmpfile(); }
// fclose gives the slot back (its flags are cleared): under the same lock, so a slot is never claimed while it is being released.
int __wrap_fclose(FILE* stream) { Guard g; return __real_fclose(stream); }

#if defined(__vita__)
void __wrap___sfp_lock_acquire(void) { StdioLockAcquire(); }
void __wrap___sfp_lock_release(void) { StdioLockRelease(); }
FILE* __wrap___sfp(struct _reent* r) { Guard g; return __real___sfp(r); }
// (wave 14, from the Galaxy port's vgx-game/fd_guard.cpp, a start-up crash seen on the console) A seek on a file handle that is not open must fail, not crash.
// The Vita C library's _lseek_r (the call under fseek) asks __vita_fd_grab for the handle's record and reads it without checking for NULL (a data abort at address 4). Wrapped
// (vita.mk: -Wl,--wrap=_lseek_r): a handle with no record answers -1 / EBADF, which fseek reports like any failed seek; every other seek goes on to the library unchanged.
// MSC_FD_GUARD=0 forwards every call (read once).
void* __vita_fd_grab(int fd);
void __vita_fd_drop(void* descriptor);
int __vita_sce_errno_to_errno(int code, int is_net);
off_t __real__lseek_r(struct _reent* reent, int fd, off_t offset, int whence);
off_t __wrap__lseek_r(struct _reent* reent, int fd, off_t offset, int whence) {
    if (!FdGuardEnabled()) return __real__lseek_r(reent, fd, offset, whence);
    void* const descriptor = (fd >= 0) ? __vita_fd_grab(fd) : nullptr;
    if (!descriptor) {
        static std::atomic<int> reported{0};
        if (reported.fetch_add(1, std::memory_order_relaxed) < 3)
            std::fprintf(stderr, "[io] a seek on file handle %d, which is not open, was refused (EBADF)\n", fd);
        if (reent) reent->_errno = EBADF;
        else errno = EBADF;
        return static_cast<off_t>(-1);
    }
    // VitaSDK's linked newlib _lseek_r reads SceUID at offset 0 and 4-byte descriptor type at offset 4.
    // Keep this single grabbed reference across sceIoLseek32 so dropping then re-grabbing fd
    // cannot race with close/reopen on another thread.
    static_assert(sizeof(SceUID) == 4 && sizeof(off_t) == sizeof(long));
    const auto* raw = static_cast<const unsigned char*>(descriptor);
    SceUID uid;
    uint32_t type = 0;
    std::memcpy(&uid, raw, sizeof(uid));
    std::memcpy(&type, raw + 4, sizeof(type));
    const bool file = (type == 0);
    const long result = file ? sceIoLseek32(uid, offset, whence) : -1;
    __vita_fd_drop(descriptor);
    if (result >= 0) return static_cast<off_t>(result);
    const int code = file ? __vita_sce_errno_to_errno(static_cast<int>(result), 0) : ESPIPE;
    if (reent) reent->_errno = code ? code : EBADF;
    else errno = code ? code : EBADF;
    return static_cast<off_t>(-1);
}
#endif

void np_stdio_lock_stats(unsigned* calls, unsigned* waits, unsigned* timeouts) {
    if (calls) *calls = g_calls.load();
    if (waits) *waits = g_waits.load();
    if (timeouts) *timeouts = g_timeouts.load();
}

// ---- the start-up retry -----------------------------------------------------------------------------------------------------------

static unsigned BudgetMs() {
    static const unsigned ms = [] {
        const char* e = std::getenv("MSC_BOOTIO_MS");
        return (e && *e) ? static_cast<unsigned>(std::strtoul(e, nullptr, 10)) : 3000u;
    }();
    return ms;
}

void np_boot_try_begin(NpBootTry* t) {
    t->attempts = 0;
    t->startUs = NowUs();
}

int np_boot_try_again(NpBootTry* t, const char* what, const char* path, int err) {
    ++t->attempts;
    const unsigned long long spentMs = (NowUs() - t->startUs) / 1000ull;
    const bool more = spentMs < BudgetMs();
    std::fprintf(stderr, "[bootio] %s: %s failed (attempt %u, %s, %llu ms)%s\n", what ? what : "file", path ? path : "(no path)", t->attempts,
                 err ? std::strerror(err) : "no error code", spentMs, more ? "; trying again" : "; giving up");
    if (!more) return 0;
    if (NpBootScreenNotice) NpBootScreenNotice();
    usleep(50000);
    return 1;
}

FILE* np_boot_fopen_once(const char* path, const char* mode) {
    static std::atomic<unsigned> injectLeft{[] {
        const char* e = std::getenv("MSC_BOOTIO_INJECT");
        return (e && *e) ? static_cast<unsigned>(std::strtoul(e, nullptr, 10)) : 0u;
    }()};
    unsigned left = injectLeft.load();
    while (left) {
        if (injectLeft.compare_exchange_weak(left, left - 1)) { errno = EIO; return nullptr; }   // an injected failure
    }
    errno = 0;
    FILE* f = std::fopen(path, mode);
    if (f && fileno(f) < 0) {
        // a stream that shares a slot with another (the race this file prevents): its descriptor is -1. Not closed: that would free the other owner's slot too.
        errno = EBADF;
        return nullptr;
    }
    if (!f && errno == 0) errno = EIO;
    return f;
}

FILE* np_boot_fopen(const char* path, const char* mode, const char* what) {
    NpBootTry t;
    np_boot_try_begin(&t);
    for (;;) {
        FILE* f = np_boot_fopen_once(path, mode);
        if (f) return f;
        const int err = errno;
        if (!np_boot_try_again(&t, what, path, err)) { errno = err; return nullptr; }
    }
}

} // extern "C"
