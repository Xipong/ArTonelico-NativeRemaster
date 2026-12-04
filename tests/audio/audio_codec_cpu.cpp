#include "at1_audio_codec.hpp"

#include <cassert>

int main() {
    using namespace at1::audio::adx;
    std::array<std::uint8_t, 16> payload{};
    for (unsigned i = 0; i < payload.size(); ++i)
        payload[i] = static_cast<std::uint8_t>((i << 4) | (15 - i));
    const auto ramp = decode_block(payload, 100, {}, {});
    for (unsigned i = 0; i < ramp.pcm.size(); ++i) {
        const unsigned nibble = i % 2 ? 15 - i / 2 : i / 2;
        assert(ramp.pcm[i] == (int(nibble) - 16 * int(nibble >= 8)) * 100);
    }
    assert(ramp.history.newest == 0 && ramp.history.older == -100);

    // Unity predictor carries the first block's clipped history across a boundary.
    payload.fill(0x77);
    const auto rising = decode_block(payload, 8192, {4096, 0}, {});
    for (auto sample : rising.pcm) assert(sample == 32767);
    payload.fill(0x88);
    const auto falling = decode_block(payload, 8192, {4096, 0}, rising.history);
    for (auto sample : falling.pcm) assert(sample == -32768);

    // Both predictor products equal 2^30. Their 32-bit sum wraps before shifting.
    payload.fill(0);
    const auto wrapped = decode_block(payload, 1, {-32768, -32768}, {-32768, -32768});
    for (auto sample : wrapped.pcm) assert(sample == -32768);

    const auto header = Header::read(std::array<std::uint8_t, 2>{0x81, 0x23}, 0x120, -3, 11);
    assert(header.end && header.scale == 4 && header.next_seed == 31915);
}
