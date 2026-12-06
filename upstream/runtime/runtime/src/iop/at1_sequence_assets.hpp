#pragma once

#include "at1_ezmidi_bank.hpp"
#include "at1_ezmidi_sequence.hpp"
#include "at1_native_lzr.hpp"
#include "at1_sequence_catalog.hpp"
#include "ps2/disc.hpp"

#include <array>
#include <optional>
#include <stdexcept>
#include <vector>

namespace ps2::iop::at1_ezmidi {

struct AudioBank {
    InstrumentBank instruments;
    SequenceBank sequences;
};

inline AudioBank read_audio_bank(const BankAsset &asset) {
    constexpr std::size_t pack_limit = 1u << 20;
    const auto bytes = disc::named_resource(asset.archive, pack_limit);
    if (!bytes)
        throw std::runtime_error("Missing installed EzMIDI sound bank");
    const auto member = [&](AssetSpan source) {
        if (source.offset > bytes->size() || source.bytes > bytes->size() - source.offset)
            throw std::runtime_error("Truncated installed EzMIDI sound bank");
        return std::span<const std::uint8_t>(*bytes).subspan(source.offset, source.bytes);
    };
    const auto sequence = at1_native_lzr::decode(member(asset.sequence), pack_limit);
    const auto header = at1_native_lzr::decode(member(asset.header), pack_limit);
    return {decode_instrument_bank(header, bytes, asset.body.offset, asset.body.bytes), decode_sequence_bank(sequence)};
}

class Banks {
public:
    const AudioBank &get(unsigned id) {
        if (id >= entries_.size()) throw std::runtime_error("Invalid EzMIDI bank identity");
        const auto mount = disc::mount_revision();
        if (mount != mount_) {
            entries_ = {};
            mount_ = mount;
        }
        auto &entry = entries_[id];
        if (!entry) entry.emplace(read_audio_bank(bank_assets[id]));
        return *entry;
    }

private:
    std::uint64_t mount_{};
    std::array<std::optional<AudioBank>, bank_assets.size()> entries_;
};

}
