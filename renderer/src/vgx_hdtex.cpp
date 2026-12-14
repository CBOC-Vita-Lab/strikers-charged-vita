// HD texture replacement (see vgx_hdtex.h; pack format: tools/hdtex/README.md). Ported from the Galaxy port (1.1): the
// character textures of Strikers, 2x, made from the owner's own game files.
//
// The pack's index is read once at start-up. When the texture cache uploads a guest texture
// (first bind, or its bytes changed), Replace() is asked: if the texture's format and size occur
// in the pack, its level-0 texels (and palette) are hashed and looked up; a hit hands the back
// end the pack's image (DXT1/DXT5 with its own mip chain) in place of the decoded original.
// Never consulted for EFB copies (the cache answers those before), and never per frame.
// The guest-visible dimensions (TEV texel sizes, texture matrices) stay the original ones: only
// the back-end texture is larger.
#include "vgx_hdtex.h"
#include "vgx_state.h"
#include "vgx_texdecode.h"

#define XXH_INLINE_ALL
#include <xxhash.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__vita__)
extern "C" unsigned long long sceKernelGetProcessTimeWide(void);
#endif

#if defined(__vita__) || defined(__VGX_VITA__)
extern "C" FILE* np_boot_fopen(const char* path, const char* mode, const char* what) __attribute__((weak));   // platform/vita/include/np_boot_io.h
#endif

