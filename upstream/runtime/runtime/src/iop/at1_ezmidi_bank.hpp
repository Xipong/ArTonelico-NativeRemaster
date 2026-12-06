#pragma once

#include "native_adpcm.hpp"

#include <bit>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace ps2::iop::at1_ezmidi {

struct Wave {
    std::uint32_t first_block{}, block_count{};
    std::uint16_t rate{};
    bool loops{};
};

struct EffectTimbre {
    std::uint16_t wave{}, attack_decay{}, sustain_release{};
    std::uint8_t gain{}, pan{};
    std::int8_t transpose{}, detune{};
    std::uint8_t priority{}, routing{};
    bool phase_pan{};
};

struct MidiSample {
    std::uint16_t wave{}, attack_decay{}, sustain_release{};
    std::uint8_t base_note{}, gain{}, pan{}, priority{}, routing{};
    std::int8_t detune{};
};

struct MidiSplit {
    MidiSample sample;
    std::uint16_t bend_down{}, bend_up{};
    std::uint8_t low_note{}, high_note{};
    std::uint8_t gain{}, pan{};
    std::int8_t transpose{}, detune{};
};

struct MidiProgram {
    std::vector<MidiSplit> splits;
    std::uint8_t gain{}, pan{};
    std::int8_t transpose{}, detune{};
};

// The archive contains little-endian ADPCM words, which may begin at an
// unaligned byte address. Read a block by value without aliasing byte storage
// as an array of Block objects. The predictor remains local to each voice.
struct WaveBlocks {
    std::span<const std::uint8_t> bytes;
    bool empty() const { return bytes.empty(); }
    std::size_t size() const { return bytes.size()/sizeof(audio::native_adpcm::Block); }
    audio::native_adpcm::Block operator[](std::size_t index) const {
        audio::native_adpcm::Block block;
        const auto *p=bytes.data()+index*sizeof(block);
        if constexpr (std::endian::native==std::endian::little) {
            std::memcpy(block.data(),p,sizeof(block));
        } else {
            for (auto &word:block) {
                word=std::uint16_t(p[0] | unsigned(p[1])<<8);
                p+=2;
            }
        }
        return block;
    }
};

class InstrumentBank {
public:
    const EffectTimbre *effect(unsigned bank, unsigned timbre) const;
    const MidiProgram *program(unsigned number) const;
    const Wave &wave(unsigned index) const;
    WaveBlocks blocks(unsigned index) const;

private:
    struct EffectGroup {
        std::uint8_t first_timbre{};
        std::vector<EffectTimbre> timbres;
    };

    std::vector<Wave> waves_;
    std::shared_ptr<const std::vector<std::uint8_t>> archive_;
    std::size_t body_offset_{};
    std::vector<EffectGroup> effects_;
    std::vector<std::optional<MidiProgram>> programs_;

    friend InstrumentBank decode_instrument_bank(std::span<const std::uint8_t>,
        std::shared_ptr<const std::vector<std::uint8_t>>, std::size_t, std::size_t);
};

// HD and BD are the decompressed members of the same installed sound pack.
InstrumentBank decode_instrument_bank(std::span<const std::uint8_t> header,
                                      std::shared_ptr<const std::vector<std::uint8_t>> archive,
                                      std::size_t body_offset, std::size_t body_bytes);

}
