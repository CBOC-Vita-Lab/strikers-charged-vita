#include "NL/MemAlloc.h"
#include "NL/nlMath.h"
#include "NL/nlDebug.h"
#include "NL/nlDebugFile.h"
#include "NL/nlDLRing.h"
#include "NL/nlPrint.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <atomic>
#include "np/overlap.h"
#ifdef NP_NATIVE
extern "C" void NpFatalNote(const char* kind, const void* caller, const char* detail) __attribute__((weak));
extern MemoryAllocator StandardAllocator __attribute__((weak));
extern MemoryAllocator VirtualAllocator __attribute__((weak));
#endif


bool g_bPrintMemoryNewLowWaterMarks;
bool g_bActivateMemoryLowWaterMarkChecking;

char sTotalFreeMemoryFormat[] = "Total Free Memory: %d\n";
char sLargestFreeBlockFormat[] = "Largest Free Block: %d\n";
char sFreePanicDumpFilename[] = "FreePanicDump.txt";
extern char sFreeMemoryDumpHeader[];
extern char sFreeMemoryDumpTotalFormat[];

// ============================================================================
// Wave 3: O(1) Boundary-Tag + TLSF + High-End Allocator (MSC_ALLOC_TLSF=1)
// ============================================================================
// Preserves sizeof(MemoryAllocator) == 24 (32-bit ABI: AudioBackend embeds
// MemoryAllocator at +0x434) and exact semantics of m_allocation_count,
// m_memory_size, m_memory, m_10, m_14.
// m_free_block_list (+0x00, zero external references) points into a static
// 16-slot BSS pool s_tlsfPool[16] when TLSF is active, or holds the legacy
// FreeBlockList* ring when MSC_ALLOC_TLSF=0 (or if all 16 slots are full).
// ============================================================================
namespace {

static const u32 BLK_FREE       = 1u;
static const u32 BLK_PREV_FREE  = 2u;
static const u32 BLK_HAS_PREFIX = 0x80000000u;
static const u32 BLK_SIZE_MASK  = 0x7FFFFFFCu;

static const int TLSF_FL_MIN_BIT = 4;                  // 16 B minimum block class
static const int TLSF_FL_COUNT   = 24;                 // up to 256 MiB (2^(4+24))
static const int TLSF_SL_BITS    = 2;                  // 4 SL bins per FL -> 96 bins
static const int TLSF_SL_COUNT   = 1 << TLSF_SL_BITS;
static const int TLSF_POOL_SLOTS = 16;

#if UINTPTR_MAX > 0xFFFFFFFFu
// 64-bit host: pack pointers at 4-byte alignment so sizeof(TlsfFreeNode) == 24
// (min payload 20 B) and avoid unaligned pointer UBSan faults on 4-byte-aligned blocks.
struct __attribute__((packed, aligned(4))) TlsfFreeNode
{
    u32 hdr;
    u8 nextBytes[sizeof(void*)];
    u8 prevBytes[sizeof(void*)];
    u32 minFooter;
};
static inline TlsfFreeNode* TlsfGetNext(const TlsfFreeNode* n)
{
    TlsfFreeNode* p;
    memcpy(&p, n->nextBytes, sizeof(p));
    return p;
}
static inline TlsfFreeNode* TlsfGetPrev(const TlsfFreeNode* n)
{
    TlsfFreeNode* p;
    memcpy(&p, n->prevBytes, sizeof(p));
    return p;
}
static inline void TlsfSetNext(TlsfFreeNode* n, TlsfFreeNode* p)
{
    memcpy(n->nextBytes, &p, sizeof(p));
}
static inline void TlsfSetPrev(TlsfFreeNode* n, TlsfFreeNode* p)
{
    memcpy(n->prevBytes, &p, sizeof(p));
}
#else
// 32-bit target (Vita ARMv7 / host32): naturally 4-byte aligned, sizeof == 16 (min payload 12 B).
struct TlsfFreeNode
{
    u32 hdr;
    TlsfFreeNode* next;
    TlsfFreeNode* prev;
    u32 minFooter;
};
static inline TlsfFreeNode* TlsfGetNext(const TlsfFreeNode* n) { return n->next; }
static inline TlsfFreeNode* TlsfGetPrev(const TlsfFreeNode* n) { return n->prev; }
static inline void TlsfSetNext(TlsfFreeNode* n, TlsfFreeNode* p) { n->next = p; }
static inline void TlsfSetPrev(TlsfFreeNode* n, TlsfFreeNode* p) { n->prev = p; }
#endif

static const u32 kTlsfMinBlockSize = static_cast<u32>(sizeof(TlsfFreeNode));
static const u32 kTlsfMinPayload   = kTlsfMinBlockSize - 4u;

#if __cplusplus >= 201103L
static_assert(sizeof(TlsfFreeNode) == (sizeof(void*) == 4 ? 16u : 24u), "TlsfFreeNode layout");
#endif

struct TlsfState
{
    MemoryAllocator* owner;
    u8* arenaStart;
    u8* arenaEnd;
    u32 flBitmap;
    u8 slBitmap[TLSF_FL_COUNT];
    TlsfFreeNode* bins[TLSF_FL_COUNT][TLSF_SL_COUNT];
    TlsfFreeNode* highBlock;
    u32 freeBytes;
    u32 freeBlockCount;
    u32 used;
};

static TlsfState s_tlsfPool[TLSF_POOL_SLOTS];
static volatile int s_tlsfPoolLock = 0;
static std::atomic<int> s_tlsfEnabled(-1);
static std::atomic<int> s_tlsfCheck(-1);

static inline bool TlsfEnabled()
{
    int v = s_tlsfEnabled.load(std::memory_order_relaxed);
    if (v < 0)
    {
        const char* e = getenv("MSC_ALLOC_TLSF");
        v = (e != 0 && *e != 0 && atoi(e) == 0) ? 0 : 1;
        s_tlsfEnabled.store(v, std::memory_order_relaxed);
    }
    return v != 0;
}

static inline bool TlsfCheckEnabled()
{
    int v = s_tlsfCheck.load(std::memory_order_relaxed);
    if (v < 0)
    {
        const char* e = getenv("MSC_ALLOC_TLSF_CHECK");
        v = (e != 0 && *e != 0 && atoi(e) != 0) ? 1 : 0;
        s_tlsfCheck.store(v, std::memory_order_relaxed);
    }
    return v != 0;
}

static inline void TlsfPoolLock()
{
    while (__atomic_exchange_n(&s_tlsfPoolLock, 1, __ATOMIC_ACQUIRE)) {}
}

static inline void TlsfPoolUnlock()
{
    __atomic_store_n(&s_tlsfPoolLock, 0, __ATOMIC_RELEASE);
}

static TlsfState* TlsfAcquireSlot(MemoryAllocator* owner)
{
    TlsfPoolLock();
    TlsfState* found = 0;
    // Reuse existing slot on re-Initialize(this)
    for (int i = 0; i < TLSF_POOL_SLOTS; ++i)
    {
        if (s_tlsfPool[i].used && s_tlsfPool[i].owner == owner)
        {
            found = &s_tlsfPool[i];
            break;
        }
    }
    if (found == 0)
    {
        for (int i = 0; i < TLSF_POOL_SLOTS; ++i)
        {
            if (!s_tlsfPool[i].used)
            {
                found = &s_tlsfPool[i];
                break;
            }
        }
    }
    if (found != 0)
    {
        memset(found, 0, sizeof(*found));
        found->owner = owner;
        found->used = 1u;
    }
    TlsfPoolUnlock();
    return found;
}

static void TlsfReleaseSlot(MemoryAllocator* owner)
{
    TlsfPoolLock();
    for (int i = 0; i < TLSF_POOL_SLOTS; ++i)
    {
        if (s_tlsfPool[i].used && s_tlsfPool[i].owner == owner)
        {
            memset(&s_tlsfPool[i], 0, sizeof(s_tlsfPool[i]));
            break;
        }
    }
    TlsfPoolUnlock();
}

static inline TlsfState* GetTlsf(const MemoryAllocator* alloc)
{
    const uintptr_t p = reinterpret_cast<uintptr_t>(alloc->m_free_block_list);
    const uintptr_t base = reinterpret_cast<uintptr_t>(&s_tlsfPool[0]);
    if (p >= base && p < base + sizeof(s_tlsfPool))
    {
        return reinterpret_cast<TlsfState*>(alloc->m_free_block_list);
    }
    return 0;
}

static inline u32 EffectiveAlignment(unsigned int alignment)
{
    if (alignment > 0x40000000u)
    {
        return 0u;
    }
    uint64_t a = alignment < 4u ? 4ull : static_cast<uint64_t>(alignment);
    if ((a & 3ull) != 0ull)
    {
        a = (a & 1ull) ? (a * 4ull) : (a * 2ull);
    }
    if (a > 0x40000000ull)
    {
        return 0u;
    }
    return static_cast<u32>(a);
}

static inline uintptr_t AlignUpPtr(uintptr_t v, u32 a, bool isPoT)
{
    if (isPoT)
    {
        const uintptr_t m = static_cast<uintptr_t>(a - 1u);
        return (v + m) & ~m;
    }
    const uintptr_t rem = v % static_cast<uintptr_t>(a);
    return rem != 0u ? (v + (static_cast<uintptr_t>(a) - rem)) : v;
}

static inline uintptr_t AlignDownPtr(uintptr_t v, u32 a, bool isPoT)
{
    if (isPoT)
    {
        return v & ~static_cast<uintptr_t>(a - 1u);
    }
    return v - (v % static_cast<uintptr_t>(a));
}

static inline void TlsfMappingInsert(u32 size, int& fl, int& sl)
{
    const int bit = 31 - __builtin_clz(size);
    const int f = bit - TLSF_FL_MIN_BIT;
    if (f >= TLSF_FL_COUNT)
    {
        fl = TLSF_FL_COUNT - 1;
        sl = TLSF_SL_COUNT - 1;
        return;
    }
    fl = f;
    sl = static_cast<int>((size >> (bit - TLSF_SL_BITS)) & (TLSF_SL_COUNT - 1));
}

static inline void TlsfMappingSearch(u32 size, int& fl, int& sl)
{
    const u32 maxSize = 1u << (TLSF_FL_MIN_BIT + TLSF_FL_COUNT);
    if (size >= maxSize)
    {
        fl = TLSF_FL_COUNT - 1;
        sl = TLSF_SL_COUNT - 1;
        return;
    }
    const int bit = 31 - __builtin_clz(size);
    const u32 round = (1u << (bit - TLSF_SL_BITS)) - 1u;
    const u32 rounded = size + round;
    if (rounded < size || rounded >= maxSize)
    {
        fl = TLSF_FL_COUNT - 1;
        sl = TLSF_SL_COUNT - 1;
        return;
    }
    TlsfMappingInsert(rounded, fl, sl);
}

static inline TlsfFreeNode* TlsfFindSuitable(const TlsfState* st, int fl, int sl)
{
    const u32 slMap = static_cast<u32>(st->slBitmap[fl]) & (~0u << sl);
    if (slMap != 0u)
    {
        return st->bins[fl][__builtin_ctz(slMap)];
    }
    const u32 flMap = st->flBitmap & (~0u << (fl + 1));
    if (flMap == 0u)
    {
        return 0;
    }
    const int foundFl = __builtin_ctz(flMap);
    const int foundSl = __builtin_ctz(static_cast<u32>(st->slBitmap[foundFl]));
    return st->bins[foundFl][foundSl];
}

static inline void TlsfInsertFreeBlock(TlsfState* st, u8* blk, u32 size)
{
    TlsfFreeNode* node = reinterpret_cast<TlsfFreeNode*>(blk);
    node->hdr = size | BLK_FREE;
    *reinterpret_cast<u32*>(blk + size - 4u) = size;

    int fl, sl;
    TlsfMappingInsert(size, fl, sl);
    TlsfFreeNode* head = st->bins[fl][sl];
    TlsfSetPrev(node, 0);
    TlsfSetNext(node, head);
    if (head != 0)
    {
        TlsfSetPrev(head, node);
    }
    st->bins[fl][sl] = node;
    st->flBitmap |= (1u << fl);
    st->slBitmap[fl] |= static_cast<u8>(1u << sl);

    st->freeBytes += size;
    st->freeBlockCount++;
    if (st->highBlock == 0 || reinterpret_cast<uintptr_t>(node) > reinterpret_cast<uintptr_t>(st->highBlock))
    {
        st->highBlock = node;
    }
}

static inline void TlsfRemove(TlsfState* st, TlsfFreeNode* node)
{
    const u32 size = node->hdr & BLK_SIZE_MASK;
    int fl, sl;
    TlsfMappingInsert(size, fl, sl);
    TlsfFreeNode* prev = TlsfGetPrev(node);
    TlsfFreeNode* next = TlsfGetNext(node);
    if (prev != 0)
    {
        TlsfSetNext(prev, next);
    }
    else
    {
        st->bins[fl][sl] = next;
        if (next == 0)
        {
            st->slBitmap[fl] &= static_cast<u8>(~(1u << sl));
            if (st->slBitmap[fl] == 0u)
            {
                st->flBitmap &= ~(1u << fl);
            }
        }
    }
    if (next != 0)
    {
        TlsfSetPrev(next, prev);
    }
    st->freeBytes -= size;
    st->freeBlockCount--;
    if (st->highBlock == node)
    {
        st->highBlock = 0;
    }
}

static inline bool TlsfFitsFromStart(const TlsfFreeNode* node, u32 alignedSize, u32 effAlign, bool isPoT, u8*& outPtr, u32& outUsed)
{
    const uintptr_t blkAddr = reinterpret_cast<uintptr_t>(node);
    const u32 blockSize = node->hdr & BLK_SIZE_MASK;
    if (blockSize < alignedSize + 4u)
    {
        return false;
    }
    const uintptr_t startAddr = blkAddr + 4u;
    if (startAddr < blkAddr)
    {
        return false;
    }
    const uintptr_t ptrAddr = AlignUpPtr(startAddr, effAlign, isPoT);
    if (ptrAddr < startAddr)
    {
        return false;
    }
    const uintptr_t prefixPtr = ptrAddr - blkAddr;
    if (prefixPtr > static_cast<uintptr_t>(blockSize - alignedSize))
    {
        return false;
    }
    const u32 prefix = static_cast<u32>(prefixPtr);
    outPtr = reinterpret_cast<u8*>(ptrAddr);
    outUsed = prefix + alignedSize;
    return true;
}

static inline bool TlsfFitsFromEnd(const TlsfFreeNode* node, u32 alignedSize, u32 effAlign, bool isPoT, u8*& outPtr)
{
    const uintptr_t blkAddr = reinterpret_cast<uintptr_t>(node);
    const u32 blockSize = node->hdr & BLK_SIZE_MASK;
    if (blockSize < alignedSize + 4u)
    {
        return false;
    }
    const uintptr_t endAddr = blkAddr + blockSize;
    if (endAddr < blkAddr)
    {
        return false;
    }
    const uintptr_t ptrAddr = AlignDownPtr(endAddr - alignedSize, effAlign, isPoT);
    if (ptrAddr < blkAddr + 4u)
    {
        return false;
    }
    outPtr = reinterpret_cast<u8*>(ptrAddr);
    return true;
}

static void TlsfInitArena(TlsfState* st, void* memory, unsigned int size)
{
    const uintptr_t rawStart = reinterpret_cast<uintptr_t>(memory);
    const uintptr_t alignedStart = (rawStart + 3u) & ~static_cast<uintptr_t>(3u);
    const uintptr_t rawEnd = rawStart + static_cast<uintptr_t>(size);
    const uintptr_t alignedEnd = rawEnd & ~static_cast<uintptr_t>(3u);
    const uintptr_t span = alignedEnd > alignedStart ? (alignedEnd - alignedStart) : 0u;
    st->arenaStart = reinterpret_cast<u8*>(alignedStart);
    if (span >= kTlsfMinBlockSize)
    {
        st->arenaEnd = reinterpret_cast<u8*>(alignedEnd);
        TlsfInsertFreeBlock(st, st->arenaStart, static_cast<u32>(span));
    }
    else
    {
        st->arenaEnd = st->arenaStart;
    }
}

static void TlsfFailCheck(const char* msg)
{
    fprintf(stderr, "[tlsf] INVARIANT FAIL: %s\n", msg);
    fflush(stderr);
    abort();
}

static void TlsfVerify(const TlsfState* st)
{
    if (st == 0) return;
    u32 physFreeBytes = 0;
    u32 physFreeCount = 0;
    bool prevWasFree = false;
    bool sawHighPhys = (st->highBlock == 0);

    u8* cur = st->arenaStart;
    while (cur < st->arenaEnd)
    {
        if ((reinterpret_cast<uintptr_t>(cur) & 3u) != 0u) TlsfFailCheck("unaligned physical block");
        const u32 hdr = *reinterpret_cast<const u32*>(cur);
        const u32 sz = hdr & BLK_SIZE_MASK;
        const bool isFree = (hdr & BLK_FREE) != 0u;
        const bool prevFreeBit = (hdr & BLK_PREV_FREE) != 0u;
        if (sz < kTlsfMinBlockSize || (sz & 3u) != 0u) TlsfFailCheck("invalid physical block size");
        if (static_cast<uintptr_t>(st->arenaEnd - cur) < sz) TlsfFailCheck("block overruns arenaEnd");
        if (prevFreeBit != prevWasFree) TlsfFailCheck("BLK_PREV_FREE mismatch");
        if (isFree)
        {
            if (prevWasFree) TlsfFailCheck("adjacent free blocks not coalesced");
            if ((hdr & BLK_HAS_PREFIX) != 0u) TlsfFailCheck("free block has BLK_HAS_PREFIX");
            const u32 footer = *reinterpret_cast<const u32*>(cur + sz - 4u);
            if (footer != sz) TlsfFailCheck("free block footer mismatch");
            physFreeBytes += sz;
            physFreeCount++;
            if (reinterpret_cast<const TlsfFreeNode*>(cur) == st->highBlock) sawHighPhys = true;
        }
        prevWasFree = isFree;
        cur += sz;
    }
    if (cur != st->arenaEnd) TlsfFailCheck("physical walk did not terminate at arenaEnd");
    if (!sawHighPhys) TlsfFailCheck("highBlock not a live free physical block");

    u32 binFreeBytes = 0;
    u32 binFreeCount = 0;
    bool sawHighBin = (st->highBlock == 0);
    for (int fl = 0; fl < TLSF_FL_COUNT; ++fl)
    {
        const bool flSet = (st->flBitmap & (1u << fl)) != 0u;
        if (flSet != (st->slBitmap[fl] != 0u)) TlsfFailCheck("flBitmap/slBitmap mismatch");
        for (int sl = 0; sl < TLSF_SL_COUNT; ++sl)
        {
            const bool slSet = (st->slBitmap[fl] & (1u << sl)) != 0u;
            TlsfFreeNode* node = st->bins[fl][sl];
            if (slSet != (node != 0)) TlsfFailCheck("slBitmap/bin head mismatch");
            TlsfFreeNode* prev = 0;
            while (node != 0)
            {
                const u8* addr = reinterpret_cast<const u8*>(node);
                if (addr < st->arenaStart || addr >= st->arenaEnd) TlsfFailCheck("bin node outside arena");
                if (TlsfGetPrev(node) != prev) TlsfFailCheck("broken bin prev pointer");
                if ((node->hdr & BLK_FREE) == 0u) TlsfFailCheck("allocated block inside free bin");
                const u32 sz = node->hdr & BLK_SIZE_MASK;
                int mfl, msl;
                TlsfMappingInsert(sz, mfl, msl);
                if (mfl != fl || msl != sl) TlsfFailCheck("node in wrong TLSF bin");
                binFreeBytes += sz;
                binFreeCount++;
                if (node == st->highBlock) sawHighBin = true;
                prev = node;
                node = TlsfGetNext(node);
            }
        }
    }
    if (!sawHighBin) TlsfFailCheck("highBlock not found in bins");
    if (st->freeBlockCount == 0u && st->highBlock != 0) TlsfFailCheck("non-null highBlock with 0 free blocks");
    if (physFreeBytes != st->freeBytes || binFreeBytes != st->freeBytes) TlsfFailCheck("freeBytes accounting mismatch");
    if (physFreeCount != st->freeBlockCount || binFreeCount != st->freeBlockCount) TlsfFailCheck("freeBlockCount accounting mismatch");
}

static u32 TlsfLargestFreeBlock(const TlsfState* st)
{
    if (st->flBitmap == 0u)
    {
        return 0u;
    }
    const int hiFl = 31 - __builtin_clz(st->flBitmap);
    const int hiSl = 31 - __builtin_clz(static_cast<u32>(st->slBitmap[hiFl]));
    u32 best = 0u;
    for (TlsfFreeNode* n = st->bins[hiFl][hiSl]; n != 0; n = TlsfGetNext(n))
    {
        const u32 sz = n->hdr & BLK_SIZE_MASK;
        if (sz > best) best = sz;
    }
    return best;
}

static void TlsfFreeBlock(TlsfState* st, u8* blk, u32 totalSize, u32 prevFree)
{
    if (prevFree)
    {
        const u32 prevSize = *reinterpret_cast<const u32*>(blk - 4u);
        u8* prevBlk = blk - prevSize;
        TlsfRemove(st, reinterpret_cast<TlsfFreeNode*>(prevBlk));
        blk = prevBlk;
        totalSize += prevSize;
    }

    u8* nextBlk = blk + totalSize;
    if (nextBlk < st->arenaEnd)
    {
        const u32 nextHdr = *reinterpret_cast<const u32*>(nextBlk);
        if (nextHdr & BLK_FREE)
        {
            const u32 nextSize = nextHdr & BLK_SIZE_MASK;
            TlsfRemove(st, reinterpret_cast<TlsfFreeNode*>(nextBlk));
            totalSize += nextSize;
            nextBlk = blk + totalSize;
        }
    }

    TlsfInsertFreeBlock(st, blk, totalSize);
    if (nextBlk < st->arenaEnd)
    {
        *reinterpret_cast<u32*>(nextBlk) |= BLK_PREV_FREE;
    }
}

} // namespace

