#include "at1_ezmidi_bank.hpp"

#include <bit>
#include <cstddef>
#include <stdexcept>
#include <string_view>

namespace ps2::iop::at1_ezmidi {
namespace {

constexpr std::uint32_t missing = 0xffffffffu;
constexpr std::size_t adpcm_block_bytes = 16;

[[noreturn]] void malformed() {
    throw std::runtime_error("Invalid EzMIDI instrument bank");
}

class Bytes {
public:
    explicit Bytes(std::span<const std::uint8_t> data) : data_(data) {}

    std::size_t size() const { return data_.size(); }

    Bytes range(std::size_t offset, std::size_t length) const {
        if (offset > size() || length > size() - offset) malformed();
        return Bytes(data_.subspan(offset, length));
    }

    Bytes tail(std::size_t offset) const {
        if (offset > size()) malformed();
        return range(offset, size() - offset);
    }

    std::uint8_t u8(std::size_t offset) const { return range(offset, 1).data_[0]; }

    std::int8_t s8(std::size_t offset) const { return std::bit_cast<std::int8_t>(u8(offset)); }

    std::uint16_t u16(std::size_t offset) const {
        const auto v = range(offset, 2).data_;
        return std::uint16_t(v[0] | (std::uint16_t(v[1]) << 8));
    }

    std::uint32_t u32(std::size_t offset) const {
        const auto v = range(offset, 4).data_;
        return std::uint32_t(v[0]) | (std::uint32_t(v[1]) << 8) |
               (std::uint32_t(v[2]) << 16) | (std::uint32_t(v[3]) << 24);
    }

    void require(std::size_t offset, std::string_view expected) const {
        const auto actual = range(offset, expected.size()).data_;
        for (std::size_t i = 0; i < expected.size(); ++i)
            if (actual[i] != std::uint8_t(expected[i])) malformed();
    }

    Bytes chunk(std::size_t offset, std::string_view identifier) const {
        const auto rest = tail(offset);
        rest.require(0, "IECS");
        rest.require(4, identifier);
        const auto length = rest.u32(8);
        if (length < 12) malformed();
        return rest.range(0, length);
    }

private:
    std::span<const std::uint8_t> data_;
};

class Table {
public:
    explicit Table(Bytes chunk) : chunk_(chunk) {
        const auto last = chunk_.u32(12);
        if (last >= (chunk_.size() - 16u) / 4u) malformed();
        count_ = std::size_t(last) + 1u;
    }

    std::size_t size() const { return count_; }

    std::optional<Bytes> record(std::size_t index) const {
        if (index >= count_) return std::nullopt;
        const auto offset = chunk_.u32(16u + index * 4u);
        if (offset == missing) return std::nullopt;
        if (offset < 16u + count_ * 4u) malformed();
        return chunk_.tail(offset);
    }

