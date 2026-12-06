#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace ps2::audio::voice_dsp {

enum Phase { kOff, kAttack, kDecay, kSustain, kRelease };

struct Envelope {
    int counter = 0;
    std::int32_t level = 0;

    void step(int rate, bool decrease, bool exponential) {
        const int shift = rate >> 2;
        int cycles = 1 << std::max(0, shift - 11);
        if (exponential && !decrease && level > 0x6000) cycles *= 4;
        if (++counter < cycles) return;
        counter = 0;
        const int step = decrease ? -8 + (rate & 3) : 7 - (rate & 3);
        int delta = step * (1 << std::max(0, 11 - shift));
        // The chip scales an exponential decrease with a shift, which rounds down. A division rounds to 0, which made the step 0 once
        // the step times the level fell under 0x8000, so a release stopped short (at 4095 for rates 44 and up, lower for faster ones) and the voice never
        // went off: ENVX never read 0 and Digital Devil Saga's sound driver stopped starting effects (a wall switch made no sound).
        if (exponential && decrease) delta = (delta * level) >> 15;
        level = std::clamp(level + delta, 0, 0x7FFF);
    }
};

inline void update_envelope(Envelope &e, Phase &phase, std::uint16_t adsr1, std::uint16_t adsr2) {
    switch (phase) {
    case kAttack:
        e.step((adsr1 >> 8) & 0x7F, false, adsr1 & 0x8000u);
        if (e.level >= 0x7FFF) phase = kDecay;
        break;
    case kDecay:
        e.step(((adsr1 >> 4) & 0xF) << 2, true, true);
        if (e.level <= ((adsr1 & 0xF) + 1) * 0x800) phase = kSustain;
        break;
    case kSustain:
        e.step((adsr2 >> 6) & 0x7F, adsr2 & 0x4000u, adsr2 & 0x8000u);
        break;
    case kRelease:
        e.step((adsr2 & 0x1F) << 2, true, adsr2 & 0x20u);
        if (e.level <= 0) phase = kOff;
        break;
    default:
        break;
    }
}

