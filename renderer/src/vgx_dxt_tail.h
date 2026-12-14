#pragma once

#include "vgx_cmd.h"
#include <cstddef>
#include <cstdint>

namespace vgx::dxt {

// Called only after the normal level-zero upload and its fence. Return zero
// before submitting anything if this tail needs the ordinary per-level path.
template <class Submit, class Finish>
uint32_t UploadTail(const TexUpload& up, uintptr_t cursor, uintptr_t limit, Submit submit, Finish finish) {
    const uint32_t width = up.width, height = up.height;
    if ((up.format != TF_DXT1 && up.format != TF_DXT5) || up.genMips || up.levels.size() < 3 || up.levels.size() > 10 ||
        !width || !height || width > 2048 || height > 2048 || (width & (width - 1)) || (height & (height - 1)) ||
        !cursor || limit <= cursor) return 0;

    // vgl_reserve_data_pool rounds each staging copy to 16 bytes. A spill
    // can allocate garbage-collected memory, so never batch across one.
    uint32_t bytes = 0, staging = 0;
    for (size_t i = 0; i < up.levels.size(); ++i) {
        const uint32_t w = width >> i, h = height >> i;
        if (w < 4 || h < 4) return 0;
        const uint32_t n = (w / 4) * (h / 4) * (up.format == TF_DXT5 ? 16u : 8u);
        if (up.levels[i].size() != n) return 0;
        if (i) {
            bytes += n;
            staging += (n + 15u) & ~15u;
        }
    }
    if (staging > limit - cursor) return 0;

    // gpu_alloc_compressed_texture grows only for a level above all previous
    // successes. Even if an upload is rejected, every following level is
    // smaller than any outstanding transfer's level, so cannot move its data.
    for (size_t i = up.levels.size() - 1; i > 0; --i)
        submit(static_cast<int>(i), width >> i, height >> i, up.levels[i]);
    finish();
    return bytes;
}

} // namespace vgx::dxt
