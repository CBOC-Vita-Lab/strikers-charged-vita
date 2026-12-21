// Wave 3 unit & fuzz test for O(1) Boundary-Tag + TLSF + High-End MemoryAllocator (native/src/NL/MemAlloc.cpp).
// Tests ABI size, 4-byte minimum overhead, arbitrary PoT + non-PoT alignments (4..4096, 12, 24, 48),
// interleaved fromStart/fromEnd, highBlock preservation, tight-memory fallback, NP_HEAP_FLIP simulation,
// slot reuse across re-Initialize(), >16 allocator pool overflow fallback, O(1) scan count, and full drain coalescing.
#include "NL/MemAlloc.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <algorithm>

#if UINTPTR_MAX <= 0xFFFFFFFFu
static_assert(sizeof(MemoryAllocator) == 24, "MemoryAllocator ABI must be exactly 24 bytes on 32-bit");
#endif

// Debug stubs required by MemAlloc.cpp
static int sBreakCount = 0;
void nlBreak() { ++sBreakCount; }
void* nlOpenFileDebug(const char*, bool, bool) { return 0; }
void nlCloseFileDebug(void*) {}
bool nlDebugFileIsValid(void*) { return false; }
void nlWriteLineDebug(void*, const char*, bool) {}
int nlSNPrintf(char* buf, unsigned long sz, const char*, ...)
{
    if (buf && sz) buf[0] = 0;
    return 0;
}

extern "C" {
int NpAllocMask(void) { return 1; }
extern volatile unsigned g_npAllocScanMax;
extern volatile unsigned g_npAllocScanLong;
unsigned NpAllocScanTake(unsigned* longWalks);
}

static int sFail = 0;
#define EXPECT(cond, msg) do { if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); ++sFail; } } while (0)

struct Rng
{
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 2654435761ull + 1ull) {}
    uint32_t Next()
    {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(s >> 32);
    }
    uint32_t Range(uint32_t n) { return Next() % n; }
};

struct LiveAlloc
{
    void* ptr;
    unsigned long size;
    unsigned int align;
    uint8_t tag;
};

static bool IsLegacyMode()
{
    const char* e = getenv("MSC_ALLOC_TLSF");
    return e != 0 && *e != 0 && atoi(e) == 0;
}

static void FillPattern(void* p, unsigned long size, uint8_t tag)
{
    uint8_t* b = static_cast<uint8_t*>(p);
    for (unsigned long i = 0; i < size; ++i)
    {
        b[i] = static_cast<uint8_t>(tag ^ static_cast<uint8_t>((i * 37u) & 0xFFu));
    }
}

static bool VerifyPattern(const void* p, unsigned long size, uint8_t tag)
{
    const uint8_t* b = static_cast<const uint8_t*>(p);
    for (unsigned long i = 0; i < size; ++i)
    {
        if (b[i] != static_cast<uint8_t>(tag ^ static_cast<uint8_t>((i * 37u) & 0xFFu)))
        {
            return false;
        }
    }
    return true;
}

static void CheckNoOverlaps(const std::vector<LiveAlloc>& live)
{
    if (live.size() < 2) return;
    struct Span { uintptr_t lo, hi; };
    std::vector<Span> spans;
    spans.reserve(live.size());
    for (size_t i = 0; i < live.size(); ++i)
    {
        const uintptr_t lo = reinterpret_cast<uintptr_t>(live[i].ptr);
        const uintptr_t hi = lo + (live[i].size > 0 ? live[i].size : 1u);
        spans.push_back(Span{lo, hi});
    }
    std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.lo < b.lo; });
    for (size_t i = 1; i < spans.size(); ++i)
    {
        if (spans[i].lo < spans[i - 1].hi)
        {
            EXPECT(false, "allocated blocks overlap!");
            return;
        }
    }
}