// Sony Gaussian polyphase kernel, independently generated from Near's public-domain
// analytic generator (credit nocash/Ryphecha):
// https://forums.nesdev.org/viewtopic.php?t=10586&start=30
// All 1024 mapped taps and per-product >>15 rounding agree with PCSX2 SPU2
// at 9fe8235edaf38a257fbe464fec0f1d664f607346 (interpolate_table.h, Mixer.cpp).
// These are fixed coefficients, not a runtime floating-point approximation.
inline constexpr std::int16_t gaussian[512] = {
    -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1,
    0, 0, 0, 0, 0, 0, 0, 1,
    1, 1, 1, 2, 2, 2, 3, 3,
    3, 4, 4, 5, 5, 6, 7, 7,
    8, 9, 9, 10, 11, 12, 13, 14,
    15, 16, 17, 18, 19, 21, 22, 24,
    25, 27, 28, 30, 32, 33, 35, 37,
    39, 41, 44, 46, 48, 51, 53, 56,
    58, 61, 64, 67, 70, 73, 77, 80,
    84, 87, 91, 95, 99, 103, 107, 111,
    116, 120, 125, 130, 135, 140, 145, 150,
    156, 161, 167, 173, 179, 186, 192, 199,
    205, 212, 219, 227, 234, 242, 250, 257,
    266, 274, 283, 291, 300, 309, 319, 328,
    338, 348, 358, 369, 379, 390, 401, 412,
    424, 436, 448, 460, 473, 485, 498, 512,
    525, 539, 553, 567, 582, 597, 612, 627,
    643, 659, 675, 692, 708, 726, 743, 761,
    779, 797, 816, 835, 854, 874, 894, 914,
    935, 956, 977, 999, 1020, 1043, 1066, 1089,
    1112, 1136, 1160, 1184, 1209, 1234, 1260, 1286,
    1312, 1339, 1366, 1394, 1422, 1450, 1479, 1508,
    1537, 1567, 1598, 1628, 1660, 1691, 1723, 1756,
    1789, 1822, 1856, 1890, 1924, 1959, 1995, 2031,
    2067, 2104, 2141, 2179, 2217, 2256, 2295, 2334,
    2374, 2415, 2456, 2497, 2539, 2582, 2624, 2668,
    2712, 2756, 2801, 2846, 2892, 2938, 2985, 3032,
    3079, 3128, 3176, 3225, 3275, 3325, 3376, 3427,
    3479, 3531, 3584, 3637, 3691, 3745, 3799, 3855,
    3910, 3967, 4023, 4081, 4138, 4197, 4255, 4315,
    4374, 4435, 4495, 4557, 4619, 4681, 4744, 4807,
    4871, 4935, 5000, 5065, 5131, 5197, 5264, 5332,
    5399, 5468, 5536, 5606, 5676, 5746, 5817, 5888,
    5959, 6032, 6104, 6177, 6251, 6325, 6400, 6475,
    6550, 6626, 6702, 6779, 6856, 6934, 7012, 7091,
    7170, 7249, 7329, 7409, 7490, 7571, 7653, 7735,
    7817, 7900, 7983, 8066, 8150, 8234, 8319, 8404,
    8489, 8575, 8661, 8748, 8834, 8922, 9009, 9097,
    9185, 9273, 9362, 9451, 9541, 9630, 9720, 9811,
    9901, 9992, 10083, 10174, 10266, 10358, 10450, 10542,
    10635, 10727, 10820, 10913, 11007, 11100, 11194, 11288,
    11382, 11476, 11571, 11665, 11760, 11855, 11950, 12045,
    12140, 12236, 12331, 12427, 12522, 12618, 12714, 12809,
    12905, 13001, 13097, 13193, 13289, 13385, 13481, 13577,
    13673, 13769, 13865, 13961, 14056, 14152, 14248, 14343,
    14439, 14534, 14630, 14725, 14820, 14915, 15010, 15104,
    15199, 15293, 15387, 15481, 15575, 15669, 15762, 15855,
    15948, 16041, 16133, 16226, 16317, 16409, 16500, 16592,
    16682, 16773, 16863, 16953, 17042, 17131, 17220, 17308,
    17396, 17484, 17571, 17658, 17744, 17830, 17916, 18001,
    18086, 18170, 18254, 18337, 18420, 18502, 18584, 18665,
    18746, 18826, 18905, 18985, 19063, 19141, 19219, 19295,
    19372, 19447, 19522, 19597, 19671, 19744, 19816, 19888,
    19959, 20030, 20100, 20169, 20238, 20306, 20373, 20439,
    20505, 20570, 20634, 20698, 20760, 20822, 20884, 20944,
    21004, 21063, 21121, 21178, 21235, 21290, 21345, 21399,
    21452, 21505, 21556, 21607, 21657, 21706, 21754, 21801,
    21848, 21893, 21938, 21982, 22025, 22066, 22107, 22148,
    22187, 22225, 22262, 22299, 22334, 22369, 22402, 22435,
    22467, 22498, 22527, 22556, 22584, 22611, 22637, 22662,
    22686, 22709, 22731, 22752, 22772, 22791, 22809, 22826,
    22842, 22857, 22872, 22885, 22897, 22908, 22918, 22927,
    22935, 22942, 22948, 22953, 22957, 22960, 22962, 22963,
};

// The four chronological taps are [current-3, current-2, current-1, current].
// Keep the chip/reference's causal delay and 8-bit fractional phase, including
// its small DC attenuation. Do not normalize the table or substitute a single
// shift after summation: each signed product rounds down independently.
// Lay out the immutable kernel in the order of the four reads for each phase.
inline constexpr auto gaussian_phases = [] {
    std::array<std::array<std::int16_t, 4>, 256> phases{};
    for (unsigned p = 0; p < phases.size(); ++p)
        phases[p] = {gaussian[255 - p], gaussian[511 - p], gaussian[256 + p], gaussian[p]};
    return phases;
}();

inline std::int32_t gaussian_sample(const std::int16_t *current, const std::int16_t *previous, std::uint32_t position) {
    const unsigned index = position >> 12;
    const auto &c = gaussian_phases[(position >> 4) & 255u];
    const auto convolve = [&](const std::int16_t *s) {
        return ((c[0] * s[0]) >> 15) + ((c[1] * s[1]) >> 15) +
               ((c[2] * s[2]) >> 15) + ((c[3] * s[3]) >> 15);
    };
    if (index >= 3) return convolve(current + (index - 3));
    // Only the first three sample positions straddle a decoded-block boundary.
    const std::int16_t prefix[] = {previous[index], index < 2 ? previous[index + 1] : current[0],
                                   index == 0 ? previous[2] : current[index - 1], current[index]};
    return convolve(prefix);
}

}