    Bytes require(std::size_t index) const {
        const auto row = record(index);
        if (!row) malformed();
        return *row;
    }

private:
    Bytes chunk_;
    std::size_t count_{};
};

MidiSample decode_midi_sample(Bytes row, std::size_t wave_count) {
    MidiSample sample;
    sample.wave = row.u16(0);
    sample.base_note = row.u8(11);
    sample.detune = row.s8(12);
    sample.pan = row.u8(13);
    sample.priority = row.u8(15);
    sample.gain = row.u8(16);
    sample.attack_decay = row.u16(18);
    sample.sustain_release = row.u16(20);
    sample.routing = row.u8(41);
    // Every mounted MIDI instrument uses the whole velocity range and has
    // zero velocity/envelope follow slopes and disabled LFO oscillators.
    if (sample.wave >= wave_count || row.u8(2) != 1 || row.u8(4) != 127 || row.u8(14) ||
        row.u8(5) || row.u8(8) || row.u8(22) || row.u8(24) || row.u8(26) ||
        row.u8(28) || row.u8(30) || (row.u8(40) & 0x77u)) malformed();
    return sample;
}

EffectTimbre decode_effect(Bytes row, std::size_t wave_count) {
    EffectTimbre result;
    result.wave = row.u16(0);
    result.gain = row.u8(3);
    result.pan = row.u8(4);
    result.transpose = row.s8(5);
    result.detune = row.s8(6);
    result.priority = row.u8(9);
    result.phase_pan = (row.u8(12) & 1u) != 0;
    result.routing = row.u8(13);
    result.attack_decay = row.u16(14);
    result.sustain_release = row.u16(16);
    // Installed effects use linear velocity and the shared logical port group.
    if (result.wave >= wave_count || row.u8(2) || row.u8(7) || row.u8(8) ||
        row.u8(42) || row.u8(43) || (row.u8(49) & 0x77u)) malformed();
    return result;
}

}

InstrumentBank decode_instrument_bank(std::span<const std::uint8_t> header,
                                      std::span<const std::uint8_t> body) {
    const Bytes source(header);
    const Bytes samples(body);
    const auto version = source.chunk(0, "sreV");
    const auto head = source.chunk(version.size(), "daeH");
    if (head.u32(12) != header.size() || head.u32(16) != body.size() ||
        body.empty() || body.size() % adpcm_block_bytes) malformed();

    InstrumentBank bank;
    const Table wave_info(source.chunk(head.u32(32), "igaV"));
    bank.waves_.reserve(wave_info.size());
    std::size_t expected_start = 0;
    for (std::size_t index = 0; index < wave_info.size(); ++index) {
        const auto row = wave_info.require(index);
        const auto start = row.u32(0);
        const auto end = index + 1u < wave_info.size() ? wave_info.require(index + 1u).u32(0) : body.size();
        const auto rate = row.u16(4);
        const auto loop = row.u8(6);
        if (start != expected_start || end <= start || end > body.size() ||
            end % adpcm_block_bytes || rate == 0 || loop > 1) malformed();
        bank.waves_.push_back({std::uint32_t(start / adpcm_block_bytes),
                               std::uint32_t((end - start) / adpcm_block_bytes), rate, loop != 0});
        expected_start = end;
    }
    bank.blocks_.reserve(body.size() / adpcm_block_bytes);
    for (std::size_t offset = 0; offset < body.size(); offset += adpcm_block_bytes) {
        audio::native_adpcm::Block block;
        for (std::size_t word = 0; word < block.size(); ++word)
            block[word] = samples.u16(offset + 2u * word);
        bank.blocks_.push_back(block);
    }

    const auto program_location = head.u32(20);
    if (program_location != missing) {
        const Table programs(source.chunk(program_location, "gorP"));
        const Table sets(source.chunk(head.u32(24), "tesS"));
        const Table midi_samples(source.chunk(head.u32(28), "lpmS"));
        bank.programs_.resize(programs.size());
        for (std::size_t number = 0; number < programs.size(); ++number) {
            const auto row = programs.record(number);
            if (!row) continue;
            auto &program = bank.programs_[number].emplace();
            program.gain = row->u8(6);
            program.pan = row->u8(7);
            program.transpose = row->s8(8);
            program.detune = row->s8(9);
            if (row->u8(10) || row->u8(12) || row->u8(14) || row->u8(15)) malformed();
            const auto count = row->u8(4);
            const auto stride = row->u8(5);
            const auto first = row->u32(0);
            if (stride < 20 || first < 36u) malformed();
            const auto splits = row->range(first, std::size_t(count) * stride);
            for (std::size_t i = 0; i < count; ++i) {
                const auto split = splits.range(i * stride, stride);
                const auto set = sets.require(split.u16(0));
                // In the installed roster a split has a single sample in a
                // linear, full-range velocity set. Resolve the indirection once.
                if (set.u8(0) || set.u8(1) != 1 || set.u8(2) != 127 || set.u8(3) != 1 ||
                    split.u8(10) || split.u8(12) || split.u8(14)) malformed();
                auto &record = program.splits.emplace_back();
                record.sample = decode_midi_sample(midi_samples.require(set.u16(4)), bank.waves_.size());
                record.low_note = split.u8(2);
                record.high_note = split.u8(4);
                record.bend_down = split.u16(6);
                record.bend_up = split.u16(8);
                record.gain = split.u8(16);
                record.pan = split.u8(17);
                record.transpose = split.s8(18);
                record.detune = split.s8(19);
                if (record.low_note > record.high_note || record.high_note > 127) malformed();
            }
        }
    } else if (head.u32(24) != missing || head.u32(28) != missing) {
        malformed();
    }

    const auto effect_location = head.u32(36);
    if (effect_location != missing) {
        const auto effects = source.chunk(effect_location, "bteS");
        const auto directory_start = effects.u32(16);
        if (directory_start < 20) malformed();
        const auto directory = effects.tail(directory_start);
        const auto last = directory.u32(0);
        if (last >= (directory.size() - 4u) / 4u) malformed();
        bank.effects_.resize(last + 1u);
        const auto directory_end = directory_start + (bank.effects_.size() + 1u) * 4u;
        for (std::size_t i = 0; i < bank.effects_.size(); ++i) {
            const auto start = directory.u32(4u + 4u * i);
            const auto end = i + 1u < bank.effects_.size() ? directory.u32(8u + 4u * i) : effects.size();
            if (start < directory_end || end <= start) malformed();
            const auto group = effects.range(start, end - start);
            auto &decoded = bank.effects_[i];
            decoded.first_timbre = group.u8(5);
            const auto last_timbre = group.u8(6);
            const auto stride = group.u8(4);
            const auto first = group.u32(0);
            if (last_timbre < decoded.first_timbre || stride < 50 || first < 8u) malformed();
            const std::size_t count = last_timbre - decoded.first_timbre + 1u;
            const auto records = group.range(first, count * stride);
            decoded.timbres.reserve(count);
            for (std::size_t j = 0; j < count; ++j)
                decoded.timbres.push_back(decode_effect(records.range(j * stride, stride), bank.waves_.size()));
        }
    }
    if (bank.effects_.empty() && bank.programs_.empty()) malformed();
    return bank;
}

const EffectTimbre *InstrumentBank::effect(unsigned bank, unsigned timbre) const {
    if (bank >= effects_.size() || timbre < effects_[bank].first_timbre) return nullptr;
    const auto &group = effects_[bank];
    const auto index = timbre - group.first_timbre;
    return index < group.timbres.size() ? &group.timbres[index] : nullptr;
}

const MidiProgram *InstrumentBank::program(unsigned number) const {
    return number < programs_.size() && programs_[number] ? &*programs_[number] : nullptr;
}

const Wave &InstrumentBank::wave(unsigned index) const { return waves_.at(index); }

std::span<const audio::native_adpcm::Block> InstrumentBank::blocks(unsigned index) const {
    const auto &sample = wave(index);
    return std::span<const audio::native_adpcm::Block>(blocks_).subspan(sample.first_block, sample.block_count);
}

}
