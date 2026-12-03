#pragma once

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string_view>

namespace ps2::tail_trace {

using Clock = std::chrono::steady_clock;
// Sparse GPU phase samples from both submit owners. Static-lifetime labels;
// no file I/O between source ACKs. The host dumps after its worker drain.
class SlowJournal {
    struct Sample { const char *phase, *route; std::uint64_t frame, commands; unsigned queued; Clock::time_point begin, end; };
    std::mutex mutex_;
    std::array<Sample,4096> samples_{};
    std::size_t size_{}, dropped_{};
public:
    void add(const char *phase,const char *route,std::uint64_t frame,std::uint64_t commands,unsigned queued,
             Clock::time_point begin,Clock::time_point end) {
        std::lock_guard guard(mutex_);
        if(size_==samples_.size()) { ++dropped_; return; }
        samples_[size_++]={phase,route,frame,commands,queued,begin,end};
    }
    void finish(std::FILE *out) {
        std::lock_guard guard(mutex_);
        const auto ns=[](auto t){return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count());};
        for(std::size_t i=0;i<size_;++i) {
            const auto &s=samples_[i];
            std::fprintf(out,"[route-step] phase=%s route=%s frame=%llu commands=%llu queued=%u begin=%lld end=%lld\n",
                s.phase,s.route,static_cast<unsigned long long>(s.frame),static_cast<unsigned long long>(s.commands),s.queued,ns(s.begin),ns(s.end));
        }
        std::fprintf(out,"[route-steps] records=%zu dropped=%zu\n",size_,dropped_);
        size_=dropped_=0;
    }
};
inline SlowJournal &slow_journal() { static SlowJournal journal; return journal; }
inline bool defer_slow_steps() {
    static const bool enabled=[] {
        const auto route=std::getenv("AT1_SOURCE_ACK_ROUTE"), trace=std::getenv("AT1_GPU_LIVE_TRACE_MS");
        return route && std::string_view(route)=="1" && trace && *trace;
    }();
    return enabled;
}
struct Range { std::uint64_t first{}, last{}; };
inline const Range &range() {
    static const Range value = [] {
        const char *env = std::getenv("AT1_RENDER_TAIL_TRACE");
        if (!env) return Range{};
        const std::string_view text(env);
        const auto colon = text.find(':');
        if (colon == text.npos) return Range{};
        Range result;
        const auto parse = [](std::string_view token, std::uint64_t &n) {
            const auto [end, ec] = std::from_chars(token.data(), token.data()+token.size(), n);
            return ec == std::errc{} && end == token.data()+token.size();
        };
        if (!parse(text.substr(0,colon),result.first) || !parse(text.substr(colon+1),result.last) ||
            !result.first || result.last < result.first || result.last - result.first > 255) return Range{};
        return result;
    }();
    return value;
}
inline bool includes(std::uint64_t frame) { const auto &r = range(); return r.first && r.first <= frame && frame <= r.last; }
inline bool trace_input_edges(std::uint64_t frame) {
    static const bool enabled=[] {
        const auto *setting=std::getenv("AT1_INPUT_EDGE_TRACE_QA");
        return setting && std::string_view(setting)=="1";
    }();
    return enabled && includes(frame);
}
// Original controller bits for the D-pad and the area-map button (R2).
inline constexpr std::uint16_t observed_pad_buttons=0xf0u | (1u<<9);
// Render owner only. Source posts carry their own frame/queue identity instead.
inline thread_local std::uint64_t source_frame = 0;
struct Event {
    const char *name;
    std::uint64_t frame, a, b;
    Clock::time_point begin, end;
};
inline void write_event(std::FILE *out, const Event &event) {
    const auto ns=[](Clock::time_point t) {
        return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count());
    };
    std::fprintf(out,"[at1-tail] kind=%s frame=%llu a=%llu b=%llu begin=%lld end=%lld\n",event.name,
        static_cast<unsigned long long>(event.frame),static_cast<unsigned long long>(event.a),
        static_cast<unsigned long long>(event.b),ns(event.begin),ns(event.end));
}

