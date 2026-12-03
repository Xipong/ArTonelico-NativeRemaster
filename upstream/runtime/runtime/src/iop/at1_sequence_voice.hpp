#pragma once

#include "native_adpcm.hpp"
#include "voice_dsp.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ps2::iop::at1_ezmidi {

namespace voice_dsp = audio::voice_dsp;
namespace native_adpcm = audio::native_adpcm;

struct VoiceParameters {
    std::uint16_t pitch{};
    std::uint16_t attack_decay{};
    std::uint16_t sustain_release{};
    std::int16_t left_gain{}, right_gain{};
    std::uint8_t routing{};
};

// Wave blocks belong to the immutable bank. Each note owns its predictor,
// fractional sample position and envelope independently of other notes.
class Voice {
public:
    using Block = native_adpcm::Block;

    void start(std::span<const Block> wave, const VoiceParameters &parameters) {
        *this = Voice{};
        parameters_ = parameters;
        if (wave.empty()) return;
        phase_ = voice_dsp::kAttack;
        read_block(wave[0]);
    }

    bool active() const { return phase_ != voice_dsp::kOff; }
    bool releasing() const { return phase_ == voice_dsp::kRelease; }
    int envelope_level() const { return envelope_.level; }

    void release() {
        if (active()) phase_ = voice_dsp::kRelease;
    }

    void release_quickly() {
        parameters_.sustain_release = 0xc021;
        release();
    }

    void update(std::uint16_t pitch, std::int16_t left_gain, std::int16_t right_gain) {
        parameters_.pitch = pitch;
        parameters_.left_gain = left_gain;
        parameters_.right_gain = right_gain;
    }

    void mix(std::span<const Block> wave, std::int32_t (*dry)[2],
             std::int32_t (*wet)[2], std::size_t frames) {
        const auto step = std::min<std::uint32_t>(parameters_.pitch, 0x3fffu);
        for (std::size_t frame = 0; frame < frames && active(); ++frame) {
            const auto sample = voice_dsp::gaussian_sample(
                samples_.data(), history_.data(), position_);
            position_ += step;
            if (position_ >= samples_.size() * 4096) {
                position_ -= samples_.size() * 4096;
                next_block(wave);
            }
            voice_dsp::update_envelope(envelope_, phase_, parameters_.attack_decay,
                                       parameters_.sustain_release);
            const auto shaped = (sample * envelope_.level) >> 15;
            const auto left = (shaped * parameters_.left_gain) >> 15;
            const auto right = (shaped * parameters_.right_gain) >> 15;
            if (parameters_.routing & 1u) dry[frame][0] += left;
            if (parameters_.routing & 2u) dry[frame][1] += right;
            if (parameters_.routing & 4u) wet[frame][0] += left;
            if (parameters_.routing & 8u) wet[frame][1] += right;
        }
    }

    template <class Stream>
    void state(Stream &stream) {
        stream.pod(parameters_.pitch);
        stream.pod(parameters_.attack_decay);
        stream.pod(parameters_.sustain_release);
        stream.pod(parameters_.left_gain);
        stream.pod(parameters_.right_gain);
        stream.pod(parameters_.routing);
        stream.pod(predictor_);
        stream.pod(envelope_);
        stream.pod(samples_);
        stream.pod(history_);
        stream.pod(position_);
        stream.pod(block_);
        stream.pod(loop_);
        stream.pod(phase_);
    }

    bool matches(std::span<const Block> wave) const {
        return block_ < wave.size() && loop_ < wave.size() &&
               position_ < samples_.size() * 4096 && phase_ <= voice_dsp::kRelease &&
               phase_ >= voice_dsp::kOff && envelope_.level >= 0 &&
               envelope_.level <= 0x7fff && envelope_.counter >= 0;
    }

private:
    void read_block(const Block &block) {
        if (block[0] & 0x400u) loop_ = block_;
        native_adpcm::decode(block, predictor_, samples_);
    }

    void next_block(std::span<const Block> wave) {
        const auto flags = wave[block_][0] >> 8;
        if ((flags & 3u) == 1u) {
            phase_ = voice_dsp::kOff;
            envelope_.level = 0;
            return;
        }
        const auto next = (flags & 1u) ? loop_ : block_ + 1;
        if (next >= wave.size()) {
            phase_ = voice_dsp::kOff;
            envelope_.level = 0;
            return;
        }
        block_ = next;
        std::copy_n(samples_.end() - history_.size(), history_.size(), history_.begin());
        read_block(wave[block_]);
    }

    VoiceParameters parameters_;
    native_adpcm::History predictor_;
    voice_dsp::Envelope envelope_;
    std::array<std::int16_t, native_adpcm::block_samples> samples_{};
    std::array<std::int16_t, 3> history_{};
    std::uint32_t position_{}, block_{}, loop_{};
    voice_dsp::Phase phase_ = voice_dsp::kOff;
};

}
