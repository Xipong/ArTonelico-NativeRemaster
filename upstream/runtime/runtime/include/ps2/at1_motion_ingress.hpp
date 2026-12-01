#pragma once
// Opt-in source writer/ordered queue census, independent of live replay validity.
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace ps2::motion_ingress {
struct Range {
    std::uint64_t first{}, last{};
    static Range parse(std::string_view text) noexcept {
        const auto colon=text.find(':');
        if (!colon || colon==text.npos) return {};
        const auto read=[](std::string_view s,std::uint64_t &n) {
            const auto end=s.data()+s.size();
            const auto [at,ec]=std::from_chars(s.data(),end,n);
            return at==end && ec==std::errc{};
        };
        Range r;
        if (!read(text.substr(0,colon),r.first) || !read(text.substr(colon+1),r.last) ||
            !r.first || r.last<r.first || r.last-r.first>=64) return {};
        return r;
    }
    bool includes(std::uint64_t n) const noexcept { return first && first<=n && n<=last; }
};
inline const Range &range() noexcept {
    static const auto r=[] {
        const auto *env=std::getenv("AT1_MOTION_INGRESS_TRACE");
        return env ? Range::parse(env) : Range{};
    }();
    return r;
}

enum class Family { field, qmap_sprite, qmap_quad, actor_sprite, actor_strip, count };
enum class Step { writer, owned, stamped, stock, marked, split, decoded, kick, matched, admitted, count };
inline constexpr std::array names{"field", "qmap_sprite", "qmap_quad", "actor_sprite", "actor_strip"};
inline constexpr std::array steps{"writer", "owned", "stamped", "stock", "marked", "split", "decoded", "kick", "matched", "admitted"};
static_assert(names.size()==std::size_t(Family::count) && steps.size()==std::size_t(Step::count));

// Single thread per owner, including the inline (single-threaded) renderer.
// Both owners advance on the same queued VBlank, not on the EE's latest
// frame as seen from a different thread. seal is the actual queued token
// when it occurred in this source tick; it is not derived from the tick number.
class Census {
    std::array<std::array<unsigned,steps.size()>,names.size()> counters_{};
    std::uint64_t tick_{}, seal_{};
    std::uint64_t reported_{}; // hostile rewind/repeated markers cannot flood the log
public:
    bool active() const noexcept { return tick_!=0; }
    void hit(Family f,Step step) noexcept {
        if (active()) [[unlikely]] ++counters_[std::size_t(f)][std::size_t(step)];
    }
    void seal(std::uint64_t source) noexcept { if (active()) seal_=source; }
    void turn(const Range &selection, std::uint64_t next, const char *owner, std::FILE *to=stderr) noexcept {
        if (next==tick_) return;
        if (tick_) {
            const auto bit=std::uint64_t(1)<<(tick_-selection.first);
            if (!(reported_&bit)) {
                reported_|=bit;
                char line[2048]; // 5 families × 10 labels/counters, at most one line per owner/tick
                auto n=std::snprintf(line,sizeof line,"[at1-motion-ingress] owner=%s tick=%llu seal=%llu",owner,
                                     (unsigned long long)tick_,(unsigned long long)seal_);
                for (std::size_t f=0; f<names.size(); ++f)
                    for (std::size_t s=0; s<steps.size(); ++s)
                        if (const auto count=counters_[f][s])
                            n+=std::snprintf(line+n,sizeof line-std::size_t(n)," %s.%s=%u",names[f],steps[s],count);
                std::fprintf(to,"%s\n",line);
            }
            counters_={};
            seal_=0;
        }
        tick_=selection.includes(next) ? next : 0;
    }
};
inline Census ee, render;
} // namespace ps2::motion_ingress
