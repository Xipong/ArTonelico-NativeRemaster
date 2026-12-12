#pragma once
// Host presentation only. Never used by EE/SPU pacing or source-queue fences.
#include "../runtime/include/ps2/source_frame_range.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>
#include "../runtime/include/ps2/at1_session_timing.hpp"

namespace host_presentation {
using Clock = std::chrono::steady_clock;

// The EE stages its own paced edge immediately before publishing a source.
// This stamp travels inside the ordered publication; no display gate feeds
// back into the simulation or keeps a queue of mandatory pictures.
struct SourceStamp {
    std::uint64_t token{};
    Clock::time_point deadline{};
    Clock::duration period{};
};
inline thread_local SourceStamp source_stamp;

inline bool parse_limit(const char *text, int &fps) {
    fps = 60;
    if (!text) return true;
    const std::string_view value(text);
    if (value.empty()) return false;
    unsigned n = 0;
    for (const char ch : value) {
        if (ch < '0' || ch > '9') return false;
        const unsigned digit = unsigned(ch - '0');
        if (n > (2147483647u - digit) / 10u) return false;
        n = n * 10 + digit;
    }
    fps = int(n); // 0 explicitly means unlimited PRESENTATION, not PS2_NO_LIMIT.
    return true;
}
// Build menu choices without changing the saved cap. Query the display again
// for each edit: moving the window or changing desktop mode must not cache Hz.
inline std::vector<int> rates_for_display(std::vector<int> rates,int refresh,int selected) {
    if(refresh>0&&refresh<=1000)rates.push_back(refresh);
    if(selected>0)rates.push_back(selected); // retain custom cap after monitor move
    std::erase_if(rates,[](int n){return n<=0;});
    std::sort(rates.begin(),rates.end());
    rates.erase(std::unique(rates.begin(),rates.end()),rates.end());
    rates.push_back(0); // unlimited is always last, never the smallest numeric Hz
    return rates;
}
struct Snapshot {
    std::uint64_t ee{}, presents{}, failed{}, capped{}, intervals{};
    double interval_ms{}, p95_ms{}, max_ms{};
    // Distribution covers only the bounded recent successful-present gaps.
    // intervals/interval_ms above remain lifetime totals for delta reporting.
    double median_ms{}, p99_ms{}, session_max_ms{};
    std::size_t recent_intervals{};
    // Time the render owner actually reserved the slot minus its deadline.
    // Separate from native completion, scanout and game input latency.
    std::size_t deadline_samples{};
    std::uint64_t deadline_resyncs{};
    double deadline_p95_ms{}, deadline_p99_ms{};
};
// Render-owner policy: an elastic, ordered source journal must not turn
// into an unbounded input-to-image delay. Source commands are never dropped.
// In overload, spend fewer credits on optional visual samples until the
// consumer is close to the producer; still offer periodic display progress.
class SourceCatchup {
public:
    bool allow_visual(std::uint64_t pending, std::uint64_t consumed, bool exact_or_interactive,
                      std::optional<Clock::time_point> now = std::nullopt) {
        peak_pending_ = std::max(peak_pending_, pending);
        const bool recovery = !exact_or_interactive && pending >= 2;
        if (recovery && !active_) ++episodes_;
        active_ = recovery;
        if (!pending) recovery_sampled_ = false;
        if (exact_or_interactive || !pending || !have_admitted_) return true;

        // A completed source is already waiting. Do not start another
        // expensive sample of the same endpoint ahead of its successor.
        // Count popped seals, including multiple seals within one slice.
        const auto advanced = consumed - last_consumed_;
        if (advanced >= 2 && !active_) return true;
        // After a burst the journal may still have two seals waiting even
        // after we consumed three. Give that fresh endpoint one chance
        // before starting a fourth. A permanent backlog cannot keep taking
        // this shortcut. Failed drawable reservations don't spend it.
        if (pending == 2 && advanced >= 3 && !recovery_sampled_) return true;
        // Give the last waiting seal priority for at most two source
        // intervals. Keep the existing longer escape for deeper queues.
        // A stuck source (e.g. waiting for an upload) cannot starve display.
        const auto limit = std::chrono::milliseconds(active_ ? 50 : 33);
        if ((now ? *now : Clock::now()) - last_admitted_ >= limit) return true;
        ++deferred_turns_;
        return false;
    }
    void admitted(std::uint64_t consumed, Clock::time_point now = Clock::now()) {
        if (active_ && have_admitted_ && consumed - last_consumed_ >= 3)
            recovery_sampled_ = true;
        last_consumed_ = consumed;
        last_admitted_ = now;
        have_admitted_ = true;
    }
    // An expired cap constrains source work only when it is actually the
    // reason a new image cannot be recorded. An occupied WSI/recording slot
    // must not fragment the source into quarter-millisecond turns.
    double source_budget_ms(double cap_budget, bool cap_limited) const noexcept {
        return active_ ? 4.0 : cap_limited ? cap_budget : 1.0;
    }
    unsigned source_limit() const noexcept { return active_ ? 4u : 1u; }
    std::uint64_t peak_pending() const { return peak_pending_; }
    std::uint64_t episodes() const { return episodes_; }
    std::uint64_t deferred_turns() const { return deferred_turns_; }
private:
    bool active_{}, have_admitted_{}, recovery_sampled_{};
    std::uint64_t last_consumed_{};
    Clock::time_point last_admitted_{};
    std::uint64_t peak_pending_{}, episodes_{}, deferred_turns_{};
};

class Boundary {
public:
    void configure(int fps) {
        std::lock_guard lock(mutex_);
        const auto rate = std::clamp(fps, 0, 1'000'000'000); // no finer than one nanosecond
        // PC settings are reapplied for audio/input/video edits too. An
        // unchanged limit must not grant an extra frame or shift cadence.
        if (rate == rate_) return;
        rate_ = rate;
        phase_ = 0;
        deadline_write_ = deadline_used_ = 0;
        deadline_resyncs_ = 0;
        next_.store(unarmed,std::memory_order_release);
    }
    bool ready(Clock::time_point now = Clock::now()) const {
        return now >= observed_deadline();
    }
    // Optional trace of the existing cap; does not reserve a slot.
    Clock::time_point deadline() const {
        const auto next=observed_deadline();
        return next!=unarmed ? next : Clock::time_point{};
    }
    double work_budget_ms(double maximum, Clock::time_point now = Clock::now()) const {
        const auto next=observed_deadline();
        if (now >= next) return std::min(maximum, 0.25);
        return std::min(maximum, std::max(0.25, std::chrono::duration<double, std::milli>(next - now).count()));
    }
    // Reserve a visual sample after acquiring the drawable and recording credits.
    // No sleep or source-clock change. Keep phase across normal source jitter,
    // but discard a full missed period instead of accumulating a catch-up debt.
    bool begin(Clock::time_point now = Clock::now()) {
        std::lock_guard lock(mutex_);
        return begin_locked(now);
    }
    // Call only AFTER the native presentation result is known; acquire failure
    // is false. A queue drain / handled GPU request is NOT a success.
    void completed(bool success, Clock::time_point now = Clock::now()) {
        std::lock_guard lock(mutex_);
        if (!success) { ++failed_; return; }
        ++presents_;
        if (have_present_) {
            const double ms = std::chrono::duration<double, std::milli>(now - last_).count();
            gaps_[write_++ % gaps_.size()] = ms;
            used_ = std::min(used_ + 1, gaps_.size());
            ++intervals_;
            interval_ms_ += ms;
            session_max_ms_ = std::max(session_max_ms_, ms);
        }
        have_present_ = true;
        last_ = now;
    }
    void ee_vblank() { ee_.fetch_add(1, std::memory_order_relaxed); }
    Snapshot snapshot() const {
        Snapshot s{};
        decltype(gaps_) gaps;
        decltype(deadline_late_) lateness;
        {
            std::lock_guard lock(mutex_);
            s.ee = ee_.load(std::memory_order_relaxed);
            s.presents = presents_;
            s.failed = failed_;
            s.capped = capped_;
            s.intervals = intervals_;
            s.interval_ms = interval_ms_;
            s.session_max_ms = session_max_ms_;
            s.recent_intervals = used_;
            s.deadline_samples = deadline_used_;
            s.deadline_resyncs = deadline_resyncs_;
            std::copy_n(gaps_.begin(), used_, gaps.begin());
            std::copy_n(deadline_late_.begin(), deadline_used_, lateness.begin());
        }
        // The SDL overlay can sort its copy without delaying admission or WSI
        // completion on the graphics owner.
        if (const auto n = s.recent_intervals) {
            std::sort(gaps.begin(), gaps.begin() + n);
            s.median_ms = (gaps[(n - 1) / 2] + gaps[n / 2]) / 2;
            s.p95_ms = gaps[(n * 95 + 99) / 100 - 1];
            s.p99_ms = gaps[(n * 99 + 99) / 100 - 1];
            s.max_ms = gaps[n - 1];
        }
        if (const auto n = s.deadline_samples) {
            std::sort(lateness.begin(), lateness.begin() + n);
            s.deadline_p95_ms = lateness[(n * 95 + 99) / 100 - 1];
            s.deadline_p99_ms = lateness[(n * 99 + 99) / 100 - 1];
        }
        return s;
    }
private:
    mutable std::mutex mutex_;
    std::atomic<std::uint64_t> ee_{0};
    int rate_{};
    unsigned phase_{}; // index of next_ on the one-second rational grid
    Clock::duration cap_offset(unsigned slot) const {
        // Quantize down like the observed source clock. Rounding each cap
        // deadline up can miss a whole turn when a synchronized source is
        // sampled a fraction of one nanosecond before that exact deadline.
        return std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds(slot * 1'000'000'000ll / rate_));
    }
    Clock::time_point phase_successor(Clock::time_point next) const {
        if (next==unarmed) return unarmed;
        return next+(cap_offset(phase_+1)-cap_offset(phase_));
    }
    void record_deadline(Clock::time_point due,Clock::time_point now) {
        deadline_late_[deadline_write_++ % deadline_late_.size()]=
            std::chrono::duration<double,std::milli>(now-due).count();
        deadline_used_=std::min(deadline_used_+1,deadline_late_.size());
    }
    bool begin_locked(Clock::time_point now) {
        if (!rate_) return true;
        const auto next=next_.load(std::memory_order_relaxed);
        if (now<next) { ++capped_; return false; }
        const auto following=phase_successor(next);
        const bool resync=now>=following;
        if (next!=unarmed) {
            record_deadline(next,now);
            if (resync) ++deadline_resyncs_;
        }
        if (resync) phase_=0;
        if (++phase_==unsigned(rate_)) phase_=0;
        next_.store(resync ? now+cap_offset(1) : following,std::memory_order_release);
        return true;
    }
    // The planner sees one whole deadline without contending with the
    // submit worker's native completion counters. Only begin/configure
    // change it; period+deadline admission still remains under the mutex.
    static constexpr auto unarmed=Clock::time_point::min();
    std::atomic<Clock::time_point> next_{unarmed};
    Clock::time_point observed_deadline() const { return next_.load(std::memory_order_acquire); }
    Clock::time_point last_{};
    bool have_present_{};
    std::uint64_t presents_{}, failed_{}, capped_{}, intervals_{};
    double interval_ms_{}, session_max_ms_{};
    std::array<double, 240> gaps_{}; // bounded recent successful-present intervals
    std::size_t used_{}, write_{};
    std::array<double, 240> deadline_late_{}; // bounded recent capped slots
    std::size_t deadline_used_{}, deadline_write_{};
    std::uint64_t deadline_resyncs_{};
};
// One instance shared with the native GPU completion owner, including its
// asynchronous submit thread. Do NOT replace with one TU-local instance.
inline Boundary boundary;

using SourceAckWindow = ps2::diagnostics::SourceFrameRange<4096>;

struct SourceAckSelection {
    std::array<SourceAckWindow,8> windows{};
    std::size_t count{};
    bool includes(std::uint64_t source) const noexcept {
        for (std::size_t i=0;i<count;++i) if (windows[i].includes(source)) return true;
        return false;
    }
    static SourceAckSelection parse(std::string_view s) noexcept {
        SourceAckSelection result;
        std::uint64_t remaining=4096, last=0;
        for (;;) {
            const auto comma=s.find(',');
            const auto next=SourceAckWindow::parse(s.substr(0,comma));
            if (result.count==result.windows.size() || !next.first || next.first<=last) return {};
            const auto length=next.last-next.first+1;
            if (length>remaining) return {};
            remaining-=length;
            last=next.last;
            result.windows[result.count++]=next;
            if (comma==s.npos) return result;
            s.remove_prefix(comma+1);
        }
    }
};

inline void write_source_ack(std::FILE *stream, std::uint64_t source, long long ns) {
    std::fprintf(stream,"[native-source-ack] frame=%llu nanoseconds=%lld\n",
        static_cast<unsigned long long>(source),ns);
}

// Whole-route QA must not write to the Windows log on every Present. Retain
// the original callback order (including duplicates) and fail closed on
// overflow instead of dropping old entries to manufacture a short window.
template<std::size_t Capacity>
class SourceAckJournal {
    struct Sample { std::uint64_t source; long long ns; };
    std::mutex mutex_;
    std::array<Sample, Capacity> samples_{};
    std::size_t size_{};
    bool overflow_{}, closed_{};
public:
    void push(std::uint64_t source, long long ns) {
        std::lock_guard lock(mutex_);
        if (closed_) return;
        if (size_ < Capacity) samples_[size_++] = {source,ns};
        else overflow_ = true;
    }
    void finish(std::FILE *stream) {
        std::lock_guard lock(mutex_);
        if (closed_) return;
        closed_ = true;
        std::fputs("[native-source-ack-route] begin\n",stream);
        for (std::size_t i=0;i<size_;++i) write_source_ack(stream,samples_[i].source,samples_[i].ns);
        if (overflow_) std::fputs("[native-source-ack-overflow]\n",stream);
        std::fprintf(stream,"[native-source-ack-route] end records=%zu\n",size_);
    }
};

inline auto *source_ack_route() {
    static const bool enabled = [] {
        const char *value = std::getenv("AT1_SOURCE_ACK_ROUTE");
        return value && std::string_view(value)=="1";
    }();
    if (!enabled) return static_cast<SourceAckJournal<36000> *>(nullptr);
    static SourceAckJournal<36000> journal;
    return &journal;
}
inline void finish_source_ack_route() {
    if (auto *journal=source_ack_route()) journal->finish(stderr);
}

inline void completed(bool success, std::uint64_t source=0, Clock::time_point now=Clock::now()) {
    boundary.completed(success,now);
    if (success) ps2::session_timing::session.observe(ps2::session_timing::Metric::present_gap, source, 0, now);
    if (!success || !source) return;
    // The application boundary, not display telemetry. No output for an
    // untracked redraw or generated pose; the native owner passes its token.
    if (auto *journal=source_ack_route()) {
        const auto t=std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
        journal->push(source,static_cast<long long>(t));
        return; // never double-log when both QA selectors are set
    }
    static const auto selection=[] {
        const char *value=std::getenv("AT1_SOURCE_ACK_WINDOW");
        return value ? SourceAckSelection::parse(value) : SourceAckSelection{};
    }();
    if (selection.includes(source)) {
        const auto t=std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
        write_source_ack(stderr,source,static_cast<long long>(t));
    }
}
}


