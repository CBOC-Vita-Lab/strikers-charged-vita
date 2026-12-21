// Mode B of test_kubridge_guard.cpp: __real_ku* defined as data arrays holding ARM syscall stubs and unlinked import records.
#include <cstdint>

extern "C" {
alignas(16) extern const uint32_t __real_kuKernelFlushCaches[4] = {0xE300C049u, 0xEF000000u, 0xE12FFF1Eu, 0xE320F000u};
alignas(16) extern const uint32_t __real_kuKernelRegisterExceptionHandler[4] = {0x00010008u, 0x6DB9389Bu, 0xF9025D19u, 0xE320F000u};
alignas(16) extern const uint32_t __real_kuKernelReleaseExceptionHandler[4] = {0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u};
alignas(16) extern const uint32_t __real_kuPowerGetSysClockFrequency[4] = {0xE300C25Cu, 0xEF000000u, 0xE12FFF1Eu, 0xE320F000u};
}

namespace VitaLog {
void Note(const char*) noexcept {}
}
