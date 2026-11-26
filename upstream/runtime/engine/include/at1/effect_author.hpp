#pragma once

#include "effect_wave.hpp"
#include "hse_geometry.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace at1::effect_author {

// All positions are in the author's 1/16-pixel grid, including the target
// origin. The origin maps to clip (-1,1); the far edge to (1,-1).
struct ClipTransform {
    std::int32_t x16{}, y16{};
    std::uint16_t width{}, height{};
    bool operator==(const ClipTransform &) const = default;
};
struct Scissor {
    std::int16_t left{}, top{}, right{}, bottom{}; // inclusive target pixels
    bool operator==(const Scissor &) const = default;
};
struct Material {
    // Add/subtract RGB sample straight color and raw alpha independently.
    // Coverage composition consumes an explicitly produced surface mask.
    enum class Blend : std::uint8_t {
        source_over, additive, modulated_add_rgb, subtractive_rgb,
        // A produced surface supplies coverage; tint supplies straight RGB
        // and opacity (128/128 is unity). Composition reads the destination
        // before each quad, allowing opacity above one without a clamped
        // fixed-function blend factor. Destination alpha is preserved.
        coverage_source_over_rgb,
        // RGB uses premultiplied source-over, while alpha stores the newest
        // sample, including zero. Its output may retain RGB with zero alpha;
        // consumers must select the corresponding surface coverage policy.
        source_over_replace_alpha,
        additive_replace_alpha,
    };
    enum class Coverage : std::uint8_t {
        alpha,
        // Binary mask: any nonzero color or alpha channel is covered. This
        // preserves colored history after a transparent alpha-replacing draw.
        nonzero_color_or_alpha,
    };
    enum class AlphaCompare : std::uint8_t {
        always, never, less, less_equal, equal, greater_equal, greater, not_equal,
    };
    enum class DestinationAlpha : std::uint8_t { always, zero, one };
    enum class DepthCompare : std::uint8_t { near_equal, always, never, near };
    struct AlphaTest {
        AlphaCompare compare = AlphaCompare::always;
        std::uint8_t reference{}; // round-to-nearest UNORM8 after texture and tint modulation
        bool operator==(const AlphaTest &) const = default;
    };
    std::array<float,4> tint{1,1,1,1}; // straight color multipliers
    Blend blend = Blend::source_over;
    AlphaTest alpha{};
    bool depth_write{}; // retain the target's depth comparison
    std::uint16_t rgb_weight=256; // strength for the RGB-only methods, in 1/256 units
    // Surface consumers may derive binary opacity from a producer that keeps
    // RGB history while replacing alpha. Immutable image/HSE draws use alpha.
    Coverage coverage = Coverage::alpha;
    DestinationAlpha destination_alpha = DestinationAlpha::always;
    DepthCompare depth_compare = DepthCompare::near_equal;

    constexpr bool uses_straight_sampling() const noexcept {
        return blend==Blend::modulated_add_rgb || blend==Blend::subtractive_rgb;
    }
    constexpr bool uses_surface_coverage() const noexcept {
        return blend==Blend::coverage_source_over_rgb;
    }

    constexpr bool valid() const noexcept {
        if (blend>Blend::additive_replace_alpha || alpha.compare>AlphaCompare::not_equal ||
            destination_alpha>DestinationAlpha::one ||
            depth_compare>DepthCompare::near ||
            coverage>Coverage::nonzero_color_or_alpha ||
            (coverage!=Coverage::alpha && !uses_surface_coverage() && blend!=Blend::source_over && blend!=Blend::additive &&
             blend!=Blend::source_over_replace_alpha && blend!=Blend::additive_replace_alpha)) return false;
        for (auto c:tint) if (!(c>=0 && c<=4)) return false;
        if (uses_surface_coverage()) return tint[0]<=1 && tint[1]<=1 && tint[2]<=1 &&
            tint[3]<=255.f/128 && rgb_weight==256;
        return uses_straight_sampling() ? tint[3]<=255.f/128 && rgb_weight<=256 :
            tint[3]<=1 && rgb_weight==256;
    }
    static constexpr Material from_alpha128_tint(std::array<std::uint8_t,4> c, Blend blend,
                                                  std::uint16_t weight=256) noexcept {
        return {{c[0]/128.f,c[1]/128.f,c[2]/128.f,c[3]/128.f},blend,{},false,weight};
    }
    bool operator==(const Material &) const = default;
};
struct RgbaImage {
    std::uint32_t width{}, height{};
    std::vector<hse_source::Pixel> pixels; // straight RGBA8; the upload owns premultiplication
};
struct Image {
    using Indexed = std::shared_ptr<const hse_source::IndexedImage>;
    using Rgba = std::shared_ptr<const RgbaImage>;
    std::uint16_t ordinal{};
    std::variant<Indexed,Rgba> pixels;
    // Resources are immutable within a generation. Cache identity is not
    // the ordinal, which is local to a group and can be reused by another.
    std::uint64_t generation{};
    bool linear{};
    // The latter keeps the unscaled source alpha byte (128 = unity), and
    // requires filtering RGB and alpha independently before modulation.
    enum class Sampling { premultiplied, straight_alpha128, straight_coverage };
    Sampling sampling{};
    enum class Address : std::uint8_t { clamp, repeat };
    Address address = Address::clamp;
    // Original five-bit palette components have zero-filled low bits. Keep
    // this resource interpretation explicit and separate from full-range
    // display expansion; it must happen before any texture filtering.
    enum class Precision : std::uint8_t { full, rgb5 };
    Precision precision = Precision::full;
};
struct Surface {
    ClipTransform clip;
    // A typed transient color result, independent of physical memory layout.
    // rgb5a1 retains five color bits and the high bit of authored alpha128;
    // rgb8 masks alpha writes; rgba8_alpha128 stores the authored alpha byte.
    // Ordinary rgba8 keeps the engine's normalized coverage representation.
    enum class Encoding : std::uint8_t { rgba8, rgb5a1, rgb8, rgba8_alpha128 };
    Encoding encoding = Encoding::rgba8;
};
// IDs are indices in Group::surfaces. Every clear/paint has a distinct ID,
// even when the original author reuses a physical allocation. Main scene = 0.
using SurfaceId = std::uint32_t;

