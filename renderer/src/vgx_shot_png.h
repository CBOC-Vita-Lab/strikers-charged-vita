#pragma once

#include <cstddef>
#include <cstdint>

namespace vgx::shot {
namespace detail {

inline void Put32(uint8_t*& p, uint32_t v) {
    *p++ = static_cast<uint8_t>(v >> 24);
    *p++ = static_cast<uint8_t>(v >> 16);
    *p++ = static_cast<uint8_t>(v >> 8);
    *p++ = static_cast<uint8_t>(v);
}

struct CrcTable {
    uint32_t value[256]{};
    constexpr CrcTable() {
        for (unsigned i=0;i<256;++i) {
            uint32_t c=i;
            for (int k=0;k<8;++k) c=(c>>1)^((c&1u)?0xEDB88320u:0u);
            value[i]=c;
        }
    }
};

inline uint32_t Crc(const uint8_t* p, size_t n) {
    static constexpr CrcTable table{};
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i=0;i<n;++i) crc = table.value[(crc^p[i])&255u] ^ (crc>>8);
    return ~crc;
}

inline size_t RawBytes(int w, int h) {
    return static_cast<size_t>(h) * (static_cast<size_t>(w) * 3u + 1u);
}

inline size_t ZBytes(size_t raw) {
    return 2u + raw + ((raw + 65534u) / 65535u) * 5u + 4u;
}

inline void Chunk(uint8_t*& p, const char type[4], const uint8_t* data, size_t n) {
    Put32(p, static_cast<uint32_t>(n));
    uint8_t* crcStart = p;
    for (int i = 0; i < 4; ++i) *p++ = static_cast<uint8_t>(type[i]);
    for (size_t i = 0; i < n; ++i) *p++ = data[i];
    Put32(p, Crc(crcStart, n + 4u));
}


} // namespace detail

inline size_t PngBytes(int ow, int oh) {
    if (ow <= 0 || oh <= 0 || ow > 960 || oh > 544) return 0;
    const size_t raw = detail::RawBytes(ow, oh);
    return 8u + (12u + 13u) + (12u + detail::ZBytes(raw)) + 12u;
}

inline size_t Encode(uint8_t* out, size_t capacity, const uint8_t* rgba,
                     int w, int h, int ow, int oh, bool flip) {
    if (!out || !rgba || w <= 0 || h <= 0 || w > 4096 || h > 4096 ||
        ow <= 0 || oh <= 0 || ow > 960 || oh > 544 || ow > w || oh > h)
        return 0;
    const size_t needed = PngBytes(ow, oh);
    if (!needed || capacity < needed) return 0;

    static constexpr uint8_t signature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    uint8_t* p = out;
    for (uint8_t b : signature) *p++ = b;
    uint8_t ihdr[13] = {
        static_cast<uint8_t>(ow >> 24), static_cast<uint8_t>(ow >> 16), static_cast<uint8_t>(ow >> 8), static_cast<uint8_t>(ow),
        static_cast<uint8_t>(oh >> 24), static_cast<uint8_t>(oh >> 16), static_cast<uint8_t>(oh >> 8), static_cast<uint8_t>(oh),
        8, 2, 0, 0, 0
    };
    detail::Chunk(p, "IHDR", ihdr, sizeof(ihdr));

    const size_t rawSize = detail::RawBytes(ow, oh);
    const size_t zSize = detail::ZBytes(rawSize);
    detail::Put32(p, static_cast<uint32_t>(zSize));
    uint8_t* crcStart = p;
    *p++ = 'I'; *p++ = 'D'; *p++ = 'A'; *p++ = 'T';
    *p++ = 0x78; *p++ = 1;
    size_t remaining = rawSize, block = 0;
    uint32_t s1 = 1, s2 = 0;
    // Adler covers the uncompressed scanlines, not the zlib header or
    // stored-block lengths. A block can end even in the middle of a pixel.
    auto emit = [&](uint8_t b) {
        if (!block) {
            block = remaining < 65535u ? remaining : 65535u;
            *p++ = remaining == block ? 1 : 0;
            *p++ = static_cast<uint8_t>(block); *p++ = static_cast<uint8_t>(block >> 8);
            *p++ = static_cast<uint8_t>(~block); *p++ = static_cast<uint8_t>(~block >> 8);
            remaining -= block;
        }
        --block;
        *p++ = b;
        s1 += b; if (s1 >= 65521u) s1 -= 65521u;
        s2 += s1; if (s2 >= 65521u) s2 -= 65521u;
    };
    for (int y = 0; y < oh; ++y) {
        emit(0);
        if (w == ow && h == oh) {
            const uint8_t* row = rgba + static_cast<size_t>(flip ? h-1-y : y)*w*4u;
            for (int x = 0; x < w; ++x, row += 4) { emit(row[0]); emit(row[1]); emit(row[2]); }
            continue;
        }
        const int y0 = y*h/oh, y1 = (y+1)*h/oh;
        for (int x = 0; x < ow; ++x) {
            const int x0 = x*w/ow, x1 = (x+1)*w/ow;
            uint32_t r = 0, g = 0, b = 0;
            for (int sy = y0; sy < y1; ++sy) {
                const uint8_t* src = rgba + (static_cast<size_t>(flip ? h-1-sy : sy)*w + x0)*4u;
                for (int sx = x0; sx < x1; ++sx, src += 4) { r += src[0]; g += src[1]; b += src[2]; }
            }
            const uint32_t count = (x1-x0)*(y1-y0);
            emit(static_cast<uint8_t>(r/count)); emit(static_cast<uint8_t>(g/count)); emit(static_cast<uint8_t>(b/count));
        }
    }
    detail::Put32(p,(s2 << 16) | s1);
    detail::Put32(p,detail::Crc(crcStart,zSize+4u));
    detail::Chunk(p, "IEND", nullptr, 0);
    return static_cast<size_t>(p - out);
}

} // namespace vgx::shot
