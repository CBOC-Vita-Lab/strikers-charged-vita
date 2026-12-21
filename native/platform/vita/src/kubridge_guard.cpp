// Link-time guard for weak kubridge imports (kubridge < 0.3.1 / absent boot crash protection).
//
// Strikers links libkubridge_stub_weak.a so stock Vitas without kubridge.skprx still start.
// On a Vita with an OLDER kubridge (< 0.3.1, e.g. 0.3.0), kubridge.skprx is loaded, but exports
// added in 0.3.1 (such as kuPowerGetSysClockFrequency) remain unlinked: the weak stub address is
// non-null, yet calling it jumps into an unpatched import record / address 0 (prefetch abort at
// PC=0x0 during startup or vitaGL's first cache-flush probe).
//
// Every reference to the four kubridge functions used by Strikers and vitaGL is wrapped at link
// time (-Wl,--wrap=ku* in vita.mk). Each wrapper inspects the 3-word ARM kernel-call stub once
// (movw/mov r12, #imm; svc #0; bx lr) and caches the result atomically before ever jumping into
// __real_ku*. Anything else counts as unlinked: kuPowerGetSysClockFrequency answers -1,
// kuKernelRegisterExceptionHandler answers -1, and kuKernelFlushCaches /
// kuKernelReleaseExceptionHandler become safe no-ops.
#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" {
void __real_kuKernelFlushCaches(const void* ptr, unsigned int len) __attribute__((weak));
int __real_kuPowerGetSysClockFrequency(void) __attribute__((weak));
int __real_kuKernelRegisterExceptionHandler(unsigned int type, void* handler, void* old_handler, void* opt) __attribute__((weak));
void __real_kuKernelReleaseExceptionHandler(unsigned int type) __attribute__((weak));
}

namespace VitaLog {
void Note(const char* text) noexcept __attribute__((weak));
}

namespace {

enum Fn { kFlush = 0, kExc = 1, kRelease = 2, kClock = 3, kCount = 4 };
const char* const kNames[kCount] = {
    "kuKernelFlushCaches",
    "kuKernelRegisterExceptionHandler",
    "kuKernelReleaseExceptionHandler",
    "kuPowerGetSysClockFrequency",
};
int g_state[kCount] = {-1, -1, -1, -1};   // -1 = unprobed, 0 = not linked, 1 = linked
int g_logged = 0;

const void* StubOf(int fn) {
    // volatile: addresses are link-time constants, yet we must read the patched stub words at runtime
    const void* volatile stubs[kCount] = {
        reinterpret_cast<const void*>(&__real_kuKernelFlushCaches),
        reinterpret_cast<const void*>(&__real_kuKernelRegisterExceptionHandler),
        reinterpret_cast<const void*>(&__real_kuKernelReleaseExceptionHandler),
        reinterpret_cast<const void*>(&__real_kuPowerGetSysClockFrequency),
    };
    return stubs[fn];
}

bool SyscallStub(const void* fn, uint32_t w[3]) {
    const uintptr_t p = reinterpret_cast<uintptr_t>(fn);
    if (p == 0 || (p & 3u) != 0) return false;
    const volatile uint32_t* code = reinterpret_cast<const volatile uint32_t*>(p);
    w[0] = code[0];
    w[1] = code[1];
    w[2] = code[2];
    const bool movw = (w[0] & 0xFFF0F000u) == 0xE300C000u;   // movw r12, #imm16 (AL)
    const bool mov = (w[0] & 0xFFFFF000u) == 0xE3A0C000u;    // mov  r12, #imm   (AL)
    return (movw || mov) && w[1] == 0xEF000000u /* svc #0 */ && w[2] == 0xE12FFF1Eu /* bx lr */;
}

void LogProbe(bool ok, const char* name, const uint32_t w[3]) {
    char msg[160];
    std::snprintf(msg, sizeof(msg), "kubridge: %d %s (import stub %08x %08x %08x)",
                  ok ? 1 : 0, name,
                  static_cast<unsigned>(w[0]), static_cast<unsigned>(w[1]), static_cast<unsigned>(w[2]));
    if (VitaLog::Note) VitaLog::Note(msg);
}

bool Linked(int fn) {
    const int s = __atomic_load_n(&g_state[fn], __ATOMIC_ACQUIRE);
    if (s >= 0) return s != 0;
    uint32_t w[3] = {0, 0, 0};
    bool ok = SyscallStub(StubOf(fn), w);
    const char* off = std::getenv("MSC_KUBRIDGE_OFF");   // test switch: 1 = behave as if kubridge is absent/unlinked
    if (off && *off && std::atoi(off) != 0) ok = false;
    __atomic_store_n(&g_state[fn], ok ? 1 : 0, __ATOMIC_RELEASE);
    if (__atomic_fetch_or(&g_logged, 1 << fn, __ATOMIC_ACQ_REL) & (1 << fn)) return ok;
    LogProbe(ok, kNames[fn], w);
    return ok;
}

}  // namespace

extern "C" int __wrap_kuPowerGetSysClockFrequency(void) {
    // "Usable kubridge >= 0.3.1" requires BOTH the clock probe AND cache flush to be linked
    // (vitaGL and vgx_host_vita flush through kubridge after this probe returns > 0).
    const bool usable = Linked(kClock) && Linked(kFlush);
    if (!usable) return -1;
    return __real_kuPowerGetSysClockFrequency();
}

extern "C" void __wrap_kuKernelFlushCaches(const void* ptr, unsigned int len) {
    if (Linked(kFlush)) __real_kuKernelFlushCaches(ptr, len);
}

extern "C" int __wrap_kuKernelRegisterExceptionHandler(unsigned int type, void* handler, void* old_handler, void* opt) {
    // Pre-probe kRelease at registration time (boot) so FreezeTrap never has to call getenv()/VitaLog::Note during a freeze.
    (void)Linked(kRelease);
    if (!Linked(kExc)) return -1;
    return __real_kuKernelRegisterExceptionHandler(type, handler, old_handler, opt);
}

extern "C" void __wrap_kuKernelReleaseExceptionHandler(unsigned int type) {
    // Lock-free path during freeze/crash: use cached state if already probed; otherwise inspect stub words without getenv/log.
    const int s = __atomic_load_n(&g_state[kRelease], __ATOMIC_ACQUIRE);
    bool ok = false;
    if (s >= 0) {
        ok = s != 0;
    } else {
        uint32_t w[3] = {0, 0, 0};
        ok = SyscallStub(StubOf(kRelease), w);
        __atomic_store_n(&g_state[kRelease], ok ? 1 : 0, __ATOMIC_RELEASE);
    }
    if (ok) __real_kuKernelReleaseExceptionHandler(type);
}