static void RunFuzz(const char* label, uint64_t seed, bool flipHeap, int ops, bool legacy)
{
    const unsigned int kArenaSize = 4u * 1024u * 1024u; // 4 MiB
    std::vector<uint8_t> storage(kArenaSize + 64u);
    void* arena = reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(storage.data()) + 31u) & ~static_cast<uintptr_t>(31u));

    MemoryAllocator alloc;
    alloc.Initialize(arena, kArenaSize);
    EXPECT(alloc.m_memory == arena, "m_memory set by Initialize");
    EXPECT(alloc.m_memory_size == kArenaSize, "m_memory_size set by Initialize");
    EXPECT(alloc.m_allocation_count == 0u, "m_allocation_count == 0 after Initialize");
    EXPECT(alloc.m_10 == 0x40000000u && alloc.m_14 == 0x40000000u, "m_10 / m_14 initialized to 0x40000000");
    EXPECT(alloc.TotalFreeMemory() == kArenaSize, "initial TotalFreeMemory == m_memory_size");
    EXPECT(alloc.LargestFreeBlock() == kArenaSize, "initial LargestFreeBlock == m_memory_size");

    static const unsigned int kTlsfAligns[] = { 1, 2, 4, 8, 12, 16, 24, 32, 48, 64, 128, 256, 512, 1024, 2048, 4096 };
    static const unsigned int kLegacyAligns[] = { 1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096 };
    const unsigned int* aligns = legacy ? kLegacyAligns : kTlsfAligns;
    const uint32_t nAligns = legacy ? (sizeof(kLegacyAligns) / sizeof(kLegacyAligns[0]))
                                    : (sizeof(kTlsfAligns) / sizeof(kTlsfAligns[0]));

    Rng rng(seed);
    std::vector<LiveAlloc> live;
    live.reserve(1024);
    uint32_t totalAllocs = 0;

    for (int step = 0; step < ops; ++step)
    {
        const bool doAlloc = live.empty() || (live.size() < 600 && rng.Range(100) < 58);
        if (doAlloc)
        {
            unsigned long sz;
            const uint32_t bucket = rng.Range(100);
            if (bucket < 25)      sz = rng.Range(24);           // tiny (0..23 B)
            else if (bucket < 55) sz = 24 + rng.Range(256);     // small (24..279 B)
            else if (bucket < 85) sz = 256 + rng.Range(4096);   // medium (256 B..4 KiB)
            else                  sz = 4096 + rng.Range(32768); // large (4..36 KiB)

            const unsigned int reqAlign = aligns[rng.Range(nAligns)];
            const unsigned int effAlign = reqAlign < 4u ? 4u : reqAlign;
            bool fromEnd = (rng.Range(100) < 35);
            if (flipHeap) fromEnd = !fromEnd;

            // Only attempt alloc when there is comfortable headroom to avoid OOM nlBreak in fuzz loop.
            if (alloc.LargestFreeBlock() > sz + effAlign + 256u)
            {
                const int breaksBefore = sBreakCount;
                void* p = alloc.Allocate(sz, reqAlign, fromEnd);
                EXPECT(sBreakCount == breaksBefore, "no OOM break with ample LargestFreeBlock");
                EXPECT(p != 0, "Allocate returned non-null");
                if (p != 0)
                {
                    const uintptr_t addr = reinterpret_cast<uintptr_t>(p);
                    const uintptr_t lo = reinterpret_cast<uintptr_t>(arena);
                    const uintptr_t hi = lo + kArenaSize;
                    EXPECT(addr >= lo && addr + sz <= hi, "allocation within arena bounds");
                    EXPECT((addr % effAlign) == 0u, "allocation meets requested alignment (including non-PoT)");
                    const uint8_t tag = static_cast<uint8_t>((totalAllocs * 131u + 17u) & 0xFFu);
                    FillPattern(p, sz, tag);
                    live.push_back(LiveAlloc{p, sz, effAlign, tag});
                    ++totalAllocs;
                    EXPECT(alloc.m_allocation_count == totalAllocs, "m_allocation_count increments on Allocate");
                }
            }
        }
        else
        {
            const size_t idx = rng.Range(static_cast<uint32_t>(live.size()));
            const LiveAlloc item = live[idx];
            EXPECT(VerifyPattern(item.ptr, item.size, item.tag), "payload integrity before Free");
            alloc.Free(item.ptr);
            live[idx] = live.back();
            live.pop_back();
        }

        if ((step & 511) == 511)
        {
            CheckNoOverlaps(live);
            EXPECT(alloc.TotalFreeMemory() <= kArenaSize, "TotalFreeMemory <= m_memory_size");
            EXPECT(alloc.LargestFreeBlock() <= alloc.TotalFreeMemory(), "LargestFreeBlock <= TotalFreeMemory");
        }
    }

    CheckNoOverlaps(live);

    // Full drain in shuffled order
    while (!live.empty())
    {
        const size_t idx = rng.Range(static_cast<uint32_t>(live.size()));
        const LiveAlloc item = live[idx];
        EXPECT(VerifyPattern(item.ptr, item.size, item.tag), "payload integrity during drain");
#if defined(BREAK) && BREAK == 1
        // Mutant (run_tlsf_unit_test.sh builds it with -DBREAK=1): leak the last block; the full-drain checks must fail.
        if (live.size() == 1)
        {
            live.pop_back();
            break;
        }
#endif
        alloc.Free(item.ptr);
        live[idx] = live.back();
        live.pop_back();
    }

    // Free(nullptr) must be a clean no-op
    alloc.Free(0);

    EXPECT(alloc.TotalFreeMemory() == kArenaSize, "full drain: TotalFreeMemory() == m_memory_size");
    EXPECT(alloc.LargestFreeBlock() == kArenaSize, "full drain: LargestFreeBlock() == m_memory_size");
    EXPECT(alloc.m_allocation_count == totalAllocs, "m_allocation_count preserves monotonic allocation count");

    // Re-Initialize reuses slot and resets m_allocation_count == 0
    alloc.Initialize(arena, kArenaSize);
    EXPECT(alloc.m_allocation_count == 0u, "re-Initialize resets m_allocation_count == 0");
    EXPECT(alloc.TotalFreeMemory() == kArenaSize, "re-Initialize restores full TotalFreeMemory");
    EXPECT(alloc.LargestFreeBlock() == kArenaSize, "re-Initialize restores full LargestFreeBlock");

    printf("tlsf_unit [%s]: %u allocs fuzzed & drained cleanly (free=%u, largest=%u)\n",
           label, totalAllocs, alloc.TotalFreeMemory(), alloc.LargestFreeBlock());
}

