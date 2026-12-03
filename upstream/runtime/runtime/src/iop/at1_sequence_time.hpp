#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace ps2::iop::at1_ezmidi {

// The original sequencers accumulated microseconds in units of 1/128. The
// retained quantum sets event ordering at a deadline. Idle ports need no tick.
inline constexpr std::uint64_t service_microseconds = 4167;
inline constexpr std::uint64_t quantum_credit = service_microseconds * 128;
inline constexpr std::uint64_t cycles_per_quantum = service_microseconds * 36864 / 1000;

struct SequenceTime {
    std::uint64_t quantum{};
    std::uint64_t unused_credit{};

    std::uint64_t next(std::uint64_t cost) const {
        const auto missing = cost > unused_credit ? cost - unused_credit : 0;
        const auto elapsed = missing / quantum_credit + (missing % quantum_credit != 0);
        return elapsed > std::numeric_limits<std::uint64_t>::max() - quantum
            ? std::numeric_limits<std::uint64_t>::max()
            : quantum + elapsed;
    }

    std::uint32_t advance(std::uint64_t tick_cost, std::uint32_t ticks, std::uint64_t available) {
        if (available < quantum) return 0;
        const auto through = std::min(next(tick_cost * ticks), available);
        unused_credit += (through - quantum) * quantum_credit;
        quantum = through;
        const auto earned = std::min<std::uint64_t>(unused_credit / tick_cost, ticks);
        unused_credit -= earned * tick_cost;
        return static_cast<std::uint32_t>(earned);
    }

    void start(std::uint64_t minimum_quantum) {
        quantum = minimum_quantum;
        unused_credit = quantum_credit;
    }

    template <class Stream>
    void state(Stream &stream) {
        stream.pod(quantum);
        stream.pod(unused_credit);
    }
};

inline std::uint64_t effect_tick_cost(unsigned speed_permille) {
    return std::max(1u, 128000000u / std::max(1u, speed_permille));
}

inline std::uint64_t midi_tick_cost(std::uint32_t tempo, unsigned ppqn, unsigned speed) {
    // The MIDI module divides for the PPQN before applying its Q8 speed.
    return std::max<std::uint64_t>(1, ((std::uint64_t(tempo) * 128 / ppqn) * 256) /
                                      std::max(1u, speed));
}

}
