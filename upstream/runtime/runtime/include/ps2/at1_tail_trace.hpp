#pragma once

#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace ps2::tail_trace {

using Clock = std::chrono::steady_clock;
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
// Render owner only. Source posts carry their own frame/queue identity instead.
inline thread_local std::uint64_t source_frame = 0;
inline std::atomic<unsigned> events{0};
inline void event(const char *name, std::uint64_t frame, std::uint64_t a, std::uint64_t b,
                  Clock::time_point begin, Clock::time_point end) {
    constexpr unsigned limit=8192;
    const auto index=events.fetch_add(1,std::memory_order_relaxed);
    if (index == limit) std::fputs("[at1-tail] event limit reached\n",stderr);
    if (index >= limit) return;
    const auto ns=[](Clock::time_point t) {
        return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count());
    };
    std::fprintf(stderr,"[at1-tail] kind=%s frame=%llu a=%llu b=%llu begin=%lld end=%lld\n",name,
        static_cast<unsigned long long>(frame),static_cast<unsigned long long>(a),static_cast<unsigned long long>(b),ns(begin),ns(end));
}

struct Scope {
    const char *name;
    std::uint64_t frame, a, b;
    Clock::time_point begin;
    Scope(const char *kind,std::uint64_t frame_,std::uint64_t a_=0,std::uint64_t b_=0)
        : name(kind),frame(frame_),a(a_),b(b_),begin(frame_ && includes(frame_) ? Clock::now() : Clock::time_point{}) {}
    Scope(const Scope &)=delete;
    ~Scope() { if (begin != Clock::time_point{}) event(name,frame,a,b,begin,Clock::now()); }
};

} // namespace ps2::tail_trace