static void TestOverheadAndAlignment(bool legacy)
{
    const unsigned int kSize = 64u * 1024u;
    std::vector<uint8_t> buf(kSize + 4096u);
    void* arena = reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(buf.data()) + 4095u) & ~static_cast<uintptr_t>(4095u));

    MemoryAllocator alloc;
    alloc.Initialize(arena, kSize);

    // 4-byte minimum overhead check on unprefixed alloc (align 4, min payload)
    void* p1 = alloc.Allocate(12, 4, false);
    EXPECT(p1 != 0, "min-payload alloc succeeds");
    const unsigned int used1 = kSize - alloc.TotalFreeMemory();
#if UINTPTR_MAX <= 0xFFFFFFFFu
    EXPECT(used1 == 16u, "32-bit unprefixed min alloc overhead is exactly 4 B (12 + 4 = 16 B)");
#else
    if (!legacy) EXPECT(used1 == 24u, "64-bit unprefixed min alloc overhead is exactly 4 B (20 + 4 = 24 B)");
#endif
    alloc.Free(p1);
    EXPECT(alloc.TotalFreeMemory() == kSize && alloc.LargestFreeBlock() == kSize, "coalesced back to 64 KiB");

    if (!legacy)
    {
        // High-end preservation: create a low hole, then AllocateFromEnd must split highBlock, not touch low hole!
        void* a = alloc.Allocate(128, 8, false);
        void* b = alloc.Allocate(128, 8, false);
        void* c = alloc.Allocate(128, 8, false);
        alloc.Free(b); // low hole between a and c
        void* hi = alloc.Allocate(64, 16, true);
        EXPECT(hi != 0, "AllocateFromEnd succeeds");
        EXPECT(reinterpret_cast<uintptr_t>(hi) > reinterpret_cast<uintptr_t>(c), "AllocateFromEnd splits highBlock without touching low hole");
        alloc.Free(a);
        alloc.Free(c);
        alloc.Free(hi);
        EXPECT(alloc.TotalFreeMemory() == kSize && alloc.LargestFreeBlock() == kSize, "high-end test coalesced fully");

        // Tight-memory exact fit: fill arena with blocks until only a small remainder stays, verify exact allocation succeeds.
        std::vector<void*> tight;
        while (alloc.LargestFreeBlock() >= 256u)
        {
            tight.push_back(alloc.Allocate(252, 4, false));
        }
        const unsigned int rem = alloc.LargestFreeBlock();
        if (rem >= 24u)
        {
            void* last = alloc.Allocate(rem - 4u, 4, false);
            EXPECT(last != 0, "tight-memory floor-bin exact allocation succeeds");
            EXPECT(alloc.TotalFreeMemory() == 0u && alloc.LargestFreeBlock() == 0u, "arena 100% utilized down to 0 free bytes");
            alloc.Free(last);
        }
        for (size_t i = 0; i < tight.size(); ++i) alloc.Free(tight[i]);
        EXPECT(alloc.TotalFreeMemory() == kSize && alloc.LargestFreeBlock() == kSize, "tight-memory drain coalesced fully");

        // Non-PoT alignments 12, 24, 48 from both start and end
        const unsigned int nonPot[] = { 12, 24, 48 };
        std::vector<LiveAlloc> np;
        for (int round = 0; round < 30; ++round)
        {
            for (int k = 0; k < 3; ++k)
            {
                const unsigned int al = nonPot[k];
                const unsigned long sz = 17u + static_cast<unsigned long>(round * 13 + k * 7);
                void* ps = alloc.Allocate(sz, al, false);
                void* pe = alloc.Allocate(sz, al, true);
                EXPECT(ps != 0 && (reinterpret_cast<uintptr_t>(ps) % al) == 0u, "non-PoT fromStart alignment exact");
                EXPECT(pe != 0 && (reinterpret_cast<uintptr_t>(pe) % al) == 0u, "non-PoT fromEnd alignment exact");
                FillPattern(ps, sz, static_cast<uint8_t>(round + k));
                FillPattern(pe, sz, static_cast<uint8_t>(round + k + 99));
                np.push_back(LiveAlloc{ps, sz, al, static_cast<uint8_t>(round + k)});
                np.push_back(LiveAlloc{pe, sz, al, static_cast<uint8_t>(round + k + 99)});
            }
        }
        CheckNoOverlaps(np);
        for (size_t i = 0; i < np.size(); ++i)
        {
            EXPECT(VerifyPattern(np[i].ptr, np[i].size, np[i].tag), "non-PoT payload intact");
            alloc.Free(np[i].ptr);
        }
        EXPECT(alloc.TotalFreeMemory() == kSize && alloc.LargestFreeBlock() == kSize, "non-PoT drain coalesced fully");

        // Carbon #3 Fix #2: Huge/overflowing alignments must fail safely (return 0, no wraparound, arena intact)
        {
            const unsigned int badAligns[] = { 0x80000000u, 0x40000001u, 0x7FFFFFFFu, 0x20000001u, 0xFFFFFFFFu };
            for (size_t i = 0; i < sizeof(badAligns) / sizeof(badAligns[0]); ++i)
            {
                const int brk0 = sBreakCount;
                void* pStart = alloc.Allocate(64, badAligns[i], false);
                EXPECT(pStart == 0 && sBreakCount == brk0 + 1, "huge alignment fromStart fails cleanly with NULL");
                const int brk1 = sBreakCount;
                void* pEnd = alloc.Allocate(64, badAligns[i], true);
                EXPECT(pEnd == 0 && sBreakCount == brk1 + 1, "huge alignment fromEnd fails cleanly with NULL");
            }
            const int brkSz = sBreakCount;
            void* pHugeSz = alloc.Allocate(0x7FFFFFF1ul, 4, false);
            EXPECT(pHugeSz == 0 && sBreakCount == brkSz + 1, "oversized allocation (>0x7FFFFFF0) fails cleanly with NULL");
            EXPECT(alloc.TotalFreeMemory() == kSize && alloc.LargestFreeBlock() == kSize, "arena 100% intact after huge alignment rejections");
        }

        // Carbon #3 Fix #5a: highBlock consumed -> low hole freed -> AllocateFromEnd must NOT route to bottom while upper-half block exists!
        {
            const unsigned int kHiSize = 256u * 1024u;
            std::vector<uint8_t> hbuf(kHiSize + 64u);
            uint8_t* harena = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(hbuf.data()) + 31u) & ~static_cast<uintptr_t>(31u));
            uint8_t* hmid = harena + (kHiSize / 2u);
            MemoryAllocator ha;
            ha.Initialize(harena, kHiSize);

            void* lowA = ha.Allocate(256, 4, false);           // bottom of arena (< hmid)
            void* lowPin = ha.Allocate(130u * 1024u, 4, false);// spans past hmid (128 KiB)
            void* upperHole = ha.Allocate(64u * 1024u, 4, false); // strictly in upper half (> 130 KiB)
            void* upperPin = ha.Allocate(1024, 4, false);
            const unsigned int topRem = ha.LargestFreeBlock();
            void* topCap = ha.Allocate(topRem - 4u, 4, false); // consumes very top completely
            EXPECT(lowA && lowPin && upperHole && upperPin && topCap, "highBlock lower-half setup succeeded");
            EXPECT(ha.TotalFreeMemory() == 0u, "arena completely full before targeted frees");

            // Free upperHole (highBlock = upperHole), free topCap (highBlock = topCap), then consume topCap again -> highBlock becomes NULL while upperHole is free!
            ha.Free(upperHole);
            ha.Free(topCap);
            void* topCap2 = ha.Allocate(topRem - 4u, 4, true);
            EXPECT(topCap2 != 0, "re-consumed topCap from end");
            // Free lowA at very bottom (< hmid): previously set highBlock = lowA!
            ha.Free(lowA);
            // Now AllocateFromEnd must pick upperHole (>= hmid), NOT lowA at the bottom!
            void* endAlloc = ha.Allocate(64, 8, true);
            EXPECT(endAlloc != 0, "AllocateFromEnd succeeds with upper-half block available");
            EXPECT(reinterpret_cast<uint8_t*>(endAlloc) >= hmid, "AllocateFromEnd picks upper-half block instead of bottom lowA hole");

            ha.Free(endAlloc);
            ha.Free(topCap2);
            ha.Free(upperPin);
            ha.Free(lowPin);
            EXPECT(ha.TotalFreeMemory() == kHiSize && ha.LargestFreeBlock() == kHiSize, "highBlock lower-half test drains 100%");
        }

        // Carbon #3 Fix #5b: AddBlock on empty arena (size < minBlockSize) and bounds/unaligned safety
        {
            const unsigned int kAbSize = 16u * 1024u;
            std::vector<uint8_t> abuf(kAbSize + 64u);
            uint8_t* aarena = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(abuf.data()) + 31u) & ~static_cast<uintptr_t>(31u));
            MemoryAllocator ab;
            ab.Initialize(aarena, 8u); // empty (arenaEnd == arenaStart)
            EXPECT(ab.TotalFreeMemory() == 0u, "tiny Initialize leaves arena empty");
            ab.AddBlock(aarena, kAbSize); // must initialize empty arena cleanly
            EXPECT(ab.TotalFreeMemory() == kAbSize && ab.LargestFreeBlock() == kAbSize, "AddBlock initializes empty arena");
            // Out-of-bounds / overflowing size AddBlock must be safely ignored
            ab.AddBlock(aarena + 1, 0xFFFFFFFFu);
            ab.AddBlock(aarena + kAbSize, 64u);
            EXPECT(ab.TotalFreeMemory() == kAbSize && ab.LargestFreeBlock() == kAbSize, "AddBlock rejects overflowing/OOB blocks safely");
        }
    }
}

