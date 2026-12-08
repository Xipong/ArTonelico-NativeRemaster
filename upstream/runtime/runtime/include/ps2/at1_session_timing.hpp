#pragma once

#include "terminal_log.hpp"
#include "at1_timing_inbox.hpp"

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
    source_to_present, source_present_gap, present_gap,
    image_publish_gap, image_to_present, new_image_present_gap,
    render_cpu, visual_state_present_gap, render_submit_to_present, count
};
inline constexpr const char *names[]{"ee-gap", "source-ready-gap", "source-publish-gap", "source-handoff",
    "source-to-present", "source-present-gap", "present-gap",
    "image-publish-gap", "image-to-present", "display-bank-present-gap",
    "render-cpu-wall", "changed-visual-state-present-gap", "render-submit-to-present-return"};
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
struct Image {
    std::uint64_t serial{}, lifetime{}, epoch{};
    std::uint32_t counter{};
    Time selected{};
    Clock::duration paused_at_selection{};
    explicit operator bool() const { return serial != 0; }
    bool same(const Image &other) const {
        return serial == other.serial && lifetime == other.lifetime && epoch == other.epoch;
    }
};
// Travels by value with the picture and the corresponding WSI completion.
struct SourceReceipt {
    std::uint64_t frame{}, epoch{};
    Time ready{};
    Clock::duration paused_at_ready{};
    Image image{};
};
struct Interval {
    std::uint64_t frame{}, epoch{}, previous_frame{}, previous_epoch{};
    Time begin{}, end{};
    std::array<Reason, reason_capacity> reasons{};
    Image image{};
    Time phase_begin{}; // actual post-resume boundary when begin was dwell-normalized
    Clock::duration duration() const { return end - begin; }
};
struct Series {
    std::uint64_t samples{}, over_20ms{}, over_50ms{}, over_100ms{};
    Clock::duration total{};
    std::array<Interval, worst_capacity> worst{};
    std::size_t retained{};
};

