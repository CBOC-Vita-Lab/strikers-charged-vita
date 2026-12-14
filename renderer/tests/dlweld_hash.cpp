#include "../src/vgx_dlweld.h"

#include <cstdio>
#include <cstdint>
#include <vector>

int main() {
    vgx::dlweld::Welder w;
    w.Init(128);
    w.NewGroup();

    uint32_t first = 0, second = 0;
    const uint32_t mask = w.mask;
    std::vector<uint32_t> seenHash(mask + 1u), seenValue(mask + 1u);
    std::vector<uint8_t> seen(mask + 1u, 0);
    bool found = false;
    for (uint32_t value = 1; value < 10000 && !found; ++value) {
        const uint32_t hv = vgx::dlweld::Welder::HashVert(reinterpret_cast<const uint8_t*>(&value), 4);
        const uint32_t bucket = hv & mask;
        if (!seen[bucket]) {
            seen[bucket] = 1;
            seenHash[bucket] = hv;
            seenValue[bucket] = value;
        } else if (seenHash[bucket] != hv) {
            first = seenValue[bucket];
            second = value;
            found = true;
        }
    }
    if (!found) return 1;

    std::vector<uint8_t> out;
    const uint32_t one = w.Find(out, 0, reinterpret_cast<const uint8_t*>(&first), 4);
    const uint32_t two = w.Find(out, 0, reinterpret_cast<const uint8_t*>(&second), 4);
    const uint32_t oneAgain = w.Find(out, 0, reinterpret_cast<const uint8_t*>(&first), 4);
    const uint32_t twoAgain = w.Find(out, 0, reinterpret_cast<const uint8_t*>(&second), 4);
    if (one == two || oneAgain != one || twoAgain != two || out.size() != 8) return 2;

    std::vector<uint8_t> cursorOut(8);
    size_t pos = 0;
    w.NewGroup();
    const uint32_t c1 = w.Find(cursorOut.data(), pos, 0, reinterpret_cast<const uint8_t*>(&first), 4);
    const uint32_t c2 = w.Find(cursorOut.data(), pos, 0, reinterpret_cast<const uint8_t*>(&second), 4);
    const uint32_t c1Again = w.Find(cursorOut.data(), pos, 0, reinterpret_cast<const uint8_t*>(&first), 4);
    if (c1 == c2 || c1Again != c1 || pos != 8) return 3;
    // Force an identical tag and bucket. The bytes must still decide.
    w.NewGroup();
    out.clear();
    w.Find(out, 0, reinterpret_cast<const uint8_t*>(&first), 4);
    const uint32_t h2 = w.HashVert(reinterpret_cast<const uint8_t*>(&second), 4);
    w.buckets[h2 & mask].tag = static_cast<uint16_t>(h2 >> 16);
    if (w.Find(out, 0, reinterpret_cast<const uint8_t*>(&second), 4) != 1) return 4;
    w.cur = UINT16_MAX;
    w.NewGroup();
    if (w.cur != 1 || w.buckets[h2 & mask].stamp != 0 || w.nextSlot != 0) return 5;

    std::puts("display-list weld hash prefilter: passed");
    return 0;
}
