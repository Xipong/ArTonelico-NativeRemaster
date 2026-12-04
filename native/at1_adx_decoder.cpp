#include "at1_native_music.hpp"
#include "at1_audio_codec.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_native_music {
namespace {
std::int32_t signed_word(std::uint32_t bits) {
    return std::bit_cast<std::int32_t>(bits);
}

using ::at1::audio::adx::prediction;
using ::at1::audio::adx::sample_sum;

void multiply_result(Cpu &c, unsigned pipe, std::int32_t a, std::int32_t b) {
    const auto bits = std::uint64_t(std::int64_t(a) * b);
    c.lo.sd[pipe] = signed_word(std::uint32_t(bits));
    c.hi.sd[pipe] = signed_word(std::uint32_t(bits >> 32));
}

void charge(Cpu &c, unsigned cycles) {
    c.budget = signed_word(std::uint32_t(c.budget) - cycles);
}

struct Sample {
    std::int64_t value;
    bool clipped, below, above;
};

Sample limit_sample(std::int32_t raw, std::uint32_t bias, std::uint64_t extent, std::int64_t ceiling) {
    const bool clipped = std::uint64_t(std::int64_t(signed_word(std::uint32_t(raw) + bias))) > extent;
    const bool below = raw < -32768, above = raw > ceiling;
    return {clipped && below ? -32768 : clipped && above ? ceiling : raw, clipped, below, above};
}
}

// This address is also an EE dispatcher entry. The first predictor sum and
// the table address are live registers when execution enters here directly.
void finish_adx_pair(Cpu &c) {
    const bool first_clip = c.r[2].d[0] > c.r[8].d[0];
    auto first = c.r[4].sd[0];
    if (first_clip) {
        if (first > c.r[25].sd[0]) first = c.r[25].sd[0];
        if (c.r[3].d[0]) first = -32768;
    }
    const auto low = signed_word(ld32(c.r[12].w[0]));
    st16(c.r[6].w[0], std::uint16_t(first));
    const auto raw = sample_sum(prediction(c.r[17].w[0] * std::uint32_t(first), c.r[24].w[0]),
                                std::uint32_t(low), c.r[15].w[0]);
    const auto second = limit_sample(raw, c.r[9].w[0], c.r[8].d[0], c.r[25].sd[0]);
    multiply_result(c, 0, low, c.r[15].sw[0]);
    c.r[2].sd[0] = second.clipped ? -32768 : int(second.below);
    c.r[3].d[0] = second.clipped;
    c.r[4].sd[0] = second.value;
    c.r[5].d[0] = second.above;
    c.r[6].sd[0] = signed_word(c.r[6].w[0] + 2);
    c.r[12].d[0] = second.below;
    c.r[14].sd[0] = first;
    charge(c, 20 + 3 * (int(first_clip) + int(second.clipped)));
}

void decode_adx_pair(Cpu &c) {
    const auto packed = ld8(c.r[13].w[0]);
    const auto newer = c.r[5].sw[0];
    const auto first_prediction = prediction(c.r[17].w[0] * std::uint32_t(newer),
                                             c.r[16].w[0] * c.r[14].w[0]);
    const auto high = int(packed >> 4) - (packed & 0x80 ? 16 : 0);
    const auto raw = sample_sum(first_prediction, std::uint32_t(high), c.r[15].w[0]);
    multiply_result(c, 1, c.r[17].sw[0], newer);
    c.r[2].sd[0] = signed_word(std::uint32_t(raw) + c.r[9].w[0]);
    c.r[3].d[0] = raw < -32768;
    c.r[4].sd[0] = raw;
    c.r[12].sd[0] = signed_word(c.r[11].w[0] + 4 * (packed & 15));
    c.r[13].sd[0] = signed_word(c.r[13].w[0] + 1);
    c.r[24].sd[0] = signed_word(c.r[16].w[0] * std::uint32_t(newer));
    charge(c, 18);
    finish_adx_pair(c);
}

void decode_adx_stereo_payload(Cpu &c) {
    const auto left = std::uint8_t(c.r[3].w[0]), right = ld8(c.r[15].w[0] + 18);
    const auto first = [&](unsigned packed, unsigned channel_scale, unsigned newest, unsigned older) {
        const auto high = int(packed >> 4) - (packed & 0x80 ? 16 : 0);
        const auto pred = prediction(c.r[19].w[0] * c.r[newest].w[0], c.r[18].w[0] * c.r[older].w[0]);
        return limit_sample(sample_sum(pred, std::uint32_t(high), c.r[channel_scale].w[0]),
                            c.r[22].w[0], c.r[21].d[0], c.r[24].sd[0]);
    };
    const auto first_left = first(left, 23, 13, 10);
    const auto first_right = first(right, 20, 14, 16);
    const auto old_left = c.r[18].w[0] * c.r[13].w[0];
    const auto old_right = c.r[18].w[0] * c.r[14].w[0];
    multiply_result(c, 1, c.r[19].sw[0], c.r[14].sw[0]);

    // Either PCM destination may alias the next table lookup. Preserve the
    // source's load/store order, including overlapping left and right outputs.
    constexpr std::uint32_t table = 0xa736c8;
    const auto left_lookup = table + 4 * (left & 15);
    const auto left_low = ld32(left_lookup);
    st16(c.r[25].w[0], std::uint16_t(first_left.value));
    st16(c.r[8].w[0], std::uint16_t(first_right.value));
    const auto right_low = signed_word(ld32(table + 4 * (right & 15)));
    const auto pred_left = prediction(c.r[19].w[0] * std::uint32_t(first_left.value), old_left);
    const auto pred_right = prediction(c.r[19].w[0] * std::uint32_t(first_right.value), old_right);
    const auto second_left = limit_sample(sample_sum(pred_left, left_low, c.r[23].w[0]),
                                           c.r[22].w[0], c.r[21].d[0], c.r[24].sd[0]);
    const auto second_right = limit_sample(sample_sum(pred_right, std::uint32_t(right_low), c.r[20].w[0]),
                                            c.r[22].w[0], c.r[21].d[0], c.r[24].sd[0]);
    multiply_result(c, 0, right_low, c.r[20].sw[0]);
    c.r[2].sd[0] = second_right.clipped ? -32768 : 0;
    c.r[3].d[0] = second_right.below;
    c.r[4].d[0] = second_right.above;
    c.r[5].sd[0] = second_right.value;
    c.r[6].sd[0] = c.lo.sd[0];
    c.r[7].sd[0] = signed_word(old_right);
    c.r[8].sd[0] = signed_word(c.r[8].w[0] + 2);
    c.r[9].d[0] = right & 15;
    c.r[10].sd[0] = first_left.value;
    c.r[11].sd[0] = left_lookup;
    c.r[12].sd[0] = pred_right;
    c.r[13].sd[0] = second_left.value;
    c.r[14].sd[0] = c.r[16].sd[0] = first_right.value;
    c.r[15].sd[0] = signed_word(c.r[15].w[0] + 1);
    c.r[17].sd[0] = signed_word(old_left);
    c.r[25].sd[0] = signed_word(c.r[25].w[0] + 2);
    charge(c, 79 + 3 * (int(first_left.clipped) + int(first_right.clipped) +
                        int(second_left.clipped) + int(second_right.clipped)));
}

void decode_adx_stereo_pair(Cpu &c) {
    c.r[3].d[0] = ld8(c.r[15].w[0]);
    charge(c, 1);
    decode_adx_stereo_payload(c);
}

}
