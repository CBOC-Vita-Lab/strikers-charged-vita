#include "../src/vgx_shadow_partition.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <random>
#include <utility>
#include <vector>

namespace {
constexpr int kBand = 16;
constexpr int kMaxBands = 64;
constexpr int kMaxRects = 6;
constexpr double kEmptyLo = 1e30;
constexpr double kEmptyHi = -1e30;

struct Result {
    int count = 0;
    std::array<int, 7> gi{};
    std::array<int, 7> gj{};
};

Result Reference(int nb, int by0, int by1, const double* wlo, const double* whi) {
    Result out;
    if (nb < 1 || nb > kMaxBands || by0 < 0 || by0 >= by1 || by1 > 1024)
        return out;
    for (int b = 0; b < nb; ++b) {
        const bool empty = wlo[b] > whi[b];
        if (!empty && (!std::isfinite(wlo[b]) || !std::isfinite(whi[b]) || wlo[b] < 0 || whi[b] > 1024))
            return out;
    }
    bool any = false;
    for (int b = 0; b < nb; ++b) any |= wlo[b] <= whi[b];
    if (!any) return out;

    auto rowLo = [=](int b) { return std::max(static_cast<double>(b * kBand), static_cast<double>(by0)); };
    auto rowHi = [=](int b) { return std::min(static_cast<double>((b + 1) * kBand), static_cast<double>(by1)); };
    auto cost = [&](int i, int j) {
        double lo = kEmptyLo, hi = kEmptyHi, y0 = kEmptyLo, y1 = kEmptyHi;
        for (int b = i; b < j; ++b) {
            if (wlo[b] > whi[b]) continue;
            lo = std::min(lo, wlo[b]);
            hi = std::max(hi, whi[b]);
            y0 = std::min(y0, rowLo(b));
            y1 = std::max(y1, rowHi(b));
        }
        if (lo > hi || y0 >= y1) return 0.0;
        return (std::ceil(hi) - std::floor(lo)) * (std::ceil(y1) - std::floor(y0));
    };

    double dp[kMaxRects + 1][kMaxBands + 1];
    int from[kMaxRects + 1][kMaxBands + 1];
    for (int k = 0; k <= kMaxRects; ++k)
        for (int j = 0; j <= nb; ++j) {
            dp[k][j] = 1e30;
            from[k][j] = -1;
        }
    dp[0][0] = 0;
    for (int k = 1; k <= kMaxRects; ++k)
        for (int j = 1; j <= nb; ++j)
            for (int i = 0; i < j; ++i)
                if (dp[k - 1][i] < 1e29) {
                    const double c = dp[k - 1][i] + cost(i, j);
                    if (c < dp[k][j]) {
                        dp[k][j] = c;
                        from[k][j] = i;
                    }
                }
    int bestK = 1;
    for (int k = 2; k <= kMaxRects; ++k)
        if (dp[k][nb] < dp[bestK][nb] - kBand) bestK = k;
    int j = nb;
    for (int k = bestK; k >= 1 && j > 0; --k) {
        const int i = from[k][j];
        assert(i >= 0 && i < j);
        out.gi[out.count] = i;
        out.gj[out.count] = j;
        ++out.count;
        j = i;
    }
    return out;
}

void Check(int nb, int by0, int by1, const std::array<double, kMaxBands>& lo,
           const std::array<double, kMaxBands>& hi) {
    const Result expected = Reference(nb, by0, by1, lo.data(), hi.data());
    int gi[7] = {-91, -91, -91, -91, -91, -91, -91};
    int gj[7] = {-91, -91, -91, -91, -91, -91, -91};
    const int actualCount = vgx::shadowpart::Plan<16, 64, 6>(nb, by0, by1, lo.data(), hi.data(), gi, gj);
    assert(actualCount == expected.count);
    for (int n = 0; n < actualCount; ++n) {
        assert(gi[n] == expected.gi[n]);
        assert(gj[n] == expected.gj[n]);
    }
}

std::array<double, kMaxBands> Empty(double marker) {
    std::array<double, kMaxBands> a{};
    a.fill(marker);
    return a;
}

void InvalidArguments() {
    std::array<double, kMaxBands> lo = Empty(kEmptyLo), hi = Empty(kEmptyHi);
    int gi[7] = {}, gj[7] = {};
    auto plan = [&](int nb, int y0, int y1) {
        return vgx::shadowpart::Plan<16, 64, 6>(nb, y0, y1, lo.data(), hi.data(), gi, gj);
    };
    assert(plan(0, 0, 1) == 0);
    assert(plan(65, 0, 1) == 0);
    assert(plan(1, -1, 1) == 0);
    assert(plan(1, 2, 2) == 0);
    assert(plan(1, 3, 2) == 0);
    assert(plan(1, 0, 1025) == 0);
    lo[0] = -0.01; hi[0] = 2;
    assert(plan(1, 0, 1) == 0);
    lo[0] = 2; hi[0] = 1;
    assert(plan(1, 0, 1) == 0);
    lo[0] = 0; hi[0] = 1024.01;
    assert(plan(1, 0, 1) == 0);
    lo[0] = std::numeric_limits<double>::infinity(); hi[0] = 1;
    assert(plan(1, 0, 1) == 0);
    lo[0] = 0; hi[0] = 1;
}

void DeterministicEdges() {
    auto lo = Empty(kEmptyLo), hi = Empty(kEmptyHi);
    // Empty coverage exercises strict DP tie handling: the minimum remains one group.
    Check(8, 0, 128, lo, hi);
    // Fractional and zero-width intervals on crop-boundary rows.
    lo[0] = 0.25; hi[0] = 0.25;
    lo[1] = 2.125; hi[1] = 8.875;
    lo[7] = 100.0; hi[7] = 100.0;
    Check(8, 7, 121, lo, hi);
    // Split-worthy distant horizontal intervals; include a partial first and last row.
    lo = Empty(kEmptyLo); hi = Empty(kEmptyHi);
    lo[0] = 0.25; hi[0] = 2.75;
    lo[2] = 400.125; hi[2] = 402.5;
    lo[5] = 3.25; hi[5] = 5.75;
    lo[7] = 500.5; hi[7] = 503.125;
    Check(8, 5, 127, lo, hi);
    Check(8, 0, 128, lo, hi);
}

void RandomDifferential() {
    std::mt19937_64 rng(0x5a17d0b1ULL);
    std::uniform_int_distribution<int> bandCount(1, kMaxBands);
    std::uniform_int_distribution<int> coordinate(0, 1024);
    std::uniform_int_distribution<int> tenth(0, 9);
    std::uniform_int_distribution<int> shape(0, 9);
    for (int trial = 0; trial < 12000; ++trial) {
        const int nb = bandCount(rng);
        const int by0 = coordinate(rng) % 1024;
        const int by1 = by0 + 1 + (coordinate(rng) % (1024 - by0));
        auto lo = Empty(kEmptyLo), hi = Empty(kEmptyHi);
        for (int b = 0; b < nb; ++b) {
            if (shape(rng) < 3) continue;
            int a = coordinate(rng), z = coordinate(rng);
            if (a > z) std::swap(a, z);
            const int form = shape(rng);
            const double fracA = tenth(rng) / 10.0;
            const double fracZ = tenth(rng) / 10.0;
            lo[b] = form < 3 ? static_cast<double>(a) : a + fracA;
            hi[b] = form < 3 ? lo[b] : z + fracZ;
        }
        Check(nb, by0, by1, lo, hi);
    }
}
} // namespace

int main() {
    InvalidArguments();
    DeterministicEdges();
    RandomDifferential();
    std::cout << "shadow partition differential: ok\n";
    return 0;
}
