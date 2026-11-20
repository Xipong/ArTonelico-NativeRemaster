#pragma once
// Host presentation only. Never used by EE/SPU pacing or source-queue fences.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <vector>

namespace host_presentation {
using Clock = std::chrono::steady_clock;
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
    double median_ms{}, p99_ms{};
    std::size_t recent_intervals{};
    // Time the render owner actually reserved the slot minus its deadline.
    // Separate from native completion, scanout and game input latency.
    std::size_t deadline_samples{};
    std::uint64_t deadline_resyncs{};
    double deadline_p95_ms{}, deadline_p99_ms{};
};
class Boundary {
public:
    void configure(int fps) {
        std::lock_guard lock(mutex_);
        const auto period = fps > 0 ? std::chrono::nanoseconds(std::int64_t(std::ceil(1e9 / fps))) : std::chrono::nanoseconds::zero();
        // PC settings are reapplied for audio/input/video edits too. An
        // unchanged limit must not grant an extra frame or shift cadence.
        if (period == period_) return;
        period_ = period;
        armed_ = false;
        deadline_write_ = deadline_used_ = 0;
        deadline_resyncs_ = 0;
    }
    bool ready(Clock::time_point now = Clock::now()) const {
        std::lock_guard lock(mutex_);
        return !period_.count() || !armed_ || now >= next_;
    }
    // Render-owner waits must wake for the next presentation deadline even if
    // the EE/VU queues are empty. Round DOWN: the final sub-ms tail is yielded,
    // never a fixed sleep that quantizes 165/200/240 Hz to the source cadence.
    int wait_timeout_ms(int maximum, Clock::time_point now = Clock::now()) const {
        std::lock_guard lock(mutex_);
        if (!period_.count() || !armed_ || now >= next_) return 0;
        return std::min(maximum, int(std::chrono::duration_cast<std::chrono::milliseconds>(next_ - now).count()));
    }
    double work_budget_ms(double maximum, Clock::time_point now = Clock::now()) const {
        std::lock_guard lock(mutex_);
        if (!period_.count() || !armed_) return std::min(maximum, 0.25);
        return std::min(maximum, std::max(0.25, std::chrono::duration<double, std::milli>(next_ - now).count()));
    }
    // Call immediately BEFORE the actual SDL_RenderPresent/wgpuSurfacePresent.
    // No sleep or source-clock change. Keep phase across normal source jitter,
    // but discard a full missed period instead of accumulating a catch-up debt.
    bool begin(Clock::time_point now = Clock::now()) {
        std::lock_guard lock(mutex_);
        if (period_.count() && armed_) {
            if (now < next_) { ++capped_; return false; }
            const auto late = now - next_;
            deadline_late_[deadline_write_++ % deadline_late_.size()] = std::chrono::duration<double, std::milli>(late).count();
            deadline_used_ = std::min(deadline_used_ + 1, deadline_late_.size());
            if (late < period_) next_ += period_;
            else {
                ++deadline_resyncs_;
                next_ = now + period_;
            }
        } else next_ = now + period_;
        armed_ = true;
        return true;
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
        }
        have_present_ = true;
        last_ = now;
    }
    void ee_vblank() { ee_.fetch_add(1, std::memory_order_relaxed); }
    Snapshot snapshot() const {
        std::lock_guard lock(mutex_);
        Snapshot s{ee_.load(std::memory_order_relaxed), presents_, failed_, capped_, intervals_, interval_ms_, 0, 0};
        if (used_) {
            auto sorted = gaps_;
            std::sort(sorted.begin(), sorted.begin() + used_);
            s.median_ms = (sorted[(used_ - 1) / 2] + sorted[used_ / 2]) / 2;
            s.p95_ms = sorted[(used_ * 95 + 99) / 100 - 1];
            s.p99_ms = sorted[(used_ * 99 + 99) / 100 - 1];
            s.max_ms = sorted[used_ - 1];
            s.recent_intervals = used_;
        }
        s.deadline_resyncs = deadline_resyncs_;
        if (deadline_used_) {
            auto sorted = deadline_late_;
            std::sort(sorted.begin(), sorted.begin() + deadline_used_);
            s.deadline_samples = deadline_used_;
            s.deadline_p95_ms = sorted[(deadline_used_ * 95 + 99) / 100 - 1];
            s.deadline_p99_ms = sorted[(deadline_used_ * 99 + 99) / 100 - 1];
        }
        return s;
    }
private:
    mutable std::mutex mutex_;
    std::atomic<std::uint64_t> ee_{0};
    std::chrono::nanoseconds period_{};
    Clock::time_point next_{}, last_{};
    bool armed_{}, have_present_{};
    std::uint64_t presents_{}, failed_{}, capped_{}, intervals_{};
    double interval_ms_{};
    std::array<double, 240> gaps_{}; // bounded recent successful-present intervals
    std::size_t used_{}, write_{};
    std::array<double, 240> deadline_late_{}; // bounded recent capped slots
    std::size_t deadline_used_{}, deadline_write_{};
    std::uint64_t deadline_resyncs_{};
};
// Render-owner metadata for ONE retained immutable picture, never a queue or
// a read of the EE's latest frame. The caller owns the corresponding pixels.
// Replacing an unseen picture retires its token false. A native present consumes
// a pending token exactly once; timer-only repeats never invent pointer ACKs.
class LatestPicture {
public:
    bool available() const { return available_; }
    std::uint64_t frame() const { return frame_; }
    template<class Ack> void replace(std::uint64_t frame, const Ack &ack) {
        if (available_ && frame == frame_) return;
        completed(false, ack);
        frame_ = frame;
        pending_ = frame != 0;
        available_ = true;
    }
    template<class Ack> void completed(bool success, const Ack &ack) {
        if (pending_) { pending_ = false; ack(frame_, success); }
    }
    template<class Ack> void clear(const Ack &ack) {
        completed(false, ack);
        available_ = false;
        frame_ = 0;
    }
private:
    std::uint64_t frame_{};
    bool available_{}, pending_{};
};
// One instance shared with the native GPU completion owner, including its
// asynchronous submit thread. Do NOT replace with one TU-local instance.
inline Boundary boundary;
inline bool begin() { return boundary.begin(); }
inline void completed(bool success) { boundary.completed(success); }
}


