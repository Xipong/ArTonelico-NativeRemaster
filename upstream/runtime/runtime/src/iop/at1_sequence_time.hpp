#pragma once

#include "ps2/audio_sequence.hpp"

#include <algorithm>
#include <cstdint>

namespace ps2::iop::at1_ezmidi {

// The original sequencers accumulated microseconds in units of 1/128. The
// retained quantum sets event ordering at a deadline. Idle ports need no tick.
inline constexpr std::uint64_t service_microseconds = 4167;
inline constexpr std::uint64_t quantum_credit = service_microseconds * 128;
inline constexpr std::uint64_t cycles_per_quantum = service_microseconds * 36864 / 1000;

using SequenceTime = audio::sequence::QuantumClock<quantum_credit>;

inline unsigned modulation_ticks(unsigned milliseconds) {
    constexpr unsigned period_q8 = service_microseconds * 256 / 1000;
    return unsigned(std::uint64_t(milliseconds) * 256 / period_q8);
}

inline std::uint64_t effect_tick_cost(unsigned speed_permille) {
    return std::max(1u, 128000000u / std::max(1u, speed_permille));
}

inline std::uint64_t midi_tick_cost(std::uint32_t tempo, unsigned ppqn, unsigned speed) {
    // The MIDI module divides for the PPQN before applying its Q8 speed.
    return std::max<std::uint64_t>(1, ((std::uint64_t(tempo) * 128 / ppqn) * 256) /
                                      std::max(1u, speed));
}

}
