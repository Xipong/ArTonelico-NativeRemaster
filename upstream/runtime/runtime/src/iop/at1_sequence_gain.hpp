#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>

namespace ps2::iop::at1_ezmidi {

struct Pan {
    std::int16_t offset{};
    bool negative_phase{};
};

inline unsigned ratio_q7(unsigned value) { return value * 128 / 127; }

inline Pan position_voice(int authored_pan, int adjustment, bool phase_pan) {
    adjustment = std::clamp(adjustment, -63, 63);
    if (!phase_pan)
        return {static_cast<std::int16_t>(std::min(std::abs(authored_pan), 127) + adjustment - 64), false};

    auto angle = std::abs(authored_pan) + adjustment;
    auto invert = authored_pan < 0;
    if (angle < 0) {
        angle = -angle;
        invert = !invert;
    }
    if (angle >= 128) {
        angle = 256 - angle;
        invert = !invert;
    }
    return {static_cast<std::int16_t>(angle - 64), invert};
}

inline std::array<std::int16_t, 2> output_gain(unsigned channel_gain, unsigned group_gain,
                                               unsigned left, unsigned right, bool negative_phase) {
    const auto group_level = (channel_gain * group_gain) >> 8;
    const int phase = negative_phase ? -2 : 2;
    return {
        static_cast<std::int16_t>(phase * int(std::min(0x3fffu, (group_level * left) >> 7))),
        static_cast<std::int16_t>(phase * int(std::min(0x3fffu, (group_level * right) >> 7)))
    };
}

inline std::array<std::int16_t, 2> output_gain(unsigned channel_gain, unsigned group_gain, Pan pan) {
    const auto attenuated = std::max(0, (63 - std::abs(int(pan.offset))) * 128 / 63);
    const auto left = pan.offset > 0 ? unsigned(attenuated) : 128u;
    const auto right = pan.offset < 0 ? unsigned(attenuated) : 128u;
    return output_gain(channel_gain, group_gain, left, right, pan.negative_phase);
}

inline std::array<std::int16_t, 2> modulated_gain(unsigned channel_gain, unsigned group_gain,
                                                  std::int32_t pan_q12) {
    const int angle = static_cast<std::int8_t>(pan_q12 / 4096);
    const unsigned left = angle >= 127 ? 0u : angle > 64 ? unsigned((128 - angle) * 2) : 128u;
    const unsigned right = angle < 64 ? unsigned(angle * 2) & 255u : 128u;
    return output_gain(channel_gain, group_gain, left, right, false);
}

inline std::array<std::int16_t, 2> voice_gain(unsigned raw_gain, unsigned channel,
                                              unsigned expression, unsigned group_gain, Pan pan) {
    return output_gain((channel * expression * raw_gain) >> 14, group_gain, pan);
}

}
