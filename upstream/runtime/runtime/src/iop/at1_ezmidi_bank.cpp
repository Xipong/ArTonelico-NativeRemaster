#include "at1_ezmidi_bank.hpp"

#include "at1_ezmidi_bytes.hpp"

#include <cstddef>
#include <stdexcept>

namespace ps2::iop::at1_ezmidi {
namespace {

using namespace bank_detail;
constexpr std::size_t adpcm_block_bytes = 16;

[[noreturn]] void malformed() {
    throw std::runtime_error("Invalid EzMIDI instrument bank");
}

class Table {
public:
    explicit Table(Bytes chunk) : chunk_(chunk), count_(table_count(chunk, 16, chunk.u32(12))) {}

    std::size_t size() const { return count_; }

    std::optional<Bytes> record(std::size_t index) const {
        if (index >= count_) return std::nullopt;
        const auto offset = chunk_.u32(16u + index * 4u);
        if (offset == absent) return std::nullopt;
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
                                      std::shared_ptr<const std::vector<std::uint8_t>> archive,
                                      std::size_t body_offset,std::size_t body_bytes) {
    if (!archive || body_offset>archive->size() || body_bytes>archive->size()-body_offset)
        malformed();
    const auto body=std::span(*archive).subspan(body_offset,body_bytes);
    const Bytes source(header);
    const auto version = source.chunk(0, "sreV");
    const auto head = source.chunk(version.size(), "daeH");
    if (head.u32(12) != header.size() || head.u32(16) != body.size() ||
        body.empty() || body.size() % adpcm_block_bytes) malformed();

    InstrumentBank bank;
    bank.archive_=std::move(archive);
    bank.body_offset_=body_offset;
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
                               std::uint32_t((end - start) / adpcm_block_bytes), rate});
        expected_start = end;
    }
    const auto program_location = head.u32(20);
    if (program_location != absent) {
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
    } else if (head.u32(24) != absent || head.u32(28) != absent) {
        malformed();
    }

    const auto effect_location = head.u32(36);
    if (effect_location != absent) {
        const auto effects = source.chunk(effect_location, "bteS");
        const auto directory_start = effects.u32(16);
        if (directory_start < 20) malformed();
        const auto directory = effects.tail(directory_start);
        bank.effects_.resize(table_count(directory, 4, directory.u32(0)));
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

WaveBlocks InstrumentBank::blocks(unsigned index) const {
    const auto &sample=wave(index);
    constexpr auto bytes=sizeof(audio::native_adpcm::Block);
    return {std::span(*archive_).subspan(body_offset_+sample.first_block*bytes,sample.block_count*bytes)};
}

}
