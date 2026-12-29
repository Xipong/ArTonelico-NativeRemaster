#pragma once
// Trace the source and render queue clocks independently of live replay.
#include "ps2/source_frame_range.hpp"
#include <cstdint>
#include <cstdio>

namespace ps2::motion_ingress {
using Range = diagnostics::SourceFrameRange<64>;
inline const Range &range() noexcept {
    static const auto selection = Range::from_environment("AT1_MOTION_INGRESS_TRACE");
    return selection;
}

// Both owners advance on the same queued VBlank, not on the EE's latest
// frame as seen from a different thread. seal is the actual queued token
// when it occurred in this source tick; it is not derived from the tick number.
class ClockTrace {
    std::uint64_t tick_{}, seal_{};
    std::uint64_t reported_{}; // hostile rewind/repeated markers cannot flood the log
public:
    void seal(std::uint64_t source) noexcept { if (tick_) seal_=source; }
    void turn(const Range &selection, std::uint64_t next, const char *owner, std::FILE *to=stderr) noexcept {
        if (next==tick_) return;
        if (tick_) {
            const auto bit=std::uint64_t(1)<<(tick_-selection.first);
            if (!(reported_&bit)) {
                reported_|=bit;
                std::fprintf(to,"[at1-motion-ingress] owner=%s tick=%llu seal=%llu\n",owner,
                             (unsigned long long)tick_,(unsigned long long)seal_);
            }
            seal_=0;
        }
        tick_=selection.includes(next) ? next : 0;
    }
};
inline ClockTrace ee, render;
} // namespace ps2::motion_ingress
