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
#include "../runtime/include/at1_source_playout.hpp"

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
        original_epoch_.store(0,std::memory_order_relaxed);
        deadline_write_ = deadline_used_ = 0;
        deadline_resyncs_ = 0;
        next_.store(unarmed,std::memory_order_release);
    }
    // Equal-nominal originals follow the EE's existing audio-steered stamp.
    // Bound adjacent admissions by its fastest permitted period so a late
    // source cannot spend several expired turns in a burst.
    Clock::time_point original_deadline(Clock::time_point stamp,Clock::duration nominal,std::uint64_t epoch) const {
        std::lock_guard lock(mutex_);
        return original_deadline_locked(stamp,nominal,epoch);
    }
    bool begin_original(Clock::time_point stamp,Clock::duration nominal,std::uint64_t epoch,
                        Clock::time_point now=Clock::now()) {
        std::lock_guard lock(mutex_);
        const auto due=original_deadline_locked(stamp,nominal,epoch);
        if (now<due) { ++capped_; return false; }
        if (!matches_original_rate(nominal,epoch)) return begin_locked(now);
        record_deadline(due,now);
        last_original_admission_=now;
        original_epoch_.store(epoch,std::memory_order_relaxed);
        // An ordinary picture must still respect a full hard-cap period
        // after the most recently admitted original.
        phase_=1%unsigned(rate_);
        next_.store(now+cap_offset(1),std::memory_order_release);
        return true;
    }
    void clear_original_admission() {
        if (!original_epoch_.load(std::memory_order_relaxed)) return;
        std::lock_guard lock(mutex_);
        original_epoch_.store(0,std::memory_order_relaxed);
    }
    bool ready(Clock::time_point now = Clock::now()) const {
        return now >= observed_deadline();
    }
    // Predict begin() without spending the slot: an optional present must
    // leave the exact succeeding original an open slot at its own deadline.
    bool spare_before(Clock::time_point now,Clock::time_point original) const {
        std::lock_guard lock(mutex_);
        const auto next=next_.load(std::memory_order_relaxed);
        return now<original && now>=next && leaves_original_turn(now,next,original);
    }
    // A draw may finish before the cap opens. Predict the legal present time
    // without spending it, and still stop work at the exact source deadline.
    Clock::time_point preview_motion(Clock::time_point earliest,Clock::time_point expires,
                                     Clock::time_point original,unsigned nominal_hz) const {
        std::lock_guard lock(mutex_);
        const auto next=next_.load(std::memory_order_relaxed);
        const auto when=std::max(earliest,next);
        if (when>=expires || when>=original || !leaves_original_turn(when,next,original,nominal_hz))
            return {};
        return when;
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
    Clock::time_point nearby_source_slot(unsigned source_hz,Clock::time_point now,bool clocked_original=false) const {
        std::lock_guard lock(mutex_);
        if (!source_hz || (rate_ && (unsigned(rate_)<source_hz || (unsigned(rate_)==source_hz && !clocked_original))))
            return {};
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
    // Call immediately BEFORE the actual SDL_RenderPresent/at1HalSurfacePresent.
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
    std::atomic<std::uint64_t> original_epoch_{0};
    Clock::time_point last_original_admission_{};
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
    bool matches_original_rate(Clock::duration nominal,std::uint64_t epoch) const {
        return epoch && rate_ && nominal==cap_offset(1);
    }
    Clock::time_point original_deadline_locked(Clock::time_point stamp,Clock::duration nominal,
                                                std::uint64_t epoch) const {
        if (matches_original_rate(nominal,epoch) && original_epoch_.load(std::memory_order_relaxed)==epoch)
            return std::max(stamp,last_original_admission_+(nominal-nominal/100));
        return std::max(stamp,next_.load(std::memory_order_relaxed));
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
        original_epoch_.store(0,std::memory_order_relaxed);
        if (resync) phase_=0;
        if (++phase_==unsigned(rate_)) phase_=0;
        next_.store(resync ? now+cap_offset(1) : following,std::memory_order_release);
        return true;
    }
    bool leaves_original_turn(Clock::time_point when,Clock::time_point next,
                              Clock::time_point original,unsigned nominal_hz=0) const {
        if (!rate_) return true;
        const auto following=phase_successor(next);
        if (when<following) {
            // On the matching nominal grid, this unbroken cap phase owns B's first legal
            // turn at or after its source deadline. Never grant this allowance
            // when an optional present would resync the cap after a stall.
            return following<=original || (nominal_hz && unsigned(rate_)==nominal_hz);
        }
        return cap_offset(1)<=original-when;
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
using ::at1::scene_motion::max_motion_playout_ticks;
using ::at1::scene_motion::retained_source_capacity;

class SourceEdge {
public:
    struct MotionTiming {
        Clock::time_point deadline{};
        Clock::duration nominal_period{};
        Clock::time_point natural{};
        std::uint64_t epoch{};
        unsigned playout_ticks{};
    };
    void defer(std::uint64_t source) noexcept { held_.store(source,std::memory_order_release); }
    bool eligible(std::uint64_t source) const noexcept {
        return !source || held_.load(std::memory_order_acquire)!=source;
    }
    bool release(std::uint64_t source) noexcept {
        return source && held_.compare_exchange_strong(source,0,std::memory_order_acq_rel);
    }
    // Give the render owner bounded lookahead without extending held_ or
    // changing when simulation ticks or publishes any source.
    void configure_motion(int hz,unsigned playout_ticks=1,bool clock_originals=false) {
        const bool motion=hz>0 && hz<=::at1::scene_motion::max_rate_hz;
        const auto delay=std::clamp(playout_ticks,motion ? 1u : 0u,max_motion_playout_ticks)<<16;
        const unsigned config=motion ? unsigned(hz)|delay : clock_originals ? original_clock|delay : 0u;
        if (motion_config_.load(std::memory_order_relaxed)==config) return;
        std::lock_guard lock(motion_mutex_);
        if (motion_config_.load(std::memory_order_relaxed)==config) return;
        ++motion_epoch_;
        timings_ = {};
        last_post_source_=0;
        last_post_={};
        pressure_until_.store({},std::memory_order_release);
        motion_config_.store(config,std::memory_order_relaxed);
    }
    int motion_hz() const noexcept { return int(motion_config_.load(std::memory_order_relaxed)&0xffffu); }
    bool original_clocked() const noexcept { return (motion_config_.load(std::memory_order_relaxed)&original_clock)!=0; }
    std::uint64_t motion_epoch() const {
        std::lock_guard lock(motion_mutex_);
        return motion_hz() ? motion_epoch_ : 0;
    }
    std::uint64_t timing_epoch() const {
        if (!motion_config_.load(std::memory_order_relaxed)) return 0;
        std::lock_guard lock(motion_mutex_);
        return motion_config_.load(std::memory_order_relaxed) ? motion_epoch_ : 0;
    }
    void time_motion_source(std::uint64_t epoch, std::uint64_t source, Clock::time_point natural,
                            Clock::duration nominal_source_period,Clock::time_point observed={}) {
        if (!epoch || !source || natural <= Clock::time_point{} || nominal_source_period <= Clock::duration{}) return;
        std::lock_guard lock(motion_mutex_);
        const auto config=motion_config_.load(std::memory_order_relaxed);
        const auto delay_ticks=(config>>16)&3u;
        if (!config || epoch!=motion_epoch_ ||
            (delay_ticks && nominal_source_period>(Clock::time_point::max()-natural)/delay_ticks)) return;
        timings_[source % timings_.size()] = {
            source,{natural+nominal_source_period*delay_ticks,nominal_source_period,natural,epoch,delay_ticks}};
        // Only observe the producer here. Compare both actual spacing and
        // the stamp, since the EE clock can legitimately reset after a stall.
        if ((config&0xffffu) && observed>Clock::time_point{} && observed>last_post_) {
            const bool missed=observed-natural>nominal_source_period/2;
            const bool stretched=last_post_source_ && source>last_post_source_ && source-last_post_source_==1 &&
                observed-last_post_>nominal_source_period+nominal_source_period/2;
            if (missed || stretched)
                pressure_until_.store(observed+std::chrono::milliseconds(250),std::memory_order_release);
            last_post_source_=source;
            last_post_=observed;
        }
    }
    bool producer_ready_for_motion(Clock::time_point now) const noexcept {
        return now>=pressure_until_.load(std::memory_order_acquire);
    }
    MotionTiming motion_timing(std::uint64_t source) const {
        if (!source || !motion_hz()) return {};
        std::lock_guard lock(motion_mutex_);
        return motion_hz() ? timing_locked(source) : MotionTiming{};
    }
    MotionTiming original_timing(std::uint64_t source) const {
        if (!source || !original_clocked()) return {};
        std::lock_guard lock(motion_mutex_);
        return original_clocked() ? timing_locked(source) : MotionTiming{};
    }
    Clock::time_point motion_deadline(std::uint64_t source) const { return motion_timing(source).deadline; }

private:
    MotionTiming timing_locked(std::uint64_t source) const {
        const auto &entry=timings_[source%timings_.size()];
        return entry.source==source ? entry.timing : MotionTiming{};
    }
    struct Timing { std::uint64_t source{}; MotionTiming timing{}; };
    static constexpr unsigned original_clock=1u<<18;
    std::atomic<std::uint64_t> held_{0};
    std::atomic<unsigned> motion_config_{0};
    mutable std::mutex motion_mutex_;
    std::uint64_t motion_epoch_{},last_post_source_{};
    Clock::time_point last_post_{};
    std::atomic<Clock::time_point> pressure_until_{};
    std::array<Timing, 8> timings_{}; // timing evidence, never source pixels or an ACK
};
inline SourceEdge source_edge;

inline constexpr auto motion_record_lead = std::chrono::milliseconds(1);
inline constexpr auto slow_motion_record_lead = std::chrono::milliseconds(8);
inline constexpr auto slow_motion_limit = std::chrono::nanoseconds(::at1::scene_motion::measured_pair_limit_ns);
inline constexpr auto nominal_motion_limit = std::chrono::nanoseconds(::at1::scene_motion::nominal_pair_limit_ns);
inline unsigned motion_ordinals(int hz,Clock::duration span,unsigned held_sources=0) {
    if (hz<=0 || hz>::at1::scene_motion::max_rate_hz || span<=Clock::duration{} || span>nominal_motion_limit) return 0;
    if (held_sources>::at1::scene_motion::max_held_sources) return 0;
    const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(span).count();
    const auto nominal=((held_sources+1)*unsigned(hz)-1)/::at1::scene_motion::nominal_source_rate_hz;
    const auto limit=held_sources ? nominal : std::max(3u,nominal);
    return std::min(limit,unsigned((ns*hz-1)/1'000'000'000));
}

// At multiples of the 60 Hz transport, the middle turn belongs to the
// held source's exact deadline. Keep its neighbours on the original grid.
// Other rates take the held layers on their first grid turn at or after it.
inline Clock::duration motion_offset(int hz,unsigned ordinal,Clock::time_point first,
                                    std::span<const Clock::time_point> held_deadlines) {
    constexpr auto source_rate=::at1::scene_motion::nominal_source_rate_hz;
    for (unsigned i=0;i<held_deadlines.size();++i) {
        const auto held_offset=held_deadlines[i]-first;
        if (held_deadlines[i]!=Clock::time_point{} && held_offset>Clock::duration{} &&
            hz%source_rate==0 && ordinal==(i+1)*unsigned(hz)/source_rate &&
            held_offset>motion_grid(hz,ordinal-1) && held_offset<motion_grid(hz,ordinal+1))
            return held_offset;
    }
    return motion_grid(hz,ordinal);
}
inline bool valid_motion_holds(Clock::time_point first,Clock::time_point next,
                               std::span<const Clock::time_point> held_deadlines) {
    if (held_deadlines.size()>::at1::scene_motion::max_held_sources) return false;
    auto previous=first;
    bool ended=false;
    for (const auto held:held_deadlines) {
        if (held==Clock::time_point{}) { ended=true; continue; }
        if (ended || !(previous<held && held<next)) return false;
        previous=held;
    }
    return true;
}

// Could the ordinary, unextended interval still fund a nominal interior?
// Keep one grid turn for the exact successor and one nominal lead for encode
// and completion. As in motion_window(), the slot budget is bounded.
inline bool nominal_motion_room(int hz, Clock::time_point first, Clock::time_point next, Clock::time_point ready,
                                Clock::time_point shown, std::span<const Clock::time_point> held_deadlines) {
    if (hz<=0 || hz>::at1::scene_motion::max_rate_hz || first<=Clock::time_point{} ||
        next<=first || next-first>nominal_motion_limit ||
        !valid_motion_holds(first,next,held_deadlines)) return false;
    const auto held_sources=unsigned(std::count_if(held_deadlines.begin(),held_deadlines.end(),
        [](auto deadline){return deadline!=Clock::time_point{};}));
    const auto span=next-first;
    for (unsigned i=1;i<=motion_ordinals(hz,span,held_sources);++i) {
        const auto offset=motion_offset(hz,i,first,held_deadlines), following=motion_offset(hz,i+1,first,held_deadlines);
        if (following>span) break;
        if (first+offset<=shown) continue;
        const auto latest=first+std::min(following,span-(following-offset));
        if (ready<latest-motion_record_lead) return true;
    }
    return false;
}
inline bool nominal_motion_room(int hz, Clock::time_point first, Clock::time_point next, Clock::time_point ready,
                                Clock::time_point shown, Clock::time_point held_deadline={}) {
    return nominal_motion_room(hz,first,next,ready,shown,std::span(&held_deadline,1));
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
                                  unsigned consumed, std::span<const Clock::time_point> held_deadlines) {
    if (hz <= 0 || hz > ::at1::scene_motion::max_rate_hz) return {};
    if (first<=Clock::time_point{} || next<=first) return {};
    const auto held_sources=unsigned(std::count_if(held_deadlines.begin(),held_deadlines.end(),
        [](auto deadline){return deadline!=Clock::time_point{};}));
    if (!valid_motion_holds(first,next,held_deadlines)) return {};
    const auto ordinals=motion_ordinals(hz,next-first,held_sources);
    if (shown < first || shown > now || now >= next || consumed >= ordinals) return {};

    if (next - first > nominal_motion_limit) return {};
    const auto offset = [hz,first,held_deadlines](unsigned step) { return motion_offset(hz,step,first,held_deadlines); };
    for (unsigned ordinal = consumed + 1; ordinal <= ordinals; ++ordinal) {
        if (offset(ordinal) >= next - first) break;
        const auto due = first + offset(ordinal);
        const auto expires = first + std::min(offset(ordinal + 1), next - first);
        if (shown < due && now < expires) return {due,expires,ordinal};
    }
    return {};
}
inline MotionWindow motion_window(int hz, Clock::time_point first, Clock::time_point next,
                                  Clock::time_point shown, Clock::time_point now,
                                  unsigned consumed = 0, Clock::time_point held_deadline={}) {
    return motion_window(hz,first,next,shown,now,consumed,std::span(&held_deadline,1));
}

// Presentation turns leave the next native work item in the ring. An expired
// marker or an attempted handoff must let the queue progress.
class SourceTurn {
public:
    enum class WorkTurn { proceed, wait, present };

    bool has_reserved_submission(std::uint64_t token) const { return reserved_work_turn_==token; }

    WorkTurn before_work(std::uint64_t token, Clock::time_point deadline,
                       Clock::time_point now, bool producer_waiting, bool reserve_submission = false) {
        if (!token || token == work_turn_) return WorkTurn::proceed;
        if (now >= deadline) {
            // A refused admission must leave the native queue able to progress.
            work_turn_ = token;
            return WorkTurn::present;
        }
        if (reserve_submission) {
            reserved_work_turn_ = token;
            return WorkTurn::wait;
        }
        if (!producer_waiting && deadline - now <= std::chrono::milliseconds(2))
            return WorkTurn::wait;
        return WorkTurn::proceed;
    }

    void observe_world_seal(std::uint64_t source,std::size_t draws,Clock::duration wall) {
        const auto timing=source_edge.original_timing(source);
        if (timing.epoch && draws>=128) measured_={source,timing.epoch,draws,wall};
    }
    bool yield(std::uint64_t next_source,unsigned source_hz,Clock::time_point now,
               Clock::time_point original_due={},std::size_t next_world_draws=0) {
        const bool clocked=source_edge.original_clocked();
        const auto timing=original_due!=Clock::time_point{} && clocked && next_source>1
            ? source_edge.original_timing(next_source-1) : SourceEdge::MotionTiming{};
        // Use the same deadline that would admit this prepared original.
        // Bound the hold before the successor by half its nominal period.
        const auto slot=timing.epoch ? std::max(original_due,now) : boundary.nearby_source_slot(source_hz,now,clocked);
        auto lookahead=timing.nominal_period/2;
        if (timing.epoch && next_world_draws>=128 && measured_.epoch==timing.epoch &&
            measured_.source<next_source && next_source-measured_.source<=2 &&
            next_world_draws<=measured_.draws+measured_.draws/4 &&
            source_edge.original_timing(next_source).epoch==timing.epoch) {
            // The measured successor still has room after preserving the
            // due original. Include time for its final native hand-off.
            constexpr auto handoff=std::chrono::milliseconds(2);
            const auto fastest=timing.nominal_period-timing.nominal_period/100;
            if (measured_.wall>Clock::duration{} && measured_.wall+handoff<fastest)
                lookahead=std::max(lookahead,std::min(fastest,measured_.wall+handoff));
        }
        const bool within_lookahead=!timing.epoch || slot-now<=lookahead;
        if (next_source != source_) {
            source_ = next_source;
            timing_epoch_ = timing.epoch;
            deadline_ = within_lookahead ? slot : Clock::time_point{};
        }
        const auto expires=deadline_+retry_grace;
        return within_lookahead && deadline_ != Clock::time_point{} && slot != Clock::time_point{} &&
               timing.epoch == timing_epoch_ && now < expires && slot < expires;
    }
    // Valid after yield() grants the clocked original's turn.
    Clock::time_point clocked_deadline() const {
        return timing_epoch_ ? deadline_ : Clock::time_point{};
    }
private:
    static constexpr auto retry_grace=std::chrono::microseconds(250);
    std::uint64_t source_{}, timing_epoch_{};
    std::uint64_t work_turn_{};
    std::uint64_t reserved_work_turn_{};
    Clock::time_point deadline_{};
    struct WorldSeal {
        std::uint64_t source{}, epoch{};
        std::size_t draws{};
        Clock::duration wall{};
    } measured_;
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


