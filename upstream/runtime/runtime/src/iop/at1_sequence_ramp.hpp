#pragma once

#include <algorithm>
#include <cstdint>

namespace ps2::iop::at1_ezmidi {

struct NoteRamp {
    std::uint64_t first_quantum{};
    std::int32_t from{}, target{}, velocity{};
    std::uint32_t duration{};

    void start(std::uint64_t quantum, int current_q, int end, int delta_q, unsigned ticks) {
        first_quantum = quantum;
        from = current_q;
        target = end;
        velocity = static_cast<std::int32_t>(std::int64_t(delta_q) / ticks);
        duration = ticks;
    }

    bool active(std::uint64_t through) const { return duration && through >= first_quantum; }

    std::int64_t value(std::uint64_t through, unsigned fraction) {
        const auto elapsed = through - first_quantum;
        const auto scale = 1 << fraction;
        if (elapsed < duration) return from + std::int64_t(elapsed) * velocity;
        duration = 0;
        return std::int64_t(target) * scale;
    }

    template <class Stream>
    void state(Stream &stream) {
        stream.pod(first_quantum);
        stream.pod(from);
        stream.pod(target);
        stream.pod(velocity);
        stream.pod(duration);
    }
};

inline unsigned modulation_ticks(unsigned milliseconds) {
    constexpr unsigned period_q8 = 4167 * 256 / 1000;
    return unsigned(std::uint64_t(milliseconds) * 256 / period_q8);
}

}
