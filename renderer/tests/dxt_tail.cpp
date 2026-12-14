// Host model of gpu_alloc_compressed_texture's allocation and transfer ordering.
#include "vgx_dxt_tail.h"
#include <cassert>
#include <cstdio>

using namespace vgx;

static TexUpload Make(uint16_t w, uint16_t h, uint8_t fmt) {
    TexUpload up;
    up.width = w;
    up.height = h;
    up.format = fmt;
    while (w >= 4 && h >= 4) {
        up.levels.emplace_back(w * h / (fmt == TF_DXT1 ? 2 : 1), static_cast<uint8_t>(up.levels.size()));
        w >>= 1;
        h >>= 1;
    }
    return up;
}

static void Reject(const TexUpload& up, uintptr_t begin = 16, uintptr_t end = 1 << 23) {
    const auto bytes = dxt::UploadTail(up, begin, end, [](auto...) { assert(false); }, [] { assert(false); });
    assert(!bytes);
}

static void Check(const TexUpload& up) {
    const unsigned n = static_cast<unsigned>(up.levels.size());
    uint32_t capacity = 0, total = 0;
    for (unsigned i = 1; i < n; ++i) {
        const uint32_t bytes = static_cast<uint32_t>(up.levels[i].size());
        total += bytes;
        capacity += (bytes + 15u) & ~15u;
    }
    Reject(up, 16, 15 + capacity);
    // Try every subset of missing/rejected calls. A transfer can remain
    // outstanding only if no subsequent allocation will move its storage.
    for (unsigned mask = 0; mask < (1u << (n - 1)); ++mask) {
        unsigned calls = 0, fences = 1, allocated = 0;
        bool pending = false;
        const uint32_t bytes = dxt::UploadTail(up, 16, 16 + capacity,
            [&](unsigned l, uint32_t w, uint32_t h, const std::vector<uint8_t>& data) {
                ++calls;
                assert(l == n - calls && w == (unsigned(up.width) >> l) && h == (unsigned(up.height) >> l));
                assert(&data == &up.levels[l]);
                if (mask & (1u << (l - 1))) return;
                if (l > allocated) {
                    assert(!pending);
                    allocated = l;
                }
                pending = true;
            }, [&] { assert(calls == n - 1); ++fences; pending = false; });
        assert(!pending && bytes == total && calls == n - 1 && fences == 2);
    }
}

int main() {
    for (auto fmt : {TF_DXT1, TF_DXT5}) {
        for (int side = 16; side <= 2048; side *= 2) Check(Make(side, side, fmt));
        Check(Make(64, 256, fmt));
        Check(Make(1024, 128, fmt));
        Reject(Make(8, 8, fmt));
        auto up = Make(256, 256, fmt);
        Reject(up, 0, 65536);
        Reject(up, 8192, 4096);
        up.genMips = true;
        Reject(up);
        up.genMips = false;
        up.width = 255;
        Reject(up);
        up.width = 256;
        up.levels.back().pop_back();
        Reject(up);
    }
    Reject(Make(128, 128, TF_RGBA8));
    std::puts("PASS: DXT1/5, preflight fallbacks and descending tails, two fences including level 0");
}