namespace vgx::hdtex {

namespace {

constexpr uint8_t kPackDxt1 = 1, kPackDxt5 = 3;

#pragma pack(push, 1)
struct PackHeader {
    char magic[4];       // "HDTX"
    uint32_t version;    // 1
    uint32_t count;      // index entries
    uint32_t indexOff;   // PackEntry[count], sorted by key
    uint32_t namesOff;   // NUL-terminated names (for the log)
    uint32_t dataOff;
    uint32_t fileSize;
    uint32_t reserved;
};
struct PackEntry {
    uint64_t key;        // HdKey() of the original
    uint32_t off, size;  // all levels, level 0 first, each a whole number of 4x4 blocks
    uint16_t w, h;       // level 0 of the replacement
    uint16_t origW, origH;
    uint8_t format;      // kPackDxt1 / kPackDxt5
    uint8_t levels;      // down to 1x1
    uint8_t origFmt;     // GX texture format of the original
    uint8_t flags;       // bit 0: has alpha
    uint32_t nameOff;    // into the names
};
#pragma pack(pop)
static_assert(sizeof(PackHeader) == 32 && sizeof(PackEntry) == 32, "pack layout");

void (*g_log)(const char*, ...) __attribute__((format(printf, 1, 2))) = nullptr;
int g_mode = 0; // 0 off, 1 replace, 2 dry run
int g_requested = 1; // MSC_HDTEX as read (the run header: a missing pack leaves g_mode 0 without the switch being off)
FILE* g_file = nullptr;
std::string g_path;
PackHeader g_header{};
uint64_t g_indexHash = 0;
char g_readBuffer[16 * 1024]; // one file owner: boot, then either the reader or synchronous uploads
std::vector<PackEntry> g_index;
std::vector<uint64_t> g_shapes; // sorted ShapeKey()s of the originals: the filter in front of the hash
std::vector<char> g_names;
std::vector<uint8_t> g_preload; // the whole pack, when MSC_HDTEX_PRELOAD allows
uint64_t g_budget = 16ull << 20;
uint8_t g_mipFilter = FILT_LIN_MIP_NEAR;
long g_logLeft = 48;
std::atomic<uint64_t> g_hashed{0}, g_hits{0}, g_refused{0}, g_bytesRead{0}, g_lookupNs{0}, g_readNs{0}, g_readMaxNs{0}, g_peakLive{0};

inline uint64_t ShapeKey(uint32_t fmt, uint32_t w, uint32_t h) { return (static_cast<uint64_t>(fmt) << 32) | (w << 16) | h; }

// Must match tex_key() in tools/hdtex/build_pack.py.
inline uint64_t HdKey(const uint8_t* level0, uint32_t bytes, uint32_t fmt, uint32_t w, uint32_t h, const uint8_t* tlut, uint32_t tlutBytes) {
    uint64_t k = XXH3_64bits_withSeed(level0, bytes, static_cast<uint64_t>(fmt) | (static_cast<uint64_t>(w) << 8) | (static_cast<uint64_t>(h) << 20));
    if (tlut && tlutBytes) k = XXH3_64bits_withSeed(tlut, tlutBytes, k);
    return k;
}

inline uint64_t NowNs() {
#if defined(__vita__)
    return static_cast<uint64_t>(sceKernelGetProcessTimeWide()) * 1000ull;   // (steady_clock is ~6 us on the console; Replace() reads it twice per candidate upload)
#else
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

inline uint32_t BlockBytes(uint8_t format) { return format == kPackDxt5 ? 16u : 8u; }
inline uint32_t LevelBytes(uint8_t format, uint32_t w, uint32_t h) { return ((w + 3) / 4) * ((h + 3) / 4) * BlockBytes(format); }

const char* NameOf(const PackEntry& e) {
    return e.nameOff < g_names.size() ? &g_names[e.nameOff] : "?";
}

void Note(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Note(const char* fmt, ...) {
    char buf[320];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_log) g_log("%s", buf);
    else std::fprintf(stderr, "%s\n", buf);
}

bool ReadHeader(FILE* file, PackHeader& h) {
    // Avoid newlib's small default refill size on the memory card. Only one stream
    // uses this buffer; on failure it is closed before the next one is opened.
    std::setvbuf(file, g_readBuffer, _IOFBF, sizeof g_readBuffer);
    return std::fread(&h, sizeof h, 1, file) == 1 && !std::memcmp(h.magic, "HDTX", 4) && h.version == 1 &&
           h.count < 65536 && h.indexOff >= sizeof h &&
           h.namesOff >= static_cast<uint64_t>(h.indexOff) + h.count * sizeof(PackEntry) &&
           h.dataOff >= h.namesOff && h.fileSize >= h.dataOff && h.fileSize <= 0x7fffffffu &&
           std::fseek(file, 0, SEEK_END) == 0 && std::ftell(file) == static_cast<long>(h.fileSize);
}

bool SamePack(FILE* file) {
    PackHeader h{};
    if (!ReadHeader(file, h) || std::memcmp(&h, &g_header, sizeof h) ||
        std::fseek(file, static_cast<long>(h.indexOff), SEEK_SET) != 0) return false;
    // g_index no longer contains the excluded eye frames. Compare all on-disk
    // entries against their original hash without allocating a second index.
    XXH3_state_t hash;
    XXH3_INITSTATE(&hash);
    XXH3_64bits_reset(&hash);
    uint8_t chunk[2048];
    for (size_t left = h.count * sizeof(PackEntry); left;) {
        const size_t n = std::min(left, sizeof chunk);
        if (std::fread(chunk, 1, n, file) != n) return false;
        XXH3_64bits_update(&hash, chunk, n);
        left -= n;
    }
    return XXH3_64bits_digest(&hash) == g_indexHash;
}

bool ReadAt(uint32_t off, void* dst, uint32_t n) {
    // Suspend can invalidate the card handle. Retry a failed seek or short
    // read once, here on the owning thread, never inside the power callback.
    auto read = [&] {
        return std::fseek(g_file, static_cast<long>(off), SEEK_SET) == 0 && std::fread(dst, 1, n, g_file) == n;
    };
    if (g_file) {
        if (read()) return true;
        std::fclose(g_file);
    }
    g_file = std::fopen(g_path.c_str(), "rb");
    if (!g_file) return false;
    if (SamePack(g_file) && read()) {
        Note("hdtex: recovered texture stream after a failed read");
        return true;
    }
    std::fclose(g_file);
    g_file = nullptr;
    return false;
}

using Levels = decltype(TexUpload::levels);
void SplitLevels(const PackEntry& e, const uint8_t* src, uint32_t levels, Levels& out) {
    out.clear();
    out.reserve(levels);
    for (uint32_t l = 0, lw = e.w, lh = e.h; l < levels; ++l) {
        const uint32_t n = LevelBytes(e.format, lw, lh);
        out.emplace_back(src, src + n);
        src += n;
        lw = lw > 1 ? lw >> 1 : 1;
        lh = lh > 1 ? lh >> 1 : 1;
    }
}

// 1.1 (Strikers): the pack is too big to preload (37 MiB), and a read from the memory card on the player thread took 5-51 ms
// (console log), a hitch at the first sight of every character. Reads go to a reader thread instead: the first upload uses the
// original and says the replacement is on its way (2); when the data is in, the texture cache uploads the texture again and the
// replacement takes its place, a few frames later. MSC_HDTEX_ASYNC=0: read on the player thread as the Galaxy port does.
struct Slot {
    std::atomic<uint8_t> state{0};   // 0 nothing, 1 queued, 2 data ready, 3 read failed
    Levels mips;                     // prepared on the reader, moved to the upload after state 2
    uint32_t bytes = 0, levels = 0;
};
std::unique_ptr<Slot[]> g_slots;
bool g_async = false;
std::mutex g_qMutex;
std::condition_variable g_qCv;
std::deque<uint32_t> g_queue;
struct Reader {
    std::thread worker;
    bool stop = false;
    ~Reader() {
        if (worker.joinable()) {
            {
                std::lock_guard<std::mutex> lk(g_qMutex);
                stop = true;
            }
            g_qCv.notify_one();
            worker.join();
        }
        if (g_file) std::fclose(g_file);
    }
} g_reader; // stop before the queue, condition variable and slots are destroyed

void ReaderLoop() {
    for (;;) {
        uint32_t idx;
        {
            std::unique_lock<std::mutex> lk(g_qMutex);
            g_qCv.wait(lk, [] { return g_reader.stop || !g_queue.empty(); });
            if (g_reader.stop) return;
            idx = g_queue.front();
            g_queue.pop_front();
        }
        Slot& sl = g_slots[idx];
        const PackEntry& e = g_index[idx];
        const uint64_t t0 = NowNs();
        std::vector<uint8_t> blob(sl.bytes);
        const bool ok = ReadAt(e.off, blob.data(), sl.bytes);
        const uint64_t rd = NowNs() - t0;
        g_readNs.fetch_add(rd, std::memory_order_relaxed);
        if (rd > g_readMaxNs.load(std::memory_order_relaxed)) g_readMaxNs.store(rd, std::memory_order_relaxed);
        if (!ok) {
            Note("hdtex: %s: read failed (offset %u, %u bytes)", NameOf(e), e.off, sl.bytes);
            sl.state.store(3, std::memory_order_release);
            continue;
        }
        SplitLevels(e, blob.data(), sl.levels, sl.mips);
        g_bytesRead.fetch_add(sl.bytes, std::memory_order_relaxed);
        sl.state.store(2, std::memory_order_release);
    }
}

bool Ready(uint32_t idx) {
    // More than one cache entry may await the same slot. If another took
    // the result (state 0), let this one queue a fresh read instead of hanging.
    return g_slots && idx < g_index.size() && g_slots[idx].state.load(std::memory_order_acquire) != 1;
}

// The texture cache's hook (player thread): 0 not replaced, 1 replaced (`up` filled), 2 on its way (*wait: ask Ready(*wait)).
int Replace(const TexReplaceQuery& q, TexUpload& up, uint32_t* wait) {
    // (a dozen shapes: a few compares for the uploads that cannot be in the pack, not timed)
    if (!std::binary_search(g_shapes.begin(), g_shapes.end(), ShapeKey(q.fmt, q.width, q.height))) return 0;
    const uint64_t t0 = NowNs();
    g_hashed.fetch_add(1, std::memory_order_relaxed);
    const uint64_t key = HdKey(q.data, TexLevelSize(q.width, q.height, q.fmt), q.fmt, q.width, q.height, q.tlut, q.tlutBytes);
    auto it = std::lower_bound(g_index.begin(), g_index.end(), key, [](const PackEntry& e, uint64_t k) { return e.key < k; });
    const uint64_t t1 = NowNs();
    g_lookupNs.fetch_add(t1 - t0, std::memory_order_relaxed);
    if (it == g_index.end() || it->key != key || it->origW != q.width || it->origH != q.height || it->origFmt != q.fmt) return 0;
    const PackEntry& e = *it;
    const uint32_t idx = static_cast<uint32_t>(it - g_index.begin());
    // The levels to hand over: all of them, or (a back end that cannot take compressed levels
    // below one block: Caps::mipClamp, the Vita) down to the last level of at least 4x4.
    uint32_t levels = 1, bytes = LevelBytes(e.format, e.w, e.h);
    for (uint32_t lw = e.w, lh = e.h; levels < e.levels; ++levels) {
        if (q.mipClamp && ((lw >> 1) < 4 || (lh >> 1) < 4)) break;
        lw = lw > 1 ? lw >> 1 : 1;
        lh = lh > 1 ? lh >> 1 : 1;
        bytes += LevelBytes(e.format, lw, lh);
    }
    if (bytes > e.size) {
        Note("hdtex: %s: entry smaller than its levels (%u < %u bytes): pack damaged, not used", NameOf(e), e.size, bytes);
        return 0;
    }
    if (q.liveBytes + bytes > g_budget) {
        if (g_refused.fetch_add(1, std::memory_order_relaxed) < 8)
            Note("hdtex: %s not replaced: %llu KiB of HD textures alive, budget %llu KiB (MSC_HDTEX_BUDGET)", NameOf(e),
                 static_cast<unsigned long long>(q.liveBytes >> 10), static_cast<unsigned long long>(g_budget >> 10));
        return 0;
    }
    if (g_mode == 2) {
        g_hits.fetch_add(1, std::memory_order_relaxed);
        if (g_logLeft > 0) { --g_logLeft; Note("hdtex: %s %ux%u -> %ux%u (dry run)", NameOf(e), q.width, q.height, e.w, e.h); }
        return 0;
    }
    if (g_async) {
        Slot& sl = g_slots[idx];
        const uint8_t st = sl.state.load(std::memory_order_acquire);
        if (st == 3) {
            sl.state.store(0, std::memory_order_relaxed); // fail this upload, not every future request
            return 0;
        }
        // A queued slot belongs to the reader until state 2. A second
        // requester can use different mip limits; recheck on consumption.
        if (st == 0 || (st == 2 && (sl.bytes != bytes || sl.levels != levels))) {
            if (st == 2) sl.mips.clear();
            sl.bytes = bytes;
            sl.levels = levels;
            sl.state.store(1, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lk(g_qMutex);
                g_queue.push_back(idx);
            }
            g_qCv.notify_one();
            *wait = idx;
            return 2;
        }
        if (st == 1) { *wait = idx; return 2; }
        // ready: hand it over, and give the memory back (a later upload of the texture reads it again)
        up.levels = std::move(sl.mips);
        sl.state.store(0, std::memory_order_relaxed);
        if (g_logLeft > 0) {
            --g_logLeft;
            Note("hdtex: %s %ux%u -> %ux%u %s, %u levels, %u KiB (read on the reader thread)", NameOf(e), q.width, q.height, e.w, e.h,
                 e.format == kPackDxt5 ? "DXT5" : "DXT1", levels, bytes >> 10);
        }
    } else {
        std::vector<uint8_t> blob;
        if (g_preload.empty()) blob.resize(bytes);
        const bool ok = !g_preload.empty() || ReadAt(e.off, blob.data(), bytes);
        const uint64_t rd = NowNs() - t1;
        if (ok && g_logLeft > 0) {   // (with the read time: the pack is read on first use when it is too big to preload)
            --g_logLeft;
            Note("hdtex: %s %ux%u -> %ux%u %s, %u levels, %u KiB, read in %.1f ms", NameOf(e), q.width, q.height, e.w, e.h, e.format == kPackDxt5 ? "DXT5" : "DXT1",
                 levels, bytes >> 10, rd / 1e6);
        }
        g_readNs.fetch_add(rd, std::memory_order_relaxed);
        if (rd > g_readMaxNs.load(std::memory_order_relaxed)) g_readMaxNs.store(rd, std::memory_order_relaxed);
        if (!ok) {
            Note("hdtex: %s: read failed (offset %u, %u bytes)", NameOf(e), e.off, bytes);
            return 0;
        }
        g_bytesRead.fetch_add(bytes, std::memory_order_relaxed);
        SplitLevels(e, g_preload.empty() ? blob.data() : g_preload.data() + e.off, levels, up.levels);
    }
    up.width = e.w;
    up.height = e.h;
    up.format = e.format == kPackDxt5 ? TF_DXT5 : TF_DXT1;
    up.genMips = false;
    up.authored = static_cast<uint8_t>(levels);
    g_hits.fetch_add(1, std::memory_order_relaxed);
    const uint64_t live = q.liveBytes + bytes;
    if (live > g_peakLive.load(std::memory_order_relaxed)) g_peakLive.store(live, std::memory_order_relaxed);
    return 1;
}

} // namespace

// 1.3: an eye frame of the blink, by the pack's name list ("<folder>/<c>_eye0 <file>:<index>:<hash> ..."). Character.cpp MakeBlinker: <c>/<c>_eye0, 1, 2. Not `eyegray` and
// the like: a digit and the end of the name must follow.
bool IsEyeFrameName(const char* names) {
    for (const char* p = names; (p = std::strstr(p, "_eye")) != nullptr; p += 4) {
        const char d = p[4], end = d ? p[5] : '\0';
        if (d >= '0' && d <= '9' && (end == ' ' || end == '\0')) return true;
    }
    return false;
}

void Install(void (*log)(const char* fmt, ...) __attribute__((format(printf, 1, 2)))) {
    g_log = log;
    g_mode = static_cast<int>(EnvInt("MSC_HDTEX", 1));
    g_requested = g_mode;
    if (g_mode <= 0) {
        Note("hdtex: off (MSC_HDTEX=0)");
        return;
    }
    const char* path = std::getenv("MSC_HDTEX_PATH");
#if defined(__vita__) || defined(__VGX_VITA__)
    if (!path || !*path) path = "ux0:data/mscharged/hdtex.pack";
#else
    if (!path || !*path) path = "hdtex.pack";
#endif
    const uint64_t t0 = NowNs();
    FILE* f = std::fopen(path, "rb");
#if defined(__vita__) || defined(__VGX_VITA__)
    // (11 Nov) A file that is there but would not open (the console's fopen shares a stream slot when two threads open at once; the platform now locks that) is tried again for up
    // to 3 s, not silently given up for the whole session. np_boot_fopen is the platform's (np_boot_io.h); weak: a build without it keeps the single try.
    if (!f && errno != ENOENT && np_boot_fopen) f = np_boot_fopen(path, "rb", "HD texture pack");
#endif
    if (!f) {
        Note("hdtex: no pack at %s: textures as the game has them", path);
        g_mode = 0;
        return;
    }
    PackHeader h{};
    bool ok = ReadHeader(f, h);
    if (ok) {
        g_index.resize(h.count);
        g_names.resize(h.dataOff - h.namesOff + 1, 0);
        ok = std::fseek(f, static_cast<long>(h.indexOff), SEEK_SET) == 0 && std::fread(g_index.data(), sizeof(PackEntry), h.count, f) == h.count &&
             std::fseek(f, static_cast<long>(h.namesOff), SEEK_SET) == 0 && std::fread(g_names.data(), 1, h.dataOff - h.namesOff, f) == h.dataOff - h.namesOff;
        for (size_t i = 0; ok && i < g_index.size(); ++i) {
            const PackEntry& e = g_index[i];
            ok = (i == 0 || g_index[i - 1].key < e.key) && (e.format == kPackDxt1 || e.format == kPackDxt5) && e.levels >= 1 && e.w && e.h &&
                 !(e.w & (e.w - 1)) && !(e.h & (e.h - 1)) && e.off >= h.dataOff && static_cast<uint64_t>(e.off) + e.size <= h.fileSize;
        }
    }
    if (!ok) {
        Note("hdtex: %s is not a usable pack (version 1 expected): textures as the game has them", path);
        std::fclose(f);
        g_index.clear();
        g_mode = 0;
        return;
    }
    g_header = h;
    g_indexHash = XXH3_64bits(g_index.data(), g_index.size() * sizeof(PackEntry));
    // 1.3 MSC_HDTEX_FACES=0 (default): the eye frames stay the game's own, whatever the pack holds. The blink is a swap of three textures (Blinker.cpp), so they are hit by key as
    // any other, but the closed ones are on screen for one or two pictures: their first upload comes in the blink and shows the original while the read runs (async), they ask
    // for budget after everything else on screen (so they are the ones refused), and each was upscaled alone. An open HD eye then flicks to another picture at every blink. The
    // Galaxy port kept the originals of its eye textures after its pack broke blinking. =1: replace them as 1.1 and 1.2 did. Works on a pack already built.
    if (EnvInt("MSC_HDTEX_FACES", 0) == 0) {
        const size_t before = g_index.size();
        g_index.erase(std::remove_if(g_index.begin(), g_index.end(), [](const PackEntry& e) { return IsEyeFrameName(NameOf(e)); }), g_index.end());
        if (g_index.size() != before) Note("hdtex: %u eye frames left as the game has them (MSC_HDTEX_FACES=1 replaces them)", static_cast<unsigned>(before - g_index.size()));
    }
    for (const PackEntry& e : g_index) g_shapes.push_back(ShapeKey(e.origFmt, e.origW, e.origH));
    std::sort(g_shapes.begin(), g_shapes.end());
    g_shapes.erase(std::unique(g_shapes.begin(), g_shapes.end()), g_shapes.end());
    g_budget = static_cast<uint64_t>(EnvInt("MSC_HDTEX_BUDGET", 8)) << 20;   // (Strikers: 8 MiB; graphics memory is tight)
    SetReplacedTextureBudget(g_budget);
    g_mipFilter = EnvInt("MSC_HDTEX_TRILINEAR", 1) ? FILT_LIN_MIP_LIN : FILT_LIN_MIP_NEAR;
    g_logLeft = EnvInt("MSC_HDTEX_LOG", 48);
    // (default: the whole pack is read here when it is small, so that no texture's first use
    // during play waits on the memory card)
    const uint64_t preload = static_cast<uint64_t>(EnvInt("MSC_HDTEX_PRELOAD", 8)) << 20;
    if (preload && h.fileSize <= preload) {
        g_preload.resize(h.fileSize);
        if (std::fseek(f, 0, SEEK_SET) != 0 || std::fread(g_preload.data(), 1, h.fileSize, f) != h.fileSize) g_preload.clear();
    }
    if (!g_preload.empty()) std::fclose(f);
    else { g_path = path; g_file = f; }
    g_async = g_mode != 2 && g_preload.empty() && EnvInt("MSC_HDTEX_ASYNC", 1) != 0;
    if (g_async) {
        g_slots.reset(new Slot[g_index.size()]);
        g_reader.worker = std::thread(ReaderLoop);
    }
    SetTextureReplaceHook(&Replace, g_mipFilter, g_async ? &Ready : nullptr);
    Note("hdtex: %s: %u textures in %u shapes, %u KiB; opened in %.1f ms%s; budget %llu MiB%s", path, h.count, static_cast<unsigned>(g_shapes.size()),
         h.fileSize >> 10, (NowNs() - t0) / 1e6, g_preload.empty() ? (g_async ? ", data read on first use by a reader thread" : ", data read on first use") : ", whole pack preloaded",
         static_cast<unsigned long long>(g_budget >> 20), g_mode == 2 ? "; DRY RUN (MSC_HDTEX=2): originals uploaded" : "");
}

int Requested() { return g_requested; }
int Mode() { return g_mode; }

void GetCounters(Counters& c) {
    c.hashed = g_hashed.load(std::memory_order_relaxed);
    c.hits = g_hits.load(std::memory_order_relaxed);
    c.refused = g_refused.load(std::memory_order_relaxed);
    c.bytesRead = g_bytesRead.load(std::memory_order_relaxed);
    c.lookupNs = g_lookupNs.load(std::memory_order_relaxed);
    c.readNs = g_readNs.load(std::memory_order_relaxed);
    c.readMaxNs = g_readMaxNs.load(std::memory_order_relaxed);
    c.peakLive = g_peakLive.load(std::memory_order_relaxed);
    c.entries = static_cast<uint32_t>(g_index.size());
}

} // namespace vgx::hdtex