static void TestSlotReuseAndPoolFallback(bool legacy)
{
    const unsigned int kSmall = 8192u;
    std::vector<uint8_t> buf(kSmall * 20u + 64u);
    uint8_t* base = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(buf.data()) + 31u) & ~static_cast<uintptr_t>(31u));

    // Re-Initialize same allocator 32 times (must reuse its single slot, never leak pool slots)
    MemoryAllocator reused;
    for (int i = 0; i < 32; ++i)
    {
        reused.Initialize(base, kSmall);
        void* p = reused.Allocate(100, 16, (i & 1) != 0);
        EXPECT(p != 0, "re-initialized allocator allocates");
        reused.Free(p);
        EXPECT(reused.TotalFreeMemory() == kSmall && reused.LargestFreeBlock() == kSmall, "re-initialized allocator drains");
    }

    // O(1) scan check under heavy fragmentation (2000 holes): legacy scans >1000 blocks, TLSF scans 0!
    if (!legacy)
    {
        const unsigned int kFragSize = 2u * 1024u * 1024u;
        std::vector<uint8_t> fbuf(kFragSize + 64u);
        void* farena = reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(fbuf.data()) + 31u) & ~static_cast<uintptr_t>(31u));
        MemoryAllocator frag;
        frag.Initialize(farena, kFragSize);
        unsigned longWalks = 0;
        NpAllocScanTake(&longWalks); // reset counters

        std::vector<void*> pins;
        std::vector<void*> holes;
        for (int i = 0; i < 1500; ++i)
        {
            holes.push_back(frag.Allocate(32, 4, false));
            pins.push_back(frag.Allocate(32, 4, false));
        }
        for (size_t i = 0; i < holes.size(); ++i) frag.Free(holes[i]);
        // Now allocate 100 larger blocks (512 B): legacy would walk all 1500 holes every time!
        std::vector<void*> bigs;
        for (int i = 0; i < 100; ++i) bigs.push_back(frag.Allocate(512, 32, false));
        const unsigned maxScan = NpAllocScanTake(&longWalks);
        EXPECT(maxScan == 0u && longWalks == 0u, "TLSF performs O(1) lookup with 0 long scans across 1500 holes");
        for (size_t i = 0; i < bigs.size(); ++i) frag.Free(bigs[i]);
        for (size_t i = 0; i < pins.size(); ++i) frag.Free(pins[i]);
        EXPECT(frag.TotalFreeMemory() == kFragSize && frag.LargestFreeBlock() == kFragSize, "fragmented stress arena drains 100%");
    }

    // 18 distinct simultaneous allocators (run last): slots up to 16 TLSF, overflow cleanly falls back to legacy on 32-bit
