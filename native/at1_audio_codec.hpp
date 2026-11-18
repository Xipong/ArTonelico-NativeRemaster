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
struct DecodedPair {
    std::int32_t first, second, raw_first, raw_second;
    std::int32_t old_newest, low_nibble;
};
struct DecodedBlock {
    std::array<std::int16_t,32> pcm;
    History history;
    DecodedPair final_pair;
    unsigned clipped_samples;
};
inline DecodedBlock decode_block(std::span<const std::uint8_t,16> payload, std::uint16_t scale,
                                Coefficients coefficients, History history) {
    const auto predict=[&](History h) {
        const auto wrapped=std::bit_cast<std::int32_t>(
            std::uint32_t(coefficients.newest*h.newest)+
            std::uint32_t(coefficients.older*h.older));
        return std::int32_t(wrapped>=0 ? wrapped/4096 :
            -((-std::int64_t(wrapped)+4095)/4096));
    };
    const auto delta=[](unsigned nibble){return int(nibble)-int(nibble>=8)*16;};
    DecodedBlock block{};
    for(unsigned i=0;i<16;++i) {
        const auto old_newest=history.newest;
        const auto raw_first=predict(history)+delta(payload[i]>>4)*int(scale);
        const auto first=std::clamp(raw_first,-32768,32767);
        history={std::int16_t(first),old_newest};
        const auto low=delta(payload[i]&15);
        const auto raw_second=predict(history)+low*int(scale);
        const auto second=std::clamp(raw_second,-32768,32767);
        history={std::int16_t(second),std::int16_t(first)};
        block.pcm[2*i]=std::int16_t(first);
        block.pcm[2*i+1]=std::int16_t(second);
        block.final_pair={first,second,raw_first,raw_second,old_newest,low};
        block.clipped_samples+=unsigned(first!=raw_first)+unsigned(second!=raw_second);
    }
    block.history=history;
    return block;
}
}
