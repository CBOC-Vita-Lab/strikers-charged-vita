// Host unit test for native/platform/vita/src/kubridge_guard.cpp (link-time guard for all four kubridge imports).
// Includes the production source directly so the real ARM syscall-stub decoder, atomic cache, and four wrappers run here.
//   mode A (default)        : __real_ku* are counting functions; tests every combination of the 4 linked states + concurrency.
//   mode B (-DSTUBS_AS_DATA): __real_ku* are data arrays holding real ARM syscall-stub words and unlinked import-record words.
#include "../src/kubridge_guard.cpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

static int g_checks = 0, g_fail = 0;
#define CHECK(cond)                                                                        \
    do {                                                                                   \
        ++g_checks;                                                                        \
        if (!(cond)) {                                                                     \
            ++g_fail;                                                                      \
            std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                                  \
    } while (0)

#ifdef STUBS_AS_DATA
// __real_ku* and VitaLog::Note are defined in kubridge_guard_stubs_data.cpp
#else
static int g_calls[4];
static int g_clockResult = 333;
static int g_excResult = 0;
extern "C" void __real_kuKernelFlushCaches(const void*, unsigned int) { ++g_calls[0]; }
extern "C" int __real_kuKernelRegisterExceptionHandler(unsigned int, void*, void*, void*) { ++g_calls[1]; return g_excResult; }
extern "C" void __real_kuKernelReleaseExceptionHandler(unsigned int) { ++g_calls[2]; }
extern "C" int __real_kuPowerGetSysClockFrequency(void) { ++g_calls[3]; return g_clockResult; }
namespace VitaLog { void Note(const char*) noexcept {} }
#endif

static bool Decode(const uint32_t (&w)[3]) {
    alignas(16) static uint32_t buf[4];
    std::memcpy(buf, w, sizeof(w));
    uint32_t seen[3] = {0, 0, 0};
    const bool r = SyscallStub(buf, seen);
    CHECK(seen[0] == w[0] && seen[1] == w[1] && seen[2] == w[2]);
    return r;
}

static void ResetState() {
    for (int& s : g_state) s = -1;
    g_logged = 0;
}

int main() {
    // ---- decoder: valid linked ARM syscall stubs
    CHECK(Decode({0xE300C049u, 0xEF000000u, 0xE12FFF1Eu}));   // movw r12,#0x49 / svc #0 / bx lr
    CHECK(Decode({0xE300C25Cu, 0xEF000000u, 0xE12FFF1Eu}));   // movw r12,#0x25c / svc #0 / bx lr
    CHECK(Decode({0xE301C234u, 0xEF000000u, 0xE12FFF1Eu}));   // movw with non-zero imm4
    CHECK(Decode({0xE30FCFFFu, 0xEF000000u, 0xE12FFF1Eu}));   // max 16-bit imm
    CHECK(Decode({0xE3A0C0FFu, 0xEF000000u, 0xE12FFF1Eu}));   // mov r12,#imm form

    // ---- decoder: unlinked or foreign stubs must be rejected
    CHECK(!Decode({0x00000000u, 0x00000000u, 0x00000000u}));  // zero page -> PC=0 crash on kubridge < 0.3.1
    CHECK(!Decode({0x00010008u, 0x6DB9389Bu, 0x13371337u}));  // unpatched linker import record
    CHECK(!Decode({0xE3E00000u, 0xE12FFF1Eu, 0xE320F000u}));  // mvn r0,#0 / bx lr
    CHECK(!Decode({0xE3A00000u, 0xE12FFF1Eu, 0xE320F000u}));  // mov r0,#0 / bx lr
    CHECK(!Decode({0xE300B049u, 0xEF000000u, 0xE12FFF1Eu}));  // movw r11 (not r12)
    CHECK(!Decode({0xE340C000u, 0xEF000000u, 0xE12FFF1Eu}));  // movt r12
    CHECK(!Decode({0xE300C049u, 0xEF000001u, 0xE12FFF1Eu}));  // svc #1
    CHECK(!Decode({0xE300C049u, 0xEF000000u, 0xE12FFF1Cu}));  // bx r12
    CHECK(!Decode({0xE300C049u, 0xE12FFF1Eu, 0xEF000000u}));  // wrong order
    CHECK(!Decode({0x0300C049u, 0xEF000000u, 0xE12FFF1Eu}));  // conditional movweq
    CHECK(!Decode({0xE300C049u, 0x0F000000u, 0xE12FFF1Eu}));  // conditional svceq
    {
        uint32_t seen[3];
        CHECK(!SyscallStub(nullptr, seen));
        CHECK(!SyscallStub(reinterpret_cast<const void*>(uintptr_t(3)), seen));
        alignas(16) static uint32_t buf[4] = {0xE300C049u, 0xEF000000u, 0xE12FFF1Eu, 0};
        CHECK(SyscallStub(buf, seen));                                          // 4-byte aligned ARM stub accepted
        CHECK(!SyscallStub(reinterpret_cast<const char*>(buf) + 1, seen));      // Thumb bit / odd address rejected
        CHECK(!SyscallStub(reinterpret_cast<const char*>(buf) + 2, seen));      // 2-byte misaligned address rejected
        CHECK(!SyscallStub(reinterpret_cast<const char*>(buf) + 3, seen));      // 3-byte misaligned address rejected
    }

#ifdef STUBS_AS_DATA
    // ---- Linked() against data stubs: Flush linked, Exc UNLINKED, Release UNLINKED, Clock linked
    ResetState();
    unsetenv("MSC_KUBRIDGE_OFF");
    CHECK(Linked(kFlush));
    CHECK(!Linked(kExc));
    CHECK(!Linked(kRelease));
    CHECK(Linked(kClock));
    CHECK(g_state[kFlush] == 1 && g_state[kExc] == 0 && g_state[kRelease] == 0 && g_state[kClock] == 1);
    CHECK(g_logged == 0xF);
    // Unlinked wrappers must return -1 / no-op without ever jumping into data stubs
    CHECK(__wrap_kuKernelRegisterExceptionHandler(0, nullptr, nullptr, nullptr) == -1);
    __wrap_kuKernelReleaseExceptionHandler(0);

    // Test switch MSC_KUBRIDGE_OFF=1 disables all four
    ResetState();
    setenv("MSC_KUBRIDGE_OFF", "1", 1);
    CHECK(!Linked(kFlush) && !Linked(kExc) && !Linked(kRelease) && !Linked(kClock));
    CHECK(__wrap_kuPowerGetSysClockFrequency() == -1);
    __wrap_kuKernelFlushCaches(nullptr, 0);
    ResetState();
    setenv("MSC_KUBRIDGE_OFF", "0", 1);
    CHECK(Linked(kFlush) && Linked(kClock) && !Linked(kExc) && !Linked(kRelease));
    ResetState();
    setenv("MSC_KUBRIDGE_OFF", "", 1);
    CHECK(Linked(kFlush) && Linked(kClock));
#else
    // ---- All 16 combinations of the four linked states
    for (int mask = 0; mask < 16; ++mask) {
        const bool flush = (mask & 1) != 0;
        const bool exc = (mask & 2) != 0;
        const bool rel = (mask & 4) != 0;
        const bool clock = (mask & 8) != 0;
        ResetState();
        g_state[kFlush] = flush ? 1 : 0;
        g_state[kExc] = exc ? 1 : 0;
        g_state[kRelease] = rel ? 1 : 0;
        g_state[kClock] = clock ? 1 : 0;
        std::memset(g_calls, 0, sizeof(g_calls));
        g_clockResult = 333;
        g_excResult = 0;

        // Clock probe requires BOTH clock AND flush linked
        const int clk = __wrap_kuPowerGetSysClockFrequency();
        if (clock && flush) {
            CHECK(clk == 333);
            CHECK(g_calls[3] == 1);
        } else {
            CHECK(clk == -1);
            CHECK(g_calls[3] == 0);
        }

        __wrap_kuKernelFlushCaches(nullptr, 0);
        CHECK(g_calls[0] == (flush ? 1 : 0));

        const int ex = __wrap_kuKernelRegisterExceptionHandler(1, nullptr, nullptr, nullptr);
        if (exc) {
            CHECK(ex == 0);
            CHECK(g_calls[1] == 1);
            g_excResult = static_cast<int>(0x80010016u);
            CHECK(__wrap_kuKernelRegisterExceptionHandler(1, nullptr, nullptr, nullptr) < 0);
        } else {
            CHECK(ex == -1);
            CHECK(g_calls[1] == 0);
        }

        __wrap_kuKernelReleaseExceptionHandler(1);
        CHECK(g_calls[2] == (rel ? 1 : 0));

        if (clock && flush) {
            g_clockResult = 0;
            CHECK(__wrap_kuPowerGetSysClockFrequency() == 0);
            g_clockResult = -1;
            CHECK(__wrap_kuPowerGetSysClockFrequency() == -1);
        }
    }

    // ---- Unprobed host functions are not ARM syscall stubs -> safely refused
    ResetState();
    unsetenv("MSC_KUBRIDGE_OFF");
    CHECK(__wrap_kuPowerGetSysClockFrequency() == -1);
    CHECK(g_state[kClock] == 0);

    // ---- Concurrent first probes across 4 threads (main + render threads at boot)
    for (int round = 0; round < 200; ++round) {
        ResetState();
        std::atomic<int> go{0};
        std::atomic<int> bad{0};
        std::thread t[4];
        for (auto& th : t) {
            th = std::thread([&] {
                while (!go.load(std::memory_order_acquire)) {}
                if (__wrap_kuPowerGetSysClockFrequency() != -1) ++bad;
                __wrap_kuKernelFlushCaches(nullptr, 0);
                if (__wrap_kuKernelRegisterExceptionHandler(1, nullptr, nullptr, nullptr) != -1) ++bad;
                __wrap_kuKernelReleaseExceptionHandler(1);
            });
        }
        go.store(1, std::memory_order_release);
        for (auto& th : t) th.join();
        CHECK(bad.load() == 0);
        CHECK(g_state[kFlush] == 0 && g_state[kExc] == 0 && g_state[kRelease] == 0 && g_state[kClock] == 0);
        CHECK(g_logged == 0xF);
    }
#endif
    std::printf("test_kubridge_guard: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