struct HseDraw {
    SurfaceId target{};
    hse_source::Pose pose;
    hse_geometry::Transform transform;
    std::int32_t depth{}; // unconverted actor Z
    // Pose-part fades attenuate tint alpha in its authored 1/128-byte domain
    // before atlas sampling. ImageQuad already carries its resolved alpha.
    Material material;
    std::uint8_t color_mask{};
    struct Projection {
        // Source matrices, in authored column order; a projected actor's
        // local origin is not already a screen coordinate.
        std::array<float,16> view{}, screen{};
    };
    std::optional<Projection> projection;
};
struct Clear {
    SurfaceId target{};
    std::array<std::uint8_t,4> rgba{};
};
struct SpriteVertex {
    std::int32_t x16{}, y16{}, z{}, u16{}, v16{};
};
struct ImageQuad {
    SurfaceId target{};
    std::uint16_t image{};
    std::array<SpriteVertex,4> vertices{}; // four authored corners, strip order; UV in 1/16 texels
    Material material;
    std::optional<Scissor> scissor;
};
// The scene camera transforms authored mesh positions without a perspective
// divide. WGPU owns clipping and interpolation; resource IDs remain local to
// the group. Ordered material subsets can share the immutable geometry.
struct MeshVertex {
    std::array<float,4> clip{}; // X, Y, Z, W, before the target's aspect aperture
    std::array<float,2> uv{};   // normalized in the decoded, clamped image
    std::array<float,4> color{1,1,1,1};
};
struct MeshGeometry {
    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices; // triangle list in authored order
};
struct MeshDraw {
    SurfaceId target{};
    std::uint16_t image{};
    std::shared_ptr<const MeshGeometry> geometry;
    std::uint32_t first{}, count{}; // in indices; a complete triangle subset
    Material material;
    std::optional<Scissor> scissor;
};
// Ordered triangle geometry sampling an explicitly produced surface. No
// resource ordinal or reconstructed framebuffer state identifies its input.
struct SurfaceMesh {
    SurfaceId target{}, source{};
    std::shared_ptr<const MeshGeometry> geometry;
    std::uint32_t first{}, count{};
    Material material;
    std::optional<Scissor> scissor;
    Image::Address address = Image::Address::clamp;
    bool linear{};
};
struct Sprite {
    // The author writes the two diagonal corners of an axis-aligned sprite.
    std::array<SpriteVertex,2> vertices;
    bool culled{};
};
struct SurfaceDraw {
    SurfaceId source{}, target{};
    Material material;
    std::optional<Scissor> scissor;
    std::vector<Sprite> sprites;
    struct Quad {
        std::array<SpriteVertex,4> vertices; // strip order
        bool culled{};
    };
    std::vector<Quad> quads; // rotated surface draws, not diagonal sprites
    // Present only for wave draws. This is the continuous author input;
    // sprites above retain exact quantization, projection and culling.
    struct Wave {
        effect_wave::Axis axis{};
        std::int32_t phase_degrees{}, half_period{}, amplitude{};
        std::int16_t x{}, y{};
        std::int32_t z{};
        float x_scale{}, y_scale{};
        bool projected{};
    };
    std::optional<Wave> wave;
    Image::Address address = Image::Address::clamp;
    bool linear{};
};
using Pass = std::variant<Clear,HseDraw,SurfaceDraw,ImageQuad,MeshDraw,SurfaceMesh>;
struct Group {
    std::vector<Surface> surfaces;
    std::vector<Image> images;
    std::vector<Pass> passes; // author order across all surfaces and consumers
};

} // namespace at1::effect_author