struct MemoryStats
{
    MemoryStats(MemoryAllocator* allocator);
    u32 total;
    u32 largest;
    u32 count;
};

class MemoryStatsCallback
{
public:
    void Callback(FreeBlockList* block);

    MemoryStats* stats;
};

class FreeBlockDumpCallback
{
public:
    void Callback(FreeBlockList* block);

    void* file;
    u32 total;
    u32 count;
};

inline MemoryStats::MemoryStats(MemoryAllocator* allocator)
{
    MemoryStatsCallback callback;
    callback.stats = this;
    total = 0;
    largest = 0;
    count = 0;
    nlWalkDLRing(allocator->m_free_block_list, &callback, &MemoryStatsCallback::Callback);
}

static inline unsigned int GetTotalFreeMemory(MemoryAllocator* allocator)
{
    if (TlsfState* st = GetTlsf(allocator))
    {
        return st->freeBytes;
    }
    MemoryStats stats(allocator);
    return stats.total;
}

static inline unsigned int GetLargestFreeBlock(MemoryAllocator* allocator)
{
    if (TlsfState* st = GetTlsf(allocator))
    {
        return TlsfLargestFreeBlock(st);
    }
    MemoryStats stats(allocator);
    return stats.largest;
}

static inline void WriteFreeMemoryDump(MemoryAllocator* allocator, FILE* file)
{
    FreeBlockDumpCallback dump;
    dump.file = file;
    dump.total = 0;
    dump.count = 0;
    if (nlDebugFileIsValid(dump.file))
    {
        nlWriteLineDebug(dump.file, sFreeMemoryDumpHeader, false);
    }
    else
    {
        nlPrintf(sFreeMemoryDumpHeader);
    }

    if (TlsfState* st = GetTlsf(allocator))
    {
        u8* cur = st->arenaStart;
        while (cur < st->arenaEnd)
        {
            const u32 hdr = *reinterpret_cast<const u32*>(cur);
            const u32 sz = hdr & BLK_SIZE_MASK;
            if (sz < kTlsfMinBlockSize) break;
            if (hdr & BLK_FREE)
            {
                char line[512];
                nlSNPrintf(line, sizeof(line), "%4d| 0x%08x| %10d| \n", dump.count, static_cast<unsigned>(reinterpret_cast<unsigned long>(cur)), sz);
                line[511] = 0;
                if (nlDebugFileIsValid(dump.file))
                {
                    nlWriteLineDebug(dump.file, line, false);
                }
                else
                {
                    nlPrintf(line);
                }
                dump.count++;
                dump.total += sz;
            }
            cur += sz;
        }
    }
    else
    {
        nlWalkDLRing(allocator->m_free_block_list, &dump, &FreeBlockDumpCallback::Callback);
    }

    char buffer[512];
    nlSNPrintf(buffer, sizeof(buffer), sFreeMemoryDumpTotalFormat, dump.total);
    buffer[511] = 0;
    if (nlDebugFileIsValid(dump.file))
    {
        nlWriteLineDebug(dump.file, buffer, false);
    }
    else
    {
        nlPrintf(buffer);
    }

    if (nlDebugFileIsValid(file))
    {
        nlCloseFileDebug(file);
    }
}

