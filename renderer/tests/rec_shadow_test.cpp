// Unit & integration test for MSC_VGX_REC_SHADOW (BP/XF game-thread shadow filter,
// critical exclusions, lock-free 2048-entry 2-way state-free DL set, NotifyGuestWrite
// invalidation, and mode=2 player verification).
#include "vgx_guestmem.h"
#include "vgx_hle.h"
#include "vgx_rec.h"
#include "vgx_state.h"
#include "vgx_sync.h"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace vgx {
bool LogEnabled() { return false; }
void SubmitToBackend(CmdBuf& b) { backend::Execute(b); }
} // namespace vgx

extern "C" int NpDiagActive(void) { return 0; }
extern "C" uint64_t NpDiagNow(void) { return 0; }
extern "C" void NpDiagEvent(uint32_t, uint32_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {}
extern "C" void vgx_rec_shadow_notify_write(const void* hostPtr, uint32_t size);

static std::atomic<int> g_gsWaitDepth{0};
static std::atomic<int> g_gsWaitMaxDepth{0};
static std::atomic<uint64_t> g_gsWaitCalls{0};
extern "C" void NpGsWaitBegin(void) {
    const int d = g_gsWaitDepth.fetch_add(1, std::memory_order_relaxed) + 1;
    g_gsWaitCalls.fetch_add(1, std::memory_order_relaxed);
    int cur = g_gsWaitMaxDepth.load(std::memory_order_relaxed);
    while (d > cur && !g_gsWaitMaxDepth.compare_exchange_weak(cur, d, std::memory_order_relaxed)) {}
}
extern "C" void NpGsWaitEnd(void) { g_gsWaitDepth.fetch_sub(1, std::memory_order_relaxed); }

namespace {

int g_failures = 0;

void Check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

alignas(4096) uint8_t g_ram[196608];
alignas(4096) uint8_t g_ramBank2[8192];

// Build a pure draw-only GX display list (one triangle, indexed 8-bit pos) of at least 68 bytes (> 64 so R_STREAM_REF is used).
uint32_t BuildPureDl(uint8_t* dst, uint32_t padBytes) {
    uint32_t at = 0;
    dst[at++] = 0x90; // GX_TRIANGLES, fmt 0
    dst[at++] = 0x00;
    dst[at++] = 0x03; // 3 vertices
    dst[at++] = 0;
    dst[at++] = 1;
    dst[at++] = 2;
    while (at < padBytes) dst[at++] = 0x00; // GX_NOP padding
    return at;
}

// Build a stateful GX display list that writes BP register `reg = val` followed by a triangle draw.
uint32_t BuildStatefulDl(uint8_t* dst, uint8_t reg, uint32_t val, uint32_t padBytes) {
    uint32_t at = 0;
    dst[at++] = 0x61; // load BP
    const uint32_t rv = (static_cast<uint32_t>(reg) << 24) | (val & 0x00FFFFFFu);
    dst[at++] = static_cast<uint8_t>(rv >> 24);
    dst[at++] = static_cast<uint8_t>(rv >> 16);
    dst[at++] = static_cast<uint8_t>(rv >> 8);
    dst[at++] = static_cast<uint8_t>(rv);
    dst[at++] = 0x90;
    dst[at++] = 0x00;
    dst[at++] = 0x03;
    dst[at++] = 0;
    dst[at++] = 1;
    dst[at++] = 2;
    while (at < padBytes) dst[at++] = 0x00;
    return at;
}

void SetupPosArray() {
    uint8_t* arr = g_ram + 114688; // page 28 (shared read-only pos array)
    for (int i = 0; i < 3; ++i) {
        const float p[3] = {static_cast<float>(i), static_cast<float>(i + 1), -5.0f};
        std::memcpy(arr + i * 12, p, 12);
    }
    vgx::hle::NotifyGuestWrite(arr, 36);
    vgx::rec::Vcd(9, 2); // POS INDEX8
    vgx::rec::Vat(0, 9, 1, 4, 0); // XYZ F32
    vgx::rec::Array(9, arr, 36, 12, true, true);
}

// Publish lazy-committed state records and play everything pending (excludes the flush NOP from returned count).
uint32_t FlushAndPlay() {
    vgx::rec::Emit0(vgx::rec::R_NOP);
    const uint32_t n = vgx::rec::PlayPending();
    return n > 0 ? n - 1u : 0u;
}

void TestStaticExclusions() {
    using namespace vgx::rec;
    // Verify critical exclusions are NEVER allowed to shadow-drop.
    Check(!RecShadowBpAllowed(0xFE), "0xFE mask must be excluded");
    for (uint32_t r = 0xE0; r <= 0xE7; ++r) Check(!RecShadowBpAllowed(r), "0xE0..0xE7 banked TEV/konst must be excluded");
    Check(!RecShadowBpAllowed(0x45), "0x45 PE done must be excluded");
    Check(!RecShadowBpAllowed(0x47), "0x47 token must be excluded");
    Check(!RecShadowBpAllowed(0x48), "0x48 token must be excluded");
    Check(!RecShadowBpAllowed(0x52), "0x52 EFB copy trigger must be excluded");
    for (uint32_t r = 0x64; r <= 0x67; ++r) Check(!RecShadowBpAllowed(r), "0x64..0x67 TLUT/tex must be excluded");
    for (uint32_t r = 0x80; r <= 0xBB; ++r) Check(!RecShadowBpAllowed(r), "0x80..0xBB tex regs must be excluded");
    // Ordinary pure-store BP regs should be allowed.
    Check(RecShadowBpAllowed(0x00), "0x00 genMode allowed");
    Check(RecShadowBpAllowed(0x40), "0x40 zmode allowed");
    Check(RecShadowBpAllowed(0x41), "0x41 cmode0 allowed");
    Check(RecShadowBpAllowed(0xC0), "0xC0 tev color env allowed");
    Check(RecShadowBpAllowed(0xF3), "0xF3 alpha compare allowed");
}

void TestMode(int mode) {
    using namespace vgx;
    using namespace vgx::rec;

    char buf[8];
    std::snprintf(buf, sizeof buf, "%d", mode);
    setenv("MSC_VGX_REC_SHADOW", buf, 1);

    RecShadowResetVerifyStats();
    g_recShadow.bpTotal = g_recShadow.bpDrop = 0;
    g_recShadow.xfTotal = g_recShadow.xfDrop = 0;
    g_recShadow.dlHits = g_recShadow.dlMisses = 0;

    Reset();
    Check(g_recShadowMode == mode, "g_recShadowMode matches env");
    SetupPosArray();
    FlushAndPlay();

    // 1. Repeated whitelisted BP writes
    const uint64_t dropBeforeBp = g_recShadow.bpDrop;
    BP(0x41, 0x000123u);
    BP(0x41, 0x000123u);
    BPField(0x41, 0, 8, 0x23u); // identical result -> candidate!
    BP(0x41, 0x000456u);        // changed -> emitted
    BP(0x41, 0x000456u);        // identical -> candidate!
    const uint32_t played1 = FlushAndPlay();
    Check(g.bp[0x41] == 0x000456u, "BP 0x41 final value matches");
    if (mode == 0) {
        Check(g_recShadow.bpDrop == dropBeforeBp, "mode=0 never drops BP");
        Check(played1 == 5, "mode=0 plays all 5 BP records");
    } else if (mode == 1) {
        Check(g_recShadow.bpDrop - dropBeforeBp == 3, "mode=1 drops 3 redundant BP writes");
        Check(played1 == 2, "mode=1 plays only 2 unique BP records");
    } else {
        Check(g_recShadow.bpDrop - dropBeforeBp == 3, "mode=2 marks 3 redundant BP candidates");
        Check(played1 == 5, "mode=2 still plays all 5 BP records");
        Check(RecShadowVerifyMismatches() == 0, "mode=2 BP verify 0 mismatches");
    }

    // 2. Banked TEV reg vs konst (0xE0..0xE7) NEVER dropped
    const uint64_t dropBeforeTev = g_recShadow.bpDrop;
    const uint32_t tevRegVal = (0u << 23) | (100u << 12) | 50u;   // tevReg[0] RA: r=50, a=100
    const uint32_t tevKonstVal = (1u << 23) | (200u << 12) | 75u; // tevKonst[0] RA: r=75, a=200
    BP(0xE0, tevRegVal);
    BP(0xE0, tevRegVal);   // even identical write to 0xE0 MUST NOT drop
    BP(0xE0, tevKonstVal); // switch bank to konst
    BP(0xE0, tevRegVal);   // switch bank back to reg
    const uint32_t playedTev = FlushAndPlay();
    Check(g_recShadow.bpDrop == dropBeforeTev, "0xE0..0xE7 never shadow-dropped");
    Check(playedTev == 4, "all 4 0xE0 writes played");
    Check(g.tevReg[0][0] == 50 && g.tevReg[0][3] == 100, "tevReg[0] RA exact");
    Check(g.tevKonst[0][0] == 75 && g.tevKonst[0][3] == 200, "tevKonst[0] RA exact");

    // 3. BP 0xFE mask exclusion
    BP(0x40, 0x112233u);
    FlushAndPlay();
    Check(g.bp[0x40] == 0x112233u, "BP 0x40 initial value");
    BP(0xFE, 0x0000FFu); // mask: only low 8 bits
    BP(0x40, 0x999944u); // masked result must be 0x112244, MUST NOT drop
    const uint32_t playedMask1 = FlushAndPlay();
    Check(playedMask1 == 1, "masked BP write always emitted");
    Check(g.bp[0x40] == 0x112244u, "BP 0x40 masked value applied");
    // Repeat mask with same resulting value: still must NOT drop the masked write itself
    BP(0xFE, 0x0000FFu);
    BP(0x40, 0xAAAA44u);
    const uint32_t playedMask2 = FlushAndPlay();
    Check(playedMask2 == 1, "masked BP write with same final value still emitted");
    Check(g.bp[0x40] == 0x112244u, "BP 0x40 masked value intact");
    // Subsequent unmasked identical write CAN drop in mode 1
    const uint64_t dropBeforePostMask = g_recShadow.bpDrop;
    BP(0x40, 0x112244u);
    FlushAndPlay();
    if (mode != 0) Check(g_recShadow.bpDrop == dropBeforePostMask + 1, "post-mask unmasked repeat detected");

    // 3b. BP 0xFE mask followed by BPField (both fast BPField and slow BPFieldSlow)
    for (int fastPath = 1; fastPath >= 0; --fastPath) {
        const bool savedFast = g_recFast;
        g_recFast = (fastPath != 0);
        BP(0x40, 0x112233u);
        FlushAndPlay();
        Check(g.bp[0x40] == 0x112233u, "BP 0x40 reset before 0xFE+BPField");
        const uint64_t dropBeforeFieldMask = g_recShadow.bpDrop;
        BP(0xFE, 0x0000FFu);           // sets gs.bpMask & g_recShadow.bpMask
        BPField(0x40, 0, 8, 0x33u);    // identical resulting value 0x112233: MUST NOT drop and MUST consume both bpMasks!
        const uint32_t playedFieldMask = FlushAndPlay();
        Check(playedFieldMask == 1, "0xFE + BPField always emitted");
        Check(g_recShadow.bpDrop == dropBeforeFieldMask, "0xFE + BPField never shadow-dropped");
        Check(gs.bpMask == 0x00FFFFFFu, "0xFE + BPField consumed gs.bpMask");
        Check(g_recShadow.bpMask == 0x00FFFFFFu, "0xFE + BPField consumed g_recShadow.bpMask");
        // Next BP write MUST NOT inherit stale mask from 0xFE!
        BP(0x41, 0xABCDEFu);
        FlushAndPlay();
        Check(g.bp[0x41] == 0xABCDEFu, "BP after 0xFE + BPField not corrupted by stale mask");
        // Subsequent identical unmasked BP(0x40) CAN drop again in mode 1/2
        const uint64_t dropAfterFieldMask = g_recShadow.bpDrop;
        BP(0x40, 0x112233u);
        FlushAndPlay();
        if (mode != 0) Check(g_recShadow.bpDrop == dropAfterFieldMask + 1, "unmasked BP after 0xFE+BPField detected");
        // Also test 0xFE followed by BPField on an excluded register (0x80) -> must still consume bpMask!
        BP(0xFE, 0x00000Fu);
        BPField(0x80, 0, 4, 0x5u);
        FlushAndPlay();
        Check(gs.bpMask == 0x00FFFFFFu && g_recShadow.bpMask == 0x00FFFFFFu, "0xFE + BPField(excluded) consumes bpMask");
        g_recFast = savedFast;
    }

    // 4. Other excluded BP regs (0x52, 0x64..0x67, 0x80..0xBB) NEVER dropped
    const uint64_t dropBeforeExcl = g_recShadow.bpDrop;
    BP(0x52, 0x000001u);
    BP(0x52, 0x000001u);
    BP(0x64, 0x000002u);
    BP(0x64, 0x000002u);
    BP(0x80, 0x000003u);
    BP(0x80, 0x000003u);
    BP(0xBB, 0x000004u);
    BP(0xBB, 0x000004u);
    const uint32_t playedExcl = FlushAndPlay();
    Check(g_recShadow.bpDrop == dropBeforeExcl, "0x52/0x64/0x80/0xBB never shadow-dropped");
    Check(playedExcl == 8, "all 8 excluded BP writes emitted");

    // 5. XF whitelist 0x1000..0x1057 (single XFReg + multi-word XF + matIdxA/B)
    const uint64_t dropBeforeXf = g_recShadow.xfDrop;
    XFReg(0x1018, 0x12345678u);
    XFReg(0x1018, 0x12345678u); // repeat -> candidate
    const uint32_t blk[4] = {0x11u, 0x22u, 0x33u, 0x44u};
    XF(0x1040, 4, blk);
    XF(0x1040, 4, blk); // repeat multi-word -> candidate
    const uint32_t mtx[4] = {0x3F800000u, 0u, 0u, 0u};
    XF(0x0000, 4, mtx); // matrix memory (outside 0x1000..0x1057) -> NEVER dropped
    XF(0x0000, 4, mtx);
    const uint32_t playedXf = FlushAndPlay();
    Check(g.xfReg[0x18] == 0x12345678u && g.matIdxA == 0x12345678u, "XF 0x1018 and matIdxA exact");
    Check(g.xfReg[0x40] == 0x11u && g.xfReg[0x43] == 0x44u, "XF 0x1040..0x1043 exact");
    if (mode == 0) {
        Check(g_recShadow.xfDrop == dropBeforeXf, "mode=0 never drops XF");
        Check(playedXf == 6, "mode=0 plays all 6 XF records");
    } else if (mode == 1) {
        Check(g_recShadow.xfDrop - dropBeforeXf == 2, "mode=1 drops 2 redundant XF records");
        Check(playedXf == 4, "mode=1 plays 4 XF records (2 unique + 2 matrix mem)");
    } else {
        Check(g_recShadow.xfDrop - dropBeforeXf == 2, "mode=2 marks 2 redundant XF candidates");
        Check(playedXf == 6, "mode=2 plays all 6 XF records");
        Check(RecShadowVerifyMismatches() == 0, "mode=2 XF verify 0 mismatches");
    }

    // 6. State-free DL set + Stream() + NotifyGuestWrite invalidation!
    // Use a distinct 32 KiB region per mode so dlcache bypass state from an earlier mode never aliases.
    uint8_t* base = g_ram + static_cast<size_t>(mode) * 32768u;
    uint8_t* dl1 = base + 0;      // page +0
    uint8_t* dlMid = base + 8192; // page +2 (unrelated buffer between dl1 and dl2)
    uint8_t* dl2 = base + 16384;  // page +4
    uint8_t* dlSt = base + 24576; // page +6 (stateful DL)
    const uint32_t dl1Len = BuildPureDl(dl1, 96);
    const uint32_t dl2Len = BuildPureDl(dl2, 96);
    const uint32_t dlStLen = BuildStatefulDl(dlSt, 0x41, 0x00BEEFu, 96);
    hle::NotifyGuestWrite(dl1, dl1Len);
    hle::NotifyGuestWrite(dl2, dl2Len);
    hle::NotifyGuestWrite(dlSt, dlStLen);

    // First call to dl1 & dl2: not yet known state-free -> misses, builds in dlcache, calls NoteStateFreeDl!
    BP(0x41, 0x001111u);
    Stream(dl1, dl1Len, false);
    Stream(dl2, dl2Len, false);
    FlushAndPlay();
    Check(g.bp[0x41] == 0x001111u, "BP 0x41 after first pure DLs");

    // Second call to dl1 & dl2: MUST HIT state-free DL set and KEEP shadow gen!
    const uint64_t hitsBefore = g_recShadow.dlHits;
    const uint64_t bpDropBefore = g_recShadow.bpDrop;
    BP(0x41, 0x002222u);
    Stream(dl1, dl1Len, false);
    BP(0x41, 0x002222u); // redundant across state-free dl1!
    Stream(dl2, dl2Len, false);
    BP(0x41, 0x002222u); // redundant across state-free dl2!
    FlushAndPlay();
    if (mode != 0) {
        Check(g_recShadow.dlHits - hitsBefore == 2, "dl1 and dl2 hit state-free DL set");
        Check(g_recShadow.bpDrop - bpDropBefore == 2, "BP shadow survives across state-free DLs");
    }

    // Write to UNRELATED page between dl1 (page 0) and dl2 (page 4) -> must NOT wipe out dl1 or dl2!
    dlMid[0] ^= 0xFF;
    hle::NotifyGuestWrite(dlMid, 64);
    const uint64_t hitsAfterMid = g_recShadow.dlHits;
    Stream(dl1, dl1Len, false);
    Stream(dl2, dl2Len, false);
    FlushAndPlay();
    if (mode != 0) {
        Check(g_recShadow.dlHits - hitsAfterMid == 2, "unrelated write inside [sDlLo,sDlHi] preserves other pages");
    }

    // Now overwrite dl1 IN PLACE with a stateful BP write (0x41 = 0x00CAFE) and notify guest write!
    BuildStatefulDl(dl1, 0x41, 0x00CAFEu, 96);
    hle::NotifyGuestWrite(dl1, dl1Len);

    const uint64_t missesBefore = g_recShadow.dlMisses;
    const uint64_t bpDropBeforeMut = g_recShadow.bpDrop;
    BP(0x41, 0x003333u);
    Stream(dl1, dl1Len, false); // MUST MISS state-free DL set & bump gen!
    BP(0x41, 0x003333u);        // MUST NOT be dropped (dl1 changed 0x41 to 0xCAFE!)
    FlushAndPlay();
    Check(g.bp[0x41] == 0x003333u, "BP 0x41 restored to 0x003333 after invalidated dl1 mutated it");
    if (mode != 0) {
        Check(g_recShadow.dlMisses > missesBefore, "mutated dl1 missed state-free DL set after NotifyGuestWrite");
        Check(g_recShadow.bpDrop == bpDropBeforeMut, "BP after invalidated dl1 was NOT wrongly dropped");
    }

    // Stateful DL (never state-free): Stream() MUST bump gen so subsequent BP write is NOT dropped!
    BP(0x41, 0x004444u);
    Stream(dlSt, dlStLen, false); // sets 0x41 = 0x00BEEF on player
    const uint64_t bpDropBeforeSt = g_recShadow.bpDrop;
    BP(0x41, 0x004444u);          // MUST NOT drop!
    FlushAndPlay();
    Check(g.bp[0x41] == 0x004444u, "BP 0x41 restored after stateful DL");
    if (mode != 0) Check(g_recShadow.bpDrop == bpDropBeforeSt, "BP after stateful DL was NOT dropped");

    // 7. CopyDisp() and Flush() bump gen
    BP(0x41, 0x005555u);
    CopyDisp(false);
    const uint64_t bpDropBeforeCd = g_recShadow.bpDrop;
    BP(0x41, 0x005555u);
    Flush();
    BP(0x41, 0x005555u);
    FlushAndPlay();
    if (mode != 0) Check(g_recShadow.bpDrop == bpDropBeforeCd, "CopyDisp and Flush bump shadow gen");

    if (mode == 0) {
        Check(g_recShadowEnabled.load(std::memory_order_acquire) == 0, "mode=0 keeps g_recShadowEnabled == 0");
        Check(!HasStateFreeDl(dl1, dl1Len), "mode=0 never populates state-free DL set");
        NoteStateFreeDl(dl1, dl1Len, vgx::GuestWriteEpoch());
        Check(!HasStateFreeDl(dl1, dl1Len), "mode=0 NoteStateFreeDl early-returns with zero writes");
    }
    if (mode == 2) {
        Check(RecShadowVerifyChecked() >= 7, "mode=2 verified >= 7 candidates");
        Check(RecShadowVerifyMismatches() == 0, "mode=2 had 0 total mismatches");
    }
    std::printf("rec_shadow mode=%d: bp=%llu/%llu xf=%llu/%llu dlHit=%llu dlMiss=%llu verify=%llu/%llu\n",
                mode, (unsigned long long)g_recShadow.bpDrop, (unsigned long long)g_recShadow.bpTotal,
                (unsigned long long)g_recShadow.xfDrop, (unsigned long long)g_recShadow.xfTotal,
                (unsigned long long)g_recShadow.dlHits, (unsigned long long)g_recShadow.dlMisses,
                (unsigned long long)RecShadowVerifyChecked(), (unsigned long long)RecShadowVerifyMismatches());
}

void TestRaceWindowAndZeroOverhead() {
    using namespace vgx;
    using namespace vgx::rec;

    // 1. Verify mode=0 early-return on both NoteStateFreeDl and vgx_rec_shadow_notify_write (zero table activity).
    setenv("MSC_VGX_REC_SHADOW", "0", 1);
    Reset();
    FlushAndPlay();
    uint8_t* dlRace = g_ram + 131072;      // page 32 (brand-new untouched region)
    uint8_t* dlRace2 = g_ram + 139264;     // page 34
    const uint32_t dlLen = BuildPureDl(dlRace, 96);
    Check(g_recShadowEnabled.load(std::memory_order_acquire) == 0, "zero-overhead check: g_recShadowEnabled == 0");
    NoteStateFreeDl(dlRace, dlLen, GuestWriteEpoch());
    vgx_rec_shadow_notify_write(dlRace, dlLen);
    Check(!HasStateFreeDl(dlRace, dlLen), "zero-overhead check: NoteStateFreeDl did not populate when disabled");

    // 2. Deterministic reproduction of the Carbon #3 race window:
    //    Core 2 captures epBefore while dlRace is pure; BEFORE Core 2 calls NoteStateFreeDl (so before [sDlLo, sDlHi]
    //    or sDlPageEpoch covers dlRace), Core 0 overwrites dlRace with a stateful DL and calls NotifyGuestWrite.
    //    NoteStateFreeDl MUST reject publication via post-fence GuestWritesTouch(epBefore, epNow, &range, 1).
    RecShadowSetMode(1);
    Check(g_recShadowEnabled.load(std::memory_order_acquire) == 1, "RecShadowSetMode(1) sets g_recShadowEnabled");
    BuildPureDl(dlRace, 96);
    hle::NotifyGuestWrite(dlRace, dlLen);
    const uint64_t epBefore = GuestWriteEpoch();

    // Core 0 mutates dlRace to a stateful DL (BP 0x41 = 0x00DEAD) and notifies BEFORE Core 2 publishes!
    BuildStatefulDl(dlRace, 0x41, 0x00DEADu, 96);
    hle::NotifyGuestWrite(dlRace, dlLen);

    // Core 2 now attempts to publish using epBefore captured prior to the overwrite: MUST abort!
    NoteStateFreeDl(dlRace, dlLen, epBefore);
    Check(!HasStateFreeDl(dlRace, dlLen), "race window: NoteStateFreeDl rejected stale publication after mid-flight overwrite");

    // Confirm Stream(dlRace) misses state-free DL set and does NOT drop the following BP(0x41) restore!
    BP(0x41, 0x007777u);
    const uint64_t missesBefore = g_recShadow.dlMisses;
    const uint64_t bpDropBefore = g_recShadow.bpDrop;
    Stream(dlRace, dlLen, false); // stateful DL sets 0x41 = 0x00DEAD on player
    BP(0x41, 0x007777u);          // MUST NOT drop!
    FlushAndPlay();
    Check(g_recShadow.dlMisses > missesBefore, "race window: mutated dlRace missed state-free DL set");
    Check(g_recShadow.bpDrop == bpDropBefore, "race window: BP after mutated dlRace was NOT dropped");
    Check(g.bp[0x41] == 0x007777u, "race window: BP 0x41 restored correctly");

    // 3. Tight two-thread race stress (20,000 rounds):
    //    Each round starts with dlRace2 pure. Core 2 validates & publishes; Core 0 concurrently overwrites
    //    dlRace2 with a stateful DL and calls NotifyGuestWrite. After BOTH finish the round, dlRace2 is
    //    stateful and MUST NEVER remain published in sDlTable!
    constexpr int kRounds = 20000;
    std::atomic<int> roundStart{0};
    std::atomic<int> writerDone{0};
    std::atomic<bool> stop{false};
    uint64_t raceLeaks = 0;

    std::thread core0([&] {
        for (int r = 1; r <= kRounds; ++r) {
            while (roundStart.load(std::memory_order_acquire) < r) {
                if (stop.load(std::memory_order_relaxed)) return;
            }
            if ((r & 3) == 1) std::this_thread::yield();
            BuildStatefulDl(dlRace2, 0x41, 0x00BAD0u, 96);
            hle::NotifyGuestWrite(dlRace2, 96);
            writerDone.store(r, std::memory_order_release);
        }
    });

    for (int r = 1; r <= kRounds; ++r) {
        BuildPureDl(dlRace2, 96);
        hle::NotifyGuestWrite(dlRace2, 96);
        const uint64_t ep = GuestWriteEpoch();
        roundStart.store(r, std::memory_order_release);
        if ((r & 3) == 2) std::this_thread::yield();
        NoteStateFreeDl(dlRace2, 96, ep);
        while (writerDone.load(std::memory_order_acquire) < r) {}
        if (HasStateFreeDl(dlRace2, 96)) ++raceLeaks;
    }
    stop.store(true, std::memory_order_release);
    core0.join();
    Check(raceLeaks == 0, "20,000-round Core 0/Core 2 DL overwrite race: 0 stale publications");
    std::printf("rec_shadow race stress: %d rounds, %llu stale publications\n", kRounds, (unsigned long long)raceLeaks);
}

void TestVitaBinarySemaDekker() {
    // Model of Vita binary kernel semaphore (maxCount = 1) + Dekker g_decodedWaiter protocol matching vgx_rec.cpp.
    struct BinarySemaModel {
        std::mutex mtx;
        std::condition_variable cv;
        int count = 0;
        const int maxCount = 1;
        std::atomic<uint64_t> posts{0};
        std::atomic<uint64_t> waits{0};
        std::atomic<int> maxTokens{0};
        std::atomic<int> waitDepth{0};
        std::atomic<int> maxWaitDepth{0};

        void Post() {
            posts.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lk(mtx);
            if (count < maxCount) {
                ++count;
                int m = maxTokens.load(std::memory_order_relaxed);
                while (count > m && !maxTokens.compare_exchange_weak(m, count, std::memory_order_relaxed)) {}
                cv.notify_one();
            }
        }
        void Wait() {
            waits.fetch_add(1, std::memory_order_relaxed);
            std::unique_lock<std::mutex> lk(mtx);
            if (count > 0) { --count; return; }
            const int d = waitDepth.fetch_add(1, std::memory_order_relaxed) + 1;
            int md = maxWaitDepth.load(std::memory_order_relaxed);
            while (d > md && !maxWaitDepth.compare_exchange_weak(md, d, std::memory_order_relaxed)) {}
            cv.wait(lk, [&] { return count > 0; });
            --count;
            waitDepth.fetch_sub(1, std::memory_order_relaxed);
        }
    };

    BinarySemaModel sem;
    alignas(64) std::atomic<uint64_t> presented{0};
    alignas(64) std::atomic<uint64_t> decoded{0};
    alignas(64) std::atomic<bool> decodedWaiter{false};

    auto notifyDecoded = [&] {
        decoded.fetch_add(1, std::memory_order_seq_cst);
        if (decodedWaiter.load(std::memory_order_seq_cst) && decodedWaiter.exchange(false, std::memory_order_seq_cst))
            sem.Post();
    };
    auto presentWait = [&](uint64_t n) {
        if (decoded.load(std::memory_order_acquire) < n) {
            while (decoded.load(std::memory_order_acquire) < n) {
                decodedWaiter.store(true, std::memory_order_seq_cst);
                if (decoded.load(std::memory_order_seq_cst) >= n) break;
                sem.Wait();
            }
            decodedWaiter.store(false, std::memory_order_relaxed);
        }
    };

    // Phase 1: 2,000 frames where Core 2 always beats Core 0 -> ZERO posts, ZERO waits, ZERO accumulated tokens!
    for (int i = 0; i < 2000; ++i) {
        const uint64_t n = presented.fetch_add(1, std::memory_order_seq_cst) + 1;
        notifyDecoded();
        presentWait(n);
    }
    Check(sem.posts.load() == 0, "Dekker Phase 1 (Core 2 beats Core 0): 0 semaphore posts");
    Check(sem.waits.load() == 0, "Dekker Phase 1 (Core 2 beats Core 0): 0 semaphore waits");
    Check(sem.maxTokens.load() == 0, "Dekker Phase 1: 0 surplus tokens accumulated");

    // Phase 2: 2,000 frames of waitExecuted=true (Core 0 does NOT arm decodedWaiter) -> ZERO posts!
    for (int i = 0; i < 2000; ++i) {
        presented.fetch_add(1, std::memory_order_seq_cst);
        notifyDecoded();
    }
    Check(sem.posts.load() == 0, "Dekker Phase 2 (waitExecuted=true): 0 semaphore posts");
    Check(sem.maxTokens.load() == 0, "Dekker Phase 2: 0 surplus tokens accumulated");

    // Phase 3: 50,000 concurrent two-thread frames under heavy interleaving -> zero deadlock, maxTokens <= 1, no spin-storm!
    constexpr uint64_t kFrames = 50000;
    const uint64_t baseN = presented.load(std::memory_order_relaxed);
    std::thread player([&] {
        for (uint64_t i = 1; i <= kFrames; ++i) {
            const uint64_t target = baseN + i;
            while (presented.load(std::memory_order_acquire) < target) {
                if ((i & 63u) == 0u) std::this_thread::yield();
            }
            if ((i & 31u) == 7u) std::this_thread::yield();
            notifyDecoded();
        }
    });
    for (uint64_t i = 1; i <= kFrames; ++i) {
        const uint64_t n = presented.fetch_add(1, std::memory_order_seq_cst) + 1;
        if ((i & 31u) == 13u) std::this_thread::yield();
        presentWait(n);
    }
    player.join();
    Check(decoded.load() == baseN + kFrames, "Dekker Phase 3: all 50,000 frames completed with 0 deadlocks");
    Check(sem.maxTokens.load() <= 1, "Dekker Phase 3: binary semaphore count never exceeded 1");
    Check(sem.maxWaitDepth.load() <= 1, "Dekker Phase 3: GsWait never nested");
    Check(sem.waits.load() <= sem.posts.load() + 1, "Dekker Phase 3: no surplus-token drain spin-storm");

    // Phase 4: Verify vgx::Sema(0, "test", 1) + non-nested NpGsWaitBegin/End depth on blocking wait vs non-blocking fast path.
    g_gsWaitDepth.store(0);
    g_gsWaitMaxDepth.store(0);
    g_gsWaitCalls.store(0);
    vgx::Sema realSem(0, "test_binary", 1);
    realSem.Post();
    realSem.Wait(); // token already present -> TryWait fast path -> 0 GsWait calls!
    Check(g_gsWaitCalls.load() == 0, "vgx::Sema::Wait fast path does not call NpGsWaitBegin");
    std::thread poster([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        realSem.Post();
    });
    realSem.Wait(); // blocking wait -> 1 GsWait call, max depth 1, balanced back to 0!
    poster.join();
    Check(g_gsWaitCalls.load() == 1, "vgx::Sema::Wait blocking path invokes NpGsWaitBegin once");
    Check(g_gsWaitMaxDepth.load() == 1, "vgx::Sema::Wait GsWait depth == 1 (never nested)");
    Check(g_gsWaitDepth.load() == 0, "vgx::Sema::Wait GsWait balanced back to 0");
    std::printf("rec_shadow Dekker binary sema: %llu frames OK (posts=%llu waits=%llu maxTok=%d)\n",
                (unsigned long long)kFrames, (unsigned long long)sem.posts.load(), (unsigned long long)sem.waits.load(), sem.maxTokens.load());
}

void TestGuestRamReadOnlyAndConcurrentInit() {
    // Defect 4: IsGuestRam uses FindBankReadOnly (never mutates g_ro.readerBank or g_wc.writerBank) across multiple banks.
    vgx::hle::RegisterGuestRam(g_ramBank2, sizeof g_ramBank2);
    Check(vgx::IsGuestRam(g_ram, 64), "IsGuestRam finds bank 0");
    Check(vgx::IsGuestRam(g_ramBank2, 64), "IsGuestRam finds bank 1");
    uint8_t stackBuf[64] = {};
    Check(!vgx::IsGuestRam(stackBuf, sizeof stackBuf), "IsGuestRam rejects non-guest stack buffer");

    std::atomic<bool> stop{false};
    std::thread reader([&] {
        for (int i = 0; i < 20000; ++i) {
            const void* p = (i & 1) ? static_cast<const void*>(g_ramBank2) : static_cast<const void*>(g_ram);
            if (!vgx::IsGuestRam(p, 64)) ++g_failures;
            if (vgx::GuestWriteGeneration(p, 64) == vgx::kNotGuest) ++g_failures;
        }
        stop.store(true, std::memory_order_release);
    });
    while (!stop.load(std::memory_order_acquire)) {
        vgx::hle::NotifyGuestWrite(g_ramBank2, 64);
        if (!vgx::IsGuestRam(g_ram, 64)) ++g_failures;
    }
    reader.join();

    // Defect 5: Concurrent InitMode() CAS idempotency.
    std::vector<std::thread> ths;
    for (int i = 0; i < 4; ++i) ths.emplace_back([] { vgx::rec::InitMode(); });
    for (auto& t : ths) t.join();
}

void RunRecHashWorkload(int mode) {
    using namespace vgx::rec;
    char buf[8];
    std::snprintf(buf, sizeof buf, "%d", mode);
    setenv("MSC_VGX_REC_SHADOW", buf, 1);
    InitMode();
    Reset();
    SetupPosArray();
    // Mix of repeated BP, BPField, XF 0x1000..0x1057, XF light block 0x600..0x67F, and Present!
    BP(0x41, 0x001234u);
    BP(0x41, 0x001234u);
    BPField(0x41, 0, 8, 0x34u);
    BP(0xFE, 0x0000FFu);
    BPField(0x41, 0, 8, 0x34u);
    XFReg(0x1018, 0x01020304u);
    XFReg(0x1018, 0x01020304u);
    const uint32_t xfBlk[4] = {0x11u, 0x22u, 0x33u, 0x44u};
    XF(0x1040, 4, xfBlk);
    XF(0x1040, 4, xfBlk);
    const uint32_t lightBlk[16] = {0, 0, 0, 0x10203040u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    XF(0x600, 16, lightBlk);
    Present(false);
    Check(RecShadowVerifyMismatches() == 0, "rechash workload verify mismatches == 0");
}

void TestConcurrentDlSet() {
    using namespace vgx::rec;
    setenv("MSC_VGX_REC_SHADOW", "1", 1);
    Reset();
    vgx::rec::PlayPending();

    // Stress the lock-free 2048-entry 2-way state-free DL set under concurrent NoteStateFreeDl + RecShadowNotifyWrite + Stream queries.
    std::atomic<bool> stop{false};
    std::vector<uint8_t> arena(3000 * 64, 0x00);
    std::thread writer([&] {
        for (int round = 0; round < 20 && !stop.load(std::memory_order_relaxed); ++round) {
            for (size_t i = 0; i < 2500; ++i) NoteStateFreeDl(arena.data() + i * 64, 64);
        }
        stop.store(true, std::memory_order_release);
    });
    uint64_t invalidations = 0;
    while (!stop.load(std::memory_order_acquire)) {
        RecShadowNotifyWrite(arena.data() + ((invalidations * 137u) % 2500u) * 64, 64);
        ++invalidations;
    }
    writer.join();
    Check(invalidations > 0, "concurrent DL set stress completed");
    std::printf("rec_shadow concurrent stress: %llu invalidations OK\n", (unsigned long long)invalidations);
}

} // namespace

int main(int argc, char** argv) {
    setenv("MSC_VGX_PLAY", "frame", 1);
    vgx::hle::RegisterGuestRam(g_ram, sizeof g_ram);
    if (argc >= 4 && std::strcmp(argv[1], "--rechash") == 0) {
        setenv("MSC_REC_HASH", argv[3], 1);
        RunRecHashWorkload(std::atoi(argv[2]));
        return g_failures ? 1 : 0;
    }
    vgx::rec::InitMode();

    TestStaticExclusions();
    TestMode(0);
    TestMode(1);
    TestMode(2);
    TestRaceWindowAndZeroOverhead();
    TestVitaBinarySemaDekker();
    TestGuestRamReadOnlyAndConcurrentInit();
    TestConcurrentDlSet();

    if (g_failures) {
        std::fprintf(stderr, "rec_shadow_test: %d FAILURES\n", g_failures);
        return 1;
    }
    std::puts("rec_shadow_test: ALL PASSED");
    return 0;
}