// Producers capture boundary timestamps locally. The collector ranks intervals
// and attributes cross-thread phases in publication order.
class Session {
    struct Point { std::uint64_t frame{}, epoch{}; Time time{}; bool valid{}; Image image{}; };
    // Crash output cannot take the collection mutex or access non-atomic rows.
    // Publish only the largest interval of each series, with its strongest
    // measured overlapping phase; a torn row is skipped without spinning.
    struct CrashRow {
        std::atomic<std::uint64_t> sequence{0}, frame{0}, epoch{0}, image_serial{0}, image_lifetime{0}, image_epoch{0};
        std::atomic<std::int64_t> begin{0}, end{0}, overlap{0};
        std::atomic<const char *> phase{nullptr}, route{nullptr};
        void publish(const Interval &value) {
            sequence.fetch_add(1, std::memory_order_acq_rel);
            frame.store(value.frame, std::memory_order_relaxed);
            epoch.store(value.epoch, std::memory_order_relaxed);
            image_serial.store(value.image.serial, std::memory_order_relaxed);
            image_lifetime.store(value.image.lifetime, std::memory_order_relaxed);
            image_epoch.store(value.image.epoch, std::memory_order_relaxed);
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
    mutable TimingInbox observations_;
    std::array<Series, metric_count> series_{};
    std::array<Point, metric_count> previous_{};
    std::array<CrashRow, metric_count> crash_{};
    // A retained interval can only overlap a later-reported span if its end
    // follows the span's begin. Eviction need not lower these upper bounds.
    std::array<Time, metric_count> retained_until_{};
    Time any_retained_until_{};
    std::array<Span, 256> recent_{};
    SourceReceipt last_ready_{};
    Clock::duration paused_total_{};
    std::size_t recent_next_{}, recent_size_{};
    std::uint64_t failed_sources_{}, deliberate_pauses_{};
    std::uint64_t visual_presents_{}, visual_changes_{}, unknown_visuals_{};
    bool paused_{};
    Time pause_started_{}, resumed_at_{};
    Image current_image_{}, shown_image_{};
    // Only the simulation owner selects images, seals sources and enters
    // menu holds. Its immutable receipt can travel before metrics catch up.
    bool source_paused_{};
    Time source_pause_started_{};
    Clock::duration source_paused_total_{};

    static void attach(Interval &interval, const Span &span) {
        const auto begin = std::max({interval.begin, interval.phase_begin, span.begin});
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
                  std::uint64_t previous_frame = 0, std::uint64_t previous_epoch = 0, const Image *image = nullptr) {
        if (end < begin) return;
        const auto index = static_cast<unsigned>(metric);
        auto &series = series_[index];
        const auto duration = end - begin;
        ++series.samples;
        series.total += duration;
        series.over_20ms += duration > 20ms;
        series.over_50ms += duration > 50ms;
        series.over_100ms += duration > 100ms;
        if (series.retained == worst_capacity && duration <= series.worst.back().duration()) return;
        const auto slot = std::min(series.retained++, worst_capacity - 1);
        series.retained = std::min(series.retained, worst_capacity);
        auto &entry = series.worst[slot];
        entry = {frame, epoch, previous_frame, previous_epoch, begin, end, {}, image ? *image : Image{},
                 metric == Metric::present_gap ? begin : std::max(begin, resumed_at_)};
        for (std::size_t i = 0; i != recent_size_; ++i) attach(entry, recent_[i]);
        auto rank = slot;
        while (rank && series.worst[rank].duration() > series.worst[rank-1].duration()) {
            std::swap(series.worst[rank], series.worst[rank-1]);
            --rank;
        }
        retained_until_[index] = std::max(end, retained_until_[index]);
        any_retained_until_ = std::max(end, any_retained_until_);
        if (rank == 0) crash_[index].publish(series.worst[0]);
    }
    void observe_locked(Metric metric, std::uint64_t frame, std::uint64_t epoch, Time now, const Image *image = nullptr) {
        auto &previous = previous_[static_cast<unsigned>(metric)];
        const bool same = image ? previous.image.same(*image) : frame == previous.frame && epoch == previous.epoch;
        if (previous.valid && same && metric != Metric::present_gap) return;
        const bool producer_clock = metric == Metric::ee_gap || metric == Metric::source_ready_gap ||
            metric == Metric::source_publish_gap || metric == Metric::image_publish_gap;
        const bool suspended = paused_ && producer_clock;
        if (!suspended && previous.valid && now >= previous.time)
            interval(metric, frame, epoch, previous.time, now, previous.frame, previous.epoch, image);
        previous = {frame, epoch, now, true, image ? *image : Image{}};
    }
    Clock::duration paused_at(Time now) const {
        return source_paused_total_ + (source_paused_ ? std::max(now - source_pause_started_, Clock::duration{}) : Clock::duration{});
    }
    Time active_start(Time stamp, Clock::duration already_paused) const {
        // An ongoing pause still exposes the first menu Present. Only a
        // finished dwell can be removed from an interval at the next resume.
        return stamp + std::max(paused_total_ - already_paused, Clock::duration{});
    }
    void image_visible_locked(const SourceReceipt &entry, Time now) {
        if (!entry.image || shown_image_.same(entry.image)) return;
        if (entry.image.selected != Time{})
            interval(Metric::image_to_present, entry.frame, entry.epoch,
                     active_start(entry.image.selected, entry.image.paused_at_selection), now, 0, 0, &entry.image);
        observe_locked(Metric::new_image_present_gap, entry.frame, entry.epoch, now, &entry.image);
        shown_image_ = entry.image;
    }

public:
    void observe(Metric metric, std::uint64_t frame, std::uint64_t epoch = 0, Time now = Clock::now()) {
        observations_.post([=, this] { observe_locked(metric, frame, epoch, now); });
    }
    // A real display-bank selection, independent of Vblank/source token churn.
    // The source thread latches this identity into each ordered transport ticket.
    void image_selected(std::uint64_t frame, std::uint64_t epoch, std::uint64_t lifetime,
                        std::uint64_t serial, std::uint32_t counter, Time now = Clock::now()) {
        if (!serial || !epoch || !lifetime) return;
        const Image image{serial, lifetime, epoch, counter, now, paused_at(now)};
        if (current_image_.same(image)) return;
        current_image_ = image;
        observations_.post([=, this] { observe_locked(Metric::image_publish_gap, frame, epoch, now, &image); });
    }
    void clear_image() {
        current_image_ = {}; // older source tickets retain their exact image
    }
    // Source authoring is complete, immediately before the ordered FIFO post.
    // This precedes publication because the consumer may run before post returns.
    SourceReceipt ready(std::uint64_t frame, std::uint64_t epoch, Time now = Clock::now()) {
        if (!frame) return {};
        if (last_ready_.frame != frame || last_ready_.epoch != epoch) {
            last_ready_ = {frame, epoch, now, paused_at(now), current_image_};
            observe(Metric::source_ready_gap, frame, epoch, now);
        }
        return last_ready_;
    }
    // FIFO post returned. A source receipt can already exist; this timestamp
    // never substitutes for the ready timestamp or invents a negative queue wait.
    void published(std::uint64_t frame, std::uint64_t epoch, Time now = Clock::now()) {
        if (!frame) return;
        observe(Metric::source_publish_gap, frame, epoch, now);
    }
    void received(const SourceReceipt &entry, Time now = Clock::now()) {
        if (!entry.frame) return;
        observations_.post([=, this] {
            // The FIFO advances this marker once, even if recording yields.
            interval(Metric::source_handoff, entry.frame, entry.epoch,
                     active_start(entry.ready, entry.paused_at_ready), now);
        });
    }
    void acknowledged(const SourceReceipt &entry, bool success, Time now = Clock::now()) {
        if (!entry.frame) return;
        observations_.post([=, this] {
            if (!success) { ++failed_sources_; return; }
            const auto &previous = previous_[static_cast<unsigned>(Metric::source_present_gap)];
            if (previous.valid && previous.frame == entry.frame && previous.epoch == entry.epoch) return;
            interval(Metric::source_to_present, entry.frame, entry.epoch,
                     active_start(entry.ready, entry.paused_at_ready), now, 0, 0, &entry.image);
            image_visible_locked(entry, now);
            observe_locked(Metric::source_present_gap, entry.frame, entry.epoch, now);
        });
    }
    void image_visible(const SourceReceipt &entry, Time now = Clock::now()) {
        if (!entry.frame) return;
        observations_.post([=, this] {
            image_visible_locked(entry, now);
        });
    }
    // CPU wall time covers evaluation, command recording and queue submission;
    // drawable acquisition and physical display latency are separate quantities.
    void rendered(std::uint64_t output,std::uint64_t epoch,Time begin,Time submitted) {
        observations_.post([=, this] {
            interval(Metric::render_cpu,output,epoch,begin,submitted);
        });
    }
    // The fingerprint covers the values actually sent to the visual renderer.
    // It excludes source tokens and timestamps. This is a changed-state metric,
    // not proof of distinct pixels or display scanout. Unknown keys never count
    // as movement merely because another Present returned successfully.
    void visual_presented(std::uint64_t output,std::uint64_t epoch,std::uint64_t content,
                          Time submitted,Time returned) {
        observations_.post([=, this] {
            ++visual_presents_;
            interval(Metric::render_submit_to_present,output,epoch,submitted,returned);
            auto &previous=previous_[static_cast<unsigned>(Metric::visual_state_present_gap)];
            if(!content) {++unknown_visuals_;previous.valid=false;return;}
            const Image image{content,epoch,epoch,0,submitted};
            if(previous.valid && previous.image.same(image))return;
            ++visual_changes_;
            observe_locked(Metric::visual_state_present_gap,output,epoch,returned,&image);
        });
    }
    void phase(const Span &span) {
        if (!span.phase || span.end - span.begin < 1ms) return;
        observations_.post([=, this] {
            recent_[recent_next_] = span;
            recent_next_ = (recent_next_ + 1) % recent_.size();
            recent_size_ = std::min(recent_size_ + 1, recent_.size());
            // A phase may finish after a boundary on another thread. Attach it to
            // retained intervals then as well, preserving the original begin/end.
            if (span.begin >= any_retained_until_) return;
            for (std::size_t i = 0; i != metric_count; ++i) {
                auto &series = series_[i];
                if (!series.retained || span.begin >= retained_until_[i]) continue;
                const auto previous = series.worst[0].reasons[0].overlap;
                for (std::size_t n = 0; n != series.retained; ++n) attach(series.worst[n], span);
                if (series.worst[0].reasons[0].overlap > previous) crash_[i].publish(series.worst[0]);
            }
        });
    }
    void pause(bool paused, Time now = Clock::now()) {
        if (source_paused_ == paused) return;
        source_paused_ = paused;
        if (paused) source_pause_started_ = now;
        else source_paused_total_ += std::max(now - source_pause_started_, Clock::duration{});
        observations_.post([=, this] {
            deliberate_pauses_ += paused;
            paused_ = paused;
            if (paused) { pause_started_ = now; return; }
            paused_total_ += std::max(now - pause_started_, Clock::duration{});
            resumed_at_ = now;
            // Exclude only the intentional producer dwell. Output remains live:
            // its first menu Present, slow rendering and already queued handoffs
            // must still expose the cost of opening the menu.
            const auto omit_dwell = [&](Time &stamp) {
                if (stamp != Time{} && now > stamp)
                    stamp += now - std::max(stamp, pause_started_);
            };
            for (std::size_t i = 0; i != metric_count; ++i)
                if (i != static_cast<unsigned>(Metric::present_gap) && previous_[i].valid)
                    omit_dwell(previous_[i].time);
        });
    }
    Series snapshot(Metric metric) const {
        return observations_.snapshot([&] { return series_[static_cast<unsigned>(metric)]; });
    }
    struct CrashSample {
        std::uint64_t frame{}, epoch{}, image_serial{}, image_lifetime{}, image_epoch{};
        std::int64_t begin{}, end{}, overlap{};
        const char *phase{}, *route{};
    };
    bool crash_sample(Metric metric, CrashSample &out) const noexcept {
        const auto &entry = crash_[static_cast<unsigned>(metric)];
        const auto sequence = entry.sequence.load(std::memory_order_acquire);
        if (!sequence || sequence & 1u) return false;
        out = {entry.frame.load(std::memory_order_relaxed), entry.epoch.load(std::memory_order_relaxed),
               entry.image_serial.load(std::memory_order_relaxed), entry.image_lifetime.load(std::memory_order_relaxed),
               entry.image_epoch.load(std::memory_order_relaxed),
               entry.begin.load(std::memory_order_relaxed), entry.end.load(std::memory_order_relaxed),
               entry.overlap.load(std::memory_order_relaxed), entry.phase.load(std::memory_order_relaxed),
               entry.route.load(std::memory_order_relaxed)};
        std::atomic_thread_fence(std::memory_order_acquire);
        return sequence == entry.sequence.load(std::memory_order_relaxed);
    }
    void write(std::FILE *out) const {
        struct Report {
            std::array<Series, metric_count> series;
            std::uint64_t failed_sources, deliberate_pauses, visual_presents, visual_changes, unknown_visuals;
        };
        const auto report = observations_.snapshot([&] {
            return Report{series_, failed_sources_, deliberate_pauses_, visual_presents_, visual_changes_, unknown_visuals_};
        });
        std::fprintf(out, "[session-timing] failed_sources=%llu deliberate_pauses=%llu retained_per_metric=%zu\n",
            static_cast<unsigned long long>(report.failed_sources),
            static_cast<unsigned long long>(report.deliberate_pauses), worst_capacity);
        std::fprintf(out,"[visual-state-timing] presents=%llu changed_states=%llu unknown_states=%llu physical_display_latency=unmeasured\n",
            static_cast<unsigned long long>(report.visual_presents),static_cast<unsigned long long>(report.visual_changes),
            static_cast<unsigned long long>(report.unknown_visuals));
        for (std::size_t i = 0; i != metric_count; ++i) {
            const auto &series = report.series[i];
            const auto ms = [](auto duration) { return std::chrono::duration<double, std::milli>(duration).count(); };
            std::fprintf(out, "[session-timing-series] metric=%s samples=%llu over_20ms=%llu over_50ms=%llu over_100ms=%llu max_ms=%.3f retained=%zu mean_ms=%.3f\n",
                names[i], static_cast<unsigned long long>(series.samples), static_cast<unsigned long long>(series.over_20ms),
                static_cast<unsigned long long>(series.over_50ms), static_cast<unsigned long long>(series.over_100ms),
                series.retained ? ms(series.worst[0].duration()) : 0.0, series.retained,
                series.samples ? ms(series.total)/double(series.samples) : 0.0);
            for (std::size_t n = 0; n != series.retained; ++n) {
                const auto &entry = series.worst[n];
                std::fprintf(out, "[session-timing-worst] metric=%s rank=%zu frame=%llu epoch=%llu previous_frame=%llu previous_epoch=%llu image_serial=%llu image_lifetime=%llu image_epoch=%llu image_counter=%u begin=%lld end=%lld ms=%.3f\n",
                    names[i], n + 1, static_cast<unsigned long long>(entry.frame), static_cast<unsigned long long>(entry.epoch),
                    static_cast<unsigned long long>(entry.previous_frame), static_cast<unsigned long long>(entry.previous_epoch),
                    static_cast<unsigned long long>(entry.image.serial), static_cast<unsigned long long>(entry.image.lifetime),
                    static_cast<unsigned long long>(entry.image.epoch), unsigned(entry.image.counter),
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

// Fatal Vulkan callbacks use _Exit and cannot run normal session teardown. Use
// the existing bounded host preservation path with the lock-free maxima.
inline void write_terminal() noexcept {
    for (std::size_t i = 0; i != metric_count; ++i) {
        Session::CrashSample row;
        if (!session.crash_sample(static_cast<Metric>(i), row)) continue;
        terminal_log::report("[session-timing-terminal] metric=%s frame=%llu epoch=%llu image_serial=%llu image_lifetime=%llu image_epoch=%llu begin=%lld end=%lld phase=%s route=%s overlap_ns=%lld\n",
            names[i], static_cast<unsigned long long>(row.frame), static_cast<unsigned long long>(row.epoch),
            static_cast<unsigned long long>(row.image_serial), static_cast<unsigned long long>(row.image_lifetime),
            static_cast<unsigned long long>(row.image_epoch), static_cast<long long>(row.begin),
            static_cast<long long>(row.end), row.phase ? row.phase : "unattributed",
            row.route ? row.route : "unknown", static_cast<long long>(row.overlap));
    }
}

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
