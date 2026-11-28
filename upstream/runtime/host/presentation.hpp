#pragma once
// Host presentation only. Never used by EE/SPU pacing or source-queue fences.
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <vector>
#include "../engine/include/at1/scene_motion.hpp"

namespace host_presentation {
using Clock = std::chrono::steady_clock;

inline Clock::duration motion_grid(int hz,unsigned step=1) {
    return std::chrono::ceil<Clock::duration>(std::chrono::nanoseconds((step * 1'000'000'000ll + hz - 1) / hz));
}
// The launcher/settings transaction publishes a validated request, not an
// achieved frame rate. Native motion decides whether each draw can use it.
inline std::atomic<int> requested_interpolation_hz{0};
inline void set_interpolation_hz(int hz) { requested_interpolation_hz.store(hz, std::memory_order_relaxed); }
inline int interpolation_hz() { return requested_interpolation_hz.load(std::memory_order_relaxed); }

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
    // Predict begin() without spending the slot: an optional present must
    // leave the exact succeeding original an open slot at its own deadline.
    bool spare_before(Clock::time_point now,Clock::time_point original) const {
        std::lock_guard lock(mutex_);
        const auto next=next_.load(std::memory_order_relaxed);
        if(now>=original || now<next) return false;
        if (!rate_) return true;
        const auto following=phase_successor(next);
        return (now<following ? following : now+cap_offset(1))<=original;
    }
    // Optional trace of the existing cap; does not reserve a slot.
    Clock::time_point deadline() const {
        const auto next=observed_deadline();
        return next!=unarmed ? next : Clock::time_point{};
    }
    int effective_motion_rate(int requested) const {
        if (!requested || !::at1::scene_motion::supported_rate(requested)) return 0;
        std::lock_guard lock(mutex_);
        const auto hz = rate_ ? std::min(requested, rate_) : requested;
        // No interior can fit a <=20 Hz grid inside the 50 ms guard.
        return hz>20 ? hz : 0;
    }
    // Only a faster presenter can spend a recovery slot without competing
    // with the next nominal simulation picture. This does not reserve it.
    Clock::time_point nearby_source_slot(unsigned source_hz, Clock::time_point now) const {
        std::lock_guard lock(mutex_);
        if (!source_hz || (rate_ && unsigned(rate_)<=source_hz)) return {};
        const auto slot = std::max(next_.load(std::memory_order_relaxed), now);
        return slot - now <= std::chrono::milliseconds(2) ? slot : Clock::time_point{};
    }
    // Render-owner waits must wake for the next presentation deadline even if
    // the EE/VU queues are empty. Round DOWN: the final sub-ms tail is yielded,
    // never a fixed sleep that quantizes output to the source cadence.
    int wait_timeout_ms(int maximum, Clock::time_point now = Clock::now()) const {
        const auto next=observed_deadline();
        if (now >= next) return 0;
        return std::min(maximum, int(std::chrono::duration_cast<std::chrono::milliseconds>(next - now).count()));
    }
    double work_budget_ms(double maximum, Clock::time_point now = Clock::now()) const {
        const auto next=observed_deadline();
        if (now >= next) return std::min(maximum, 0.25);
        return std::min(maximum, std::max(0.25, std::chrono::duration<double, std::milli>(next - now).count()));
    }
    // Call immediately BEFORE the actual SDL_RenderPresent/wgpuSurfacePresent.
    // No sleep or source-clock change. Keep phase across normal source jitter,
    // but discard a full missed period instead of accumulating a catch-up debt.
    bool begin(Clock::time_point now = Clock::now()) {
        std::lock_guard lock(mutex_);
        if (!rate_) return true;
        const auto next=next_.load(std::memory_order_relaxed);
        if (now < next) { ++capped_; return false; }
        const auto following=phase_successor(next);
        const bool resync=now>=following;
        if (next!=unarmed) {
            const auto late = now - next;
            deadline_late_[deadline_write_++ % deadline_late_.size()] = std::chrono::duration<double, std::milli>(late).count();
            deadline_used_ = std::min(deadline_used_ + 1, deadline_late_.size());
            if (resync) ++deadline_resyncs_;
        }
        if (resync) phase_=0;
        if (++phase_==unsigned(rate_)) phase_=0;
        next_.store(resync ? now+cap_offset(1) : following,std::memory_order_release);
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
    // The planner sees one whole deadline without contending with the
    // submit worker's native completion counters. Only begin/configure
    // change it; period+deadline admission still remains under the mutex.
    static constexpr auto unarmed=Clock::time_point::min();
    std::atomic<Clock::time_point> next_{unarmed};
    Clock::time_point observed_deadline() const { return next_.load(std::memory_order_acquire); }
    Clock::time_point last_{};
    bool have_present_{};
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

// One simulation producer may give the renderer an exact future source to
// prepare. This gate controls acquisition only: preparation and retirement
// remain owned by the render thread, and this never counts an ACK.
class SourceEdge {
public:
    struct MotionTiming { Clock::time_point deadline{}; Clock::duration nominal_period{}; };
    void defer(std::uint64_t source) noexcept { held_.store(source,std::memory_order_release); }
    bool eligible(std::uint64_t source) const noexcept {
        return !source || held_.load(std::memory_order_acquire)!=source;
    }
    bool release(std::uint64_t source) noexcept {
        return source && held_.compare_exchange_strong(source,0,std::memory_order_acq_rel);
    }
    // One presentation-only source period lets the next actual pose finish
    // before the oldest pose's interior windows. This does NOT extend `held_`,
    // calculate a token, or command the simulation to wait any longer.
    void configure_motion(int hz) {
        if (motion_hz() == hz) return;
        std::lock_guard lock(motion_mutex_);
        if (motion_hz() == hz) return;
        ++motion_epoch_;
        timings_ = {};
        motion_hz_.store(hz, std::memory_order_relaxed);
    }
    int motion_hz() const noexcept { return motion_hz_.load(std::memory_order_relaxed); }
    std::uint64_t motion_epoch() const {
        std::lock_guard lock(motion_mutex_);
        return motion_hz() ? motion_epoch_ : 0;
    }
    void time_motion_source(std::uint64_t epoch, std::uint64_t source, Clock::time_point natural,
                            Clock::duration nominal_source_period) {
        if (!epoch || !source || natural <= Clock::time_point{} || nominal_source_period <= Clock::duration::zero() ||
            natural > Clock::time_point::max() - nominal_source_period) return;
        std::lock_guard lock(motion_mutex_);
        if (motion_hz() && epoch == motion_epoch_)
            timings_[source % timings_.size()] = {source, {natural + nominal_source_period,nominal_source_period}};
    }
    MotionTiming motion_timing(std::uint64_t source) const {
        if (!source || !motion_hz()) return {};
        std::lock_guard lock(motion_mutex_);
        const auto &entry = timings_[source % timings_.size()];
        return entry.source == source ? entry.timing : MotionTiming{};
    }
    Clock::time_point motion_deadline(std::uint64_t source) const { return motion_timing(source).deadline; }

private:
    struct Timing { std::uint64_t source{}; MotionTiming timing{}; };
    std::atomic<std::uint64_t> held_{0};
    std::atomic<int> motion_hz_{0};
    mutable std::mutex motion_mutex_;
    std::uint64_t motion_epoch_{};
    std::array<Timing, 8> timings_{}; // timing evidence, never source pixels or an ACK
};
inline SourceEdge source_edge;

inline constexpr auto motion_record_lead = std::chrono::milliseconds(1);
inline constexpr auto slow_motion_record_lead = std::chrono::milliseconds(8);
inline constexpr auto slow_motion_limit = std::chrono::nanoseconds(::at1::scene_motion::measured_pair_limit_ns);
inline constexpr auto nominal_motion_limit = std::chrono::nanoseconds(::at1::scene_motion::nominal_pair_limit_ns);
inline unsigned motion_ordinals(int hz) {
    // Preserve the existing three-slot budget up to 240 Hz. Higher capped
    // grids can use additional ordinals within one nominal 60 Hz interval.
    return std::max(3u, unsigned(hz-1)/60);
}

// Could the ordinary, unextended interval still fund a nominal interior?
// Keep one grid turn for the exact successor and one nominal lead for encode
// and completion. As in motion_window(), the slot budget is bounded.
inline bool nominal_motion_room(int hz, Clock::time_point first, Clock::time_point next, Clock::time_point ready, Clock::time_point shown) {
    if (hz<=0 || hz>::at1::scene_motion::max_rate_hz || first<=Clock::time_point{} ||
        next<=first || next-first>nominal_motion_limit) return false;
    const auto span=next-first;
    for (unsigned i=1;i<=motion_ordinals(hz);++i) {
        const auto offset=motion_grid(hz,i), following=motion_grid(hz,i+1);
        if (following>span) break;
        if (first+offset<=shown) continue;
        const auto latest=first+std::min(following,span-(following-offset));
        if (ready<latest-motion_record_lead) return true;
    }
    return false;
}

// Only a certified exact pair with an actual A ACK may use one short spare
// turn. This plans transport only, not a fixed geometry midpoint. The
// already-established exact B deadline never moves.
struct PairMidpoint {
    Clock::time_point due{}, expires{};
    explicit operator bool() const noexcept { return due!=Clock::time_point{}; }
};
inline PairMidpoint pair_midpoint(int hz, Clock::duration nominal, Clock::time_point left_produced,
        Clock::time_point right_produced, Clock::time_point shown, Clock::time_point now,
        Clock::time_point natural, Clock::time_point cap_deadline) {
    using namespace std::chrono;
    if (hz<=0 || hz>::at1::scene_motion::max_rate_hz || nominal<=Clock::duration{} || left_produced<=Clock::time_point{} ||
        right_produced<=left_produced || now<right_produced || now-right_produced>slow_motion_limit ||
        shown<left_produced || shown>now || now-shown>slow_motion_limit) return {};
    const auto grid=motion_grid(hz), gap=right_produced-left_produced;
    // Near-nominal source production can still miss the nominal display
    // window. Only actual output turns and the unchanged B deadline matter.
    if (gap<2*grid+2ms || gap>slow_motion_limit) return {};
    const auto lead=std::clamp<Clock::duration>(gap/3,5ms,slow_motion_record_lead);
    constexpr auto grace=2ms;
    // Final submit/receipt publication is mandatory work, not optional
    // display residency. Spend at most one measured source interval
    // after the exact moving pair is available to the render owner.
    const auto bound=std::min<Clock::duration>(gap,gap/2+nanoseconds(::at1::scene_motion::adaptive_slack_ns));
    if (now>Clock::time_point::max()-bound) return {};
    const auto limit=now+bound;
    const auto due=std::max(now+lead,cap_deadline);
    if (due-now>slow_motion_record_lead || due>limit || limit-due<grace+grid) return {};
    const auto expires=due+grace;
    if (natural<=expires || natural-expires<grid) return {};
    return {due,expires};
}

struct MotionWindow {
    Clock::time_point deadline{}, expires{};
    unsigned ordinal{};
};
// Anchor to the first exact display deadline, not the end of rendering or a
// late host poll. Select a still-live window directly, never a catch-up burst.
inline MotionWindow motion_window(int hz, Clock::time_point first, Clock::time_point next,
                                  Clock::time_point shown, Clock::time_point now,
                                  unsigned consumed = 0) {
    if (hz <= 0 || hz > ::at1::scene_motion::max_rate_hz) return {};
    const auto ordinals=motion_ordinals(hz);
    if (first <= Clock::time_point{} || next <= first ||
        shown < first || shown > now || now >= next || consumed >= ordinals) return {};

    if (next - first > nominal_motion_limit) return {};
    const auto offset = [hz](unsigned step) { return motion_grid(hz,step); };
    for (unsigned ordinal = consumed + 1; ordinal <= ordinals; ++ordinal) {
        if (offset(ordinal) >= next - first) break;
        const auto due = first + offset(ordinal);
        const auto expires = first + std::min(offset(ordinal + 1), next - first);
        if (shown < due && now < expires) return {due, expires, ordinal};
    }
    return {};
}

// The render ring keeps one already queued marker in place, not another
// retained picture. Never re-arm an expired turn for that same marker.
class SourceTurn {
public:
    bool yield(std::uint64_t next_source, unsigned source_hz, Clock::time_point now) {
        const auto slot = boundary.nearby_source_slot(source_hz, now);
        if (next_source != source_) {
            source_ = next_source;
            expires_ = slot == Clock::time_point{} ? slot : slot + std::chrono::microseconds(250);
        }
        return slot != Clock::time_point{} && now < expires_ && slot < expires_;
    }
private:
    std::uint64_t source_{};
    Clock::time_point expires_{};
};

struct SourceAckWindow {
    std::uint64_t first{}, last{};
    bool includes(std::uint64_t source) const noexcept { return first && first<=source && source<=last; }
    static SourceAckWindow parse(std::string_view s) noexcept {
        SourceAckWindow result;
        const auto sep=s.find(':');
        if (!sep || sep==s.npos || sep+1==s.size()) return {};
        const auto parse_id=[](std::string_view text,std::uint64_t &id) {
            const auto end=text.data()+text.size();
            const auto [ptr,ec]=std::from_chars(text.data(),end,id);
            return ptr==end && ec==std::errc{};
        };
        if (!parse_id(s.substr(0,sep),result.first) || !parse_id(s.substr(sep+1),result.last) ||
            !result.first || result.last<result.first || result.last-result.first>=4096) return {};
        return result;
    }
};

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

inline void completed(bool success, std::uint64_t source=0) {
    const auto now=Clock::now();
    boundary.completed(success,now);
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


