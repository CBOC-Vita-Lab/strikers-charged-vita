// Synthetic HDTX: replace the card file under an open stream, without touching game data.
#include "vgx_hdtex.h"
#include "vgx_state.h"
#include "vgx_texdecode.h"
#define XXH_INLINE_ALL
#include <xxhash.h>

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace vgx {
static int (*hook)(const TexReplaceQuery&, TexUpload&, uint32_t*);
static bool (*ready)(uint32_t);
void SetTextureReplaceHook(decltype(hook) fn, uint8_t, decltype(ready) done) { hook = fn; ready = done; }
void SetReplacedTextureBudget(uint64_t) {}
uint32_t TexLevelSize(uint32_t w, uint32_t h, uint32_t) { return w * h / 2; }
}
using namespace vgx;

static const uint8_t guest[32] = {};
static constexpr uint32_t dataOff = 65536; // keep payload outside the initial stdio read-ahead
static constexpr uint32_t payload = 64 + 16 + 16 + 16; // DXT5 8x8 to 1x1

template <class T> static void Put(std::vector<uint8_t>& out, T v) {
    const size_t offset = out.size();
    out.resize(offset + sizeof v);
    std::memcpy(&out[offset], &v, sizeof v);
}

static void WritePack(const char* path, const std::string& variant) {
    const uint64_t key = XXH3_64bits_withSeed(guest, sizeof guest, 14 | (8 << 8) | (8 << 20));
    std::vector<uint8_t> out{'H', 'D', 'T', 'X'};
    for (uint32_t v : {1u, 2u, 32u, 96u, dataOff, dataOff + payload * 2, 0u}) Put(out, v);
    for (uint32_t i = 0; i < 2; ++i) {
        // The second entry is filtered out of the runtime index. It still identifies the pack.
        Put(out, key + i + (i && variant == "different" ? 1 : 0));
        Put(out, variant == "overlap" ? 32u : dataOff + i * payload);
        Put(out, payload);
        for (int j = 0; j < 4; ++j) Put<uint16_t>(out, 8);
        for (int v : {3, 4, 14, 1}) Put<uint8_t>(out, static_cast<uint8_t>(v));
        Put(out, i * 5u);
    }
    const char names[] = "body\0item_eye1";
    out.insert(out.end(), names, names + sizeof names);
    out.resize(dataOff, 0);
    for (int i = 0; i < 2; ++i)
        for (int l = 0; l < 4; ++l) out.insert(out.end(), l ? 16 : 64, static_cast<uint8_t>(0x10 + l));
    if (variant == "partial") out.resize(dataOff + 17);
    FILE* f = std::fopen(path, "wb");
    assert(f && std::fwrite(out.data(), 1, out.size(), f) == out.size());
    assert(std::fclose(f) == 0);
}

static int Read(bool async, bool clamp, bool duplicate) {
    TexReplaceQuery q{};
    q.data = guest;
    q.fmt = 14;
    q.width = q.height = 8;
    q.mipClamp = clamp;
    TexUpload up;
    up.texId = 99;
    up.hdArrive = true;
    uint32_t wait = 999;
    int r = hook(q, up, &wait);
    if (async) {
        assert(r == 2 && ready && wait == 0);
        for (int i = 0; i < 2000 && !ready(wait); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        assert(ready(wait));
        r = hook(q, up, &wait);
        if (duplicate) assert(ready(wait)); // a second waiting address must get another chance
    }
    assert(up.texId == 99 && up.hdArrive);
    if (r == 1) {
        assert(up.format == TF_DXT5 && up.width == 8 && up.height == 8 && !up.genMips);
        assert(up.authored == (clamp ? 2 : 4) && up.levels.size() == up.authored);
        for (size_t i = 0; i < up.levels.size(); ++i)
            assert(up.levels[i] == std::vector<uint8_t>(i ? 16 : 64, static_cast<uint8_t>(0x10 + i)));
    } else assert(r == 0 && up.levels.empty());
    return r;
}

int main(int argc, char** argv) {
    assert(argc == 4);
    const char* path = argv[1];
    const std::string scenario = argv[2];
    const bool async = !std::strcmp(argv[3], "1");
    setenv("MSC_HDTEX_PATH", path, 1);
    setenv("MSC_HDTEX_PRELOAD", scenario == "preload" ? "1" : "0", 1);
    setenv("MSC_HDTEX_ASYNC", argv[3], 1);
    WritePack(path, scenario == "overlap" ? scenario : "normal");
    hdtex::Install(nullptr);
    if (scenario == "overlap") {
        assert(!hook && hdtex::Mode() == 0);
        return 0;
    }
    assert(hook && hdtex::Mode() == 1);
    if (scenario != "normal") {
        const std::string old = std::string(path) + ".stale";
        assert(std::rename(path, old.c_str()) == 0);
        WritePack(old.c_str(), "partial");
        if (scenario != "missing" && scenario != "preload") WritePack(path, scenario);
    }
    const bool failure = scenario == "different" || scenario == "partial" || scenario == "missing";
    assert(Read(async, true, async && !failure) == !failure);
    hdtex::Counters c;
    hdtex::GetCounters(c);
    assert(c.entries == 1 && c.hits == !failure && c.bytesRead == (failure ? 0u : 80u));
    if (failure) WritePack(path, "normal"); // a bad read does not poison this slot for life
    assert(Read(async, false, false) == 1);
    hdtex::GetCounters(c);
    assert(c.hits == (failure ? 1u : 2u) && c.bytesRead == (failure ? payload : 80u + payload));
    return 0;
}
