#pragma once

#include "adx_guest.hpp"

namespace ps2 {
inline unsigned mono_pairs{}, stereo_pairs{}, polls{};

inline void mono_pair(Cpu &cpu) {
    at1_native_music::decode_adx_pair(cpu);
    ++mono_pairs;
}

inline void stereo_pair(Cpu &cpu) {
    at1_native_music::decode_adx_stereo_pair(cpu);
    ++stereo_pairs;
}

bool preempt(Cpu &) {
    ++polls;
    return true;
}
}

namespace fixture {
inline ps2::Cpu randomized_cpu(std::mt19937 &random) {
    ps2::Cpu cpu;
    std::generate_n(reinterpret_cast<std::uint8_t *>(&cpu), sizeof cpu, [&] { return random(); });
    cpu.r[0] = {};
    return cpu;
}

// The original and transformed EE bodies run from identical state. Compare
// all guest RAM, registers and scheduler exits so untouched bytes stay covered.
struct AdxComparison {
    std::vector<std::uint8_t> before = std::vector<std::uint8_t>(ps2::kRamSize);
    std::vector<std::uint8_t> expected = std::vector<std::uint8_t>(ps2::kRamSize);

    struct Result { ps2::Cpu cpu; unsigned polls; };

    Result run(ps2::Cpu original, auto check, auto run_original, auto run_native) {
        using namespace ps2;
        auto native = original;
        std::memcpy(before.data(), g_ram, kRamSize);
        const auto start = polls;
        run_original(original);
        const auto original_polls = polls - start;
        std::memcpy(expected.data(), g_ram, kRamSize);
        std::memcpy(g_ram, before.data(), kRamSize);
        const auto split = polls;
        run_native(native);
        check(polls - split == original_polls);

        const bool same_cpu = std::memcmp(&original, &native, sizeof original) == 0;
        if (!same_cpu) {
            for (unsigned r = 0; r < 32; ++r)
                if (std::memcmp(&original.r[r], &native.r[r], sizeof original.r[r]))
                    std::cerr << "r" << r << ": " << original.r[r].sd[0] << " != " << native.r[r].sd[0] << '\n';
            std::cerr << "budget: " << original.budget << " != " << native.budget << '\n';
        }
        check(same_cpu);
        check(std::memcmp(expected.data(), g_ram, kRamSize) == 0);
        return {native, original_polls};
    }
};

// Exact 60-byte job layout witnessed by the actual game producer and caller.
struct AdxJob {
    std::uint32_t reserved[3], phase, completed, channels, input, blocks, left, right;
    std::int16_t left_history[2], right_history[2], coefficients[2];
    std::uint16_t seed;
    std::int16_t multiplier, increment, reserved_tail;
};
static_assert(sizeof(AdxJob) == 60 && offsetof(AdxJob, phase) == 12 && offsetof(AdxJob, seed) == 52);
}
