#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace at1::scene_motion {

// All positions are render-only homogeneous clip coordinates. Positive W at
// both endpoints keeps their convex interpolation in front of the eye. Depth
// may cross the near/far planes: retain the full triangles for the rasterizer
// to clip, just like the ordinary source draw. The scene producer supplies
// stable part, resource and camera-cut identities. There are no GS addresses.
struct Point {
    float x{}, y{}, depth{}, w{1.f};
    bool operator==(const Point &) const = default;
};

struct Draw {
    std::uint64_t part{}, lifetime{}, material_version{};
    std::uint32_t first{}, count{};
    bool operator==(const Draw &) const = default;
};

// Stamps describe an adjacent pair on one playback timeline. A producer must
// bump continuity for a cut/teleport or any change in object correspondence.
struct ScenePose {
    std::uint64_t tick{}, continuity{};
    std::int64_t time_ns{};
    unsigned width{}, height{};
    std::span<const Draw> draws;
    std::span<const Point> points;
};

struct Sample {
    std::int64_t offset_ns{}, span_ns{};
    double alpha() const noexcept { return static_cast<double>(offset_ns) / static_cast<double>(span_ns); }
};

// Authored simulation time. Zero is a valid first epoch; a negative time is
// missing evidence, never a reason to borrow a presentation timestamp.
struct SourceTime {
    std::uint64_t epoch{};
    std::int64_t time_ns{-1};
    bool operator==(const SourceTime &) const = default;
};

inline constexpr int max_rate_hz = 360;
inline constexpr unsigned nominal_source_rate_hz = 60;
inline constexpr unsigned max_motion_playout_ticks=3;
inline constexpr unsigned retained_source_capacity=max_motion_playout_ticks+1;
inline constexpr unsigned max_single_source_slots = max_rate_hz / nominal_source_rate_hz - 1;
// Three nominal transport ticks. Each nanosecond stamp may round 1/60 s up;
// keep that rational boundary without admitting an additional transport turn.
inline constexpr std::int64_t nominal_pair_limit_ns = 3 * ((1'000'000'000ll + nominal_source_rate_hz - 1) / nominal_source_rate_hz);
inline constexpr unsigned max_held_sources = nominal_pair_limit_ns * nominal_source_rate_hz / 1'000'000'000 - 1;
inline constexpr unsigned max_interior_slots = nominal_pair_limit_ns * max_rate_hz / 1'000'000'000 - 1;
inline constexpr bool supported_rate(int hz) noexcept {
    return hz == 0 || hz == 120 || hz == 144 || hz == 165 || hz == 200 || hz == 240 || hz == max_rate_hz;
}
// Only the production presenter may use this bound, with measured adjacent
// seals and explicit adaptive playout. Ordinary scene cadence still cuts at 50 ms.
inline constexpr std::int64_t measured_pair_limit_ns = 90'000'000;
inline constexpr std::int64_t adaptive_slack_ns = 8'000'000;
inline constexpr std::int64_t adaptive_max_delay_ns = measured_pair_limit_ns / 2 + adaptive_slack_ns;
// Map a time chosen by the existing host scheduler onto the known source
// interval. The two original deadlines stay fixed, and no poll/ACK/submit
// timestamp affects the visual phase. Endpoints map exactly to A and B.
[[nodiscard]] std::optional<Sample> sample_at(SourceTime left, SourceTime right,
    std::int64_t left_due_ns, std::int64_t right_due_ns, std::int64_t due_ns) noexcept;

// A clear-only pose is a valid source, but it cannot form a moving pair.
bool valid_pose(const ScenePose &pose) noexcept;

// Validate poses at their publication boundary once, not at every output Hz.
// The borrowed immutable data must stay alive through every evaluation and
// output is owned by the renderer. Scope: ordered triangle-list draws.
class Pair {
public:
    static std::optional<Pair> bind(const ScenePose &left, const ScenePose &right,
                                    bool measured = false) noexcept;
    bool evaluate(Sample sample, std::span<Point> out) const noexcept;
    std::int64_t left_ns() const noexcept { return left_.time_ns; }
    std::int64_t right_ns() const noexcept { return right_.time_ns; }

private:
    Pair(const ScenePose &left, const ScenePose &right) noexcept : left_(left), right_(right) {}
    ScenePose left_, right_;
};

// Query with an existing presentation owner's monotonic clock. The phase grid
// is anchored across pairs and rounded per slot (not period-by-period). Late
// calls return only the current slot, never a burst of old synthetic poses.
// Playback is delayed by the caller's one-source-pair playout buffer; no future
// pose extrapolation, simulation advance, ACK, sleep or present occurs here.
class Cadence {
public:
    bool configure(int hz) noexcept;
    void reset(std::int64_t anchor_ns) noexcept;
    std::optional<Sample> next(const Pair &pair, std::int64_t now_ns,
                               std::int64_t delay_ns) noexcept;

private:
    int hz_{};
    std::int64_t anchor_ns_{};
    std::int64_t latest_query_ns_{-1}, emitted_at_ns_{-1};
};

} // namespace at1::scene_motion
