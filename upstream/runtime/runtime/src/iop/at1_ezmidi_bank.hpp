#pragma once

#include "native_adpcm.hpp"

#include <cstdint>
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

class InstrumentBank {
public:
    const EffectTimbre *effect(unsigned bank, unsigned timbre) const;
    const MidiProgram *program(unsigned number) const;
    const Wave &wave(unsigned index) const;
    std::span<const audio::native_adpcm::Block> blocks(unsigned index) const;

private:
    struct EffectGroup {
        std::uint8_t first_timbre{};
        std::vector<EffectTimbre> timbres;
    };

    std::vector<Wave> waves_;
    std::vector<audio::native_adpcm::Block> blocks_;
    std::vector<EffectGroup> effects_;
    std::vector<std::optional<MidiProgram>> programs_;

    friend InstrumentBank decode_instrument_bank(std::span<const std::uint8_t>, std::span<const std::uint8_t>);
};

// HD and BD are the decompressed members of the same installed sound pack.
InstrumentBank decode_instrument_bank(std::span<const std::uint8_t> header,
                                      std::span<const std::uint8_t> body);

}
