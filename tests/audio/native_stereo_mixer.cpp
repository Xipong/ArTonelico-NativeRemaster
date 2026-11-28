#include "iop/native_pcm.hpp"
#include <cassert>
#include <iostream>
#include <limits>

namespace {
using Mixer = ps2::audio::native_pcm::StereoMixer;
std::int64_t scale(std::int32_t sample, std::int32_t gain) {
    // Independent oracle: signed division, then explicitly round down.
    const auto value = std::int64_t(sample) * gain;
    return value / 32768 - (value < 0 && value % 32768 != 0 ? 1 : 0);
}
std::int16_t output(std::int64_t value) {
    return value < -32768 ? -32768 : value > 32767 ? 32767 : static_cast<std::int16_t>(value);
}
}
int main() {
    // Cancellation requires saturation AFTER adding sources, not for each bus.
    Mixer cancel;
    cancel.add(1000000, -1000000); cancel.add(-999999, 999999);
    assert((cancel.pcm16() == std::array<std::int16_t, 2>{1, -1}));
    Mixer extrema;
    for (unsigned i = 0; i < 48; ++i)
        extrema.add(std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::min());
    assert((extrema.pcm16() == std::array<std::int16_t, 2>{32767, -32768}));
    Mixer gain;
    gain.add(-32768, -32768, -32768, 0);
    assert((gain.pcm16() == std::array<std::int16_t, 2>{32767, 0}));
    Mixer half;
    half.add(3, -3, 16384, 16384);
    assert((half.pcm16() == std::array<std::int16_t, 2>{1, -2}));
    Mixer isolated;
    isolated.add(12345, 0); isolated.add(0, -12345);
    assert((isolated.pcm16() == std::array<std::int16_t, 2>{12345, -12345}));

    std::uint32_t state = 0xd31f9627;
    const auto random = [&] { state = state * 1664525u + 1013904223u; return state; };
    for (unsigned iteration = 0; iteration < 100000; ++iteration) {
        Mixer mix;
        std::int64_t left{}, right{};
        for (unsigned n = 0, count = 1 + random() % 48; n < count; ++n) {
            const auto l = static_cast<std::int32_t>(random());
            const auto r = static_cast<std::int32_t>(random());
            const auto gl = std::int32_t(random() % 65537) - 32768;
            const auto gr = std::int32_t(random() % 65537) - 32768;
            const auto source = mix.add(l, r, gl, gr);
            const auto expected_l = scale(l, gl), expected_r = scale(r, gr);
            assert(source.left == expected_l && source.right == expected_r);
            left += expected_l; right += expected_r;
        }
        assert((mix.pcm16() == std::array<std::int16_t, 2>{output(left), output(right)}));
    }
    std::cout << "native stereo mixer: 100000 randomized wide sums, signed gains, cancellation, channels PASS\n";
}
