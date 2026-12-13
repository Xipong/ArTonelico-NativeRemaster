#pragma once

#include <array>
#include <cstdint>
#include <variant>
#include <memory>

namespace ps2::screen_source { struct EffectGeometry; }

namespace ps2::renderer::gpu::hw {

// CPU raster geometry shared by source admission, sampling proofs and the
// native vertex compiler. Rectangles retain their authored extent; exact raw
// depth has an integer origin and separately rounded floating deltas.
struct ScenePrimitive {
    using XY=std::array<float,2>;
    struct Triangle { std::array<XY,3> points{}; };
    struct Rectangle { XY origin{},extent{}; };
    struct Line { XY first{},last{}; std::uint32_t steps{}; };
    struct Point { std::array<std::int32_t,2> position{}; };
    enum class Kind { triangle,rectangle,line,point };

    std::variant<Triangle,Rectangle,Line,Point> geometry{Triangle{}};
    std::array<std::uint32_t,3> rgba{};
    std::array<std::array<float,3>,3> stq{};
    std::array<std::uint8_t,3> fog{};
    std::uint32_t depth{};
    std::array<float,2> depth_delta{};
    std::uint32_t material{},provenance{};
    std::array<std::uint16_t,4> bounds{}; // inclusive left, top, right, bottom
    std::shared_ptr<const screen_source::EffectGeometry> effect;
    std::array<std::uint8_t,3> effect_vertices{0,1,2};
    std::array<int,2> effect_origin{};

    Kind kind() const noexcept { return static_cast<Kind>(geometry.index()); }
    const Triangle &triangle() const { return std::get<Triangle>(geometry); }
    const Rectangle &rectangle() const { return std::get<Rectangle>(geometry); }
    const Line &line() const { return std::get<Line>(geometry); }
    const Point &point() const { return std::get<Point>(geometry); }
};

inline constexpr std::uint32_t kSceneUpscaledSource=0x100u;
inline constexpr std::uint32_t kSceneStaticTexture=0x800u;
inline constexpr std::uint32_t kSceneStaticSprite=0x1000u;
inline constexpr std::uint32_t kSceneRenderedTexture=0x2000u;
inline constexpr std::uint32_t kSceneViewportSpace=0x4000u;
inline constexpr std::uint32_t kSceneSourceRightEdge=0x8000u;

} // namespace ps2::renderer::gpu::hw
