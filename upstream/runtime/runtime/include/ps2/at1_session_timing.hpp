#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace ps2::session_timing {

using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
using namespace std::chrono_literals;

enum class Metric : unsigned {
    ee_gap, source_ready_gap, source_publish_gap, source_handoff,
    source_to_present, new_image_present_gap, present_gap, count
};
inline constexpr const char *names[]{"ee-gap", "source-ready-gap", "source-publish-gap", "source-handoff",
    "source-to-present", "new-image-present-gap", "present-gap"};
inline constexpr std::size_t metric_count = static_cast<unsigned>(Metric::count);
inline constexpr std::size_t worst_capacity = 16, reason_capacity = 4;

inline std::int64_t nanoseconds(Time time) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count();
}
struct Span {
    const char *phase{}, *route{}; // call sites supply static names
    std::uint64_t frame{}, a{}, b{};
    Time begin{}, end{};
};
struct Reason { Span span{}; Clock::duration overlap{}; };
struct Interval {
    std::uint64_t frame{}, epoch{}, previous_frame{}, previous_epoch{};
    Time begin{}, end{};
    std::array<Reason, reason_capacity> reasons{};
    Clock::duration duration() const { return end - begin; }
};
struct Series {
    std::uint64_t samples{}, over_20ms{}, over_50ms{}, over_100ms{};
    std::array<Interval, worst_capacity> worst{};
    std::size_t retained{};
};

// Always-on evidence, independent of the optional detailed trace and the FPS
// overlay's last 240 Presents. No file IO, allocation, frame retention, queue
// admission or pacing. A mutex is taken only at source/Present boundaries and
// when an already existing phase scope exceeded one millisecond.
class Session {
    struct Point { std::uint64_t frame{}, epoch{}; Time time{}; bool valid{}; };
    struct Source {
        std::uint64_t frame{}, epoch{};
        Time ready{};
        bool valid{}, received{}, shown{};
    };
    // Crash output cannot take the collection mutex or access non-atomic rows.
    // Publish only the largest interval of each series, with its strongest
    // measured overlapping phase; a torn row is skipped without spinning.
    struct CrashRow {
        std::atomic<std::uint64_t> sequence{0}, frame{0}, epoch{0};
        std::atomic<std::int64_t> begin{0}, end{0}, overlap{0};
        std::atomic<const char *> phase{nullptr}, route{nullptr};
        void publish(const Interval &value) {
            sequence.fetch_add(1, std::memory_order_acq_rel);
            frame.store(value.frame, std::memory_order_relaxed);
            epoch.store(value.epoch, std::memory_order_relaxed);
            begin.store(nanoseconds(value.begin), std::memory_order_relaxed);
            end.store(nanoseconds(value.end), std::memory_order_relaxed);
            phase.store(value.reasons[0].span.phase, std::memory_order_relaxed);
            route.store(value.reasons[0].span.route, std::memory_order_relaxed);
            overlap.store(std::chrono::duration_cast<std::chrono::nanoseconds>(value.reasons[0].overlap).count(),
                          std::memory_order_relaxed);
            sequence.fetch_add(1, std::memory_order_release);
        }
    };
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(std::atomic<const char *>::is_always_lock_free);
    mutable std::mutex mutex_;
    std::array<Series, metric_count> series_{};
    std::array<Point, metric_count> previous_{};
    std::array<CrashRow, metric_count> crash_{};
    std::array<Span, 256> recent_{};
    std::array<Source, 64> sources_{};
    std::size_t recent_next_{}, recent_size_{};
    std::uint64_t failed_sources_{}, missing_sources_{}, deliberate_pauses_{};
    bool paused_{};

