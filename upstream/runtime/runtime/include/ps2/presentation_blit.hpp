#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>

namespace ps2::native_video {

// Host look bits retain their settings and diagnostic encoding.
inline constexpr std::uint32_t kEdgeAA = 1u;
inline constexpr std::uint32_t kSoftLook = 2u;
inline constexpr std::uint32_t kCubicLook = 4u;
inline constexpr std::uint32_t kOutputDriven = 0x80000000u;

// The integer overlap resolve bounds both the interval arithmetic and the
// number of sampled texels. These are resolve limits, not device capabilities.
inline constexpr std::uint32_t kMaxResolveReduction = 8;
inline constexpr std::uint32_t kMaxResolveOutputExtent = 65535;

// Values are the ABI of the "resolve_mode" scalar in blit.frag / blit_area.vert.
// The CPU selects the general fragment algorithm; the shader does not
// independently reclassify dimensions or choose a different sampling footprint.
enum class ResolveMode : std::uint32_t {
    reconstruct = 0, exact_area = 1, bounded_reduction = 2, float_area = 3,
    exact_double = 4, exact_five_four = 5, exact_three_two = 6
};
enum class BlitPipeline { general, point_sample, fractional_area, double_area };

struct BlitParams {
    std::uint32_t source_width{}, source_height{}, target_width{}, target_height{}, options{};
    constexpr bool operator==(const BlitParams &other) const {
        return source_width == other.source_width && source_height == other.source_height &&
            target_width == other.target_width && target_height == other.target_height &&
            options == other.options;
    }
    constexpr bool operator!=(const BlitParams &other) const { return !(*this == other); }

