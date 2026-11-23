#include "at1/scene_motion.hpp"

#include <algorithm>
#include <cmath>
#include <functional>

namespace at1::scene_motion {
namespace {
constexpr std::int64_t second = 1'000'000'000;
// Do not draw a slow-motion tween across a hitch or suspended simulation.
constexpr std::int64_t longest_source_interval = 50'000'000;

bool finite(const Point p) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.depth) && std::isfinite(p.w) &&
           p.w > 0 && p.depth >= 0 && p.depth <= p.w;
}

bool overlap(std::span<const Point> a, std::span<const Point> b) noexcept {
    const std::less<const Point*> before;
    return before(a.data(), b.data() + b.size()) && before(b.data(), a.data() + a.size());
}

bool valid_layout(const ScenePose &pose) noexcept {
    if (!pose.continuity || pose.time_ns < 0 || !pose.width || !pose.height) return false;
    std::size_t end = 0;
    for (const auto &draw : pose.draws) {
        if (!draw.part || !draw.lifetime || !draw.material_version || draw.first != end ||
            !draw.count || draw.count % 3 || draw.count > pose.points.size() - end) return false;
        end += draw.count;
    }
    return end == pose.points.size();
}
} // namespace

bool supported_rate(int hz) noexcept {
    return hz == 0 || hz == 120 || hz == 144 || hz == 165 || hz == 200 || hz == 240;
}

bool valid_pose(const ScenePose &pose) noexcept {
    return valid_layout(pose) && std::ranges::all_of(pose.points, finite);
}

std::optional<Pair> Pair::bind(const ScenePose &left, const ScenePose &right) noexcept {
    if (left.continuity != right.continuity ||
        left.tick >= right.tick || right.tick - left.tick != 1 ||
        !valid_layout(left) || left.time_ns >= right.time_ns ||
        right.time_ns - left.time_ns > longest_source_interval ||
        left.width != right.width || left.height != right.height ||
        left.draws.empty() || left.points.size() != right.points.size() ||
        !std::ranges::equal(left.draws, right.draws)) return {};
    bool moving = false;
    for (std::size_t i = 0; i < left.points.size(); ++i) {
        const auto a = left.points[i], b = right.points[i];
        if (!finite(a) || !finite(b)) return {};
        moving |= a != b;
    }
    if (!moving) return {};
    return Pair(left, right);
}

bool Pair::evaluate(Sample sample, std::span<Point> out) const noexcept {
    if (sample.span_ns != right_ns() - left_ns() || sample.offset_ns <= 0 ||
        sample.offset_ns >= sample.span_ns || out.size() != left_.points.size() ||
        overlap(out, left_.points) || overlap(out, right_.points)) return false;
    const auto f = static_cast<float>(sample.alpha());
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto a = left_.points[i], b = right_.points[i];
        out[i] = {std::lerp(a.x, b.x, f), std::lerp(a.y, b.y, f), std::lerp(a.depth, b.depth, f), std::lerp(a.w, b.w, f)};
    }
    return true;
}

bool Cadence::configure(int hz) noexcept {
    if (!supported_rate(hz)) return false;
    hz_ = hz;
    return true;
}

void Cadence::reset(std::int64_t anchor_ns) noexcept {
    anchor_ns_ = anchor_ns;
    latest_query_ns_ = emitted_at_ns_ = -1;
}

std::optional<Sample> Cadence::next(const Pair &pair, std::int64_t now_ns,
                                    std::int64_t delay_ns) noexcept {
    if (!hz_ || anchor_ns_ < 0 || now_ns < anchor_ns_ || now_ns < latest_query_ns_ || delay_ns < 0) return {};
    latest_query_ns_ = now_ns;
    const auto elapsed = now_ns - anchor_ns_;
    // Split quotient and remainder: elapsed*Hz (and, below, index*1e9)
    // would overflow on an ordinary long-lived monotonic clock.
    const auto index = (elapsed / second) * hz_ + (elapsed % second) * hz_ / second;
    const auto due = anchor_ns_ + (index / hz_) * second + ((index % hz_) * second + hz_ - 1) / hz_;
    // A different grid must not replay a deadline before an already served poll.
    if (due <= emitted_at_ns_ || delay_ns > due) return {};
    const auto t = due - delay_ns;
    if (t <= pair.left_ns() || t >= pair.right_ns()) return {};
    emitted_at_ns_ = now_ns;
    return Sample{t - pair.left_ns(), pair.right_ns() - pair.left_ns()};
}
} // namespace at1::scene_motion