#if UINTPTR_MAX <= 0xFFFFFFFFu
    MemoryAllocator many[18];
    void* ptrs[18];
    for (int i = 0; i < 18; ++i)
    {
        many[i].Initialize(base + i * kSmall, kSmall);
        ptrs[i] = many[i].Allocate(64, 16, false);
        EXPECT(ptrs[i] != 0, "18 simultaneous allocators all succeed");
    }
    for (int i = 0; i < 18; ++i)
    {
        many[i].Free(ptrs[i]);
        EXPECT(many[i].TotalFreeMemory() == kSmall && many[i].LargestFreeBlock() == kSmall, "all 18 allocators drain cleanly");
    }
#endif
}

int main()
{
    const bool legacy = IsLegacyMode();
    printf("tlsf_unit: running in %s mode (MSC_ALLOC_TLSF_CHECK=%s)\n",
           legacy ? "LEGACY (MSC_ALLOC_TLSF=0)" : "TLSF (MSC_ALLOC_TLSF=1)",
           getenv("MSC_ALLOC_TLSF_CHECK") ? getenv("MSC_ALLOC_TLSF_CHECK") : "0");

    TestOverheadAndAlignment(legacy);
    RunFuzz("normal-interleaved", 0x12345678ull, false, legacy ? 4000 : 12000, legacy);
    RunFuzz("NP_HEAP_FLIP",       0x9ABCDEF0ull, true,  legacy ? 4000 : 12000, legacy);
    TestSlotReuseAndPoolFallback(legacy);

    if (sFail)
    {
        printf("FAILED: tlsf_unit (%d failure(s))\n", sFail);
        return 1;
    }
    printf("passed: tlsf_unit\n");
    return 0;
}
