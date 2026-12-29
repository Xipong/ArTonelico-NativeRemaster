#pragma once

#include "ps2/native_video.hpp"
#include <algorithm>
#include <cstdint>

namespace ps2::renderer::gpu::detail {

struct SceneRasterLimits {
    std::uint32_t image_dimension;
    std::uint64_t copy_bytes;

    constexpr const char *rejection(native_video::SceneExtent extent) const {
        if (!extent.width || !extent.height) return "empty native scene extent";
        if (extent.width>image_dimension || extent.height>image_dimension)
            return "native scene extent exceeds the Vulkan image limit";
        // Each readback plane is tightly packed, with one 32-bit word per texel.
        const auto row_bytes=std::uint64_t(extent.width)*sizeof(std::uint32_t);
        if (row_bytes>copy_bytes/extent.height) return "native scene copy exceeds the Vulkan buffer limit";
        return nullptr;
    }

    // SDL can change the drawable after the configured render scale was
    // validated. Keep the actual viewport and its projection; bound only the
    // internal raster by reducing both dimensions at the same ratio.
    constexpr native_video::SceneExtent bounded(native_video::SceneExtent requested) const {
        if (!rejection(requested)) return requested;
        if (!requested.width || !requested.height || rejection({1,1})) return {};
        const auto major=std::max(requested.width,requested.height);
        const auto raster=[&](std::uint32_t edge) -> native_video::SceneExtent {
            const auto scale=[&](std::uint32_t size) {
                return std::max(1u,std::uint32_t(std::uint64_t(size)*edge/major));
            };
            return {scale(requested.width),scale(requested.height)};
        };
        // Both dimensions grow monotonically with the major edge.
        std::uint32_t good=1, bad=major;
        while (bad-good>1) {
            const auto mid=good+(bad-good)/2;
            if (rejection(raster(mid))) bad=mid;
            else good=mid;
        }
        return raster(good);
    }
};

SceneRasterLimits scene_raster_limits();

} // namespace ps2::renderer::gpu::detail