static inline void DumpFreeBlocks(MemoryAllocator* allocator, const char* filename)
{
    FILE* file;
    if (filename == 0)
    {
        file = 0;
    }
    else
    {
        file = (FILE*)nlOpenFileDebug(filename, false, false);
    }
    WriteFreeMemoryDump(allocator, file);
}

static inline void ReportAllocationFailure(MemoryAllocator* allocator, unsigned long reqSize, unsigned int reqAlign)
{
    const char* filename;
    const unsigned int totalFree = GetTotalFreeMemory(allocator);
    const unsigned int largestFree = GetLargestFreeBlock(allocator);
    nlPrintf(sTotalFreeMemoryFormat, totalFree);
    nlPrintf(sLargestFreeBlockFormat, largestFree);
#ifdef NP_NATIVE
    if (NpFatalNote != 0)
    {
        char line[192];
        const char* name = "other";
        if (&StandardAllocator != 0 && allocator == &StandardAllocator) name = "Standard";
        else if (&VirtualAllocator != 0 && allocator == &VirtualAllocator) name = "Virtual";
        snprintf(line, sizeof(line), "alloc=%s(%p) req=%lu align=%u free=%u largest=%u tlsf=%d",
                 name, (const void*)allocator, reqSize, reqAlign, totalFree, largestFree,
                 GetTlsf(allocator) != 0 ? 1 : 0);
        NpFatalNote("game heap exhausted", __builtin_return_address(0), line);
    }
#else
    (void)reqSize;
    (void)reqAlign;
#endif

    filename = sFreePanicDumpFilename;
    DumpFreeBlocks(allocator, filename);
    nlBreak();
}

