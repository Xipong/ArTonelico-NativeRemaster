#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <variant>
#include <vector>

namespace ps2::iop::at1_ezmidi {

struct EffectNote {
    std::uint32_t tick;
    std::uint8_t bank, timbre, velocity;
};

struct SequenceSettings {
    std::uint8_t gain, pan;
    std::uint16_t speed; // Per thousand. At 1000, one effect tick is one millisecond.
};

struct EffectTrack {
    SequenceSettings settings;
    std::uint32_t end_tick{};
    std::vector<EffectNote> notes;
};

struct EffectGroup {
    SequenceSettings settings;
    std::vector<std::optional<EffectTrack>> tracks;
};

struct MidiKeyOn { std::uint8_t note, velocity; };
struct MidiKeyOff { std::uint8_t note; };
struct MidiSelectProgram { std::uint8_t program; };
struct MidiPitch { std::uint16_t bend; };
struct MidiTempo { std::uint32_t microseconds_per_quarter; };
struct MidiEnd {};

enum class Controller : std::uint8_t {
    modulation = 1,
    portamento_time = 5,
    data_entry = 6,
    volume = 7,
    pan = 10,
    expression = 11,
    data_entry_low = 38,
    sustain = 64,
    portamento = 65,
    portamento_control = 84,
    parameter_low = 98,
    parameter_high = 99
};

struct MidiControl {
    Controller controller;
    std::uint8_t value;
};

struct MidiRepeat {
    std::size_t next_event;
    std::uint8_t id;
    std::uint8_t count; // Zero repeats without a finite limit.
};

struct MidiEvent {
    using Command = std::variant<MidiKeyOn, MidiKeyOff, MidiControl, MidiSelectProgram,
                                 MidiPitch, MidiTempo, MidiRepeat, MidiEnd>;
    std::uint32_t delta;
    std::uint8_t channel;
    Command command;
};

struct MidiTrack {
    std::uint16_t pulses_per_quarter;
    std::vector<MidiEvent> events;
};

struct SequenceBank {
    std::optional<MidiTrack> midi;
    std::vector<std::optional<EffectGroup>> effects;

    const EffectTrack *effect(unsigned group, unsigned track) const noexcept {
        if (group >= effects.size() || !effects[group]) return nullptr;
        const auto &tracks = effects[group]->tracks;
        if (track >= tracks.size() || !tracks[track]) return nullptr;
        return &*tracks[track];
    }
};

namespace sequence_detail {

inline constexpr std::uint32_t absent = 0xffffffffu;

inline void require(bool accepted, const char *reason) {
    if (!accepted) throw std::runtime_error(reason);
}

class Bytes {
    std::span<const std::uint8_t> bytes_;

public:
    explicit Bytes(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    std::size_t size() const { return bytes_.size(); }

    Bytes sub(std::size_t offset, std::size_t size) const {
        require(offset <= bytes_.size() && size <= bytes_.size() - offset,
                "Truncated EzMIDI sequence data");
        return Bytes(bytes_.subspan(offset, size));
    }

    std::uint8_t byte(std::size_t offset) const {
        return sub(offset, 1).bytes_[0];
    }

    std::uint16_t u16(std::size_t offset) const {
        const auto row = sub(offset, 2).bytes_;
        return std::uint16_t(row[0] | (unsigned(row[1]) << 8));
    }

    std::uint32_t u32(std::size_t offset) const {
        const auto row = sub(offset, 4).bytes_;
        return row[0] | (std::uint32_t(row[1]) << 8) | (std::uint32_t(row[2]) << 16) |
               (std::uint32_t(row[3]) << 24);
    }

    Bytes chunk(std::size_t offset, std::string_view kind) const {
        const auto head = sub(offset, 12).bytes_;
        const auto signature = std::string_view(reinterpret_cast<const char *>(head.data()), 8);
        require(signature.starts_with("IECS") && signature.substr(4) == kind,
                "Invalid EzMIDI sequence chunk");
        const auto length = u32(offset + 8);
        require(length >= 12, "Invalid EzMIDI sequence chunk length");
        return sub(offset, length);
    }
};

class Cursor {
    Bytes bytes_;
    std::size_t position_{};

public:
    explicit Cursor(Bytes bytes) : bytes_(bytes) {}
    bool done() const { return position_ == bytes_.size(); }
    std::uint8_t peek() const { return bytes_.byte(position_); }
    std::uint8_t take() { return bytes_.byte(position_++); }

