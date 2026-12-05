#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>

// Native ADX block mathematics only. No guest CPU/RAM, instruction budget,
// transport, playback device or persistent global state. Fixed extents and
// signed-16 coefficients/history make the arithmetic domain explicit.
namespace at1::audio::adx {
struct History { std::int16_t newest, older; };
struct Coefficients { std::int16_t newest, older; };
struct Header {
    std::uint16_t scale, next_seed;
    bool end;
    static Header read(std::span<const std::uint8_t,2> bytes, std::uint16_t seed,
                              std::int16_t multiplier, std::int16_t increment) {
        const unsigned header=(unsigned(bytes[0])<<8)|bytes[1];
        const auto next=std::int32_t(seed)*multiplier+std::int32_t(increment);
        return {std::uint16_t(((header^seed)&8191)+1),
                std::uint16_t(std::uint32_t(next)&32767),bool(header&32768)};
    }
};
inline std::int32_t prediction(std::uint32_t newer_product, std::uint32_t older_product) {
    return std::bit_cast<std::int32_t>(newer_product + older_product) >> 12;
}

inline std::int32_t sample_sum(std::int32_t prediction, std::uint32_t delta, std::uint32_t scale) {
    return std::bit_cast<std::int32_t>(std::uint32_t(prediction) + delta * scale);
}

struct DecodedBlock {
    std::array<std::int16_t, 32> pcm;
    History history;
};
inline History decode_block_into(std::span<const std::uint8_t,16> payload, std::uint16_t scale,
                                 Coefficients coefficients, History history, std::span<std::int16_t,32> out) {
    std::int32_t newest = history.newest, older = history.older;
    const auto next_sample = [&](std::int32_t delta) {
        const auto predicted = prediction(coefficients.newest * newest, coefficients.older * older);
        older = newest;
        newest = std::clamp(sample_sum(predicted, std::uint32_t(delta), scale), -32768, 32767);
        return static_cast<std::int16_t>(newest);
    };
    for (unsigned i = 0; i < payload.size(); ++i) {
        const auto byte = payload[i];
        out[2 * i] = next_sample(int((byte >> 4) ^ 8) - 8);
        out[2 * i + 1] = next_sample(int((byte & 15) ^ 8) - 8);
    }
    return {static_cast<std::int16_t>(newest), static_cast<std::int16_t>(older)};
}

inline DecodedBlock decode_block(std::span<const std::uint8_t,16> payload, std::uint16_t scale,
                                Coefficients coefficients, History history) {
    DecodedBlock block;
    block.history = decode_block_into(payload, scale, coefficients, history, block.pcm);
    return block;
}
}