static inline void* InitializeAllocation(void* block, unsigned long size, u32 prefixSize, u32 suffixSize)
{
    void* result = (u8*)block + prefixSize;
    u32 header = size;
    if (prefixSize > 4)
    {
        header = size | 0x80000000;
        *(u32*)((u8*)result - 8) = prefixSize - 4;
    }
    u8* blockEnd = (u8*)result + size;
    if (suffixSize != 0)
    {
        header |= 0x40000000;
        *(u32*)((reinterpret_cast<uintptr_t>(blockEnd) + 3u) & ~static_cast<uintptr_t>(3u)) = suffixSize;
    }
    *(u32*)((u8*)result - 4) = header;
    return result;
}

#ifdef NP_NATIVE
// 1.3 smooth (the "alloc" part of a [hitch] line, renderer vgx_backend_gl.cpp HitchRecord): the free list is walked from its start on every allocation; this keeps the longest walk
// and the number of walks over 1000 blocks since the last NpAllocScanTake. Two counters written by the game thread and read, then cleared, by the back end's thread: a diagnostic, a
// lost update is no harm. It changes no allocation.
extern "C" {
volatile unsigned g_npAllocScanMax = 0, g_npAllocScanLong = 0;
unsigned NpAllocScanTake(unsigned* longWalks)
{
    const unsigned m = g_npAllocScanMax;
    if (longWalks) *longWalks = g_npAllocScanLong;
    g_npAllocScanMax = 0;
    g_npAllocScanLong = 0;
    return m;
}
}
#endif