    constexpr bool output_driven() const { return (options & kOutputDriven) != 0; }
    constexpr bool edge_aa() const { return (options & kEdgeAA) != 0; }
    constexpr bool cubic() const { return (options & kCubicLook) != 0; }
    constexpr bool reducing() const {
        return source_width > target_width || source_height > target_height;
    }
    constexpr bool unity() const {
        return source_width == target_width && source_height == target_height;
    }
    constexpr bool supports_exact_area() const {
        return source_width && source_height && target_width && target_height &&
            target_width <= kMaxResolveOutputExtent && target_height <= kMaxResolveOutputExtent &&
            source_width <= std::uint64_t(kMaxResolveReduction) * target_width &&
            source_height <= std::uint64_t(kMaxResolveReduction) * target_height &&
            // The shader uses u32 interval products and a u32 normalization area.
            std::uint64_t(source_width) * target_width <= std::numeric_limits<std::uint32_t>::max() &&
            std::uint64_t(source_height) * target_height <= std::numeric_limits<std::uint32_t>::max() &&
            std::uint64_t(source_width) * source_height <= std::numeric_limits<std::uint32_t>::max();
    }
    // Resolve classification is shared by the optimized entry point, its
    // general implementation and the uniform. No per-fragment ratio tests.
    constexpr bool supports_float_area() const {
        return target_width && target_height &&
            source_width >= target_width && source_height >= target_height &&
            source_width <= std::uint64_t(kMaxResolveReduction) * target_width &&
            source_height <= std::uint64_t(kMaxResolveReduction) * target_height;
    }
    constexpr ResolveMode reduction_mode() const {
        return supports_float_area() ? ResolveMode::float_area : ResolveMode::bounded_reduction;
    }
    constexpr ResolveMode resolve_mode() const {
        if (output_driven() && reducing()) {
            if (!supports_exact_area()) return reduction_mode();
            if (4ull * source_width == 5ull * target_width && 4ull * source_height == 5ull * target_height)
                return ResolveMode::exact_five_four;
            if (2ull * source_width == 3ull * target_width && 2ull * source_height == 3ull * target_height)
                return ResolveMode::exact_three_two;
            if (source_width == 2ull * target_width && source_height == 2ull * target_height)
                return ResolveMode::exact_double;
            return ResolveMode::exact_area;
        }
        // The non-output-driven look uses its original 1/16 reduction threshold.
        if (source_width > std::uint64_t(target_width) + target_width / 16u ||
            source_height > std::uint64_t(target_height) + target_height / 16u)
            return reduction_mode();
        return ResolveMode::reconstruct;
    }
    constexpr BlitPipeline pipeline(bool unorm8, std::uint32_t drawable_width, std::uint32_t drawable_height) const {
        if (!output_driven()) return BlitPipeline::general;
        // In the crisp look at exactly 2x, the pixel centres are at 1/4
        // and 3/4 of a texel. Both fall on sample_scene's flat interior:
        // it returns the same texel as the existing point-sampled pipeline.
        // Test the fitted viewport itself (50% rounds up on odd extents).
        // The general shader's interpolated UV can drift slightly from the
        // exact centre. Keep its original arithmetic for sRGB conversion,
        // and for large drawables where drift can change an 8-bit result.
        if (unity() || (unorm8 && drawable_width <= 4096 && drawable_height <= 4096 &&
                        options == kOutputDriven && source_width && source_height &&
                        target_width == 2ull * source_width && target_height == 2ull * source_height))
            return BlitPipeline::point_sample;
        const auto mode=resolve_mode();
        if (mode == ResolveMode::exact_double) return BlitPipeline::double_area;
        if (mode == ResolveMode::exact_five_four || mode == ResolveMode::exact_three_two)
            return BlitPipeline::fractional_area;
        return BlitPipeline::general;
    }
};

// Only the five live parameters and the selected resolve mode cross the GPU
// boundary. All fields are 32-bit scalars in the native GLSL block; there is no previous-frame ABI.
struct BlitUniform {
    BlitParams params;
    ResolveMode resolve_mode;
};
static_assert(std::is_standard_layout_v<BlitParams> && std::is_standard_layout_v<BlitUniform> &&
              std::is_trivially_copyable_v<BlitUniform>);
static_assert(sizeof(BlitParams) == 20 && sizeof(BlitUniform) == 24);
static_assert(offsetof(BlitParams, source_width) == 0 && offsetof(BlitParams, source_height) == 4 &&
              offsetof(BlitParams, target_width) == 8 && offsetof(BlitParams, target_height) == 12 &&
              offsetof(BlitParams, options) == 16 && offsetof(BlitUniform, resolve_mode) == 20);
constexpr BlitUniform blit_uniform(BlitParams params) { return {params, params.resolve_mode()}; }

struct PixelRect {
    std::uint32_t x{}, y{}, width{}, height{};
    constexpr bool operator==(const PixelRect &other) const {
        return x == other.x && y == other.y && width == other.width && height == other.height;
    }
    constexpr bool empty() const { return !width || !height; }
    constexpr bool inside(std::uint32_t w, std::uint32_t h) const {
        return x <= w && y <= h && width <= w - x && height <= h - y;
    }
    static constexpr PixelRect from_array(const std::array<std::uint32_t,4> &bounds) {
        const auto &[x,y,w,h] = bounds;
        return {x,y,w,h};
    }
    constexpr std::array<std::uint32_t,4> array() const { return {x,y,width,height}; }
};

// Full means no safe/useful restriction; empty is a proven no-draw result.
// The latter is not equivalent to unknown source bounds.
struct RepaintRegion {
    enum class Kind { full, empty, clipped };
    Kind kind = Kind::full;
    PixelRect rect{};
    constexpr bool bounded() const { return kind != Kind::full; }
    constexpr bool draws() const { return kind != Kind::empty; }
    static constexpr RepaintRegion clipped(PixelRect rect) {
        return rect.empty() ? RepaintRegion{Kind::empty,{}} : RepaintRegion{Kind::clipped,rect};
    }
};

// Conservative source-texel support of sample_scene(), sharp_scene(), edge_aa()
// in blit.frag / blit_area.vert. EDGE_REACH is six texels; the furthest directional AA tap
// is half that distance plus one texel for linear reconstruction.
inline constexpr unsigned kLinearRadius = 1;
inline constexpr unsigned kCubicRadius = 2;
inline constexpr unsigned kEdgeAARadius = 4;
constexpr unsigned reconstruction_radius(const BlitParams &params) {
    if (params.reducing() || params.unity()) return 0;
    if (params.edge_aa()) return kEdgeAARadius;
    return params.cubic() ? kCubicRadius : kLinearRadius;
}

constexpr std::pair<std::uint32_t,std::uint32_t> project_axis(
        std::uint32_t start,std::uint32_t extent,std::uint32_t source,
        std::uint32_t target,unsigned radius) {
    const auto first = start - std::min(start,radius);
    const auto end = std::min<std::uint64_t>(source,std::uint64_t(start)+extent+radius);
    const auto lo = std::uint64_t(first)*target/source;
    const auto hi = (end*target+source-1)/source;
    // Include an output pixel on either edge for raster UV rounding.
    return {std::uint32_t(lo ? lo-1 : 0),std::uint32_t(std::min<std::uint64_t>(target,hi+1))};
}

// The source owner certifies black bounds or a change rectangle separately.
// Map either through the actual sampling footprint into the fitted drawable.
constexpr RepaintRegion project_affected_region(const BlitParams &params,PixelRect source,
                                                  PixelRect viewport) {
    if (!params.output_driven() || !params.supports_exact_area() ||
        !source.inside(params.source_width,params.source_height) ||
        viewport.width != params.target_width || viewport.height != params.target_height ||
        !viewport.inside(std::numeric_limits<std::uint32_t>::max(),
                         std::numeric_limits<std::uint32_t>::max())) return {};
    if (source.empty()) return {RepaintRegion::Kind::empty,{}};
    const auto radius = reconstruction_radius(params);
    const auto [x0,x1] = project_axis(source.x,source.width,params.source_width,params.target_width,radius);
    const auto [y0,y1] = project_axis(source.y,source.height,params.source_height,params.target_height,radius);
    if (x1-x0 == viewport.width && y1-y0 == viewport.height) return {};
    return RepaintRegion::clipped({viewport.x+x0,viewport.y+y0,x1-x0,y1-y0});
}
} // namespace ps2::native_video