    std::uint32_t variable() {
        std::uint32_t value{};
        for (int i = 0; i < 4; ++i) {
            const auto part = take();
            value = (value << 7) | (part & 0x7fu);
            if (part < 0x80) return value;
        }
        throw std::runtime_error("Invalid EzMIDI sequence delay");
    }
};

inline SequenceSettings settings(Bytes bytes, std::size_t at) {
    const SequenceSettings value{bytes.byte(at), bytes.byte(at + 1), bytes.u16(at + 2)};
    require(value.gain <= 127 && value.pan <= 127 && value.speed != 0,
            "Invalid EzMIDI sequence settings");
    return value;
}

inline std::size_t table_count(Bytes bytes, std::size_t start, std::uint32_t last) {
    const auto count = std::uint64_t(last) + 1;
    require(start <= bytes.size() && count <= (bytes.size() - start) / 4,
            "Invalid EzMIDI sequence index");
    return static_cast<std::size_t>(count);
}

// modsesq::21F8 resolves a group, then an effect, from qseS-relative
// offsets. Across the mounted banks, effect tracks use only play and end.
inline std::vector<std::optional<EffectGroup>> effects(Bytes chunk) {
    const auto groups_begin = std::size_t(chunk.u32(0x10)) + 0x10;
    const auto groups_count = table_count(chunk, groups_begin, chunk.u32(0x0c));
    std::vector<std::optional<EffectGroup>> groups(groups_count);
    for (std::size_t group = 0; group < groups_count; ++group) {
        const auto row = chunk.u32(groups_begin + group * 4);
        if (row == absent) continue;
        const auto tracks_begin = std::size_t(row) + 4 + chunk.u32(std::size_t(row) + 4);
        const auto tracks_count = table_count(chunk, tracks_begin, chunk.u32(row));
        auto &target = groups[group].emplace(EffectGroup{
            settings(chunk, std::size_t(row) + 8), {}});
        target.tracks.resize(tracks_count);
        for (std::size_t track = 0; track < tracks_count; ++track) {
            const auto head = chunk.u32(tracks_begin + track * 4);
            if (head == absent) continue;
            const auto rel_commands = chunk.u32(head);
            require(rel_commands >= 16, "Invalid EzMIDI effect track header");
            auto &out = target.tracks[track].emplace(EffectTrack{
                settings(chunk, std::size_t(head) + 4), 0, {}});
            Cursor commands(chunk.sub(std::size_t(head) + rel_commands,
                                      chunk.u32(std::size_t(head) + 8)));
            std::uint32_t tick{};
            for (;;) {
                const auto delta = commands.variable();
                require(delta <= std::numeric_limits<std::uint32_t>::max() - tick,
                        "EzMIDI effect timeline overflow");
                tick += delta;
                const auto op = commands.take();
                if (op == 0xff) {
                    require(commands.done(), "Trailing EzMIDI effect events");
                    out.end_tick = tick;
                    break;
                }
                require(op == 0x90, "Unsupported EzMIDI effect event");
                const auto bank = commands.take();
                const auto timbre = commands.take();
                const auto velocity = commands.take();
                require(velocity <= 127, "Invalid EzMIDI effect velocity");
                out.notes.push_back({tick, bank, timbre, velocity});
            }
        }
    }
    return groups;
}

inline Controller controller(std::uint8_t number) {
    switch (number) {
    case 1: case 5: case 6: case 7: case 10: case 11:
    case 38: case 64: case 65: case 84: case 98: case 99:
        return static_cast<Controller>(number);
    default:
        throw std::runtime_error("Unsupported EzMIDI MIDI controller");
    }
}

struct MidiLoops {
    struct Start {
        std::size_t next_event;
        std::uint64_t tick;
    };

    std::array<std::optional<Start>, 128> starts;
    std::optional<std::uint8_t> parameter, loop;