void* MemoryAllocator::AllocateFromStart(unsigned long size, unsigned int alignment)
{
    if (TlsfState* st = GetTlsf(this))
    {
        if (size > 0x7FFFFFF0ul || alignment > 0x40000000u)
        {
            ReportAllocationFailure(this, size, alignment);
            return 0;
        }
        const u32 effAlign = EffectiveAlignment(alignment);
        if (effAlign == 0u)
        {
            ReportAllocationFailure(this, size, alignment);
            return 0;
        }
        const bool isPoT = (effAlign & (effAlign - 1u)) == 0u;
        u32 alignedSize = (static_cast<u32>(size) + 3u) & ~3u;
        if (alignedSize < kTlsfMinPayload)
        {
            alignedSize = kTlsfMinPayload;
        }

        // Worst-case needed block size: alignment padding adds at most (effAlign - 4) bytes on top of 4-byte header -> effAlign total.
        const u32 worstNeed = (effAlign < 0x7FFFFFFCu && alignedSize <= 0x7FFFFFFCu - effAlign)
                              ? (alignedSize + effAlign) : 0x7FFFFFFCu;
        int searchFl, searchSl;
        TlsfMappingSearch(worstNeed, searchFl, searchSl);

        TlsfFreeNode* cand = TlsfFindSuitable(st, searchFl, searchSl);
        u8* ptr = 0;
        u32 usedSize = 0;
        bool found = false;

        if (cand != 0)
        {
            // Preserve highBlock for AllocateFromEnd when another block in the same bin fits.
            if (cand == st->highBlock && TlsfGetNext(cand) != 0)
            {
                TlsfFreeNode* alt = TlsfGetNext(cand);
                if (TlsfFitsFromStart(alt, alignedSize, effAlign, isPoT, ptr, usedSize))
                {
                    cand = alt;
                    found = true;
                }
            }
            if (!found)
            {
                if (TlsfFitsFromStart(cand, alignedSize, effAlign, isPoT, ptr, usedSize))
                {
                    found = true;
                }
                else
                {
                    // Only reachable if worstNeed clamped at top bin (23, 3): scan that bin.
                    for (TlsfFreeNode* n = TlsfGetNext(cand); n != 0; n = TlsfGetNext(n))
                    {
                        if (TlsfFitsFromStart(n, alignedSize, effAlign, isPoT, ptr, usedSize))
                        {
                            cand = n;
                            found = true;
                            break;
                        }
                    }
                }
            }
        }

        if (!found)
        {
            // Tight-memory fallback: try highBlock first, then scan floor bins in [alignedSize+4 .. worstNeed].
            if (st->highBlock != 0 && TlsfFitsFromStart(st->highBlock, alignedSize, effAlign, isPoT, ptr, usedSize))
            {
                cand = st->highBlock;
                found = true;
            }
            else if (st->flBitmap != 0u)
            {
#ifdef NP_NATIVE
                unsigned scanned = 0;
#endif
                int minFl, minSl, maxFl, maxSl;
                TlsfMappingInsert(alignedSize + 4u, minFl, minSl);
                TlsfMappingInsert(worstNeed, maxFl, maxSl);
                for (int fl = minFl; fl <= maxFl && !found; ++fl)
                {
                    if ((st->flBitmap & (1u << fl)) == 0u) continue;
                    const int slLo = (fl == minFl) ? minSl : 0;
                    const int slHi = (fl == maxFl) ? maxSl : (TLSF_SL_COUNT - 1);
                    for (int sl = slLo; sl <= slHi && !found; ++sl)
                    {
                        if ((st->slBitmap[fl] & (1u << sl)) == 0u) continue;
                        for (TlsfFreeNode* n = st->bins[fl][sl]; n != 0; n = TlsfGetNext(n))
                        {
                            if (TlsfFitsFromStart(n, alignedSize, effAlign, isPoT, ptr, usedSize))
                            {
                                cand = n;
                                found = true;
                                break;
                            }
#ifdef NP_NATIVE
                            ++scanned;
#endif
                        }
                    }
                }
#ifdef NP_NATIVE
                if (scanned > 1000u)
                {
                    ++g_npAllocScanLong;
                    if (scanned > g_npAllocScanMax) g_npAllocScanMax = scanned;
                }
#endif
            }
        }

        if (!found)
        {
            ReportAllocationFailure(this, size, alignment);
            return 0;
        }

        TlsfRemove(st, cand);
        u8* blk = reinterpret_cast<u8*>(cand);
        u32 blockSize = cand->hdr & BLK_SIZE_MASK;
        u32 prefix = static_cast<u32>(ptr - blk);
        u8* allocBlk = blk;
        u32 allocPrevFree = 0u;

        // Split leading slack if it can form a free block (>= sizeof(TlsfFreeNode)) before the 4-byte header.
        if (prefix >= kTlsfMinBlockSize + 4u)
        {
            const u32 leadSize = prefix - 4u;
            TlsfInsertFreeBlock(st, blk, leadSize);
            allocBlk = ptr - 4u;
            allocPrevFree = BLK_PREV_FREE;
            blockSize -= leadSize;
            prefix = 4u;
        }

        const u32 allocUsed = prefix + alignedSize;
        const u32 trailSize = blockSize - allocUsed;
        u32 allocSize;
        if (trailSize >= kTlsfMinBlockSize)
        {
            allocSize = allocUsed;
            u8* trailBlk = allocBlk + allocSize;
            TlsfInsertFreeBlock(st, trailBlk, trailSize);
            u8* afterTrail = trailBlk + trailSize;
            if (afterTrail < st->arenaEnd)
            {
                *reinterpret_cast<u32*>(afterTrail) |= BLK_PREV_FREE;
            }
        }
        else
        {
            allocSize = blockSize;
            u8* afterAlloc = allocBlk + allocSize;
            if (afterAlloc < st->arenaEnd)
            {
                *reinterpret_cast<u32*>(afterAlloc) &= ~BLK_PREV_FREE;
            }
        }

        *reinterpret_cast<u32*>(allocBlk) = allocSize | allocPrevFree;
        if (prefix > 4u)
        {
            *reinterpret_cast<u32*>(ptr - 4u) = prefix | BLK_HAS_PREFIX;
        }

        m_allocation_count++;
        if (TlsfCheckEnabled()) TlsfVerify(st);
        return ptr;
    }

#ifdef NP_NATIVE
    unsigned scanned = 0;
#endif
    FreeBlockList* start = nlDLRingGetStart(m_free_block_list);
    FreeBlockList* cur = start;
    u32 alignedSize = (size + 3) & ~3u;
    u32 prefix;
    u32 usedSize;
    u32 blockSize;
    // MSC_ALLOC_MASK (np/overlap.h): nlAlignUp is value % alignment (a software divide on the Cortex-A9, once per block that is big enough, the whole free list
    // from the start on each allocation). For a nonzero power of two a is (v + a - 1) & ~(a - 1) the same number for every v, wrap-around included
    // (v - v % a + a when v % a != 0, v otherwise; 2^32 is a multiple of a).
    const u32 alignMask = alignment - 1;
    const bool maskAlign = NpAllocMask() != 0 && alignment != 0 && (alignment & alignMask) == 0;

    for (;;)
    {
        blockSize = cur->m_size;
        if (blockSize > alignedSize)
        {
#if UINTPTR_MAX <= 0xFFFFFFFFu
            u32 address = maskAlign ? (((u32)cur + 4 + alignMask) & ~alignMask) : nlAlignUp((u32)cur + 4, alignment);
            prefix = address - (u32)cur;
#else
            uintptr_t curAddr = reinterpret_cast<uintptr_t>(cur);
            uintptr_t address = maskAlign ? ((curAddr + 4u + alignMask) & ~static_cast<uintptr_t>(alignMask))
                                          : (curAddr + 4u + (((curAddr + 4u) % alignment) ? (alignment - ((curAddr + 4u) % alignment)) : 0u));
            prefix = static_cast<u32>(address - curAddr);
#endif
            usedSize = prefix + alignedSize;
            if (usedSize <= blockSize)
            {
                break;
            }
        }

#ifdef NP_NATIVE
        ++scanned;
#endif
        cur = cur->m_next;
        if (cur == start)
        {
            ReportAllocationFailure(this, size, alignment);
        }
    }

#ifdef NP_NATIVE
    if (scanned > 1000)
    {
        ++g_npAllocScanLong;
        if (scanned > g_npAllocScanMax) g_npAllocScanMax = scanned;
    }
#endif
    FreeBlockList* prev = cur->m_prev;
    if (cur->m_next == cur)
    {
        m_free_block_list = 0;
    }
    else
    {
        cur->m_prev->m_next = cur->m_next;
        cur->m_next->m_prev = cur->m_prev;
        if (m_free_block_list == cur)
        {
            m_free_block_list = cur->m_prev;
        }
    }

    u32 remaining = cur->m_size - usedSize;
    if (remaining > sizeof(FreeBlockList))
    {
        FreeBlockList* newFree = (FreeBlockList*)((u8*)cur + usedSize);
        newFree->m_size = remaining;
        if (m_free_block_list == 0 || cur == start)
        {
            FreeBlockList* head = m_free_block_list;
            if (head == 0)
            {
                m_free_block_list = newFree;
                newFree->m_next = newFree;
                newFree->m_prev = newFree;
            }
            else
            {
                head->m_next->m_prev = newFree;
                newFree->m_next = head->m_next;
                newFree->m_prev = head;
                head->m_next = newFree;
            }
        }
        else
        {
            prev->m_next->m_prev = newFree;
            newFree->m_next = prev->m_next;
            newFree->m_prev = prev;
            prev->m_next = newFree;
            if (m_free_block_list == prev)
            {
                m_free_block_list = newFree;
            }
        }
        cur->m_size = usedSize;
    }

    void* result = InitializeAllocation(cur, size, prefix, cur->m_size - usedSize);
    m_allocation_count++;
    return result;
}

