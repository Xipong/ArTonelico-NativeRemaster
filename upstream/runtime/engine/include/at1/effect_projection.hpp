#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
#include "../../../runtime/include/ps2/cpu.hpp" // value-only local arithmetic workspace

namespace at1::effect_projection {

// The active source transform for one authored call of retail 2f0a3fe2.
// Columns x, y, z, w are the binary32 values consumed by 0x15873c
// (vf20..vf23), including the source viewport bias. These are live input
// state, not the actor's scale/pose and not a matrix fitted to output pixels.
using Matrix = std::array<std::array<float, 4>, 4>;
struct Source {
    std::uint32_t actor_flags{}; // effective wave actor +148, bit 5 selects projection
    std::optional<Matrix> matrix; // absent = no source-camera state for this call
};

struct Corner {
    std::int32_t x{}, y{}, z{}; // author's signed local XYZ before 0x157fc8, implicit W=1
};
struct FloatCorner {
    float x{}, y{}, z{}; // 0x127abc's local float coordinates, implicit W=1
};
struct Point {
    std::uint16_t x16{}, y16{}, z{}; // GS coordinate chart, Z16S, not clip space
    bool operator==(const Point &) const = default;
};
struct Strip {
    std::array<Point, 2> diagonal; // 00, 11, with UV from the wave composer
    bool culled{};
};

// A value-owned result of the same calculation as the native strip. The
// private retail ingress can restore VU-visible state when its exact input
// and matrix match; no guest register or memory address is retained here.
using Words = std::array<std::uint32_t, 4>;
struct LaneState {
    Words local, acc, divided, fixed;
    std::uint32_t q{}, mac{}, status{};
    bool operator==(const LaneState &) const = default;
};
using StripState = std::array<LaneState,2>;
struct Quad {
    std::array<Point,4> corners{};
    bool culled{};
};
struct QuadState {
    std::array<LaneState,4> corners{};
    unsigned completed{}; // original count=1 calls stop on the first clipped corner
};

// One immutable source matrix, validated once for an authored wave. The
// arithmetic workspace is local to this value; it never aliases live guest
// state. Every point overwrites the arithmetic inputs and status it reads,
// so a rejected point cannot contaminate the next strip.
class Projector {
    ps2::Vu0Regs registers_{};
    Projector() = default;
public:
    static std::optional<Projector> prepare(const Source &source) noexcept;
    std::optional<Strip> project(const std::array<Corner,2> &diagonal,
                                StripState *state=nullptr) noexcept;
    // The rotated source author invokes its projector separately for each
    // corner. This deliberately does not use the two-diagonal strip rule.
    // Unsupported arithmetic refuses the result without publishing state.
    std::optional<Quad> project_quad(const std::array<Corner,4> &corners,
                                    QuadState *state=nullptr) noexcept;
    // 0x128f2c projects one complete HSE part and then tests its aggregate
    // screen bounds. With two corners the writer emits a screen sprite;
    // with four it emits the projected strip. This is not four count=1
    // rotated-surface calls and must not cull on the first outside point.
    std::optional<Quad> project_hse(const std::array<FloatCorner,4> &corners,
                                   unsigned count) noexcept;
};
// 0x127b4c composes the context matrix with an authored scale matrix using
// VU operations, then leaves both the context and active camera changed.
std::optional<Matrix> scale_hse_matrix(const Matrix &,float x,float y) noexcept;
struct SurfaceProjection {
    Matrix matrix;
    StripState corners;
    bool operator==(const SurfaceProjection &) const = default;
};
struct ProjectionBatch {
    static constexpr std::size_t max_retained_strips=8192;
    // Wave authors keep one matrix. A plain/layered author may change the
    // active matrix through direct HSE before its next surface consumer.
    Matrix matrix{};
    std::vector<std::vector<StripState>> waves;
    std::vector<SurfaceProjection> surfaces;
    std::size_t retained_strips{};

    StripState *retain_surface(const Matrix &source) {
        if (retained_strips>=max_retained_strips) return nullptr;
        auto &entry=surfaces.emplace_back(SurfaceProjection{source,{}});
        ++retained_strips;
        return &entry.corners;
    }
};

// Project two authored corners, not a four-corner world quad. Preserve the
// original 1/16 XY truncation and 640x448 coarse rejection. No partial
// result on unsupported 2D placement, missing matrix, or unproved Z range.
std::optional<Strip> project(const Source &source, const std::array<Corner, 2> &diagonal,
                             StripState *state=nullptr) noexcept;

enum class Blend { source_over, additive };
struct Paint {
    std::array<std::uint8_t, 4> rgba; // source RGBAQ bytes; 0x80 = unity, not 0xff
    Blend blend;
    // Source TEST: GEQUAL, no alpha test/DATE. Source ZBUF: masked writes.
    // The native target and texture still have their own lifetime and state.
    static constexpr bool greater_equal_depth = true, write_depth = false, alpha_test = false;
    std::array<float, 4> factors() const noexcept;
};

// Takes the effective wave actor's +116 little-endian RGBA and +131 blend
// selector. Owns no destination state and never substitutes a default mode.
std::optional<Paint> paint(std::uint32_t rgba, std::uint8_t blend) noexcept;

} // namespace at1::effect_projection
