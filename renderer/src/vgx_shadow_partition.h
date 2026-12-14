// Exact minimum-area partition of the outward-rounded shadow bands.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vgx::shadowpart {

// The back end is single threaded. Keep the DP scratch off the render stack.
// No area exceeds 1024^2 and at most six rectangles can contribute.
template<int Band, int MaxBands, int MaxRects>
inline int Plan(int n, double clipTop, double clipBottom, const double* lo, const double* hi,
                int* first, int* limit) {
    static_assert(MaxRects > 0 && MaxRects <= 6 && MaxBands <= 64 && Band > 0);
    if (n <= 0 || n > MaxBands || !(clipTop >= 0 && clipTop < clipBottom && clipBottom <= 1024)) return 0;
    int left[MaxBands], right[MaxBands];
    bool any = false;
    for (int i = 0; i < n; ++i) {
        if (lo[i] > hi[i]) { left[i] = 1025; right[i] = -1; continue; }
        if (!(lo[i] >= 0 && hi[i] <= 1024)) return 0;
        left[i] = static_cast<int>(std::floor(lo[i]));
        right[i] = static_cast<int>(std::ceil(hi[i]));
        any = true;
    }
    if (!any) return 0;
    const int y0 = static_cast<int>(std::floor(clipTop)), y1 = static_cast<int>(std::ceil(clipBottom));
    // Rounding min/max outwards commutes with union. Grow each span
    // backwards once and consume it for all feasible rectangle counts.
    static int dp[MaxBands + 1][MaxRects + 1];
    static uint8_t from[MaxBands + 1][MaxRects + 1];
    for (int j = 1; j <= n; ++j) {
        for (int k = 2; k <= std::min(j,MaxRects); ++k) dp[j][k] = 1 << 28;
        int l = 1025, r = -1, top = 1024, bottom = 0;
        for (int i = j - 1; i >= 0; --i) {
            if (left[i] <= right[i]) {
                l = std::min(l,left[i]);
                r = std::max(r,right[i]);
                top = std::max(i * Band,y0);
                if (!bottom) bottom = std::min((i + 1) * Band,y1);
            }
            const int area = bottom > top ? (r - l) * (bottom - top) : 0;
            if (!i) { dp[j][1] = area; from[j][1] = 0; break; }
            for (int k = 2; k <= std::min(i + 1,MaxRects); ++k) {
                const int cost = dp[i][k - 1] + area;
                // Reverse iteration: keep the earliest equal-cost split.
                if (cost <= dp[j][k]) {
                    dp[j][k] = cost;
                    from[j][k] = static_cast<uint8_t>(i);
                }
            }
        }
    }
    int best = 1;
    for (int k = 2; k <= std::min(n,MaxRects); ++k)
        if (dp[n][k] < dp[n][best] - Band) best = k;
    for (int i = 0; i < best; ++i) {
        limit[i] = n;
        n = first[i] = from[n][best-i];
    }
    return best;
}

} // namespace vgx::shadowpart