static inline void* AllocateFromBlockEnd(FreeBlockList** freeBlocks, FreeBlockList* block, unsigned long size,
    uintptr_t address, u32 requestSize)
{
    u32 remaining = block->m_size - requestSize;
    u32 prefixSize = 4;
    if (remaining > sizeof(FreeBlockList))
    {
        block->m_size = remaining;
    }
    else
    {
        prefixSize = remaining + 4;
        nlDLRingRemove(freeBlocks, block);
    }
    return InitializeAllocation(reinterpret_cast<void*>(address - prefixSize), size, prefixSize, requestSize - ((size + 3) & ~3u) - 4);
}

void* MemoryAllocator::AllocateFromEnd(unsigned long size, unsigned int alignment)
{
    if (TlsfState* st = GetTlsf(this))
    {
        if (size > 0x7FFFFFF0ul || alignment > 0x40000000u)
        {
            ReportAllocationFailure(this, size, alignment);
            return 0;
        }
        const u32 effAlign = EffectiveAlignment(alignment);
        if (effAlign == 0u)
        {
            ReportAllocationFailure(this, size, alignment);
            return 0;
        }
        const bool isPoT = (effAlign & (effAlign - 1u)) == 0u;
        u32 alignedSize = (static_cast<u32>(size) + 3u) & ~3u;
        if (alignedSize < kTlsfMinPayload)
        {
            alignedSize = kTlsfMinPayload;
        }

        TlsfFreeNode* cand = 0;
        u8* ptr = 0;
        bool found = false;
        u8* const arenaMid = st->arenaStart + (static_cast<uintptr_t>(st->arenaEnd - st->arenaStart) >> 1);

        // O(1) >99% fast path: try highest-address free block first when it lies in the upper half of the arena.
        if (st->highBlock != 0 &&
            reinterpret_cast<u8*>(st->highBlock) >= arenaMid &&
            TlsfFitsFromEnd(st->highBlock, alignedSize, effAlign, isPoT, ptr))
        {
            cand = st->highBlock;
            found = true;
        }
        else if (st->flBitmap != 0u)
        {
            // Fallback: O(1) descending scan from highest non-empty TLSF bin (prevents a lower-half highBlock
            // created after top consumption from routing end allocations to the bottom while upper blocks exist).
            u8* highPtr = 0;
            const bool highFits = (st->highBlock != 0) && TlsfFitsFromEnd(st->highBlock, alignedSize, effAlign, isPoT, highPtr);

            int minFl, minSl;
            TlsfMappingInsert(alignedSize + 4u, minFl, minSl);
            const int hiFl = 31 - __builtin_clz(st->flBitmap);
            for (int fl = hiFl; fl >= minFl && !found; --fl)
            {
                if ((st->flBitmap & (1u << fl)) == 0u) continue;
                const int slLo = (fl == minFl) ? minSl : 0;
                const int slHi = 31 - __builtin_clz(static_cast<u32>(st->slBitmap[fl]));
                for (int sl = slHi; sl >= slLo && !found; --sl)
                {
                    if ((st->slBitmap[fl] & (1u << sl)) == 0u) continue;
                    for (TlsfFreeNode* n = st->bins[fl][sl]; n != 0; n = TlsfGetNext(n))
                    {
                        u8* candPtr = 0;
                        if (TlsfFitsFromEnd(n, alignedSize, effAlign, isPoT, candPtr))
                        {
                            cand = n;
                            ptr = candPtr;
                            found = true;
                            break;
                        }
                    }
                }
            }
            if (highFits && (!found || reinterpret_cast<uintptr_t>(st->highBlock) > reinterpret_cast<uintptr_t>(cand)))
            {
                cand = st->highBlock;
                ptr = highPtr;
                found = true;
            }
        }

        if (!found)
        {
            ReportAllocationFailure(this, size, alignment);
            return 0;
        }

        TlsfRemove(st, cand);
        u8* blk = reinterpret_cast<u8*>(cand);
        const u32 blockSize = cand->hdr & BLK_SIZE_MASK;
        u8* blkEnd = blk + blockSize;
        const u32 leadSpan = static_cast<u32>(ptr - blk);

        u8* allocBlk;
        u32 allocPrevFree;
        u32 prefix;

        // Leave low remainder intact when >= sizeof(TlsfFreeNode).
        if (leadSpan >= kTlsfMinBlockSize + 4u)
        {
            const u32 lowRemSize = leadSpan - 4u;
            TlsfInsertFreeBlock(st, blk, lowRemSize);
            allocBlk = ptr - 4u;
            allocPrevFree = BLK_PREV_FREE;
            prefix = 4u;
        }
        else
        {
            allocBlk = blk;
            allocPrevFree = 0u;
            prefix = leadSpan;
        }

        // Split trailing alignment slack at the high end if >= sizeof(TlsfFreeNode).
        u8* allocEnd = ptr + alignedSize;
        const u32 trailSize = static_cast<u32>(blkEnd - allocEnd);
        u32 allocSize;
        if (trailSize >= kTlsfMinBlockSize)
        {
            allocSize = static_cast<u32>(allocEnd - allocBlk);
            TlsfInsertFreeBlock(st, allocEnd, trailSize);
            if (blkEnd < st->arenaEnd)
            {
                *reinterpret_cast<u32*>(blkEnd) |= BLK_PREV_FREE;
            }
        }
        else
        {
            allocSize = static_cast<u32>(blkEnd - allocBlk);
            if (blkEnd < st->arenaEnd)
            {
                *reinterpret_cast<u32*>(blkEnd) &= ~BLK_PREV_FREE;
            }
        }

        *reinterpret_cast<u32*>(allocBlk) = allocSize | allocPrevFree;
        if (prefix > 4u)
        {
            *reinterpret_cast<u32*>(ptr - 4u) = prefix | BLK_HAS_PREFIX;
        }

        m_allocation_count++;
        if (TlsfCheckEnabled()) TlsfVerify(st);
        return ptr;
    }

    FreeBlockList* end = nlDLRingGetEnd(m_free_block_list);
    u32 alignedSize = (size + 3) & ~3u;
    uintptr_t alignMask = ~static_cast<uintptr_t>(alignment - 1u);
    FreeBlockList* cur = end;
    u32 blockSize;
    uintptr_t offset;
    u32 requestSize;

    for (;;)
    {
        blockSize = cur->m_size;
        if (blockSize > alignedSize)
        {
            uintptr_t endAddress = reinterpret_cast<uintptr_t>(cur) + blockSize;
            uintptr_t delta = endAddress - alignedSize;
            offset = delta & alignMask;
            requestSize = static_cast<u32>(endAddress - offset) + 4u;
            if (requestSize <= blockSize)
            {
                break;
            }
        }

        cur = cur->m_next;
        if (cur == end)
        {
            ReportAllocationFailure(this, size, alignment);
        }
    }

    void* result = AllocateFromBlockEnd(&m_free_block_list, cur, size, offset, requestSize);
    m_allocation_count++;
    return result;
}