inline constexpr unsigned event_limit=8192;
// One bounded journal shared by EE, render and the submit worker. A
// timed scope never writes to the log while those owners can delay a frame.
class EventJournal {
    std::mutex mutex_;
    std::array<Event,event_limit> samples_{};
    std::size_t size_{};
    bool overflow_{};
public:
    void add(const Event &event) {
        std::lock_guard guard(mutex_);
        if (size_ < samples_.size()) samples_[size_++] = event;
        else overflow_ = true;
    }
    void finish(std::FILE *out) {
        std::lock_guard guard(mutex_);
        for (std::size_t i=0;i<size_;++i) write_event(out,samples_[i]);
        if (overflow_) std::fputs("[at1-tail] event limit reached\n",out);
        size_=0;
        overflow_=false;
    }
};
inline EventJournal &event_journal() { static EventJournal journal; return journal; }
inline bool defer_events{}; // Set once by the host, before starting any runtime workers.
inline void finish_events(std::FILE *out) { if (defer_events) event_journal().finish(out); }

struct DeferEvents {
    DeferEvents() { defer_events=range().first!=0; }
    ~DeferEvents() { finish_events(stderr); }
};

inline std::atomic<unsigned> events{};
inline void event(const char *name, std::uint64_t frame, std::uint64_t a, std::uint64_t b,
                  Clock::time_point begin, Clock::time_point end) {
    const Event sample{name,frame,a,b,begin,end};
    if (defer_events) {
        event_journal().add(sample);
        return;
    }
    const auto index=events.fetch_add(1,std::memory_order_relaxed);
    if (index == event_limit) std::fputs("[at1-tail] event limit reached\n",stderr);
    if (index < event_limit) write_event(stderr,sample);
}

struct Scope {
    const char *name;
    std::uint64_t frame, a, b;
    Clock::time_point begin;
    std::chrono::nanoseconds minimum;
    Scope(const char *kind,std::uint64_t frame_,std::uint64_t a_=0,std::uint64_t b_=0,
          std::chrono::nanoseconds minimum_={})
        : name(kind),frame(frame_),a(a_),b(b_),
          begin(frame_ && includes(frame_) ? Clock::now() : Clock::time_point{}),minimum(minimum_) {}
    Scope(const Scope &)=delete;
    ~Scope() {
        if (begin == Clock::time_point{}) return;
        const auto end=Clock::now();
        if (end-begin>=minimum) event(name,frame,a,b,begin,end);
    }
};

// Render owner only. Defer host samples until exit so logging cannot delay a
// wake, deadline, or native submit. The key is a source present marker, not an ACK.
enum class WindowDecision : unsigned { hidden, unavailable, no_work, capped, rejected, submitted, deferred, pending };
class WindowPresentTrace {
    struct Sample {
        const char *kind;
        std::uint64_t frame, a, b;
        Clock::time_point begin, end;
    };
    std::array<Sample,4096> samples_{};
    std::size_t size_{}, omitted_{};
    std::uint64_t marker_{};
    unsigned last_[2]{~0u,~0u};
public:
    void record(const char *kind, std::uint64_t frame, std::uint64_t a, std::uint64_t b,
                Clock::time_point begin, Clock::time_point end) {
        if (size_ < samples_.size()) samples_[size_++] = {kind,frame,a,b,begin,end};
        else ++omitted_;
    }
    void decision(std::uint64_t frame, bool pre, WindowDecision result, bool allow_repeat,
                  Clock::time_point begin, Clock::time_point deadline) {
        const auto end = Clock::now();
        if (includes(frame)) {
            if (marker_ != frame) {
                marker_ = frame;
                last_[0] = last_[1] = ~0u;
            }
            const unsigned state = static_cast<unsigned>(result) * 2 + unsigned(allow_repeat);
            if (state == last_[pre] && result != WindowDecision::submitted) return;
            last_[pre] = state;
            const auto next_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline.time_since_epoch()).count();
            record(pre ? "window-present-pre" : "window-present-post",frame,state,next_ns,begin,end);
        } else if (end - begin >= std::chrono::milliseconds(6)) {
            record("window-present-slow",frame,static_cast<unsigned>(result),pre,begin,end);
        }
    }
    void finish(std::FILE *stream) const {
        const auto ns=[](Clock::time_point t) {
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count());
        };
        for (std::size_t i=0;i<size_;++i) {
            const auto &s=samples_[i];
            std::fprintf(stream,"[at1-tail] kind=%s frame=%llu a=%llu b=%llu begin=%lld end=%lld\n",s.kind,
                         static_cast<unsigned long long>(s.frame),static_cast<unsigned long long>(s.a),
                         static_cast<unsigned long long>(s.b),ns(s.begin),ns(s.end));
        }
        std::fprintf(stream,"[at1-window-tail] records=%zu omitted=%zu\n",size_,omitted_);
    }
};

} // namespace ps2::tail_trace
