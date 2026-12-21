// Compact the generated fragment uniform array, never the game's canonical
// TEV block. Shader text, the compiled binary and its upload layout must agree.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

namespace vgx::tevcompact {

constexpr unsigned kRows = 28;
struct Layout {
    uint8_t count = 0;
    uint8_t row[kRows] = {};

    uint32_t Mask() const {
        uint32_t mask = 0;
        for (unsigned i = 0; i < count; ++i) mask |= 1u << row[i];
        return mask;
    }
    void SetMask(uint32_t mask) {
        count = 0;
        for (unsigned i = 0; i < kRows; ++i)
            if (mask & (1u << i)) row[count++] = static_cast<uint8_t>(i);
    }

    // The driver may report a shorter active prefix than the declaration.
    void Pack(float* dst, const float* src, unsigned active) const {
        for (unsigned i = 0; i < active; ++i)
            std::memcpy(dst + 4 * i, src + 4 * row[i], 4 * sizeof(float));
    }
};

// Only accept the generator's literal subscripts. Dynamic indexing, a
// second declaration or a future different spelling keeps the old shader.
inline bool Rewrite(const std::string& source, unsigned originalRows, Layout& layout, std::string& output,
                    uint8_t initMask = 15) {
    layout = Layout{};
    if (originalRows < 2 || originalRows > kRows) return false;
    std::string reduced;
    if (initMask != 15) {
        constexpr char initialFloat[] = "  vec4 prev = u_tev[0], c0 = u_tev[1], c1 = u_tev[2], c2 = u_tev[3];";
        constexpr char initialHalf[] = "  HV4 prev = HV4(u_tev[0]), c0 = HV4(u_tev[1]), c1 = HV4(u_tev[2]), c2 = HV4(u_tev[3]);";
        size_t first = source.find(initialFloat);
        bool isHalf = false;
        if (first == std::string::npos) {
            first = source.find(initialHalf);
            isHalf = first != std::string::npos;
        }
        if (first == std::string::npos) return false;
        reduced = source;
        size_t from = first;
        for (unsigned i = 0; i < 4; ++i) {
            if (isHalf) {
                from = reduced.find("HV4(u_tev[", from);
                if (from == std::string::npos) return false;
                if (!(initMask & (1u << i))) {
                    reduced.replace(from, 13, "HV4(0.0)");
                    from += 8;
                } else {
                    from += 13;
                }
            } else {
                from = reduced.find("u_tev[", from);
                if (from == std::string::npos) return false;
                if (!(initMask & (1u << i))) {
                    reduced.replace(from, 8, "vec4(0.0)");
                    from += 9;
                } else {
                    from += 8;
                }
            }
        }
    }
    const auto& input = reduced.empty() ? source : reduced;
    constexpr char decl[] = "uniform vec4 u_tev[";
    const size_t start = input.find(decl);
    if (start == std::string::npos || input.find("u_tev") != start + sizeof("uniform vec4 ") - 1 ||
        input.find(decl, start + 1) != std::string::npos) return false;
    auto number = [&](size_t& p, unsigned& value) {
        if (p >= input.size() || input[p] < '0' || input[p] > '9') return false;
        value = 0;
        do {
            value = value * 10 + static_cast<unsigned>(input[p++] - '0');
            if (value > kRows) return false;
        } while (p < input.size() && input[p] >= '0' && input[p] <= '9');
        return p < input.size() && input[p] == ']';
    };
    const size_t sizeAt = start + sizeof(decl) - 1;
    size_t end = sizeAt;
    unsigned n;
    if (!number(end, n) || n != originalRows || input.compare(end, 2, "];") != 0) return false;
    uint32_t used = 0;
    for (size_t p = end; (p = input.find("u_tev", p)) != std::string::npos;) {
        if (input.compare(p, 6, "u_tev[") != 0) return false;
        p += 6;
        if (!number(p, n) || n >= originalRows) return false;
        used |= 1u << n;
    }
    if (used == (1u << originalRows) - 1) return false;
    // GLSL disallows an empty array. An otherwise unused single row is
    // optimized out by the linker; a stub driver may still report it.
    if (!used) used = 1;
    uint8_t remap[kRows] = {};
    for (unsigned i = 0; i < originalRows; ++i) {
        if (!(used & (1u << i))) continue;
        remap[i] = layout.count;
        layout.row[layout.count++] = static_cast<uint8_t>(i);
    }
    output.clear();
    output.reserve(input.size());
    output.append(input, 0, sizeAt);
    output += std::to_string(layout.count);
    size_t prev = end;
    for (size_t p = end; (p = input.find("u_tev[", p)) != std::string::npos;) {
        p += 6;
        output.append(input, prev, p - prev);
        number(p, n);  // validated in the first pass
        output += std::to_string(remap[n]);
        prev = p;
    }
    output.append(input, prev, std::string::npos);
    return true;
}
} // namespace vgx::tevcompact