void MemoryAllocator::Free(void* p)
{
    if (p == 0)
    {
        return;
    }

    if (TlsfState* st = GetTlsf(this))
    {
        u8* ptr = reinterpret_cast<u8*>(p);
        const u32 tag = *reinterpret_cast<const u32*>(ptr - 4u);
        u8* blk;
        u32 hdr;
        if (tag & BLK_HAS_PREFIX)
        {
            const u32 offset = tag & 0x7FFFFFFFu;
            blk = ptr - offset;
            hdr = *reinterpret_cast<const u32*>(blk);
        }
        else
        {
            blk = ptr - 4u;
            hdr = tag;
        }
        const u32 totalSize = hdr & BLK_SIZE_MASK;
        const u32 prevFree = hdr & BLK_PREV_FREE;
        TlsfFreeBlock(st, blk, totalSize, prevFree);
        if (TlsfCheckEnabled()) TlsfVerify(st);
        return;
    }

    FreeBlockList* block = (FreeBlockList*)((u8*)p - 4);
    s32 size;
    s32 header;
    header = *(u32*)block;
    size = header & 0x3FFFFFFF;
    size = (size + 3) & 0xFFFFFFFC;
    if (header & 0x40000000)
    {
        size += *(u32*)((u8*)p + size);
    }
    size += 4;
    if (header & 0x80000000)
    {
        u32 offset = *(u32*)((u8*)block - 4);
        block = (FreeBlockList*)((u8*)block - offset);
        size += offset;
    }
    AddBlock(block, size);
}

