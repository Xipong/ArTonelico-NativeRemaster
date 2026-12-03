#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace ps2::iop::at1_ezmidi {

// The admitted libsd image uses these lookup tables at 0x4860 and 0x4878.
// Each entry is floor(32768 * 2^(index/12)) or floor(32768 * 2^(index/1536)).
inline constexpr std::array<std::uint16_t, 12> semitone_pitch{{
    32768, 34716, 36780, 38967, 41285, 43740, 46340, 49096,
    52015, 55108, 58385, 61857,
}};
inline constexpr std::array<std::uint16_t, 128> fraction_pitch{{
    32768, 32782, 32797, 32812, 32827, 32842, 32856, 32871,
    32886, 32901, 32916, 32931, 32945, 32960, 32975, 32990,
    33005, 33020, 33035, 33050, 33065, 33080, 33094, 33109,
    33124, 33139, 33154, 33169, 33184, 33199, 33214, 33229,
    33244, 33259, 33274, 33289, 33304, 33319, 33334, 33349,
    33364, 33379, 33394, 33410, 33425, 33440, 33455, 33470,
    33485, 33500, 33515, 33530, 33546, 33561, 33576, 33591,
    33606, 33621, 33636, 33652, 33667, 33682, 33697, 33712,
    33728, 33743, 33758, 33773, 33789, 33804, 33819, 33834,
    33850, 33865, 33880, 33896, 33911, 33926, 33941, 33957,
    33972, 33987, 34003, 34018, 34033, 34049, 34064, 34080,
    34095, 34110, 34126, 34141, 34157, 34172, 34187, 34203,
    34218, 34234, 34249, 34265, 34280, 34296, 34311, 34327,
    34342, 34358, 34373, 34389, 34404, 34420, 34435, 34451,
    34466, 34482, 34497, 34513, 34528, 34544, 34560, 34575,
    34591, 34606, 34622, 34638, 34653, 34669, 34685, 34700,
}};

inline std::uint16_t wave_pitch(unsigned sample_rate, int semitones, int fractional) {
    semitones += fractional / 128;
    fractional %= 128;
    if (fractional < 0) {
        --semitones;
        fractional += 128;
    }
    int octave = semitones / 12;
    int note = semitones % 12;
    if (note < 0) {
        --octave;
        note += 12;
    }
    auto pitch = (unsigned(semitone_pitch[note]) * fraction_pitch[fractional]) >> 16;
    const int shift = 2 - octave;
    if (shift >= 32) return 0;
    if (shift > 0) pitch = (pitch + (1u << (shift - 1))) >> shift;
    const auto rate = (std::uint64_t(sample_rate) * 0x057619f1u) >> 26;
    return static_cast<std::uint16_t>(std::min<std::uint64_t>((pitch * rate) >> 16, 0x3fffu));
}

}