    MidiEvent::Command control(Controller cc, std::uint8_t value, std::size_t event,
                               std::uint64_t tick) {
        switch (cc) {
        case Controller::parameter_high:
            parameter = value;
            loop.reset();
            break;
        case Controller::data_entry:
            loop = value;
            if (parameter == 0) starts[value] = Start{event + 1, tick};
            break;
        case Controller::data_entry_low:
            if (parameter == 1) {
                require(loop.has_value() && starts[*loop].has_value() &&
                            starts[*loop]->next_event < event && starts[*loop]->tick < tick,
                        "Invalid EzMIDI MIDI repeat");
                return MidiRepeat{starts[*loop]->next_event, *loop, value};
            }
            break;
        default:
            break;
        }
        return MidiControl{cc, value};
    }
};

inline MidiTrack midi(Bytes chunk) {
    require(chunk.u32(0x0c) == 0, "Invalid EzMIDI MIDI roster");
    const auto header = std::size_t(chunk.u32(0x10));
    const auto ppqn = chunk.u16(header + 4);
    require(header >= 0x14 && chunk.u32(header) == 6 && ppqn != 0,
            "Invalid EzMIDI MIDI track header");
    const auto begin = header + 6;
    Cursor stream(chunk.sub(begin, chunk.size() - begin));
    MidiTrack result{ppqn, {}};
    MidiLoops loops{};
    std::uint8_t status{};
    std::uint64_t tick{};
    bool attached{};
    for (;;) {
        const auto delta = attached ? 0u : stream.variable();
        tick += delta;
        const auto next = stream.peek();
        attached = false;
        if (next == 0xff) {
            stream.take();
            const auto type = stream.take();
            const auto length = stream.variable();
            if (type == 0x2f && length == 0) {
                result.events.push_back({delta, 0, MidiEnd{}});
                return result;
            }
            require(type == 0x51 && length == 3, "Unsupported EzMIDI MIDI metadata");
            const auto high = std::uint32_t(stream.take()) << 16;
            const auto middle = std::uint32_t(stream.take()) << 8;
            const auto tempo = high | middle | stream.take();
            require(tempo != 0, "Invalid EzMIDI MIDI tempo");
            result.events.push_back({delta, 0, MidiTempo{tempo}});
            continue;
        }
        if (next >= 0x80) status = stream.take();
        const auto channel = std::uint8_t(status & 0x0f);
        const auto data = [&stream, &attached](bool last) {
            const auto value = stream.take();
            require(value < 0x80 || last, "Invalid EzMIDI MIDI data byte");
            if (last) attached = value >= 0x80;
            return std::uint8_t(value & 0x7f);
        };
        MidiEvent::Command command;
        switch (status & 0xf0) {
        case 0x80:
            command = MidiKeyOff{data(true)};
            break;
        case 0x90: {
            const auto note = data(false);
            const auto velocity = data(true);
            if (velocity) command = MidiKeyOn{note, velocity};
            else command = MidiKeyOff{note};
            break;
        }
        case 0xb0: {
            const auto cc = controller(data(false));
            command = loops.control(cc, data(true), result.events.size(), tick);
            break;
        }
        case 0xc0:
            command = MidiSelectProgram{data(true)};
            break;
        case 0xe0: {
            const auto low = data(false);
            command = MidiPitch{std::uint16_t(low | (unsigned(data(true)) << 7))};
            break;
        }
        default:
            throw std::runtime_error("Unsupported EzMIDI MIDI event");
        }
        result.events.push_back({delta, channel, command});
    }
}

} // namespace sequence_detail

inline SequenceBank decode_sequence_bank(std::span<const std::uint8_t> bytes) {
    using namespace sequence_detail;
    const Bytes source(bytes);
    const auto version = source.chunk(0, "sreV");
    require(version.size() == 16 && version.u16(14) == 2, "Invalid EzMIDI sequence version");
    const auto header = source.chunk(version.size(), "uqeS");
    require(header.size() == 32 && header.u32(0x0c) == source.size() &&
                header.u32(0x10) == absent && header.u32(0x1c) == absent,
            "Invalid EzMIDI sequence header");
    const auto midi_chunk = header.u32(0x14);
    const auto effect_chunk = header.u32(0x18);
    const auto first_chunk = version.size() + header.size();
    require((midi_chunk != absent || effect_chunk != absent) &&
                (midi_chunk == absent || midi_chunk >= first_chunk) &&
                (effect_chunk == absent || effect_chunk >= first_chunk),
            "Invalid EzMIDI sequence lanes");
    SequenceBank result;
    if (midi_chunk != absent) result.midi = midi(source.chunk(midi_chunk, "idiM"));
    if (effect_chunk != absent) result.effects = effects(source.chunk(effect_chunk, "qseS"));
    return result;
}

} // namespace ps2::iop::at1_ezmidi