void* MemoryAllocator::Allocate(unsigned long size, unsigned int alignment, bool fromEnd)
{
    if (alignment < 4)
    {
        alignment = 4;
    }
    if (GetTlsf(this) != 0)
    {
        if (size < kTlsfMinPayload)
        {
            size = kTlsfMinPayload;
        }
    }
    else if (size < sizeof(FreeBlockList))
    {
        size = sizeof(FreeBlockList);
    }
    if (fromEnd)
    {
        return AllocateFromEnd(size, alignment);
    }
    return AllocateFromStart(size, alignment);
}

void MemoryAllocator::Initialize(void* memory, unsigned int size)
{
    m_allocation_count = 0;
    m_memory = memory;
    m_memory_size = size;
    m_10 = 0x40000000;
    m_14 = 0x40000000;
    if (TlsfEnabled())
    {
        TlsfState* st = TlsfAcquireSlot(this);
        if (st != 0)
        {
            m_free_block_list = reinterpret_cast<FreeBlockList*>(st);
            TlsfInitArena(st, memory, size);
            if (TlsfCheckEnabled()) TlsfVerify(st);
            return;
        }
    }
    TlsfReleaseSlot(this);
    m_free_block_list = 0;
    AddBlock(memory, size);
}

void MemoryAllocator::AddBlock(void* memory, unsigned int size)
{
    if (TlsfState* st = GetTlsf(this))
    {
        if (st->arenaStart == 0 || st->arenaEnd == st->arenaStart)
        {
            TlsfInitArena(st, memory, size);
            if (TlsfCheckEnabled()) TlsfVerify(st);
            return;
        }
        const uintptr_t rawAddr = reinterpret_cast<uintptr_t>(memory);
        const uintptr_t alignedAddr = (rawAddr + 3u) & ~static_cast<uintptr_t>(3u);
        if (alignedAddr < rawAddr)
        {
            return;
        }
        const uintptr_t leadAdj = alignedAddr - rawAddr;
        if (static_cast<uintptr_t>(size) <= leadAdj)
        {
            return;
        }
        const u32 sz = static_cast<u32>((static_cast<uintptr_t>(size) - leadAdj) & ~static_cast<uintptr_t>(3u));
        u8* blk = reinterpret_cast<u8*>(alignedAddr);
        if (sz < kTlsfMinBlockSize || blk < st->arenaStart || blk >= st->arenaEnd)
        {
            return;
        }
        if (static_cast<uintptr_t>(st->arenaEnd - blk) < static_cast<uintptr_t>(sz))
        {
            return;
        }
        u32 prevFree = 0u;
        if (blk > st->arenaStart)
        {
            u8* cur = st->arenaStart;
            while (cur < blk)
            {
                const u32 h = *reinterpret_cast<const u32*>(cur);
                const u32 csz = h & BLK_SIZE_MASK;
                if (csz < kTlsfMinBlockSize) break;
                if (static_cast<uintptr_t>(blk - cur) == static_cast<uintptr_t>(csz))
                {
                    if (h & BLK_FREE) prevFree = BLK_PREV_FREE;
                    break;
                }
                if (static_cast<uintptr_t>(blk - cur) < static_cast<uintptr_t>(csz)) break;
                cur += csz;
            }
        }
        TlsfFreeBlock(st, blk, sz, prevFree);
        if (TlsfCheckEnabled()) TlsfVerify(st);
        return;
    }

    FreeBlockList* block = (FreeBlockList*)memory;
    block->m_size = size;
    FreeBlockList* start = m_free_block_list == 0 ? 0 : m_free_block_list->m_next;
    if (start > block || start == 0)
    {
        FreeBlockList* head = m_free_block_list;
        if (head == 0)
        {
            m_free_block_list = block;
            block->m_next = block;
            block->m_prev = block;
        }
        else
        {
            head->m_next->m_prev = block;
            block->m_next = head->m_next;
            block->m_prev = head;
            head->m_next = block;
        }
    }
    else
    {
        FreeBlockList* iter = start->m_next;
        while (iter != start)
        {
            if (iter > block)
            {
                break;
            }
            iter = iter->m_next;
        }
        FreeBlockList* after = iter->m_prev;
        after->m_next->m_prev = block;
        block->m_next = after->m_next;
        block->m_prev = after;
        after->m_next = block;
        if (m_free_block_list == after)
        {
            m_free_block_list = block;
        }
    }

    FreeBlockList* next = block->m_next;
    if (next > block && (u8*)block + block->m_size == (u8*)next)
    {
        block->m_size += next->m_size;
        if (next->m_next == next)
        {
            m_free_block_list = 0;
        }
        else
        {
            next->m_prev->m_next = next->m_next;
            next->m_next->m_prev = next->m_prev;
            if (m_free_block_list == next)
            {
                m_free_block_list = next->m_prev;
            }
        }
    }

    FreeBlockList* prev = block->m_prev;
    if (prev < block && (u8*)prev + prev->m_size == (u8*)block)
    {
        prev->m_size += block->m_size;
        if (block->m_next == block)
        {
            m_free_block_list = 0;
        }
        else
        {
            block->m_prev->m_next = block->m_next;
            block->m_next->m_prev = block->m_prev;
            if (m_free_block_list == block)
            {
                m_free_block_list = block->m_prev;
            }
        }
    }
}

void MemoryStatsCallback::Callback(FreeBlockList* block)
{
    stats->total += block->m_size;
    u32 largest = stats->largest;
    if (block->m_size >= largest)
    {
        largest = block->m_size;
    }
    stats->largest = largest;
    stats->count++;
}

unsigned int MemoryAllocator::TotalFreeMemory()
{
    if (TlsfState* st = GetTlsf(this))
    {
        return st->freeBytes;
    }
    MemoryStats stats(this);
    return stats.total;
}

unsigned int MemoryAllocator::LargestFreeBlock()
{
    if (TlsfState* st = GetTlsf(this))
    {
        return TlsfLargestFreeBlock(st);
    }
    MemoryStats stats(this);
    return stats.largest;
}

char sFreeMemoryDumpHeader[] = "count   address     size        allocNum    file(line)  description \n";
char sFreeMemoryDumpTotalFormat[] = "Total free memory: %d\n";

void FreeBlockDumpCallback::Callback(FreeBlockList* block)
{
    char buffer[512];
    nlSNPrintf(buffer, sizeof(buffer), "%4d| 0x%08x| %10d| \n", count, static_cast<unsigned>(reinterpret_cast<unsigned long>(block)), block->m_size);
    buffer[511] = 0;
    if (nlDebugFileIsValid(file))
    {
        nlWriteLineDebug(file, buffer, false);
    }
    else
    {
        nlPrintf(buffer);
    }
    u32 newCount = count + 1;
    u32 newTotal = total + block->m_size;
    count = newCount;
    total = newTotal;
}