    static void attach(Interval &interval, const Span &span) {
        const auto begin = std::max(interval.begin, span.begin);
        const auto end = std::min(interval.end, span.end);
        if (end <= begin) return;
        const auto overlap = end - begin;
        auto &reasons = interval.reasons;
        if (overlap < 1ms || overlap <= reasons.back().overlap) return;
        for (const auto &reason : reasons)
            if (reason.span.phase == span.phase && reason.span.route == span.route &&
                reason.span.begin == span.begin && reason.span.end == span.end) return;
        reasons.back() = {span, overlap};
        for (std::size_t i = reasons.size() - 1; i && reasons[i].overlap > reasons[i-1].overlap; --i)
            std::swap(reasons[i], reasons[i-1]);
    }
    void interval(Metric metric, std::uint64_t frame, std::uint64_t epoch, Time begin, Time end,
                  std::uint64_t previous_frame = 0, std::uint64_t previous_epoch = 0) {
        if (end < begin) return;
        const auto index = static_cast<unsigned>(metric);
        auto &series = series_[index];
        const auto duration = end - begin;
        ++series.samples;
        series.over_20ms += duration > 20ms;
        series.over_50ms += duration > 50ms;
        series.over_100ms += duration > 100ms;
        if (series.retained == worst_capacity && duration <= series.worst.back().duration()) return;
        const auto slot = std::min(series.retained++, worst_capacity - 1);
        series.retained = std::min(series.retained, worst_capacity);
        auto &entry = series.worst[slot];
        entry = {frame, epoch, previous_frame, previous_epoch, begin, end, {}};
        for (std::size_t i = 0; i != recent_size_; ++i) attach(entry, recent_[i]);
        for (std::size_t i = slot; i && series.worst[i].duration() > series.worst[i-1].duration(); --i)
            std::swap(series.worst[i], series.worst[i-1]);
        crash_[index].publish(series.worst[0]);
    }
    void observe_locked(Metric metric, std::uint64_t frame, std::uint64_t epoch, Time now) {
        auto &previous = previous_[static_cast<unsigned>(metric)];
        if (previous.valid && frame == previous.frame && epoch == previous.epoch && metric != Metric::present_gap) return;
        if (!paused_ && previous.valid && now >= previous.time)
            interval(metric, frame, epoch, previous.time, now, previous.frame, previous.epoch);
        previous = {frame, epoch, now, !paused_};
    }
    Source *source(std::uint64_t frame, std::uint64_t epoch) {
        auto &entry = sources_[frame % sources_.size()];
        return entry.valid && entry.frame == frame && entry.epoch == epoch ? &entry : nullptr;
    }

public:
    void observe(Metric metric, std::uint64_t frame, std::uint64_t epoch = 0, Time now = Clock::now()) {
        std::lock_guard lock(mutex_);
        observe_locked(metric, frame, epoch, now);
    }
    // Source authoring is complete, immediately before the ordered FIFO post.
    // This precedes publication because the consumer may run before post returns.
    void ready(std::uint64_t frame, std::uint64_t epoch, Time now = Clock::now()) {
        if (!frame) return;
        std::lock_guard lock(mutex_);
        if (source(frame, epoch)) return;
        sources_[frame % sources_.size()] = {frame, epoch, now, true, false, false};
        observe_locked(Metric::source_ready_gap, frame, epoch, now);
    }
    // FIFO post returned. A source receipt can already exist; this timestamp
    // never substitutes for the ready timestamp or invents a negative queue wait.
    void published(std::uint64_t frame, std::uint64_t epoch, Time now = Clock::now()) {
        if (!frame) return;
        observe(Metric::source_publish_gap, frame, epoch, now);
    }
    void received(std::uint64_t frame, std::uint64_t epoch, Time now = Clock::now()) {
        if (!frame) return;
        std::lock_guard lock(mutex_);
        auto *entry = source(frame, epoch);
        if (!entry || entry->received) return;
        entry->received = true;
        if (!paused_) interval(Metric::source_handoff, frame, epoch, entry->ready, now);
    }
    void acknowledged(std::uint64_t frame, std::uint64_t epoch, bool success, Time now = Clock::now()) {
        if (!frame) return; // repeats/generated poses do not advance this clock
        std::lock_guard lock(mutex_);
        if (!success) { ++failed_sources_; return; }
        auto *entry = source(frame, epoch);
        if (entry && entry->shown) return;
        if (entry) {
            entry->shown = true;
            if (!paused_) interval(Metric::source_to_present, frame, epoch, entry->ready, now);
        } else ++missing_sources_;
        observe_locked(Metric::new_image_present_gap, frame, epoch, now);
    }
    void phase(const Span &span) {
        if (!span.phase || span.end - span.begin < 1ms) return;
        std::lock_guard lock(mutex_);
        recent_[recent_next_] = span;
        recent_next_ = (recent_next_ + 1) % recent_.size();
        recent_size_ = std::min(recent_size_ + 1, recent_.size());
        // A phase may finish after a boundary on another thread. Attach it to
        // retained intervals then as well, preserving the original begin/end.
        for (std::size_t i = 0; i != metric_count; ++i) {
            auto &series = series_[i];
            for (std::size_t n = 0; n != series.retained; ++n) attach(series.worst[n], span);
            if (series.retained) crash_[i].publish(series.worst[0]);
        }
    }
    void pause(bool paused) {
        std::lock_guard lock(mutex_);
        if (paused_ == paused) return;
        deliberate_pauses_ += paused;
        paused_ = paused;
        // An intentional quick-menu dwell is not a transition stall. Rearm
        // boundary clocks, preserving all prior session evidence and totals.
        previous_ = {};
        if (!paused) for (auto &entry : sources_) entry.valid = false;
    }
    Series snapshot(Metric metric) const {
        std::lock_guard lock(mutex_);
        return series_[static_cast<unsigned>(metric)];
    }
    struct CrashSample {
        std::uint64_t frame{}, epoch{};
        std::int64_t begin{}, end{}, overlap{};
        const char *phase{}, *route{};
    };
    bool crash_sample(Metric metric, CrashSample &out) const noexcept {
        const auto &entry = crash_[static_cast<unsigned>(metric)];
        const auto sequence = entry.sequence.load(std::memory_order_acquire);
        if (!sequence || sequence & 1u) return false;
        out = {entry.frame.load(std::memory_order_relaxed), entry.epoch.load(std::memory_order_relaxed),
               entry.begin.load(std::memory_order_relaxed), entry.end.load(std::memory_order_relaxed),
               entry.overlap.load(std::memory_order_relaxed), entry.phase.load(std::memory_order_relaxed),
               entry.route.load(std::memory_order_relaxed)};
        return sequence == entry.sequence.load(std::memory_order_acquire);
    }
    void write(std::FILE *out) const {
        std::lock_guard lock(mutex_);
        std::fprintf(out, "[session-timing] failed_sources=%llu unmatched_sources=%llu deliberate_pauses=%llu retained_per_metric=%zu\n",
            static_cast<unsigned long long>(failed_sources_), static_cast<unsigned long long>(missing_sources_),
            static_cast<unsigned long long>(deliberate_pauses_), worst_capacity);
        for (std::size_t i = 0; i != metric_count; ++i) {
            const auto &series = series_[i];
            const auto ms = [](auto duration) { return std::chrono::duration<double, std::milli>(duration).count(); };
            std::fprintf(out, "[session-timing-series] metric=%s samples=%llu over_20ms=%llu over_50ms=%llu over_100ms=%llu max_ms=%.3f retained=%zu\n",
                names[i], static_cast<unsigned long long>(series.samples), static_cast<unsigned long long>(series.over_20ms),
                static_cast<unsigned long long>(series.over_50ms), static_cast<unsigned long long>(series.over_100ms),
                series.retained ? ms(series.worst[0].duration()) : 0.0, series.retained);
            for (std::size_t n = 0; n != series.retained; ++n) {
                const auto &entry = series.worst[n];
                std::fprintf(out, "[session-timing-worst] metric=%s rank=%zu frame=%llu epoch=%llu previous_frame=%llu previous_epoch=%llu begin=%lld end=%lld ms=%.3f\n",
                    names[i], n + 1, static_cast<unsigned long long>(entry.frame), static_cast<unsigned long long>(entry.epoch),
                    static_cast<unsigned long long>(entry.previous_frame), static_cast<unsigned long long>(entry.previous_epoch),
                    static_cast<long long>(nanoseconds(entry.begin)), static_cast<long long>(nanoseconds(entry.end)), ms(entry.duration()));
                for (const auto &reason : entry.reasons) if (reason.span.phase)
                    std::fprintf(out, "[session-timing-phase] metric=%s rank=%zu phase=%s route=%s frame=%llu a=%llu b=%llu begin=%lld end=%lld overlap_ms=%.3f\n",
                        names[i], n + 1, reason.span.phase, reason.span.route ? reason.span.route : "unknown",
                        static_cast<unsigned long long>(reason.span.frame), static_cast<unsigned long long>(reason.span.a),
                        static_cast<unsigned long long>(reason.span.b), static_cast<long long>(nanoseconds(reason.span.begin)),
                        static_cast<long long>(nanoseconds(reason.span.end)), ms(reason.overlap));
            }
        }
    }
};
inline Session session;

class Scope {
    Span span_{};
public:
    Scope(const char *phase, const char *route, std::uint64_t frame, std::uint64_t a, std::uint64_t b)
        : span_{phase, route, frame, a, b, phase ? Clock::now() : Time{}, {}} {}
    Scope(const Scope &) = delete;
    ~Scope() {
        if (span_.phase) { span_.end = Clock::now(); session.phase(span_); }
    }
};
class Pause {
public:
    Pause() { session.pause(true); }
    Pause(const Pause &) = delete;
    ~Pause() { session.pause(false); }
};

} // namespace ps2::session_timing
